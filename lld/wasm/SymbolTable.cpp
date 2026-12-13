//===- SymbolTable.cpp ----------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "SymbolTable.h"
#include "Config.h"
#include "InputChunks.h"
#include "InputElement.h"
#include "WriterUtils.h"
#include "lld/Common/CommonLinkerContext.h"
#include <optional>

#define DEBUG_TYPE "lld"

using namespace llvm;
using namespace llvm::wasm;
using namespace llvm::object;

namespace lld::wasm {
SymbolTable *symtab;

void SymbolTable::addFile(InputFile *file, StringRef symName) {
  log("Processing: " + toString(file));

  // Lazy object file
  if (file->lazy) {
    if (auto *f = dyn_cast<BitcodeFile>(file)) {
      ctx.lazyBitcodeFiles.push_back(f);
      f->parseLazy();
    } else {
      cast<ObjFile>(file)->parseLazy();
    }
    return;
  }

  // .so file
  if (auto *f = dyn_cast<SharedFile>(file)) {
    // FIREBOX PATCH (firebox#25T): -t/--trace names every input file, shared
    // libraries included, as GNU ld and ELF lld do. Build tooling reads it to
    // learn which file -l<name> resolved to (CPython's ctypes.util
    // find_library runs `cc -Wl,-t -l<name>` and `ld -t -l<name>`).
    if (ctx.arg.trace)
      message(toString(file));
    // If we are not reporting undefined symbols that we don't actualy
    // parse the shared library symbol table.
    // FIREBOX PATCH (firebox#J38): a shared library has a place in the link
    // order too (InputFile::linkOrder), which the diagnostics name.
    f->linkOrder = nextLinkOrder++;
    f->parse();
    ctx.sharedFiles.push_back(f);
    return;
  }

  // stub file
  if (auto *f = dyn_cast<StubFile>(file)) {
    f->parse();
    ctx.stubFiles.push_back(f);
    return;
  }

  if (ctx.arg.trace)
    message(toString(file));

  // FIREBOX PATCH (firebox#J38): see InputFile::linkOrder.
  file->linkOrder = nextLinkOrder++;

  // LLVM bitcode file
  if (auto *f = dyn_cast<BitcodeFile>(file)) {
    // This order, first adding to `bitcodeFiles` and then parsing is necessary.
    // See https://github.com/llvm/llvm-project/pull/73095
    ctx.bitcodeFiles.push_back(f);
    f->parse(symName);
    return;
  }

  // Regular object file
  auto *f = cast<ObjFile>(file);
  f->parse(false);
  ctx.objectFiles.push_back(f);
}

// This function is where all the optimizations of link-time
// optimization happens. When LTO is in use, some input files are
// not in native object file format but in the LLVM bitcode format.
// This function compiles bitcode files into a few big native files
// using LLVM functions and replaces bitcode symbols with the results.
// Because all bitcode files that the program consists of are passed
// to the compiler at once, it can do whole-program optimization.
std::vector<ObjFile *> SymbolTable::compileBitcodeFiles() {
  // Prevent further LTO objects being included
  BitcodeFile::doneLTO = true;

  // Compile bitcode files and replace bitcode symbols.
  lto.reset(new BitcodeCompiler);
  for (BitcodeFile *f : ctx.bitcodeFiles)
    lto->add(*f);

  std::vector<ObjFile *> outputs;
  for (auto &file : lto->compile()) {
    auto *obj = cast<ObjFile>(file);
    obj->linkOrder = nextLinkOrder++; // FIREBOX PATCH (firebox#J38)
    obj->parse(true);
    ctx.objectFiles.push_back(obj);
    outputs.push_back(obj);
  }
  return outputs;
}

Symbol *SymbolTable::find(StringRef name) {
  auto it = symMap.find(CachedHashStringRef(name));
  if (it == symMap.end() || it->second == -1)
    return nullptr;
  return symVector[it->second];
}

void SymbolTable::replace(StringRef name, Symbol* sym) {
  auto it = symMap.find(CachedHashStringRef(name));
  symVector[it->second] = sym;
}

std::pair<Symbol *, bool> SymbolTable::insertName(StringRef name) {
  bool trace = false;
  auto p = symMap.insert({CachedHashStringRef(name), (int)symVector.size()});
  int &symIndex = p.first->second;
  bool isNew = p.second;
  if (symIndex == -1) {
    symIndex = symVector.size();
    trace = true;
    isNew = true;
  }

  if (!isNew)
    return {symVector[symIndex], false};

  Symbol *sym = reinterpret_cast<Symbol *>(make<SymbolUnion>());
  sym->isUsedInRegularObj = false;
  sym->canInline = true;
  sym->traced = trace;
  sym->forceExport = false;
  sym->referenced = !ctx.arg.gcSections;
  sym->nonWeakRef = false;
  symVector.emplace_back(sym);
  return {sym, true};
}

std::pair<Symbol *, bool> SymbolTable::insert(StringRef name,
                                              const InputFile *file) {
  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insertName(name);

  if (!file || file->kind() == InputFile::ObjectKind)
    s->isUsedInRegularObj = true;

  return {s, wasInserted};
}

static void reportTypeError(const Symbol *existing, const InputFile *file,
                            llvm::wasm::WasmSymbolType type) {
  error("symbol type mismatch: " + toString(*existing) + "\n>>> defined as " +
        toString(existing->getWasmType()) + " in " +
        toString(existing->getFile()) + "\n>>> defined as " + toString(type) +
        " in " + toString(file));
}

// Check the type of new symbol matches that of the symbol is replacing.
// Returns true if the function types match, false is there is a signature
// mismatch.
static bool signatureMatches(FunctionSymbol *existing,
                             const WasmSignature *newSig) {
  const WasmSignature *oldSig = existing->signature;

  // If either function is missing a signature (this happens for bitcode
  // symbols) then assume they match.  Any mismatch will be reported later
  // when the LTO objects are added.
  if (!newSig || !oldSig)
    return true;

  return *newSig == *oldSig;
}

static void checkGlobalType(const Symbol *existing, const InputFile *file,
                            const WasmGlobalType *newType) {
  if (!isa<GlobalSymbol>(existing)) {
    reportTypeError(existing, file, WASM_SYMBOL_TYPE_GLOBAL);
    return;
  }

  const WasmGlobalType *oldType = cast<GlobalSymbol>(existing)->getGlobalType();
  if (*newType != *oldType) {
    error("Global type mismatch: " + existing->getName() + "\n>>> defined as " +
          toString(*oldType) + " in " + toString(existing->getFile()) +
          "\n>>> defined as " + toString(*newType) + " in " + toString(file));
  }
}

static void checkTagType(const Symbol *existing, const InputFile *file,
                         const WasmSignature *newSig) {
  const auto *existingTag = dyn_cast<TagSymbol>(existing);
  if (!isa<TagSymbol>(existing)) {
    reportTypeError(existing, file, WASM_SYMBOL_TYPE_TAG);
    return;
  }

  const WasmSignature *oldSig = existingTag->signature;
  if (*newSig != *oldSig)
    warn("Tag signature mismatch: " + existing->getName() +
         "\n>>> defined as " + toString(*oldSig) + " in " +
         toString(existing->getFile()) + "\n>>> defined as " +
         toString(*newSig) + " in " + toString(file));
}

static void checkTableType(const Symbol *existing, const InputFile *file,
                           const WasmTableType *newType) {
  if (!isa<TableSymbol>(existing)) {
    reportTypeError(existing, file, WASM_SYMBOL_TYPE_TABLE);
    return;
  }

  const WasmTableType *oldType = cast<TableSymbol>(existing)->getTableType();
  if (newType->ElemType != oldType->ElemType) {
    error("Table type mismatch: " + existing->getName() + "\n>>> defined as " +
          toString(*oldType) + " in " + toString(existing->getFile()) +
          "\n>>> defined as " + toString(*newType) + " in " + toString(file));
  }
  // FIXME: No assertions currently on the limits.
}

static void checkDataType(const Symbol *existing, const InputFile *file) {
  if (!isa<DataSymbol>(existing))
    reportTypeError(existing, file, WASM_SYMBOL_TYPE_DATA);
}

DefinedFunction *SymbolTable::addSyntheticFunction(StringRef name,
                                                   uint32_t flags,
                                                   InputFunction *function) {
  LLVM_DEBUG(dbgs() << "addSyntheticFunction: " << name << "\n");
  assert(!find(name));
  ctx.syntheticFunctions.emplace_back(function);
  return replaceSymbol<DefinedFunction>(insertName(name).first, name,
                                        flags, nullptr, function);
}

// Adds an optional, linker generated, data symbol.  The symbol will only be
// added if there is an undefine reference to it, or if it is explicitly
// exported via the --export flag.  Otherwise we don't add the symbol and return
// nullptr.
DefinedData *SymbolTable::addOptionalDataSymbol(StringRef name,
                                                uint64_t value) {
  Symbol *s = find(name);
  if (!s && (ctx.arg.exportAll || ctx.arg.exportedSymbols.count(name) != 0))
    s = insertName(name).first;
  // FIREBOX PATCH (firebox#J38): a shared library's definition does not stop
  // the module defining its own, as in ELF's linker (whose shared symbols are
  // not defined ones): __dso_handle is each module's, and the object's hidden
  // reference to it took libc.so's, whose address it cannot have
  // (scanRelocations).
  else if (!s || (s->isDefined() && !s->isShared()))
    return nullptr;
  LLVM_DEBUG(dbgs() << "addOptionalDataSymbol: " << name << "\n");
  auto *rtn = replaceSymbol<DefinedData>(
      s, name, WASM_SYMBOL_VISIBILITY_HIDDEN | WASM_SYMBOL_ABSOLUTE);
  rtn->setVA(value);
  rtn->referenced = true;
  return rtn;
}

DefinedData *SymbolTable::addSyntheticDataSymbol(StringRef name,
                                                 uint32_t flags) {
  LLVM_DEBUG(dbgs() << "addSyntheticDataSymbol: " << name << "\n");
  assert(!find(name));
  return replaceSymbol<DefinedData>(insertName(name).first, name,
                                    flags | WASM_SYMBOL_ABSOLUTE);
}

DefinedGlobal *SymbolTable::addSyntheticGlobal(StringRef name, uint32_t flags,
                                               InputGlobal *global) {
  LLVM_DEBUG(dbgs() << "addSyntheticGlobal: " << name << " -> " << global
                    << "\n");
  assert(!find(name));
  ctx.syntheticGlobals.emplace_back(global);
  return replaceSymbol<DefinedGlobal>(insertName(name).first, name, flags,
                                      nullptr, global);
}

DefinedGlobal *SymbolTable::addOptionalGlobalSymbol(StringRef name,
                                                    InputGlobal *global) {
  Symbol *s = find(name);
  if (!s || s->isDefined())
    return nullptr;
  LLVM_DEBUG(dbgs() << "addOptionalGlobalSymbol: " << name << " -> " << global
                    << "\n");
  ctx.syntheticGlobals.emplace_back(global);
  return replaceSymbol<DefinedGlobal>(s, name, WASM_SYMBOL_VISIBILITY_HIDDEN,
                                      nullptr, global);
}

DefinedTable *SymbolTable::addSyntheticTable(StringRef name, uint32_t flags,
                                             InputTable *table) {
  LLVM_DEBUG(dbgs() << "addSyntheticTable: " << name << " -> " << table
                    << "\n");
  Symbol *s = find(name);
  assert(!s || s->isUndefined());
  if (!s)
    s = insertName(name).first;
  ctx.syntheticTables.emplace_back(table);
  return replaceSymbol<DefinedTable>(s, name, flags, nullptr, table);
}

static bool shouldReplace(const Symbol *existing, InputFile *newFile,
                          uint32_t newFlags) {
  // If existing symbol is undefined, replace it.
  if (!existing->isDefined()) {
    LLVM_DEBUG(dbgs() << "resolving existing undefined symbol: "
                      << existing->getName() << "\n");
    return true;
  }

  // FIREBOX PATCH (firebox#J38): the program's main, by either of its names,
  // is the executable's own over a shared library's, a weak one too, as ELF
  // binds a name to the executable's definition. (Other names keep the
  // upstream rule here, under which a library read first keeps a weak
  // name.)
  if (existing->isShared() &&
      (existing->getName() == "main" ||
       existing->getName() == "__main_argc_argv") &&
      symtab->isProgramMainLink()) {
    LLVM_DEBUG(dbgs() << "replacing a shared library's main\n");
    return true;
  }

  // Now we have two defined symbols. If the new one is weak, we can ignore it.
  if ((newFlags & WASM_SYMBOL_BINDING_MASK) == WASM_SYMBOL_BINDING_WEAK) {
    LLVM_DEBUG(dbgs() << "existing symbol takes precedence\n");
    return false;
  }

  // If the existing symbol is weak, we should replace it.
  if (existing->isWeak()) {
    LLVM_DEBUG(dbgs() << "replacing existing weak symbol\n");
    return true;
  }

  // Similarly with shared symbols
  if (existing->isShared()) {
    LLVM_DEBUG(dbgs() << "replacing existing shared symbol\n");
    return true;
  }

  // Neither symbol is week. They conflict.
  if (ctx.arg.allowMultipleDefinition)
    return false;

  errorOrWarn("duplicate symbol: " + toString(*existing) + "\n>>> defined in " +
              toString(existing->getFile()) + "\n>>> defined in " +
              toString(newFile));
  return true;
}

static void reportFunctionSignatureMismatch(StringRef symName,
                                            FunctionSymbol *sym,
                                            const WasmSignature *signature,
                                            InputFile *file,
                                            bool isError = true) {
  std::string msg =
      ("function signature mismatch: " + symName + "\n>>> defined as " +
       toString(*sym->signature) + " in " + toString(sym->getFile()) +
       "\n>>> defined as " + toString(*signature) + " in " + toString(file))
          .str();
  if (isError)
    error(msg);
  else
    warn(msg);
}

static void reportFunctionSignatureMismatch(StringRef symName,
                                            FunctionSymbol *a,
                                            FunctionSymbol *b,
                                            bool isError = true) {
  reportFunctionSignatureMismatch(symName, a, b->signature, b->getFile(),
                                  isError);
}

Symbol *SymbolTable::addSharedFunction(StringRef name, uint32_t flags,
                                       InputFile *file,
                                       const WasmSignature *sig) {
  LLVM_DEBUG(dbgs() << "addSharedFunction: " << name << " [" << toString(*sig)
                    << "]\n");
  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);

