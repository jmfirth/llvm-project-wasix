//===- Relocations.cpp ----------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Relocations.h"

#include "InputChunks.h"
#include "OutputSegment.h"
#include "SymbolTable.h"
#include "SyntheticSections.h"

using namespace llvm;
using namespace llvm::wasm;

namespace lld::wasm {

static bool requiresGOTAccess(const Symbol *sym) {
  if (sym->isShared())
    return true;
  if (!ctx.isPic &&
      ctx.arg.unresolvedSymbols != UnresolvedPolicy::ImportDynamic)
    return false;
  if (sym->isHidden() || sym->isLocal())
    return false;
  // FIREBOX PATCH (firebox#RWZ r2): in a Firebox Linux link a host-only
  // export is no dynamic symbol (llvm::wasm::isFireboxHostOnlyExport), so a
  // module's reference to its own definition of one cannot be preempted and
  // binds locally, as a reference to a hidden symbol does. Without this, a
  // `-shared` module's `&__wasm_call_ctors` became a GOT.func import:
  // the default entry is made default-visible so that it is exported, and
  // the loader, which finds no such symbol, failed the dlopen.
  // RETIRES with isFireboxHostOnlyExport (see llvm/BinaryFormat/Wasm.cpp).
  if (sym->isDefined() && symtab->isFireboxLinuxLink() &&
      llvm::wasm::isFireboxHostOnlyExport(sym->getName()))
    return false;
  // With `-Bsymbolic` (or when building an executable) as don't need to use
  // the GOT for symbols that are defined within the current module.
  if (sym->isDefined() && (!ctx.arg.shared || ctx.arg.bsymbolic))
    return false;
  // FIREBOX PATCH (firebox#J38): see SymbolTable::bindsLocally.
  if (symtab->bindsLocally(sym))
    return false;
  return true;
}

static bool allowUndefined(const Symbol* sym) {
  // Symbols that are explicitly imported are always allowed to be undefined at
  // link time.
  if (sym->isImported())
    return true;
  if (isa<UndefinedFunction>(sym) && ctx.arg.importUndefined)
    return true;

  return ctx.arg.allowUndefinedSymbols.count(sym->getName()) != 0;
}

static void reportUndefined(ObjFile *file, Symbol *sym) {
  if (!allowUndefined(sym)) {
    switch (ctx.arg.unresolvedSymbols) {
    case UnresolvedPolicy::ReportError:
      error(toString(file) + ": undefined symbol: " + toString(*sym));
      break;
    case UnresolvedPolicy::Warn:
      warn(toString(file) + ": undefined symbol: " + toString(*sym));
      break;
    case UnresolvedPolicy::Ignore:
      LLVM_DEBUG(dbgs() << "ignoring undefined symbol: " + toString(*sym) +
                               "\n");
      break;
    case UnresolvedPolicy::ImportDynamic:
      break;
    }

    if (auto *f = dyn_cast<UndefinedFunction>(sym)) {
      if (!f->stubFunction &&
          ctx.arg.unresolvedSymbols != UnresolvedPolicy::ImportDynamic &&
          !ctx.arg.importUndefined) {
        f->stubFunction = symtab->createUndefinedStub(*f->getSignature());
        f->stubFunction->markLive();
        // Mark the function itself as a stub which prevents it from being
        // assigned a table entry.
        f->isStub = true;
      }
    }
  }
}

// FIREBOX PATCH (firebox#J38): a direct call is typed by its callee, so a
// call the linker bound to a function of another type is a module that fails
// validation. The object's symbol for the callee carries the type the call
// was compiled against; the symbol the linker bound it to carries the type
// it reaches. Where they differ the linker bound the call wrongly (a call of
// another signature reaches its callee through an adapter of its own type,
// handleSymbolVariants), and the link fails rather than write the module.
static void checkCallType(ObjFile *file, const WasmRelocation &reloc,
                          const Symbol *sym) {
  const WasmObjectFile *obj = file->getWasmObj();
  if (reloc.Index >= obj->getNumberOfSymbols())
    return;
  llvm::object::DataRefImpl ref;
  ref.d.b = reloc.Index;
  const WasmSymbol &declared = obj->getWasmSymbol(ref);
  if (!declared.isTypeFunction() || !declared.Signature)
    return;
  const WasmSignature *reached = nullptr;
  if (auto *d = dyn_cast<DefinedFunction>(sym); d && d->function)
    reached = &d->function->signature;
  else if (auto *f = dyn_cast<FunctionSymbol>(sym))
    reached = f->signature;
  if (!reached || *reached == *declared.Signature)
    return;
  error(toString(file) + ": internal linker error: a call to " +
        declared.Info.Name + " " + toString(*declared.Signature) +
        " was bound to " + toString(*sym) + " " + toString(*reached));
}

// FIREBOX PATCH (firebox#J38): the end of the message refusing a relocation
// that needs the symbol's address in this module (a relative or TLS one) when
// the symbol has none: it is undefined, or a shared library defines it. Where
// the object itself defines the symbol too (a weak or hidden definition of
// its own, which lost to a shared library linked ahead of it, firebox#1F7),
// the message says so rather than blame the shared library alone. Only then:
// the object's symbol must be the one the relocation reached by name (under
// --wrap the slot names another symbol), and the shared library must come
// before the object in the link order.
static std::string noOwnAddress(ObjFile *file, const WasmRelocation &reloc,
                                const Symbol *sym) {
  std::string name = "`" + toString(*sym) + "`";
  if (!sym->isShared())
    return (sym->isDefined() ? "symbol " : "an undefined symbol ") + name;
  const WasmObjectFile *obj = file->getWasmObj();
  InputFile *lib = sym->getFile();
  if (reloc.Index < obj->getNumberOfSymbols() && lib &&
      lib->linkOrder < file->linkOrder) {
    llvm::object::DataRefImpl ref;
    ref.d.b = reloc.Index;
    const WasmSymbol &own = obj->getWasmSymbol(ref);
    if (own.isDefined() && own.Info.Name == sym->getName())
      return name + ", which this object defines, but which the link bound to "
                    "the definition of " +
             toString(lib) + ", linked ahead of it";
  }
  return "a symbol a shared library defines " + name;
}

static void addGOTEntry(Symbol *sym) {
  if (requiresGOTAccess(sym))
    out.importSec->addGOTEntry(sym);
  else
    out.globalSec->addInternalGOTEntry(sym);
}

void scanRelocations(InputChunk *chunk) {
  if (!chunk->live)
    return;
  ObjFile *file = chunk->file;
  ArrayRef<WasmSignature> types = file->getWasmObj()->types();
  bool checkCalls = symtab->isFireboxLinuxLink();
  for (const WasmRelocation &reloc : chunk->getRelocations()) {
    if (reloc.Type == R_WASM_TYPE_INDEX_LEB) {
      // Mark target type as live
      file->typeMap[reloc.Index] =
          out.typeSec->registerType(types[reloc.Index]);
      file->typeIsUsed[reloc.Index] = true;
      continue;
    }

    // Other relocation types all have a corresponding symbol
    Symbol *sym = file->getSymbols()[reloc.Index];
    if (checkCalls && reloc.Type == R_WASM_FUNCTION_INDEX_LEB)
      checkCallType(file, reloc, sym);

    switch (reloc.Type) {
    case R_WASM_TABLE_INDEX_I32:
    case R_WASM_TABLE_INDEX_I64:
    case R_WASM_TABLE_INDEX_SLEB:
    case R_WASM_TABLE_INDEX_SLEB64:
    case R_WASM_TABLE_INDEX_REL_SLEB:
    case R_WASM_TABLE_INDEX_REL_SLEB64:
      if (requiresGOTAccess(sym))
        break;
      out.elemSec->addEntry(cast<FunctionSymbol>(sym));
      break;
    case R_WASM_GLOBAL_INDEX_LEB:
    case R_WASM_GLOBAL_INDEX_I32:
      if (!isa<GlobalSymbol>(sym))
        addGOTEntry(sym);
      break;
    case R_WASM_MEMORY_ADDR_TLS_SLEB:
    case R_WASM_MEMORY_ADDR_TLS_SLEB64:
      // FIREBOX PATCH (firebox#J38): a shared library's symbol too, as for the
      // relative relocations below: an offset from __tls_base is this
      // module's TLS block, and a shared library's variable is not in it (the
      // value written was 0, another variable's offset). isDefined() is true
      // for a shared symbol.
      if (!sym->isDefined() || sym->isShared()) {
        error(toString(file) + ": relocation " + relocTypeToString(reloc.Type) +
              " cannot be used against " + noOwnAddress(file, reloc, sym));
      }
      // In single-threaded builds TLS is lowered away and TLS data can be
      // merged with normal data and allowing TLS relocation in non-TLS
      // segments.
      if (ctx.arg.sharedMemory) {
        if (!sym->isTLS()) {
          error(toString(file) + ": relocation " +
                relocTypeToString(reloc.Type) +
                " cannot be used against non-TLS symbol `" + toString(*sym) +
                "`");
        }
        if (auto *D = dyn_cast<DefinedData>(sym)) {
          if (!D->segment->outputSeg->isTLS()) {
            error(toString(file) + ": relocation " +
                  relocTypeToString(reloc.Type) + " cannot be used against `" +
                  toString(*sym) +
                  "` in non-TLS section: " + D->segment->outputSeg->name);
          }
        }
      }
      break;
    }

    if (ctx.isPic || sym->isShared() ||
        (sym->isUndefined() &&
         ctx.arg.unresolvedSymbols == UnresolvedPolicy::ImportDynamic)) {
      switch (reloc.Type) {
      case R_WASM_TABLE_INDEX_SLEB:
      case R_WASM_TABLE_INDEX_SLEB64:
      case R_WASM_MEMORY_ADDR_SLEB:
      case R_WASM_MEMORY_ADDR_LEB:
      case R_WASM_MEMORY_ADDR_SLEB64:
      case R_WASM_MEMORY_ADDR_LEB64:
        // Certain relocation types can't be used when building PIC output,
        // since they would require absolute symbol addresses at link time.
        error(toString(file) + ": relocation " + relocTypeToString(reloc.Type) +
              " cannot be used against symbol `" + toString(*sym) +
              "`; recompile with -fPIC");
        break;
      case R_WASM_TABLE_INDEX_I32:
      case R_WASM_TABLE_INDEX_I64:
      case R_WASM_MEMORY_ADDR_I32:
      case R_WASM_MEMORY_ADDR_I64:
        // These relocation types are only present in the data section and
        // will be converted into code by `generateRelocationCode`.  This
        // code requires the symbols to have GOT entries.
        if (requiresGOTAccess(sym))
          addGOTEntry(sym);
        break;
      }
    }

    // FIREBOX PATCH (firebox#J38): a shared library's symbol too. A
    // relative relocation is the module's own address of a symbol it
    // defines (a hidden declaration, which the compiler addresses relative to
    // __table_base or __memory_base); a symbol another module defines has
    // none, and the value written was another function's slot. ELF's linker
    // refuses a hidden reference that no object defines (undefined reference).
    if (!ctx.arg.relocatable && (sym->isUndefined() || sym->isShared())) {
      switch (reloc.Type) {
      case R_WASM_TABLE_INDEX_REL_SLEB:
      case R_WASM_TABLE_INDEX_REL_SLEB64:
      case R_WASM_MEMORY_ADDR_REL_SLEB:
      case R_WASM_MEMORY_ADDR_REL_SLEB64:
        // These relocation types are for symbols that exists relative to
        // `__memory_base` or `__table_base` and as such only make sense for
        // defined symbols.
        error(toString(file) + ": relocation " + relocTypeToString(reloc.Type) +
              " is not supported against " + noOwnAddress(file, reloc, sym));
        break;
      case R_WASM_MEMORY_ADDR_LOCREL_I32:
        // FIREBOX PATCH (firebox#J38): an offset from the place to the symbol,
        // both in this module's memory; a shared library's symbol is not
        // (calcNewValue wrote 0). An undefined one keeps upstream's handling.
        if (sym->isShared())
          error(toString(file) + ": relocation " +
                relocTypeToString(reloc.Type) + " is not supported against " +
                noOwnAddress(file, reloc, sym));
        break;
      }
    }

    if (!ctx.arg.relocatable && sym->isUndefined()) {
      if (!sym->isWeak()) {
        // Report undefined symbols
        reportUndefined(file, sym);
      }
    }
  }
}

} // namespace lld::wasm