  auto replaceSym = [&](Symbol *sym) {
    replaceSymbol<SharedFunctionSymbol>(sym, name, flags, file, sig);
  };

  if (wasInserted || s->isLazy()) {
    replaceSym(s);
    return s;
  }

  auto existingFunction = dyn_cast<FunctionSymbol>(s);
  if (!existingFunction) {
    reportTypeError(s, file, WASM_SYMBOL_TYPE_FUNCTION);
    return s;
  }

  // Shared symbols should never replace locally-defined ones
  if (s->isDefined()) {
    return s;
  }

  LLVM_DEBUG(dbgs() << "resolving existing undefined symbol: " << s->getName()
                    << "\n");

  bool checkSig = true;
  if (auto ud = dyn_cast<UndefinedFunction>(existingFunction))
    checkSig = ud->isCalledDirectly;

  if (checkSig && !signatureMatches(existingFunction, sig)) {
    if (ctx.arg.shlibSigCheck && isa<UndefinedFunction>(existingFunction)) {
      // A direct call whose signature disagrees with a shared library's
      // definition is handled exactly as one that disagrees with an object's
      // (addDefinedFunction): the definition becomes a variant and the
      // primary symbol, and handleSymbolVariants() later warns and gives the
      // mismatched call site an `unreachable` stub of its own signature. C
      // has no link-time signature check against a shared library, so
      // autoconf's `char F (); int main (void) { return F (); }` probe of a
      // REAL libc function must link (F is present) on Firebox Linux as on
      // Linux; failing it made every AC_CHECK_FUNC against the provider
      // answer "no" (firebox#B16 L10, MEASURED by L2 on jemalloc-sys). The
      // wrong prototype is undefined behaviour there; here it traps at the
      // call, as it does against an object. A correctly typed caller still
      // binds to the shared definition and imports it with ITS type, and a
      // mismatched caller imports nothing, so no import ever carries a type
      // the definition does not have. --no-shlib-sigcheck keeps upstream's
      // meaning below.
      Symbol *variant;
      if (getFunctionVariant(s, sig, file, &variant) ||
          !isa<DefinedFunction>(variant))
        replaceSymbol<SharedFunctionSymbol>(variant, name, flags, file, sig);
      replace(name, variant);
      return variant;
    } else if (ctx.arg.shlibSigCheck) {
      // Two shared libraries disagree about the definition itself.
      reportFunctionSignatureMismatch(name, existingFunction, sig, file);
    } else {
      // With --no-shlib-sigcheck we ignore the signature of the function as
      // defined by the shared library and instead use the signature as
      // expected by the program being linked.
      sig = existingFunction->signature;
    }
  }

  replaceSym(s);
  return s;
}

Symbol *SymbolTable::addSharedData(StringRef name, uint32_t flags,
                                   InputFile *file) {
  LLVM_DEBUG(dbgs() << "addSharedData: " << name << "\n");
  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);

  if (wasInserted || s->isLazy()) {
    replaceSymbol<SharedData>(s, name, flags, file);
    return s;
  }

  // Shared symbols should never replace locally-defined ones
  if (s->isDefined()) {
    return s;
  }

  checkDataType(s, file);
  replaceSymbol<SharedData>(s, name, flags, file);
  return s;
}

Symbol *SymbolTable::addDefinedFunction(StringRef name, uint32_t flags,
                                        InputFile *file,
                                        InputFunction *function) {
  LLVM_DEBUG(dbgs() << "addDefinedFunction: " << name << " ["
                    << (function ? toString(function->signature) : "none")
                    << "]\n");
  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);

  auto replaceSym = [&](Symbol *sym) {
    // If the new defined function doesn't have signature (i.e. bitcode
    // functions) but the old symbol does, then preserve the old signature
    const WasmSignature *oldSig = s->getSignature();
    auto* newSym = replaceSymbol<DefinedFunction>(sym, name, flags, file, function);
    if (!newSym->signature)
      newSym->signature = oldSig;
  };

  if (wasInserted || s->isLazy()) {
    replaceSym(s);
    return s;
  }

  auto existingFunction = dyn_cast<FunctionSymbol>(s);
  if (!existingFunction) {
    reportTypeError(s, file, WASM_SYMBOL_TYPE_FUNCTION);
    return s;
  }

  bool checkSig = true;
  if (auto ud = dyn_cast<UndefinedFunction>(existingFunction))
    checkSig = ud->isCalledDirectly;

  if (checkSig && function && !signatureMatches(existingFunction, &function->signature)) {
    Symbol* variant;
    if (getFunctionVariant(s, &function->signature, file, &variant))
      // New variant, always replace
      replaceSym(variant);
    // FIREBOX PATCH (firebox#J38): in a Firebox Linux link the variant of
    // this signature decides, not the primary symbol (of another signature):
    // upstream asked whether the primary gives way, so a strong definition
    // silently replaced a strong one of its own signature whenever a weak
    // definition of another signature had been linked between them. Other
    // targets keep upstream's rule (isFireboxLinuxLink).
    else if (shouldReplace(isFireboxLinuxLink() ? variant : s, file, flags))
      // Variant already exists, replace it after checking shouldReplace
      replaceSym(variant);

    // This variant we found take the place in the symbol table as the primary
    // variant.
    replace(name, variant);
    return variant;
  }

  // Existing function with matching signature.
  if (shouldReplace(s, file, flags))
    replaceSym(s);

  return s;
}

Symbol *SymbolTable::addDefinedData(StringRef name, uint32_t flags,
                                    InputFile *file, InputChunk *segment,
                                    uint64_t address, uint64_t size) {
  LLVM_DEBUG(dbgs() << "addDefinedData:" << name << " addr:" << address
                    << "\n");
  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);

  auto replaceSym = [&]() {
    replaceSymbol<DefinedData>(s, name, flags, file, segment, address, size);
  };

  if (wasInserted || s->isLazy()) {
    replaceSym();
    return s;
  }

  checkDataType(s, file);

  if (shouldReplace(s, file, flags))
    replaceSym();
  return s;
}

Symbol *SymbolTable::addDefinedGlobal(StringRef name, uint32_t flags,
                                      InputFile *file, InputGlobal *global) {
  LLVM_DEBUG(dbgs() << "addDefinedGlobal:" << name << "\n");

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);

  auto replaceSym = [&]() {
    replaceSymbol<DefinedGlobal>(s, name, flags, file, global);
  };

  if (wasInserted || s->isLazy()) {
    replaceSym();
    return s;
  }

  checkGlobalType(s, file, &global->getType());

  if (shouldReplace(s, file, flags))
    replaceSym();
  return s;
}

Symbol *SymbolTable::addDefinedTag(StringRef name, uint32_t flags,
                                   InputFile *file, InputTag *tag) {
  LLVM_DEBUG(dbgs() << "addDefinedTag:" << name << "\n");

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);

  auto replaceSym = [&]() {
    replaceSymbol<DefinedTag>(s, name, flags, file, tag);
  };

  if (wasInserted || s->isLazy()) {
    replaceSym();
    return s;
  }

  checkTagType(s, file, &tag->signature);

  if (shouldReplace(s, file, flags))
    replaceSym();
  return s;
}

Symbol *SymbolTable::addDefinedTable(StringRef name, uint32_t flags,
                                     InputFile *file, InputTable *table) {
  LLVM_DEBUG(dbgs() << "addDefinedTable:" << name << "\n");

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);

  auto replaceSym = [&]() {
    replaceSymbol<DefinedTable>(s, name, flags, file, table);
  };

  if (wasInserted || s->isLazy()) {
    replaceSym();
    return s;
  }

  checkTableType(s, file, &table->getType());

  if (shouldReplace(s, file, flags))
    replaceSym();
  return s;
}

// This function get called when an undefined symbol is added, and there is
// already an existing one in the symbols table.  In this case we check that
// custom 'import-module' and 'import-field' symbol attributes agree.
// With LTO these attributes are not available when the bitcode is read and only
// become available when the LTO object is read.  In this case we silently
// replace the empty attributes with the valid ones.
template <typename T>
static void setImportAttributes(T *existing,
                                std::optional<StringRef> importName,
                                std::optional<StringRef> importModule,
                                uint32_t flags, InputFile *file) {
  if (importName) {
    if (!existing->importName)
      existing->importName = importName;
    if (existing->importName != importName)
      error("import name mismatch for symbol: " + toString(*existing) +
            "\n>>> defined as " + *existing->importName + " in " +
            toString(existing->getFile()) + "\n>>> defined as " + *importName +
            " in " + toString(file));
  }

  if (importModule) {
    if (!existing->importModule)
      existing->importModule = importModule;
    if (existing->importModule != importModule)
      error("import module mismatch for symbol: " + toString(*existing) +
            "\n>>> defined as " + *existing->importModule + " in " +
            toString(existing->getFile()) + "\n>>> defined as " +
            *importModule + " in " + toString(file));
  }

  // Update symbol binding, if the existing symbol is weak
  uint32_t binding = flags & WASM_SYMBOL_BINDING_MASK;
  if (existing->isWeak() && binding != WASM_SYMBOL_BINDING_WEAK) {
    existing->flags = (existing->flags & ~WASM_SYMBOL_BINDING_MASK) | binding;
  }
}

// FIREBOX PATCH (firebox#4AK): records a regular reference's binding for
// --as-needed (see Symbol::nonWeakRef). Regular means what insert() counts as
// one, plus bitcode: ELF counts a bitcode reference the same way.
static void noteReference(Symbol *s, uint32_t flags, const InputFile *file) {
  if ((flags & WASM_SYMBOL_BINDING_MASK) == WASM_SYMBOL_BINDING_WEAK)
    return;
  if (!file || file->kind() == InputFile::ObjectKind ||
      file->kind() == InputFile::BitcodeKind)
    s->nonWeakRef = true;
}

Symbol *SymbolTable::addUndefinedFunction(StringRef name,
                                          std::optional<StringRef> importName,
                                          std::optional<StringRef> importModule,
                                          uint32_t flags, InputFile *file,
                                          const WasmSignature *sig,
                                          bool isCalledDirectly) {
  LLVM_DEBUG(dbgs() << "addUndefinedFunction: " << name << " ["
                    << (sig ? toString(*sig) : "none")
                    << "] IsCalledDirectly:" << isCalledDirectly << " flags=0x"
                    << utohexstr(flags) << "\n");
  assert(flags & WASM_SYMBOL_UNDEFINED);

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);
  if (s->traced)
    printTraceSymbolUndefined(name, file);
  noteReference(s, flags, file);

  auto replaceSym = [&]() {
    replaceSymbol<UndefinedFunction>(s, name, importName, importModule, flags,
                                     file, sig, isCalledDirectly);
  };

  if (wasInserted) {
    replaceSym();
  } else if (auto *lazy = dyn_cast<LazySymbol>(s)) {
    if ((flags & WASM_SYMBOL_BINDING_MASK) == WASM_SYMBOL_BINDING_WEAK) {
      lazy->setWeak();
      lazy->signature = sig;
    } else if (name == "main" && mainDefinedAsEntry()) {
      // FIREBOX PATCH (firebox#J38): see mainDefinedAsEntry.
      replaceSym();
    } else {
      lazy->extract();
      if (!ctx.arg.whyExtract.empty())
        ctx.whyExtractRecords.emplace_back(toString(file), s->getFile(), *s);
      // extract() replaces the LazySymbol IN PLACE with the archive member's
      // DefinedFunction, and `sig` -- the CALL SITE's signature -- was being
      // dropped here. The signature check and the function-variant
      // registration live in the sibling `else` branch, which is unreachable
      // for this symbol, and addDefinedFunction cannot compensate: when the
      // archive member is parsed by extract() above, `s` is still a
      // LazySymbol, so addDefinedFunction takes its `wasInserted || isLazy()`
      // early return BEFORE its own signature check -- and the call site's
      // signature is not a parameter of that function anyway. This frame is
      // the only one that holds both the extracted definition and `sig`.
      //
      // Without this, a mismatch that IS diagnosed and stubbed when the object
      // precedes the archive is SILENTLY IGNORED when the archive precedes the
      // object: wasm-ld exits 0, emits no diagnostic, and writes a module
      // whose `call` is a type error. wasixcc always emits
      // `wasm-ld <libs...> <objects...>`, so every wasixcc link took that path
      // (firebox#WC2).
      //
      // Registering the variant is the WHOLE fix and it must not be
      // accompanied by a reportFunctionSignatureMismatch() call here.
      // getFunctionVariant() only records the variant; handleSymbolVariants()
      // later emits the warning (isError=false) and calls
      // replaceWithUnreachable() to synthesise the stub carrying the call
      // site's signature. Reporting here as well is not merely redundant --
      // that helper's `isError` parameter DEFAULTS TO TRUE, so it would
      // error() and fail the link, which is the same fabricated `no` for
      // AC_CHECK_FUNC that the silent path produces, just louder. MEASURED
      // 2026-08-10 on exactly that shape: `error: function signature
      // mismatch`, link_ok=no.
      if (isCalledDirectly && sig) {
        if (auto *extracted = dyn_cast<FunctionSymbol>(s)) {
          if (!signatureMatches(extracted, sig)) {
            if (getFunctionVariant(s, sig, file, &s))
              replaceSym();
          }
        }
      }
    }
  } else {
    auto existingFunction = dyn_cast<FunctionSymbol>(s);
    if (!existingFunction) {
      reportTypeError(s, file, WASM_SYMBOL_TYPE_FUNCTION);
      return s;
    }
    if (!existingFunction->signature && sig)
      existingFunction->signature = sig;
    auto *existingUndefined = dyn_cast<UndefinedFunction>(existingFunction);
    if (isCalledDirectly && !signatureMatches(existingFunction, sig)) {
      // A shared definition seen before the call site: under --shlib-sigcheck
      // the call site takes a variant below, as against an object's
      // definition (see addSharedFunction for the other order; firebox#B16
      // L10).
      if (existingFunction->isShared() && !ctx.arg.shlibSigCheck) {
        existingFunction->signature = sig;
      }
      // If the existing undefined functions is not called directly then let
      // this one take precedence.  Otherwise the existing function is either
      // directly called or defined, in which case we need a function variant.
      else if (existingUndefined && !existingUndefined->isCalledDirectly)
        replaceSym();
      else if (getFunctionVariant(s, sig, file, &s))
        replaceSym();
    }
    if (existingUndefined) {
      setImportAttributes(existingUndefined, importName, importModule, flags,
                          file);
      if (isCalledDirectly)
        existingUndefined->isCalledDirectly = true;
      if (s->isWeak())
        s->flags = flags;
    }
  }

  return s;
}

Symbol *SymbolTable::addUndefinedData(StringRef name, uint32_t flags,
                                      InputFile *file) {
  LLVM_DEBUG(dbgs() << "addUndefinedData: " << name << "\n");
  assert(flags & WASM_SYMBOL_UNDEFINED);

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);
  if (s->traced)
    printTraceSymbolUndefined(name, file);
  noteReference(s, flags, file);

  if (wasInserted) {
    replaceSymbol<UndefinedData>(s, name, flags, file);
  } else if (auto *lazy = dyn_cast<LazySymbol>(s)) {
    if ((flags & WASM_SYMBOL_BINDING_MASK) == WASM_SYMBOL_BINDING_WEAK)
      lazy->setWeak();
    else
      lazy->extract();
  } else if (s->isDefined()) {
    checkDataType(s, file);
  } else if (s->isWeak()) {
    s->flags = flags;
  }
  return s;
}

Symbol *SymbolTable::addUndefinedGlobal(StringRef name,
                                        std::optional<StringRef> importName,
                                        std::optional<StringRef> importModule,
                                        uint32_t flags, InputFile *file,
                                        const WasmGlobalType *type) {
  LLVM_DEBUG(dbgs() << "addUndefinedGlobal: " << name << "\n");
  assert(flags & WASM_SYMBOL_UNDEFINED);

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);
  if (s->traced)
    printTraceSymbolUndefined(name, file);

  if (wasInserted)
    replaceSymbol<UndefinedGlobal>(s, name, importName, importModule, flags,
                                   file, type);
  else if (auto *lazy = dyn_cast<LazySymbol>(s))
    lazy->extract();
  else if (s->isDefined())
    checkGlobalType(s, file, type);
  else if (s->isWeak())
    s->flags = flags;
  return s;
}

Symbol *SymbolTable::addUndefinedTable(StringRef name,
                                       std::optional<StringRef> importName,
                                       std::optional<StringRef> importModule,
                                       uint32_t flags, InputFile *file,
                                       const WasmTableType *type) {
  LLVM_DEBUG(dbgs() << "addUndefinedTable: " << name << "\n");
  assert(flags & WASM_SYMBOL_UNDEFINED);

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);
  if (s->traced)
    printTraceSymbolUndefined(name, file);

  if (wasInserted)
    replaceSymbol<UndefinedTable>(s, name, importName, importModule, flags,
                                  file, type);
  else if (auto *lazy = dyn_cast<LazySymbol>(s))
    lazy->extract();
  else if (s->isDefined())
    checkTableType(s, file, type);
  else if (s->isWeak())
    s->flags = flags;
  return s;
}

Symbol *SymbolTable::addUndefinedTag(StringRef name,
                                     std::optional<StringRef> importName,
                                     std::optional<StringRef> importModule,
                                     uint32_t flags, InputFile *file,
                                     const WasmSignature *sig) {
  LLVM_DEBUG(dbgs() << "addUndefinedTag: " << name << "\n");
  assert(flags & WASM_SYMBOL_UNDEFINED);

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insert(name, file);
  if (s->traced)
    printTraceSymbolUndefined(name, file);

  if (wasInserted)
    replaceSymbol<UndefinedTag>(s, name, importName, importModule, flags, file,
                                sig);
  else if (auto *lazy = dyn_cast<LazySymbol>(s))
    lazy->extract();
  else if (s->isDefined())
    checkTagType(s, file, sig);
  else if (s->isWeak())
    s->flags = flags;
  return s;
}

TableSymbol *SymbolTable::createUndefinedIndirectFunctionTable(StringRef name) {
  WasmLimits limits{0, 0, 0, 0}; // Set by the writer.
  WasmTableType *type = make<WasmTableType>();
  type->ElemType = ValType::FUNCREF;
  type->Limits = limits;
  uint32_t flags = ctx.arg.exportTable ? 0 : WASM_SYMBOL_VISIBILITY_HIDDEN;
  flags |= WASM_SYMBOL_UNDEFINED;
  Symbol *sym =
      addUndefinedTable(name, name, defaultModule, flags, nullptr, type);
  sym->markLive();
  sym->forceExport = ctx.arg.exportTable;
  return cast<TableSymbol>(sym);
}

TableSymbol *SymbolTable::createDefinedIndirectFunctionTable(StringRef name) {
  const uint32_t invalidIndex = -1;
  WasmLimits limits{0, 0, 0, 0}; // Set by the writer.
  WasmTableType type{ValType::FUNCREF, limits};
  WasmTable desc{invalidIndex, type, name};
  InputTable *table = make<InputTable>(desc, nullptr);
  uint32_t flags = ctx.arg.exportTable ? 0 : WASM_SYMBOL_VISIBILITY_HIDDEN;
  TableSymbol *sym = addSyntheticTable(name, flags, table);
  sym->markLive();
  sym->forceExport = ctx.arg.exportTable;
  return sym;
}

// Whether or not we need an indirect function table is usually a function of
// whether an input declares a need for it.  However sometimes it's possible for
// no input to need the indirect function table, but then a late
// addInternalGOTEntry causes a function to be allocated an address.  In that
// case address we synthesize a definition at the last minute.
TableSymbol *SymbolTable::resolveIndirectFunctionTable(bool required) {
  Symbol *existing = find(functionTableName);
  if (existing) {
    if (!isa<TableSymbol>(existing)) {
      error(Twine("reserved symbol must be of type table: `") +
            functionTableName + "`");
      return nullptr;
    }
    if (existing->isDefined()) {
      error(Twine("reserved symbol must not be defined in input files: `") +
            functionTableName + "`");
      return nullptr;
    }
  }

  if (ctx.arg.importTable) {
    if (existing) {
      existing->importModule = defaultModule;
      existing->importName = functionTableName;
      return cast<TableSymbol>(existing);
    }
    if (required)
      return createUndefinedIndirectFunctionTable(functionTableName);
  } else if ((existing && existing->isLive()) || ctx.arg.exportTable ||
             required) {
    // A defined table is required.  Either because the user request an exported
    // table or because the table symbol is already live.  The existing table is
    // guaranteed to be undefined due to the check above.
    return createDefinedIndirectFunctionTable(functionTableName);
  }

  // An indirect function table will only be present in the symbol table if
  // needed by a reloc; if we get here, we don't need one.
  return nullptr;
}

void SymbolTable::addLazy(StringRef name, InputFile *file) {
  LLVM_DEBUG(dbgs() << "addLazy: " << name << "\n");

  Symbol *s;
  bool wasInserted;
  std::tie(s, wasInserted) = insertName(name);

  if (wasInserted) {
    replaceSymbol<LazySymbol>(s, name, 0, file);
    // FIREBOX PATCH (firebox#7JX): a shared library read earlier references
    // it (ELF lld records that reference as an Undefined symbol, which the
    // archive's lazy symbol then extracts).
    auto it = sharedReferences.find(CachedHashStringRef(name));
    if (it != sharedReferences.end() && it->second) {
      cast<LazySymbol>(s)->extract();
      if (!ctx.arg.whyExtract.empty())
        ctx.whyExtractRecords.emplace_back(toString(it->second), s->getFile(),
                                           *s);
    }
    return;
  }

  if (!s->isUndefined())
    return;

  // The existing symbol is undefined, load a new one from the archive,
  // unless the existing symbol is weak in which case replace the undefined
  // symbols with a LazySymbol.
  if (s->isWeak()) {
    const WasmSignature *oldSig = nullptr;
    // In the case of an UndefinedFunction we need to preserve the expected
    // signature.
    if (auto *f = dyn_cast<UndefinedFunction>(s))
      oldSig = f->signature;
    LLVM_DEBUG(dbgs() << "replacing existing weak undefined symbol\n");
    auto newSym =
        replaceSymbol<LazySymbol>(s, name, WASM_SYMBOL_BINDING_WEAK, file);
    newSym->signature = oldSig;
    return;
  }

  // FIREBOX PATCH (firebox#J38): see mainDefinedAsEntry.
  if (name == "main" && mainDefinedAsEntry())
    return;

  // FIREBOX PATCH (firebox#J38): the start file's reference to
  // __main_argc_argv stands for Linux crt1's reference to `main` (see
  // extractProgramMain). A program that defines `main` satisfies it, so an
  // archive's main is not extracted for it then, as on Linux; the program's
  // own main gets a __main_argc_argv (resolveProgramMain). An archive read
  // earlier that defines `main` satisfies it before this one: on Linux the
  // first archive with a member defining main is the one extracted, so its
  // member is extracted instead.
  if (name == "__main_argc_argv" && isProgramMainLink()) {
    if (Symbol *main = find("main")) {
      if (main->isDefined())
        return;
      if (auto *lazy = dyn_cast<LazySymbol>(main)) {
        const InputFile *oldFile = s->getFile();
        lazy->extract();
        if (!ctx.arg.whyExtract.empty())
          ctx.whyExtractRecords.emplace_back(toString(oldFile), main->getFile(),
                                             *main);
        return;
      }
    }
  }

  LLVM_DEBUG(dbgs() << "replacing existing undefined\n");
  const InputFile *oldFile = s->getFile();
  LazySymbol(name, 0, file).extract();
  if (!ctx.arg.whyExtract.empty())
    ctx.whyExtractRecords.emplace_back(toString(oldFile), s->getFile(), *s);
}

// FIREBOX PATCH (firebox#7JX): see the declaration. Only the extraction and
// the export are ELF's: a reference nothing defines stays the library's own
// business, as before (wasm-ld does not check a shared library's undefined
// symbols; --no-allow-shlib-undefined is refused), so no Undefined symbol is
// added and nothing new is imported or reported.
void SymbolTable::addSharedReference(StringRef name, InputFile *file,
                                     bool weak) {
  InputFile *&ref = sharedReferences[CachedHashStringRef(name)];
  if (weak || ref)
    return;
  ref = file;
  Symbol *s = find(name);
  if (!s || !s->isLazy())
    return;
  cast<LazySymbol>(s)->extract();
  if (!ctx.arg.whyExtract.empty())
    ctx.whyExtractRecords.emplace_back(toString(file), s->getFile(), *s);
}

// A definition in this link that a shared library references is what that
// library binds to at load, so it is exported, as ELF lld puts it in .dynsym
// (exportDynamic) without --export-dynamic. A hidden or local definition is
// not, there as here.
void SymbolTable::exportSharedReferences() {
  for (auto &entry : sharedReferences) {
    Symbol *s = find(entry.first.val());
    if (s && s->isDefined() && !s->isShared() && !s->isLocal() &&
        !s->isHidden())
      s->forceExport = true;
  }
}

bool SymbolTable::addComdat(StringRef name) {
  return comdatGroups.insert(CachedHashStringRef(name)).second;
}

// The new signature doesn't match.  Create a variant to the symbol with the
// signature encoded in the name and return that instead.  These symbols are
// then unified later in handleSymbolVariants.
bool SymbolTable::getFunctionVariant(Symbol* sym, const WasmSignature *sig,
                                     const InputFile *file, Symbol **out) {
  LLVM_DEBUG(dbgs() << "getFunctionVariant: " << sym->getName() << " -> "
                    << " " << toString(*sig) << "\n");
  Symbol *variant = nullptr;

  // Linear search through symbol variants.  Should never be more than two
  // or three entries here.
  auto &variants = symVariants[CachedHashStringRef(sym->getName())];
  if (variants.empty())
    variants.push_back(sym);

  for (Symbol* v : variants) {
    if (*v->getSignature() == *sig) {
      variant = v;
      break;
    }
  }

  bool wasAdded = !variant;
  if (wasAdded) {
    // Create a new variant;
    LLVM_DEBUG(dbgs() << "added new variant\n");
    variant = reinterpret_cast<Symbol *>(make<SymbolUnion>());
    variant->isUsedInRegularObj =
        !file || file->kind() == InputFile::ObjectKind;
    variant->canInline = true;
    variant->traced = false;
    variant->forceExport = false;
    variants.push_back(variant);
  } else {
    LLVM_DEBUG(dbgs() << "variant already exists: " << toString(*variant) << "\n");
    assert(*variant->getSignature() == *sig);
  }

  *out = variant;
  return wasAdded;
}

// Set a flag for --trace-symbol so that we can print out a log message
// if a new symbol with the same name is inserted into the symbol table.
void SymbolTable::trace(StringRef name) {
  symMap.insert({CachedHashStringRef(name), -1});
}

void SymbolTable::wrap(Symbol *sym, Symbol *real, Symbol *wrap) {
  // Swap symbols as instructed by -wrap.
  int &origIdx = symMap[CachedHashStringRef(sym->getName())];
  int &realIdx= symMap[CachedHashStringRef(real->getName())];
  int &wrapIdx = symMap[CachedHashStringRef(wrap->getName())];
  LLVM_DEBUG(dbgs() << "wrap: " << sym->getName() << "\n");

  // Anyone looking up __real symbols should get the original
  realIdx = origIdx;
  // Anyone looking up the original should get the __wrap symbol
  origIdx = wrapIdx;
}

static const uint8_t unreachableFn[] = {
    0x03 /* ULEB length */, 0x00 /* ULEB num locals */,
    0x00 /* opcode unreachable */, 0x0b /* opcode end */
};

// Replace the given symbol body with an unreachable function.
// This is used by handleWeakUndefines in order to generate a callable
// equivalent of an undefined function and also handleSymbolVariants for
// undefined functions that don't match the signature of the definition.
InputFunction *SymbolTable::replaceWithUnreachable(Symbol *sym,
                                                   const WasmSignature &sig,
                                                   StringRef debugName) {
  auto *func = make<SyntheticFunction>(sig, sym->getName(), debugName);
  func->setBody(unreachableFn);
  ctx.syntheticFunctions.emplace_back(func);
  // Mark new symbols as local. For relocatable output we don't want them
  // to be exported outside the object file.
  replaceSymbol<DefinedFunction>(sym, debugName, WASM_SYMBOL_BINDING_LOCAL,
                                 nullptr, func);
  // Ensure the stub function doesn't get a table entry.  Its address
  // should always compare equal to the null pointer.
  sym->isStub = true;
  return func;
}

// FIREBOX PATCH (firebox#8ZY): see handleSymbolVariants. The adapter has the
// call site's signature, so every reference from the call site's object
// validates against it, as the unreachable stub did; its body (written by the
// Writer once function indices are known) calls the definition.
void SymbolTable::replaceWithAdapter(Symbol *sym, FunctionSymbol *target,
                                     StringRef debugName, Symbol *address) {
  const WasmSignature *sig = cast<FunctionSymbol>(sym)->signature;
  auto *func = make<SyntheticFunction>(*sig, sym->getName(), debugName);
  func->setBody(unreachableFn); // until the Writer writes the call
  ctx.syntheticFunctions.emplace_back(func);
  replaceSymbol<DefinedFunction>(sym, debugName, WASM_SYMBOL_BINDING_LOCAL,
                                 nullptr, func);
  // A shared definition is called through its import.
  if (target->isShared())
    target->isUsedInRegularObj = true;
  adapters.push_back({cast<DefinedFunction>(sym), target});
  adapterTargets[sym] = target;
  // FIREBOX PATCH (firebox#J38): the adapter is for calls; the name's address
  // is its definition's (separateAdapterAddresses).
  adapterAddresses[sym] = address ? address : target;
}

// FIREBOX PATCH (firebox#8ZY): what an ELF calling convention does with a call
// whose declared signature differs from the callee's, an adapter can do for
// values of wasm's four number types: they travel in registers there, an
// argument the callee does not take is ignored, one it takes but the caller
// did not pass reads whatever the register holds, and a result the caller
// does not expect is ignored. A reference or vector type has no such
// counterpart (no C type is one), so a signature with one keeps the trap.
static bool isNumberType(ValType t) {
  return t == ValType::I32 || t == ValType::I64 || t == ValType::F32 ||
         t == ValType::F64;
}

static bool canAdaptSignature(const WasmSignature &a, const WasmSignature &b) {
  for (const WasmSignature *sig : {&a, &b}) {
    for (ValType t : sig->Params)
      if (!isNumberType(t))
        return false;
    for (ValType t : sig->Returns)
      if (!isNumberType(t))
        return false;
  }
  return true;
}

// FIREBOX PATCH (firebox#J38): whether this is a Firebox Linux link, whose
// symbols resolve as ELF resolves them across signature variants
// (handleSymbolVariants) and whose program's main resolves as Linux's does
// (isProgramMainLink). Three signals, any of which suffices: the clang
// driver passes --firebox-linux on every link it makes for the target; the
// linker runs as the family's dialect (<arch>-unknown-linux-muslfirebox-ld,
// or ld on a wasm host); or the family's start file is an input, which
// defines the mark __fbx_linux_crt1 (wasix-libc crt1-command.c). The mark
// covers what links a program without the driver (rustc's wasm-ld, a build
// system's), and the flag covers a driver whose sysroot's start files are
// older than the mark: the two ship on different clocks. The start file
// precedes the program's inputs, so the mark is defined before the archives
// are read (addLazy) and before the definitions it orders
// (addDefinedFunction). Other wasm targets keep upstream's resolution.
bool SymbolTable::isFireboxLinuxLink() {
  if (ctx.arg.fireboxLinux)
    return true;
  Symbol *mark = find("__fbx_linux_crt1");
  return mark && mark->isDefined();
}

// FIREBOX PATCH (firebox#J38): the order in which a definition's file joined
// the link (SymbolTable::addFile), the order ELF resolves symbols in. A
// synthetic definition has no file and comes last.
static uint32_t linkOrder(const Symbol *sym) {
  return sym->getFile() ? sym->getFile()->linkOrder : UINT32_MAX;
}

// FIREBOX PATCH (firebox#J38): whether definition `a` prevails over definition
// `b` of one name, as ELF resolves them: a strong one over a weak one, else
// the one whose file joined the link first. (Two strong ones are a duplicate,
// which the caller reports; with --allow-multiple-definition the first one
// prevails, as on ELF.)
static bool prevailsOver(const Symbol *a, const Symbol *b) {
  if (a->isWeak() != b->isWeak())
    return !a->isWeak();
  return linkOrder(a) < linkOrder(b);
}

// FIREBOX PATCH (firebox#J38): the function definition `name` resolves to
// among all its signature variants (handleSymbolVariants picks the same one),
// or null. Before LTO a bitcode definition counts.
DefinedFunction *SymbolTable::prevailingFunction(StringRef name) {
  DefinedFunction *best = nullptr;
  auto consider = [&](Symbol *sym) {
    auto *f = dyn_cast_or_null<DefinedFunction>(sym);
    if (f && (!best || prevailsOver(f, best)))
      best = f;
  };
  auto it = symVariants.find(CachedHashStringRef(name));
  if (it != symVariants.end())
    for (Symbol *sym : it->second)
      consider(sym);
  else
    consider(find(name));
  return best;
}

// FIREBOX PATCH (firebox#J38): every definition of `name`, of any signature,
// becomes a reference with no file, so the files that defined it no longer
// define the program's `name`. LTO treats a bitcode one as not prevailing
// (BitcodeCompiler::add compares the symbol's file) and drops it.
void SymbolTable::demoteFunction(StringRef name) {
  auto demote = [&](Symbol *sym) {
    if (auto *f = dyn_cast_or_null<DefinedFunction>(sym))
      replaceSymbol<UndefinedFunction>(f, name, std::nullopt, std::nullopt,
                                       WASM_SYMBOL_UNDEFINED, nullptr,
                                       f->signature);
  };
  auto it = symVariants.find(CachedHashStringRef(name));
  if (it != symVariants.end())
    for (Symbol *sym : it->second)
      demote(sym);
  else
    demote(find(name));
}

// FIREBOX PATCH (firebox#J38): the Linux family's program entry. Linux's crt1
// references `main`, whatever main's shape and whatever compiled it, and a
// program has one main. The family's start files reference
// __main_argc_argv(int, char **) instead, which clang defines for the C mains
// it compiles: main(int, char **) is mangled to it, and the other shapes get a
// thunk to their own TU's main. So a program's main is defined under one name
// or both, and the two names are resolved here as Linux resolves its one:
// - a main that defines only `main` (Rust's #![no_main] with #[no_mangle]
//   extern "C" fn main, assembly, LLVM IR, a C main clang gives no thunk such
//   as `char main(void)` or an `alias` main) gets a __main_argc_argv that calls
//   it (resolveProgramMain);
// - when the prevailing definitions of the two names come from different
//   files, the program's main is the one that prevails as ELF resolves `main`
//   (prevailsOver), two strong ones are a duplicate main, and the other name
//   is demoted here and later made an adapter to it.
// This runs before LTO, which sees the outcome: a demoted bitcode definition
// does not prevail and is dropped, and the definition the adapter will call
// is kept. (After LTO the two definitions could sit in one LTO object.)
//
// A Firebox Linux -r link reconciles and demotes as well (Driver.cpp), as ELF
// -r resolves `main` among its inputs: its output carries the main that
// prevailed, the first of two weak ones, under its name. Keeping both would
// put one TU's __main_argc_argv beside another's `main` in one file, which
// the final link could no longer order (linkOrder ties within a file).

// Whether this is such a link: a Firebox Linux link whose output is a
// program, not -shared or -r.
bool SymbolTable::isProgramMainLink() {
  return !ctx.arg.relocatable && !ctx.arg.shared && isFireboxLinuxLink();
}

// An archive member that defines only `main` is extracted when the program
// defines no main of either name, as crt1's reference to `main` extracts it.
void SymbolTable::extractProgramMain() {
  Symbol *entry = find("__main_argc_argv");
  Symbol *main = find("main");
  if (entry && entry->isUndefined() && !entry->isWeak() && main &&
      main->isLazy())
    cast<LazySymbol>(main)->extract();
}

// And the other way round: a reference to `main`, in a Firebox Linux link of
// any kind, does not extract an archive member while __main_argc_argv is
// defined. On Linux a main(int, char **) defines `main`, which the reference
// then finds, and no archive member is extracted for a defined symbol, weak
// or strong. Here such a main defines __main_argc_argv only, and the
// reference reaches it through an adapter (adaptProgramMain, or
// exportModuleMain in a shared library; a -r output's is made where it is
// linked).
bool SymbolTable::mainDefinedAsEntry() {
  if (!isFireboxLinuxLink())
    return false;
  Symbol *entry = find("__main_argc_argv");
  return entry && entry->isDefined();
}

// The symbols through which `fn` calls a function directly.
static SmallVector<DefinedFunction *, 4> directCallees(ObjFile *obj,
                                                       InputFunction *fn) {
  SmallVector<DefinedFunction *, 4> callees;
  for (const WasmRelocation &rel : fn->getRelocations())
    if (rel.Type == R_WASM_FUNCTION_INDEX_LEB)
      if (auto *f = dyn_cast<DefinedFunction>(obj->getSymbol(rel)))
        if (f->function)
          callees.push_back(f);
  return callees;
}

// Whether the compiled object `obj`'s `entry` (__main_argc_argv) is the thunk
// clang emits beside `main` in main's own TU (CodeGenModule::EmitMainVoidAlias).
// One file is one TU unless it is the output of a -r partial link (or, for
// bitcode, of llvm-link), which can hold one TU's __main_argc_argv and
// another's `main`, so the object is asked for evidence that ties the two
// together, whatever the optimiser made of the thunk (firebox#MFJ):
// - the thunk calls main's function directly, through a symbol local to the
//   TU (__main_argc_argv.body, as clang emits it) or through `main` itself (the
//   optimiser resolves the local alias once main cannot be interposed: hidden
//   or protected visibility, a non-PIC compile, LTO). A local symbol is only
//   ever its own TU's; and a C main(int, char **) of another TU never names
//   `main`, which in C is its own name, __main_argc_argv;
// - or the TU's local alias __main_argc_argv.body, which clang keeps in
//   llvm.compiler.used, names main's function, and the thunk is strong. The
//   optimiser deletes the thunk's call when main has no effects and its
//   result is known (`void main(void) {}`; `int main(void) { return 0; }`
//   under LTO), and then only the alias is left. A strong thunk is its TU's
//   strong main, so a -r link holding it holds no other strong
//   __main_argc_argv (the -r link would have refused the duplicate): the one
//   that prevails is it. Weak ones could be another TU's, which ELF -r keeps
//   by order; a weak main can be interposed, so the optimiser never resolves
//   the thunk's call to it, which the first rule finds.
// clang before firebox#J38 round 4 gave a main(void) another shape, still
// found in objects and archives it built: WebAssemblyFixFunctionBitcasts
// renamed the body __original_main and made `main` a wrapper calling it, and
// the thunk's local alias names __original_main's function; that shape is
// accepted by those names only. Anything else takes the two-file path, where
// two strong mains are a duplicate, so a thunk tied to its main by none of
// these is not told apart from a C main(int, char **) of another TU and the
// failure is the loud one.
static bool thunkOfMain(ObjFile *obj, DefinedFunction *entry,
                        DefinedFunction *main) {
  if (entry->function == main->function)
    return true;
  for (DefinedFunction *callee : directCallees(obj, entry->function)) {
    if (callee != main && !callee->isLocal())
      continue;
    if (callee->function == main->function)
      return true;
    for (DefinedFunction *mainCallee : directCallees(obj, main->function))
      if (mainCallee->getName() == "__original_main" &&
          mainCallee->function == callee->function)
        return true;
  }
  if (entry->isWeak())
    return false;
  // A full LTO link of several modules gives a clashing local name a suffix.
  for (Symbol *sym : obj->getSymbols())
    if (auto *alias = dyn_cast_or_null<DefinedFunction>(sym))
      if (alias->isLocal() && alias->function == main->function &&
          (alias->getName() == "__main_argc_argv.body" ||
           alias->getName().starts_with("__main_argc_argv.body.")))
        return true;
  return false;
}

// Before --wrap=main renames the references to `main`: the program's thunk
// calls its main's function, whatever its call names. Where the optimiser
// resolved the local alias the call names `main` itself, and the rename would
// make the thunk, which is main as the start file calls it (and as
// __real_main reaches it), call __wrap_main again. Such a call is bound to
// main's function through a local symbol of its own, as the alias bound it
// (firebox#MFJ). A -r link keeps ELF -r's renaming and leaves the thunk's
// file to the final link.
void SymbolTable::bindThunkCallToMain() {
  if (ctx.arg.relocatable)
    return;
  auto *entry = dyn_cast_or_null<DefinedFunction>(find("__main_argc_argv"));
  auto *main = dyn_cast_or_null<DefinedFunction>(find("main"));
  if (!entry || !main || entry->getFile() != main->getFile() ||
      !entry->function || !main->function ||
      entry->function == main->function)
    return;
  auto *obj = dyn_cast<ObjFile>(entry->getFile());
  if (!obj || !thunkOfMain(obj, entry, main))
    return;
  ArrayRef<WasmRelocation> rels = entry->function->getRelocations();
  std::vector<WasmRelocation> *copy = nullptr;
  uint32_t slot = UINT32_MAX;
  for (size_t i = 0, e = rels.size(); i != e; ++i) {
    if (rels[i].Type != R_WASM_FUNCTION_INDEX_LEB ||
        obj->getSymbol(rels[i]) != main)
      continue;
    if (slot == UINT32_MAX)
      slot = obj->addSymbolSlot(make<DefinedFunction>(
          "__main_argc_argv.body",
          WASM_SYMBOL_BINDING_LOCAL | WASM_SYMBOL_VISIBILITY_HIDDEN, obj,
          main->function));
    if (!copy)
      copy = make<std::vector<WasmRelocation>>(rels.begin(), rels.end());
    (*copy)[i].Index = slot;
  }
  if (copy)
    entry->function->setRelocations(*copy);
}

// Whether `entry` is the thunk clang emits beside `main` in main's own TU: then
// the two are one main. The thunk has main's binding and visibility. A
// compiled object is asked for the evidence (thunkOfMain); a bitcode module
// cannot be asked before LTO, and is asked in the LTO output
// (checkProgramMainThunk).
static bool isOwnThunk(DefinedFunction *entry, DefinedFunction *main) {
  if (entry->getFile() != main->getFile() ||
      entry->isWeak() != main->isWeak() ||
      entry->isHidden() != main->isHidden())
    return false;
  auto *obj = dyn_cast<ObjFile>(entry->getFile());
  if (!obj)
    return true;
  if (!entry->function || !main->function)
    return false;
  return thunkOfMain(obj, entry, main);
}

void SymbolTable::reconcileProgramMain() {
  Symbol *entryRef = find("__main_argc_argv");
  // A data `main` beside the program's main function is a duplicate main, as
  // it is on Linux. (Beside a function `main` it is already a type mismatch.)
  if (auto *data = dyn_cast_or_null<DefinedData>(find("main")))
    if (auto *entry = prevailingFunction("__main_argc_argv"))
      if (!data->isWeak() && !entry->isWeak() &&
          !ctx.arg.allowMultipleDefinition) {
        errorOrWarn("duplicate symbol: main\n>>> defined in " +
                    toString(data->getFile()) + "\n>>> defined in " +
                    toString(entry->getFile()));
        return;
      }
  DefinedFunction *main = prevailingFunction("main");
  if (!entryRef || !main)
    return;
  DefinedFunction *entry = prevailingFunction("__main_argc_argv");
  if (!entry) {
    // __main_argc_argv will call it; LTO must keep it.
    main->isUsedInRegularObj = true;
    return;
  }
  if (isOwnThunk(entry, main)) {
    // LTO keeps `main` for the check (checkProgramMainThunk).
    if (isa<BitcodeFile>(entry->getFile())) {
      main->isUsedInRegularObj = true;
      checkThunkAfterLTO = true;
    }
    return;
  }
  if (!entry->isWeak() && !main->isWeak() &&
      !ctx.arg.allowMultipleDefinition) {
    const Symbol *first = prevailsOver(entry, main) ? entry : main;
    const Symbol *second = first == entry ? main : entry;
    errorOrWarn("duplicate symbol: main\n>>> defined in " +
                toString(first->getFile()) + "\n>>> defined in " +
                toString(second->getFile()));
    return;
  }
  // Two weak mains in one file come from a -r link that did not reconcile
  // them (one without a Firebox Linux signal): its inputs' functions are laid
  // out in link order, so the first defined is the one ELF -r kept.
  bool entryPrevails = prevailsOver(entry, main);
  if (entry->getFile() == main->getFile() &&
      entry->isWeak() == main->isWeak() && entry->function && main->function)
    entryPrevails = entry->function->getFunctionInputOffset() <
                    main->function->getFunctionInputOffset();
  if (entryPrevails) {
    entry->isUsedInRegularObj = true;
    demotedMain = "main";
  } else {
    main->isUsedInRegularObj = true;
    demotedMain = "__main_argc_argv";
  }
  demoteFunction(demotedMain);
}

// After LTO: the name reconcileProgramMain demoted stays undefined. LTO
// drops a demoted bitcode definition, as it does any that does not prevail,
// except where it cannot: ThinLTO keeps a non-prevailing definition that an
// alias refers to (clang's thunk TU aliases its main as
// __main_argc_argv.body and __main_void), and the LTO object's definition
// would then fill the demoted name, running the losing main.
// FIREBOX PATCH (firebox#J38): whether a relocation in an object refers to
// `sym`.
static bool isRelocated(const Symbol *sym) {
  for (ObjFile *file : ctx.objectFiles) {
    ArrayRef<Symbol *> syms = file->getSymbols();
    if (!llvm::is_contained(syms, sym))
      continue;
    auto refers = [&](const InputChunk *chunk) {
      for (const WasmRelocation &rel : chunk->getRelocations())
        if (rel.Type != R_WASM_TYPE_INDEX_LEB && rel.Index < syms.size() &&
            syms[rel.Index] == sym)
          return true;
      return false;
    };
    for (const InputChunk *c : file->functions)
      if (refers(c))
        return true;
    for (const InputChunk *c : file->segments)
      if (refers(c))
        return true;
    for (const InputChunk *c : file->customSections)
      if (refers(c))
        return true;
  }
  return false;
}

void SymbolTable::redemoteProgramMain() {
  if (!demotedMain.empty())
    demoteFunction(demotedMain);
  if (checkThunkAfterLTO)
    checkProgramMainThunk();
  // A -r output carries the demoted name only where an input refers to it:
  // ELF -r drops the losing definition, and an undefined `main` left in its
  // place would extract an archive's main in the final link.
  if (ctx.arg.relocatable && !demotedMain.empty()) {
    dropDemotedVariants(demotedMain);
    if (Symbol *sym = find(demotedMain))
      if (sym->isUndefined() && !isRelocated(sym))
        sym->isUsedInRegularObj = false;
  }
}

// In a -r link, a demoted definition of another signature than a reference
// to the name is a variant of the name (getFunctionVariant), and with the
// definition gone the variants would be references of different signatures
// that no definition reconciles (handleSymbolVariants), a mismatch ELF -r
// does not have. A demoted one that no relocation refers to is no reference:
// it leaves the variants, and the name finds a reference that remains.
void SymbolTable::dropDemotedVariants(StringRef name) {
  auto it = symVariants.find(CachedHashStringRef(name));
  if (it == symVariants.end())
    return;
  std::vector<Symbol *> &variants = it->second;
  Symbol *named = find(name);
  bool droppedNamed = false;
  llvm::erase_if(variants, [&](Symbol *sym) {
    if (!isa<UndefinedFunction>(sym) || sym->getFile() || isRelocated(sym))
      return false;
    sym->isUsedInRegularObj = false;
    droppedNamed |= sym == named;
    return true;
  });
  if (droppedNamed && !variants.empty()) {
    // The variant is written to the output's symbol table now (Writer::
    // populateSymtab), so it is live as insertName makes a name's symbol;
    // getFunctionVariant does not set the flag.
    variants.front()->referenced = !ctx.arg.gcSections;
    replace(name, variants.front());
  }
  if (variants.size() < 2)
    symVariants.erase(it);
}

// After LTO: a bitcode file whose __main_argc_argv and `main` were taken for
// one TU's thunk and main (isOwnThunk) is asked for the same evidence in the
// LTO output (thunkOfMain): the thunk's call to main's function, which LTO
// names by `main` once it resolves the alias, or, where LTO deleted the call,
// the alias itself. Two mains that llvm-link put in one module fail here
// instead, as a duplicate. reconcileProgramMain kept `main` through LTO for
// this.
void SymbolTable::checkProgramMainThunk() {
  auto *entry = dyn_cast_or_null<DefinedFunction>(find("__main_argc_argv"));
  auto *main = dyn_cast_or_null<DefinedFunction>(find("main"));
  if (!entry || !main || ctx.arg.allowMultipleDefinition)
    return;
  auto *obj = dyn_cast_or_null<ObjFile>(entry->getFile());
  if (obj && entry->getFile() == main->getFile() && entry->function &&
      main->function) {
    if (thunkOfMain(obj, entry, main))
      return;
    // The LTO output is one object: a call to main's function by any name.
    for (DefinedFunction *callee : directCallees(obj, entry->function))
      if (callee->function == main->function)
        return;
  }
  errorOrWarn("duplicate symbol: main\n>>> defined in " +
              toString(entry->getFile()) + "\n>>> defined in " +
              toString(main->getFile()));
}

// FIREBOX PATCH (firebox#J38): which of `file`'s symbols it calls directly,
// as ObjFile::parse finds them for addUndefinedFunction.
static std::vector<bool> calledDirectly(ObjFile *file) {
  std::vector<bool> called(file->getSymbols().size(), false);
  auto scan = [&](const InputChunk *chunk) {
    for (const WasmRelocation &rel : chunk->getRelocations())
      if (rel.Type == R_WASM_FUNCTION_INDEX_LEB && rel.Index < called.size())
        called[rel.Index] = true;
  };
  for (const InputChunk *c : file->functions)
    scan(c);
  for (const InputChunk *c : file->segments)
    scan(c);
  for (const InputChunk *c : file->customSections)
    scan(c);
  return called;
}

// FIREBOX PATCH (firebox#J38): see wrapProgramMain. In a -r link a reference
// to __real_main is a reference to `main` (SymbolTable::wrap), as ELF -r
// makes it: to `main` where the link defines it, else an undefined `main`
// the final link resolves to the program's main. A -r link writes no
// adapter, and a call is typed by its callee, so where that `main` has
// another signature than the reference (a main(void), defined, or demoted by
// reconcileProgramMain beside a C main(int, char **) of another file), the
// reference names the program's main by its entry's name, __main_argc_argv,
// as a C main's own references do: defined with the reference's signature,
// or else undefined, for the final link to adapt to `main`
// (resolveProgramMain), as it does the start file's reference. An undefined
// reference takes the signature of the first of them where it has none, and
// the output carries it: a demoted `main` is carried only where an input
// referred to it (redemoteProgramMain), which a __real_main reference, bound
// to it after that, did not count as, and its relocation then named a symbol
// the output did not have. A reference that no symbol of its signature can
// take is an error, not a call of the wrong type.
void SymbolTable::bindRelocatableRealMain(ObjFile *file, Symbol *&slot,
                                          const WasmSignature &sig) {
  auto *bound = dyn_cast<FunctionSymbol>(slot);
  if (!bound)
    return;
  if (bound->isDefined() && bound->signature && *bound->signature == sig)
    return;
  auto takes = [&](FunctionSymbol *undef) {
    if (!isa<UndefinedFunction>(undef))
      return false;
    if (!undef->signature)
      undef->signature = &sig;
    if (*undef->signature != sig)
      return false;
    undef->isUsedInRegularObj = true;
    slot = undef;
    return true;
  };
  if (takes(bound))
    return;
  auto *entry = dyn_cast_or_null<FunctionSymbol>(find("__main_argc_argv"));
  if (entry && entry->isDefined() && entry->signature &&
      *entry->signature == sig) {
    entry->isUsedInRegularObj = true;
    slot = entry;
    return;
  }
  if (!find("__main_argc_argv"))
    entry = cast<FunctionSymbol>(
        addUndefinedFunction("__main_argc_argv", std::nullopt, std::nullopt,
                             WASM_SYMBOL_UNDEFINED, file, &sig, true));
  if (entry && takes(entry))
    return;
  error(toString(file) + ": __real_main " + toString(sig) +
        " cannot be bound to " + toString(*bound) +
        (bound->signature ? " " + toString(*bound->signature) : "") +
        " in a relocatable link, which makes no adapter");
}

// The signature of the first object reference whose slot is `sym`.
static const WasmSignature *referenceSignature(const Symbol *sym) {
  for (ObjFile *file : ctx.objectFiles) {
    ArrayRef<Symbol *> syms = file->getSymbols();
    const WasmObjectFile *obj = file->getWasmObj();
    size_t n = std::min<size_t>(syms.size(), obj->getNumberOfSymbols());
    for (size_t i = 0; i != n; ++i) {
      if (syms[i] != sym)
        continue;
      DataRefImpl ref;
      ref.d.b = i;
      const WasmSymbol &wasmSym = obj->getWasmSymbol(ref);
      if (wasmSym.isTypeFunction() && wasmSym.Signature)
        return wasmSym.Signature;
    }
  }
  return nullptr;
}

// FIREBOX PATCH (firebox#J38): after -wrap, in a Firebox Linux link. A
// __wrap_<name> that no input defines took <name>'s signature before LTO
// (addWrappedSymbols), which a bitcode <name> does not have; an undefined
// function without one cannot be imported, and wasm-ld crashed writing it.
// It takes <name>'s now LTO has run, else that of a reference to it. With
// neither, nothing refers to it (a -r link's bitcode `main` that
// reconcileProgramMain demoted and LTO dropped: its definition was the only
// slot -wrap renamed), and the output does not carry it, as ELF's -wrap adds
// no reference that no input makes. So too for an undefined <name> without a
// signature, which addWrappedSymbols makes for `main` where nothing defines
// it by that name: the references to __real_main that -wrap renamed to it
// give it theirs, unless a -r link bound them to __main_argc_argv
// (bindRelocatableRealMain). The symbol that was __real_<name> before -wrap
// is no one's reference now (wrapSymbols renamed every slot that held it),
// as addWrappedSymbols left it; a bitcode reference to it, which LTO's object
// made again, left it in a -r output as an undefined __real_<name>.
void SymbolTable::settleWrapSymbol(Symbol *wrapSym, Symbol *sym,
                                   Symbol *real) {
  if (real && real != sym && real != wrapSym && real->isUndefined())
    real->isUsedInRegularObj = false;
  if (auto *wrap = dyn_cast_or_null<UndefinedFunction>(wrapSym);
      wrap && !wrap->signature) {
    wrap->signature = sym ? sym->getSignature() : nullptr;
    if (!wrap->signature)
      wrap->signature = referenceSignature(wrap);
    if (!wrap->signature)
      wrap->isUsedInRegularObj = false;
  }
  if (auto *undef = dyn_cast_or_null<UndefinedFunction>(sym);
      undef && !undef->signature) {
    undef->signature = referenceSignature(undef);
    if (!undef->signature)
      undef->isUsedInRegularObj = false;
  }
}

// After -wrap: with --wrap=main every reference to the program's main is a
// reference to `main`, as on Linux: by that name, and by __main_argc_argv,
// the name the start file's reference to main has here (and a C
// main(int, char **)'s, whoever calls it). Those reach __wrap_main.
// References to __real_main reach the program's main: __main_argc_argv, as
// the start file would have called it, whatever main's shape (a definition of
// it, an adapter to the program's `main` (resolveProgramMain), or a shared
// library's), so it gets argc and argv. Each reference is bound by its own
// signature (bindReference): where a call's differs from its target's, it
// calls the target through an adapter of its own signature, as #8ZY adapts a
// call, so the module stays valid and a reference declaring argc and argv
// passes them; one that only takes the address takes the target's. A program with
// no main still links when nothing calls __real_main, as on Linux. The
// definitions of the names keep them.
//
// A shared library (a Firebox Linux one) binds its references the same way:
// its __main_argc_argv is its own main's, and a __wrap_main it does not
// define is the loader's to find, by the signature of the first reference.
//
// A -r link (a Firebox Linux one) keeps ELF -r's renaming only: references
// to `main` are references to __wrap_main and those to __real_main are
// references to `main`, which takes the signature of the first of them, as
// --wrap made it with none. Its output is linked again, where `main` is
// resolved.
void SymbolTable::wrapProgramMain(Symbol *wrapSym) {
  bool relocatable = ctx.arg.relocatable;
  bool shared = ctx.arg.shared;
  auto *program = dyn_cast_or_null<FunctionSymbol>(find("__main_argc_argv"));
  if (program && (!program->isDefined() || relocatable))
    program = nullptr;
  // A shared library's calls to __real_main reach its own main
  // (ownDefinition), as exportModuleMain's do.
  FunctionSymbol *ownProgram = program;
  if (auto *def = dyn_cast_or_null<DefinedFunction>(program))
    ownProgram = ownDefinition(def);
  auto *wrap = dyn_cast_or_null<FunctionSymbol>(wrapSym);
  for (ObjFile *file : ctx.objectFiles) {
    const WasmObjectFile *wasmObj = file->getWasmObj();
    MutableArrayRef<Symbol *> syms = file->getMutableSymbols();
    std::vector<bool> called;
    size_t i = 0;
    for (const SymbolRef &ref : wasmObj->symbols()) {
      size_t index = i++;
      const WasmSymbol &wasmSym = wasmObj->getWasmSymbol(ref.getRawDataRefImpl());
      if (index >= syms.size() || wasmSym.isDefined() ||
          !wasmSym.isTypeFunction() || !wasmSym.Signature)
        continue;
      StringRef name = wasmSym.Info.Name;
      if (name != "main" && name != "__main_argc_argv" && name != "__real_main")
        continue;
      if (called.empty())
        called = calledDirectly(file); // only a file that names main
      FunctionSymbol *target;
      if (name == "main" || name == "__main_argc_argv") {
        if (relocatable)
          continue;
        if (wrap && !wrap->isDefined() && shared && !wrap->signature)
          wrap->signature = wasmSym.Signature;
        // On Linux crt1's reference to main is then undefined.
        if (!wrap || (!wrap->isDefined() && !shared)) {
          error("undefined symbol: " + toString(*wrapSym) +
                " (the program's main, under --wrap=main)");
          return;
        }
        target = wrap;
      } else if (name == "__real_main" && program) {
        target = called[index] ? ownProgram : program;
      } else if (name == "__real_main" && relocatable) {
        bindRelocatableRealMain(file, syms[index], *wasmSym.Signature);
        continue;
      } else {
        // With no main, __real_main is an undefined reference to `main`,
        // which --wrap made without a signature; it takes the reference's.
        if (name == "__real_main")
          if (auto *undef = dyn_cast<UndefinedFunction>(syms[index]))
            if (!undef->signature)
              undef->signature = wasmSym.Signature;
        continue;
      }
      syms[index] = bindReference(target, *wasmSym.Signature, name,
                                  called[index], true);
    }
  }

  // The start file calls the program's main through its own __main_void,
  // which reads argc and argv and calls __main_argc_argv. A main(void) TU
  // defines __main_void too, as an alias of its main (clang, firebox#EEA),
  // which then prevails and would reach main without __wrap_main; so the
  // start file's own references bind to its own __main_void again.
  Symbol *start = ctx.arg.entry.empty() || relocatable || shared
                      ? nullptr
                      : find(ctx.arg.entry);
  auto *startFile = start ? dyn_cast_or_null<ObjFile>(start->getFile()) : nullptr;
  Symbol *mainVoid = find("__main_void");
  if (!startFile || !mainVoid || !mainVoid->isDefined() ||
      mainVoid->getFile() == startFile)
    return;
  const WasmObjectFile *wasmObj = startFile->getWasmObj();
  MutableArrayRef<Symbol *> syms = startFile->getMutableSymbols();
  size_t i = 0;
  for (const SymbolRef &ref : wasmObj->symbols()) {
    const WasmSymbol &wasmSym = wasmObj->getWasmSymbol(ref.getRawDataRefImpl());
    if (i < syms.size() && syms[i] == mainVoid && wasmSym.isDefined() &&
        wasmSym.isTypeFunction()) {
      InputFunction *own =
          startFile->functions[wasmSym.Info.ElementIndex -
                               wasmObj->getNumImportedFunctions()];
      auto *bridge = reinterpret_cast<Symbol *>(make<SymbolUnion>());
      bridge->canInline = true;
      bridge->traced = false;
      bridge->forceExport = false;
      replaceSymbol<DefinedFunction>(bridge, mainVoid->getName(),
                                     WASM_SYMBOL_BINDING_LOCAL, startFile, own);
      bridge->isUsedInRegularObj = true;
      syms[i] = bridge;
    }
    ++i;
  }
}

// FIREBOX PATCH (firebox#J38): a reference of signature `sig` that -wrap bound
// to `target` by name, outside symbol resolution: `target` itself where the
// signatures agree, else a local adapter of the reference's signature that
// calls it, as #8ZY adapts a call across signatures (handleSymbolVariants),
// so the module validates (a wasm call is typed by its callee) and the
// reference passes what it declares. One adapter serves every reference of
// one signature to one target. An adapter to a program's main passes it envp
// (envpProvider). Signatures no adapter can bridge are an error.
Symbol *SymbolTable::bindBySignature(FunctionSymbol *target,
                                     const WasmSignature &sig, StringRef name,
                                     bool programMain) {
  if (target->signature && *target->signature == sig)
    return target;
  for (const BoundReference &b : boundReferences)
    if (b.target == target && *b.sig == sig)
      return b.adapter;
  if (!target->signature || !canAdaptSignature(sig, *target->signature)) {
    error(toString(*target) + " in " + toString(target->getFile()) +
          " cannot be called as " + name + " " + toString(sig));
    return target;
  }
  auto *sym = reinterpret_cast<Symbol *>(make<SymbolUnion>());
  sym->canInline = true;
  sym->traced = false;
  sym->forceExport = false;
  StringRef debugName = saver().save(
      (programMain ? "main_adapter:" : "signature_adapter:") + name);
  auto *func = make<SyntheticFunction>(sig, name, debugName);
  func->setBody(unreachableFn); // until the Writer writes the call
  ctx.syntheticFunctions.emplace_back(func);
  replaceSymbol<DefinedFunction>(sym, debugName, WASM_SYMBOL_BINDING_LOCAL,
                                 nullptr, func);
  sym->isUsedInRegularObj = true;
  addAdapter(cast<DefinedFunction>(sym), target, programMain);
  adapterAddresses[sym] = target;
  boundReferences.push_back({target, &sig, sym});
  return sym;
}

// FIREBOX PATCH (firebox#J38): a reference that -wrap bound to `target` by
// name. Only one that its file calls directly is bound by its signature
// (bindBySignature), as only a called reference takes a #8ZY variant
// (addUndefinedFunction): a wasm call is typed by its callee, a table entry is
// not. A reference that only takes the address keeps `target` itself, so
// &foo is one address in every file whatever each declared, as it is without
// -wrap and on Linux.
Symbol *SymbolTable::bindReference(FunctionSymbol *target,
                                   const WasmSignature &sig, StringRef name,
                                   bool called, bool programMain) {
  if (!called)
    return target;
  return bindBySignature(target, sig, name, programMain);
}

// FIREBOX PATCH (firebox#J38): see bindWrappedReferences. In a Firebox Linux
// link a reference to __real_<name> is bound by name after -wrap, whatever
// it declared, so references of several signatures to it, none defined, are
// not a mismatch (handleSymbolVariants). Nor are references to <name>
// itself, which reach __wrap_<name>.
void SymbolTable::addWrappedName(StringRef name) {
  wrappedReals.insert(CachedHashStringRef(saver().save("__real_" + name)));
  wrappedReals.insert(CachedHashStringRef(saver().save(name)));
}

// FIREBOX PATCH (firebox#J38): after -wrap in a Firebox Linux link, for any
// wrapped name. -wrap rebinds references by name, as ELF does: every
// reference to `foo` reaches __wrap_foo and every one to __real_foo reaches
// `foo`. A Firebox Linux link resolves the references of one name across
// signatures (handleSymbolVariants), so the references are found by the name
// their object gives them, not by the symbol that name resolved to: a
// reference whose signature differs from foo's definition's resolved to a
// variant of its own, which upstream's renaming (wrapSymbols) does not see,
// and reached `foo` around __wrap_foo. Each is bound to its new target
// (bindReference): by its signature where it calls a target of another, so
// the module validates and the call passes what it declares, else to the
// target itself. A target defined nowhere is bound as it is where the
// signatures agree or the reference only takes the address: the link reports
// it, or the loader binds it. A call of another signature to it cannot be
// bound to it (the module would call one type as another): to a weak target
// it reaches a null stub of its own signature, as a weak reference to an
// undefined function is null on Linux; to a strong one it is an error. A
// symbol local to its file is not the name. (wrapProgramMain binds the
// references to main's names; this binds the files' own definitions of
// `main`.) One pass serves every wrapped name. A -r link binds them the same
// way, except a call of another signature than its target's, which it
// cannot carry and refuses by name (below).
void SymbolTable::bindWrappedReferences(ArrayRef<StringRef> names) {
  struct Targets {
    FunctionSymbol *target;
    bool programMain;
    StringRef name; // the wrapped name
  };
  DenseMap<CachedHashStringRef, Targets> byName;
  for (StringRef name : names) {
    bool programMain = name == "main";
    // A -r link keeps main's renaming (wrapProgramMain).
    if (programMain && ctx.arg.relocatable)
      continue;
    auto *wrap =
        dyn_cast_or_null<FunctionSymbol>(find(("__wrap_" + name).str()));
    byName[CachedHashStringRef(name)] = {wrap, programMain, name};
    // After SymbolTable::wrap, __real_<name> finds what <name> resolved to.
    // wrapProgramMain binds __real_main.
    if (!programMain) {
      StringRef realName = saver().save("__real_" + name);
      byName[CachedHashStringRef(realName)] = {
          dyn_cast_or_null<FunctionSymbol>(find(realName)), false, name};
    }
  }
  for (ObjFile *file : ctx.objectFiles) {
    const WasmObjectFile *wasmObj = file->getWasmObj();
    MutableArrayRef<Symbol *> syms = file->getMutableSymbols();
    std::vector<bool> called;
    size_t i = 0;
    for (const SymbolRef &ref : wasmObj->symbols()) {
      size_t index = i++;
      const WasmSymbol &wasmSym =
          wasmObj->getWasmSymbol(ref.getRawDataRefImpl());
      if (index >= syms.size() || !wasmSym.isTypeFunction() ||
          wasmSym.isBindingLocal() || !wasmSym.Signature)
        continue;
      StringRef refName = wasmSym.Info.Name;
      auto it = byName.find(CachedHashStringRef(refName));
      if (it == byName.end())
        continue;
      FunctionSymbol *target = it->second.target;
      bool programMain = it->second.programMain;
      if (!target || (programMain && !wasmSym.isDefined()))
        continue;
      const WasmSignature &sig = *wasmSym.Signature;
      if (!target->signature || *target->signature == sig) {
        syms[index] = target;
        continue;
      }
      if (called.empty())
        called = calledDirectly(file);
      if (ctx.arg.relocatable) {
        // A -r link writes no adapter, and its output can name the target
        // by one symbol only: a wasm object holds one global symbol per name
        // (WasmObjectFile refuses a second), so it cannot also carry a
        // reference to it of the call's signature for the final link to
        // adapt. The final link can: the caller's object, linked there with
        // --wrap, gets an adapter.
        if (called[index])
          error(toString(file) + ": -r --wrap=" + it->second.name +
                ": a call to " + refName + " " + toString(sig) +
                " reaches " + toString(*target) + ", which is " +
                toString(*target->signature) +
                "; a relocatable output cannot carry a call of another "
                "signature to it. Link " + toString(file) +
                " in the final link, with --wrap=" + it->second.name);
        else
          syms[index] = target;
        continue;
      }
      if (target->isDefined()) {
        syms[index] =
            bindReference(target, sig, refName, called[index], programMain);
      } else if (!called[index]) {
        syms[index] = target;
      } else if (target->isWeak() && wasmSym.isBindingWeak()) {
        // Null, and a call traps (handleWeakUndefines' stub, of this
        // reference's signature).
        syms[index] = createUndefinedStub(sig);
      } else if (ctx.arg.unresolvedSymbols == UnresolvedPolicy::ReportError &&
                 !ctx.arg.importUndefined) {
        // The link reports the target undefined, as ELF's does for a strong
        // reference to it.
        error(toString(file) + ": undefined symbol: " + toString(*target));
      } else {
        error("function signature mismatch: " + refName + "\n>>> called as " +
              toString(sig) + " in " + toString(file) + "\n>>> which " +
              toString(*target) + " is " + toString(*target->signature) +
              ", defined nowhere");
      }
    }
  }
}

// After LTO, before the variants: a `main` that is referenced but defined
// nowhere, because it was demoted or because the program's main is a C
// main(int, char **), which defines only __main_argc_argv, becomes an adapter
// to __main_argc_argv. So a call to `main` by name, or &main, reaches the
// program's main, as on Linux. Each reference of another signature gets its
// own adapter to __main_argc_argv, not one to `main`'s: through `main`'s,
// main(7) from one file would lose its argument when another file's
// reference (a demoted weak main(void)) gave `main` no parameters. A
// reference that no object made (a bitcode main LTO dropped, kept by
// --export=main) has no signature; it takes the entry's.
void SymbolTable::adaptProgramMain() {
  auto *main = dyn_cast_or_null<FunctionSymbol>(find("main"));
  auto *entry = dyn_cast_or_null<DefinedFunction>(find("__main_argc_argv"));
  if (!main || isa<DefinedFunction>(main) || !entry || !entry->signature ||
      prevailingFunction("main"))
    return;
  // A shared library's `main` does not take the name from the program's
  // main: ELF binds a name to the executable's definition, weak or strong,
  // over any shared library's.
  auto it = symVariants.find(CachedHashStringRef("main"));
  if (it != symVariants.end()) {
    for (Symbol *sym : it->second) {
      auto *f = cast<FunctionSymbol>(sym);
      if (isa<DefinedFunction>(f))
        return;
    }
    for (Symbol *sym : it->second) {
      auto *f = cast<FunctionSymbol>(sym);
      if (f == main)
        continue;
      // &main is `main`'s, which becomes the adapter below.
      if (canAdaptSignature(*f->signature, *entry->signature))
        replaceWithAdapter(
            f, entry, saver().save("signature_adapter:" + toString(*f)), main);
      else
        replaceWithUnreachable(
            f, *f->signature,
            saver().save("signature_mismatch:" + toString(*f)));
    }
    symVariants.erase(it);
  }
  if (!main->signature)
    main->signature = entry->signature;
  replaceWithEntryAdapter(main, entry);
}

// FIREBOX PATCH (firebox#J38): a Firebox Linux shared library that defines a
// main exports `main` as main(int, char **), whatever main's shape: what
// dlsym(handle, "main") returns is called through that prototype, and a wasm
// table entry is called only through its own type. Its target is the
// module's __main_argc_argv, which passes a C main what it takes, else its
// `main`. A hidden main is not exported, and neither is this.
//
// The module's own references to `main` keep the definition, through its own
// prototype: direct calls, and &main, which a shared library takes through a
// GOT.func entry the loader fills by name, so from this export, where a call
// through the module's own int (*)(void) would trap. The definition is
// hidden, so they bind to it in the module. So the program cannot interpose
// a library's own &main, as it cannot its direct calls to main.
//
// The adapters call the module's own definition (ownDefinition): a weak
// __main_argc_argv, a weak C main(int, char **)'s or the thunk of a weak
// main of another shape, is imported as well as exported, and the program's
// own __main_argc_argv would fill the import, so dlsym(handle, "main") would
// run the program's main, as Linux's does not.
void SymbolTable::exportModuleMain() {
  auto *entry = dyn_cast_or_null<DefinedFunction>(find("__main_argc_argv"));
  auto *main = dyn_cast_or_null<DefinedFunction>(find("main"));
  if (entry && (entry->isHidden() || !entry->signature))
    entry = nullptr;
  if (main && (main->isHidden() || !main->signature))
    return;
  FunctionSymbol *target = entry ? static_cast<FunctionSymbol *>(entry) : main;
  if (!target)
    return;
  ValType ptr = ctx.arg.is64.value_or(false) ? ValType::I64 : ValType::I32;
  auto *sig = make<WasmSignature>();
  sig->Returns.push_back(ValType::I32);
  sig->Params.push_back(ValType::I32);
  sig->Params.push_back(ptr);
  if (main && *main->signature == *sig)
    return;
  if (!canAdaptSignature(*sig, *target->signature))
    return;
  Symbol *sym = find("main");
  // A module whose main is a C main(int, char **), defining __main_argc_argv
  // only, may still refer to `main` (a call through another prototype, or
  // --wrap=main). Its references reach its own main, as a definition's do:
  // the reference becomes an adapter to __main_argc_argv, by its own
  // signature, and the export is made beside it as for a definition.
  if (entry && sym && isa<UndefinedFunction>(sym)) {
    auto *ref = cast<FunctionSymbol>(sym);
    if (!ref->signature)
      ref->signature = sig;
    replaceWithEntryAdapter(ref, ownDefinition(entry));
    if (!isa<DefinedFunction>(ref) || *ref->signature == *sig)
      return;
    main = cast<DefinedFunction>(ref);
  }
  if (sym && !isa<DefinedFunction>(sym))
    return; // a shared library's, or a reference: not this module's main
  if (sym) {
    main->setHidden(true);
    sym = reinterpret_cast<Symbol *>(make<SymbolUnion>());
    sym->isUsedInRegularObj = true;
    sym->canInline = true;
    sym->traced = false;
    sym->forceExport = false;
    replaceSymbol<UndefinedFunction>(sym, "main", std::nullopt, std::nullopt, 0,
                                     nullptr, sig);
    replace("main", sym);
  } else {
    sym = addUndefinedFunction("main", std::nullopt, std::nullopt, 0, nullptr,
                               sig, false);
  }
  replaceWithEntryAdapter(cast<FunctionSymbol>(sym),
                          ownDefinition(cast<DefinedFunction>(target)));
}

// FIREBOX PATCH (firebox#J38): the definition `def` as a call from its own
// module reaches it. A call by a symbol's index reaches an import where the
// Writer imports the symbol, which it does for a weak definition of default
// visibility in a shared library (shouldImport), and the loader may fill that
// import from another module; such a definition is called by a symbol local
// to its file, for the same function.
FunctionSymbol *SymbolTable::ownDefinition(DefinedFunction *def) {
  if (!ctx.arg.shared || !def->isWeak() || def->isHidden())
    return def;
  return localAlias(def);
}

// FIREBOX PATCH (firebox#J38): a symbol local to `def`'s file for the same
// function, one per definition. A reference to it is the module's own: a
// call by its own function index, never an import, and an address from the
// module's own table slot, never a GOT.func entry the loader fills by name.
FunctionSymbol *SymbolTable::localAlias(DefinedFunction *def) {
  if (def->isLocal() || !def->function)
    return def;
  FunctionSymbol *&alias = localAliases[def];
  if (alias)
    return alias;
  auto *sym = reinterpret_cast<Symbol *>(make<SymbolUnion>());
  sym->canInline = true;
  sym->traced = false;
  sym->forceExport = false;
  replaceSymbol<DefinedFunction>(sym, def->getName(), WASM_SYMBOL_BINDING_LOCAL,
                                 def->getFile(), def->function);
  sym->isUsedInRegularObj = true;
  alias = cast<FunctionSymbol>(sym);
  return alias;
}

// FIREBOX PATCH (firebox#J38): whether a Firebox Linux shared library's own
// references to its definition `sym` bind to it in the module, as a hidden
// definition's do: a call by the module's own function index, never through
// an import (Writer's shouldImport imports a weak definition of default
// visibility, so another module can interpose it), and an address from the
// module's own table slot, never through a GOT.func entry the loader fills by
// name (requiresGOTAccess). The definition is still exported.
//
// -Bsymbolic binds every defined symbol so, as ELF's does; upstream's binds
// only the addresses, so a weak definition's calls stayed interposable.
// -Bsymbolic-functions binds every defined function so.
//
// The module's main binds so under either name, weak or strong. A C
// main(int, char **) defines __main_argc_argv, and clang names a call to it,
// or its address, by that name too, so the library's own code refers to its
// main as __main_argc_argv. Every program defines and exports that name (the
// start file calls it), so the library's own call to its weak main, or
// through its &main, ran the program's main. On Linux the library's
// reference binds to its own main unless the program exports `main`, which
// a C program does only with -rdynamic; a Firebox PIE exports everything it
// defines (-rdynamic is its only shape), so that interposition cannot be told
// from the ordinary case, and the library's own main is the answer.
bool SymbolTable::bindsLocally(const Symbol *sym) {
  if (!ctx.arg.shared || ctx.arg.relocatable || !sym->isDefined() ||
      sym->isShared() || !isFireboxLinuxLink())
    return false;
  if (ctx.arg.bsymbolic)
    return true;
  if (!isa<FunctionSymbol>(sym))
    return false;
  // -Bsymbolic-functions: every defined function, as ELF's binds them; data
  // stays interposable.
  if (ctx.arg.bsymbolicFunctions)
    return true;
  StringRef name = sym->getName();
  return name == "main" || name == "__main_argc_argv";
}

// The relocations that take a function's address: a table slot, directly or
// through a GOT.func entry.
static bool takesAddress(const WasmRelocation &rel, const Symbol *sym) {
  switch (rel.Type) {
  case R_WASM_TABLE_INDEX_I32:
  case R_WASM_TABLE_INDEX_I64:
  case R_WASM_TABLE_INDEX_SLEB:
  case R_WASM_TABLE_INDEX_SLEB64:
  case R_WASM_TABLE_INDEX_REL_SLEB:
  case R_WASM_TABLE_INDEX_REL_SLEB64:
    return true;
  case R_WASM_GLOBAL_INDEX_LEB:
  case R_WASM_GLOBAL_INDEX_I32:
    return isa<FunctionSymbol>(sym);
  default:
    return false;
  }
}

// FIREBOX PATCH (firebox#8ZY, #J38): after every call adapter is made (the
// variants', handleSymbolVariants and adaptProgramMain; -wrap's,
// bindBySignature), before the relocations are scanned. A call adapter is
// for calls: a direct call through a prototype that disagrees with the
// definition reaches it through an adapter of the call's own type. A name's
// address is its definition's, whatever prototype took it and whatever
// order the files were linked in, as on Linux, where &bar is one address
// and a call through the right type runs bar. An object names the function
// by one symbol for its calls and for its address, and where that symbol
// became an adapter its address was the adapter's: so where the first file
// linked called `bar` through another prototype, the name's own symbol was
// the adapter, and every &bar in the program, its table slot and its
// GOT.func entry, was an adapter of that prototype; a call through the
// definition's own type trapped. Here each object's relocations that take
// an adapter's address are bound, through a slot of their own, to the
// symbol whose address the name has (replaceWithAdapter): the definition,
// or for a `main` adapted to the program's entry, `main`.
void SymbolTable::separateAdapterAddresses() {
  if (adapterAddresses.empty())
    return;
  for (ObjFile *file : ctx.objectFiles) {
    // The slots this file's address relocations are rebound to, by slot.
    DenseMap<uint32_t, uint32_t> addressSlot;
    size_t numSymbols = file->getSymbols().size();
    for (size_t i = 0; i < numSymbols; ++i) {
      auto it = adapterAddresses.find(file->getSymbols()[i]);
      if (it != adapterAddresses.end())
        addressSlot[i] = UINT32_MAX;
    }
    if (addressSlot.empty())
      continue;
    auto rebind = [&](InputChunk *chunk) {
      ArrayRef<WasmRelocation> rels = chunk->getRelocations();
      std::vector<WasmRelocation> *copy = nullptr;
      for (size_t i = 0, e = rels.size(); i != e; ++i) {
        const WasmRelocation &rel = rels[i];
        if (rel.Type == R_WASM_TYPE_INDEX_LEB)
          continue;
        auto it = addressSlot.find(rel.Index);
        if (it == addressSlot.end() ||
            !takesAddress(rel, file->getSymbols()[rel.Index]))
          continue;
        if (it->second == UINT32_MAX) {
          Symbol *address =
              adapterAddresses.lookup(file->getSymbols()[rel.Index]);
          // Never to a stub, which has no table slot. A shared library's
          // definition has none in this module either: its address comes
          // through a GOT.func entry the loader fills, and a relative
          // relocation, which can only name a slot of the module's own, is
          // refused against it (scanRelocations), so the link fails rather
          // than writing another function's slot.
          if (!isa<FunctionSymbol>(address) || address->isStub) {
            addressSlot.erase(it);
            continue;
          }
          address->isUsedInRegularObj = true;
          it->second = file->addSymbolSlot(address);
        }
        if (!copy)
          copy = make<std::vector<WasmRelocation>>(rels.begin(), rels.end());
        (*copy)[i].Index = it->second;
      }
      if (copy)
        chunk->setRelocations(*copy);
    };
    for (InputChunk *c : file->functions)
      rebind(c);
    for (InputChunk *c : file->segments)
      rebind(c);
    for (InputChunk *c : file->customSections)
      rebind(c);
  }
}

// After the variants: a __main_argc_argv that nothing defines, or that was
// demoted, becomes an adapter to the program's `main`, by main's actual
// signature, as #8ZY adapts a call. It passes argc and argv, which are what
// Linux passes first; a main that takes more (envp) is refused, since the
// adapter has no value for it and a zero would run main with a NULL
// environment where Linux passes the real one. (clang's thunk passes envp to
// a C main: CodeGenModule::EmitMainVoidAlias.)
//
// A shared library's __main_argc_argv is the program's main only when the
// program defines no main of its own: ELF binds `main` to the executable's
// definition, weak or strong, over any shared library's. A program that
// defines none runs a shared library's `main`, as crt1's reference to `main`
// binds to it on Linux, when no library defines __main_argc_argv.
void SymbolTable::resolveProgramMain() {
  auto *entry = dyn_cast_or_null<FunctionSymbol>(find("__main_argc_argv"));
  auto *main = dyn_cast_or_null<FunctionSymbol>(find("main"));
  if (!entry || !entry->signature || !main || !main->signature)
    return;
  if (isa<DefinedFunction>(main)
          ? !isa<UndefinedFunction>(entry) && !isa<SharedFunctionSymbol>(entry)
          : !isa<SharedFunctionSymbol>(main) || !isa<UndefinedFunction>(entry))
    return;
  if (main->signature->Params.size() > entry->signature->Params.size()) {
    error(toString(*main) + " in " + toString(main->getFile()) +
          " has signature " + toString(*main->signature) +
          ": the start file passes it argc and argv only");
    return;
  }
  replaceWithEntryAdapter(entry, main);
}

// Unlike replaceWithAdapter's, this adapter keeps the name it replaces, global
// and default visibility, so the start file and the export find it.
void SymbolTable::replaceWithEntryAdapter(FunctionSymbol *sym,
                                          FunctionSymbol *target) {
  const WasmSignature *sig = sym->signature;
  if (!canAdaptSignature(*sig, *target->signature)) {
    error(toString(*target) + " in " + toString(target->getFile()) +
          " has signature " + toString(*target->signature) + ", which " +
          sym->getName() + " " + toString(*sig) + " cannot call");
    return;
  }
  StringRef name = sym->getName();
  StringRef debugName = saver().save("main_adapter:" + name);
  auto *func = make<SyntheticFunction>(*sig, name, debugName);
  func->setBody(unreachableFn); // until the Writer writes the call
  ctx.syntheticFunctions.emplace_back(func);
  replaceSymbol<DefinedFunction>(sym, name, 0, nullptr, func);
  sym->isUsedInRegularObj = true;
  addAdapter(cast<DefinedFunction>(sym), target, /*programMain=*/true);
}

// FIREBOX PATCH (firebox#J38): records an adapter for the Writer, which writes
// its body, and for MarkLive, which keeps what it calls.
void SymbolTable::addAdapter(DefinedFunction *adapter, FunctionSymbol *target,
                             bool programMain) {
  // A shared definition is called through its import.
  if (target->isShared())
    target->isUsedInRegularObj = true;
  FunctionSymbol *envp =
      programMain ? envpProvider(*adapter->signature, *target->signature)
                  : nullptr;
  adapters.push_back({adapter, target, envp});
  adapterTargets[adapter] = target;
  if (envp)
    adapterEnvp[adapter] = envp;
}

// FIREBOX PATCH (firebox#J38): Linux passes a program's main its environment
// as envp, the third parameter, which is environ at entry. An adapter that
// reaches a main, or a __wrap_main, that takes envp from a reference that
// does not pass it (the start file's __main_argc_argv(int, char **), above
// all) passes environ, as clang's thunk does for a C main
// (CodeGenModule::EmitMainVoidAlias), where a zero would run it with a NULL
// environment. The linker writes no data access, which in a PIC module would
// need a GOT entry for environ, so it calls the family's libc for it:
// __wasilibc_get_environ, wasi-libc's public accessor (<wasi/libc-environ.h>),
// returns environ, initializing it first as the start does. Called by index,
// it is reached wherever libc is, a static archive (extracted before LTO by
// extractEnvpProvider) or libc.so. A link with no libc that defines it has no
// environment, and the adapter passes zero; a link with the family's start
// file has the family's libc, and a provider missing there is an error, not
// a NULL envp (wasix-libc's definition names this caller).
static constexpr StringLiteral envpProviderName = "__wasilibc_get_environ";

FunctionSymbol *SymbolTable::envpProvider(const WasmSignature &from,
                                          const WasmSignature &to) {
  if (from.Params.size() > 2 || to.Params.size() < 3 ||
      (to.Params[2] != ValType::I32 && to.Params[2] != ValType::I64))
    return nullptr;
  auto *f = dyn_cast_or_null<FunctionSymbol>(find(envpProviderName));
  if (!f || !f->isDefined() || !f->signature ||
      !f->signature->Params.empty() || f->signature->Returns.size() != 1 ||
      (f->signature->Returns[0] != ValType::I32 &&
       f->signature->Returns[0] != ValType::I64)) {
    Symbol *mark = find("__fbx_linux_crt1");
    if (mark && mark->isDefined())
      error(Twine(envpProviderName) +
            " is not defined as a function returning environ: a main that "
            "takes envp is called from a reference that does not pass it, "
            "and the start file's libc provides it");
    return nullptr;
  }
  // A shared definition is called through its import.
  f->isUsedInRegularObj = true;
  return f;
}

// FIREBOX PATCH (firebox#J38): see envpProvider. Before LTO, in a link that
// wraps main, whose __wrap_main may take envp: a static libc's member is
// extracted while the link can still take it, and the link's garbage
// collection drops it if no adapter calls it. A bitcode definition, from an
// archive member or an input file, is kept through LTO: the adapters that
// call it are made after LTO, and LTO drops a definition nothing outside
// the bitcode uses.
void SymbolTable::extractEnvpProvider() {
  if (auto *lazy = dyn_cast_or_null<LazySymbol>(find(envpProviderName)))
    lazy->extract();
  if (Symbol *sym = find(envpProviderName))
    if (sym->isDefined())
      sym->isUsedInRegularObj = true;
}

void SymbolTable::replaceWithUndefined(Symbol *sym) {
  // Add a synthetic dummy for weak undefined functions.  These dummies will
  // be GC'd if not used as the target of any "call" instructions.
  StringRef debugName = saver().save("undefined_weak:" + toString(*sym));
  replaceWithUnreachable(sym, *sym->getSignature(), debugName);
  // Hide our dummy to prevent export.
  sym->setHidden(true);
}

// For weak undefined functions, there may be "call" instructions that reference
// the symbol. In this case, we need to synthesise a dummy/stub function that
// will abort at runtime, so that relocations can still provided an operand to
// the call instruction that passes Wasm validation.
void SymbolTable::handleWeakUndefines() {
  for (Symbol *sym : symbols()) {
    if (sym->isUndefWeak() && sym->isUsedInRegularObj) {
      if (sym->getSignature()) {
        replaceWithUndefined(sym);
      } else {
        // It is possible for undefined functions not to have a signature (eg.
        // if added via "--undefined"), but weak undefined ones do have a
        // signature.  Lazy symbols may not be functions and therefore Sig can
        // still be null in some circumstance.
        assert(!isa<FunctionSymbol>(sym));
      }
    }
  }
}

DefinedFunction *SymbolTable::createUndefinedStub(const WasmSignature &sig) {
  if (auto it = stubFunctions.find(sig); it != stubFunctions.end())
    return it->second;
  LLVM_DEBUG(dbgs() << "createUndefinedStub: " << toString(sig) << "\n");
  auto *sym = reinterpret_cast<DefinedFunction *>(make<SymbolUnion>());
  sym->isUsedInRegularObj = true;
  sym->canInline = true;
  sym->traced = false;
  sym->forceExport = false;
  sym->signature = &sig;
  replaceSymbol<DefinedFunction>(
      sym, "undefined_stub", WASM_SYMBOL_VISIBILITY_HIDDEN, nullptr, nullptr);
  replaceWithUnreachable(sym, sig, "undefined_stub");
  stubFunctions[sig] = sym;
  return sym;
}

// Remove any variant symbols that were created due to function signature
// mismatches.
void SymbolTable::handleSymbolVariants() {
  bool fireboxLinux = isFireboxLinuxLink();
  for (auto pair : symVariants) {
    // Push the initial symbol onto the list of variants.
    StringRef symName = pair.first.val();
    std::vector<Symbol *> &variants = pair.second;

#ifndef NDEBUG
    LLVM_DEBUG(dbgs() << "symbol with (" << variants.size()
                      << ") variants: " << symName << "\n");
    for (auto *s: variants) {
      auto *f = cast<FunctionSymbol>(s);
      LLVM_DEBUG(dbgs() << " variant: " + f->getName() << " "
                        << toString(*f->signature) << "\n");
    }
#endif

    // Find the one definition: a local one if any, else a shared library's
    // (firebox#B16 L10, the variant addSharedFunction registers).
    //
    // FIREBOX PATCH (firebox#J38): among local definitions of different
    // signatures, the one that prevails is the one ELF would pick, where a
    // symbol has no signature (prevailsOver): a strong one over a weak one,
    // else the first linked; two strong ones are a duplicate, as they are
    // between definitions of one signature (shouldReplace). Upstream took the
    // first definition in variant order, weak or not, and every caller then
    // reached it: a weak main(void) linked ahead of a strong `int main(int)`
    // ran instead of it, and two strong definitions linked.
    // Other targets keep upstream's rule (isFireboxLinuxLink).
    FunctionSymbol *defined = nullptr;
    if (fireboxLinux) {
      for (auto *symbol : variants) {
        auto *f = dyn_cast<DefinedFunction>(symbol);
        if (!f)
          continue;
        if (defined && !defined->isWeak() && !f->isWeak() &&
            !ctx.arg.allowMultipleDefinition) {
          const Symbol *first = prevailsOver(f, defined) ? f : defined;
          const Symbol *second = first == f ? defined : f;
          errorOrWarn("duplicate symbol: " + toString(*f) +
                      "\n>>> defined in " + toString(first->getFile()) +
                      "\n>>> defined in " + toString(second->getFile()));
        }
        if (!defined || prevailsOver(f, defined))
          defined = f;
      }
      // The prevailing definition is the one the name finds.
      if (defined)
        replace(symName, defined);
    } else {
      for (auto *symbol : variants) {
        if (auto f = dyn_cast<DefinedFunction>(symbol)) {
          defined = f;
          break;
        }
      }
    }
    if (!defined)
      for (auto *symbol : variants)
        if (auto f = dyn_cast<SharedFunctionSymbol>(symbol)) {
          defined = f;
          break;
        }

    // FIREBOX PATCH (firebox#J38): references to __real_foo, under
    // --wrap=foo, are bound by name after -wrap (bindWrappedReferences).
    if (!defined && fireboxLinux &&
        wrappedReals.contains(CachedHashStringRef(symName)))
      continue;

    // FIREBOX PATCH (firebox#J38): weak references of several signatures,
    // none defined, resolve together, as ELF's one symbol does. The reference
    // the name finds stays the name's weak undefined symbol. Where the link
    // makes it null (a non-PIC link: handleWeakUndefines), every other one
    // becomes a stub of its own signature, whose address is 0 and whose call
    // traps (a call through null). Where it is imported and the loader may
    // resolve it (PIC: -shared, -pie), every other one becomes an adapter
    // onto it (#8ZY), with its address: all resolve, or all stay null. A
    // signature an adapter cannot express keeps upstream's error, as does a
    // -r link, whose output carries one symbol per name.
    if (!defined && fireboxLinux && !ctx.arg.relocatable &&
        llvm::all_of(variants, [](Symbol *s) {
          return isa<UndefinedFunction>(s) && s->isWeak();
        })) {
      auto *named = cast<FunctionSymbol>(find(symName));
      for (auto *symbol : variants) {
        if (symbol == named)
          continue;
        auto *f = cast<FunctionSymbol>(symbol);
        if (!ctx.isPic) {
          replaceWithUnreachable(f, *f->signature,
                                 saver().save("undefined_weak:" + toString(*f)));
        } else if (canAdaptSignature(*f->signature, *named->signature)) {
          replaceWithAdapter(f, named,
                             saver().save("signature_adapter:" + toString(*f)));
        } else {
          reportFunctionSignatureMismatch(symName, f, named);
        }
      }
      continue;
    }

    // If there are no definitions, and the undefined symbols disagree on
    // the signature, there is not we can do since we don't know which one
    // to use as the signature on the import.
    if (!defined) {
      reportFunctionSignatureMismatch(symName,
                                      cast<FunctionSymbol>(variants[0]),
                                      cast<FunctionSymbol>(variants[1]));
      return;
    }

    for (auto *symbol : variants) {
      if (symbol != defined) {
        auto *f = cast<FunctionSymbol>(symbol);
        reportFunctionSignatureMismatch(symName, f, defined, false);
        // FIREBOX PATCH (firebox#8ZY): the call site calls the definition
        // through an adapter of its own signature where the ELF calling
        // conventions would run the call (canAdaptSignature); a call through
        // a C prototype that disagrees with the definition is undefined
        // behaviour, and every ELF ABI runs it. Only a signature an adapter
        // cannot express keeps upstream's trapping stub. A -r link keeps the
        // stub too: its output is relinked, and a synthetic body carries no
        // relocations for that.
        if (!ctx.arg.relocatable &&
            canAdaptSignature(*f->signature, *defined->signature)) {
          StringRef debugName =
              saver().save("signature_adapter:" + toString(*f));
          replaceWithAdapter(f, defined, debugName);
          continue;
        }
        StringRef debugName =
            saver().save("signature_mismatch:" + toString(*f));
        replaceWithUnreachable(f, *f->signature, debugName);
      }
    }
  }
}

} // namespace wasm::lld
