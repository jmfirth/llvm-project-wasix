//===- SymbolTable.h --------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLD_WASM_SYMBOL_TABLE_H
#define LLD_WASM_SYMBOL_TABLE_H

#include "InputFiles.h"
#include "LTO.h"
#include "Symbols.h"
#include "lld/Common/LLVM.h"
#include "llvm/ADT/CachedHashString.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/BinaryFormat/WasmTraits.h"
#include <optional>

namespace lld::wasm {

class InputSegment;

// SymbolTable is a bucket of all known symbols, including defined,
// undefined, or lazy symbols (the last one is symbols in archive
// files whose archive members are not yet loaded).
//
// We put all symbols of all files to a SymbolTable, and the
// SymbolTable selects the "best" symbols if there are name
// conflicts. For example, obviously, a defined symbol is better than
// an undefined symbol. Or, if there's a conflict between a lazy and a
// undefined, it'll read an archive member to read a real definition
// to replace the lazy symbol. The logic is implemented in the
// add*() functions, which are called by input files as they are parsed.
// There is one add* function per symbol type.
class SymbolTable {
public:
  ArrayRef<Symbol *> symbols() const { return symVector; }

  void wrap(Symbol *sym, Symbol *real, Symbol *wrap);

  void addFile(InputFile *file, StringRef symName = {});

  // FIREBOX PATCH (firebox#B16 R review r2): returns LTO's output objects
  std::vector<ObjFile *> compileBitcodeFiles();

  Symbol *find(StringRef name);

  void replace(StringRef name, Symbol* sym);

  void trace(StringRef name);

  Symbol *addSharedFunction(StringRef name, uint32_t flags, InputFile *file,
                            const WasmSignature *sig);
  Symbol *addSharedData(StringRef name, uint32_t flags, InputFile *file);
  Symbol *addDefinedFunction(StringRef name, uint32_t flags, InputFile *file,
                             InputFunction *function);
  Symbol *addDefinedData(StringRef name, uint32_t flags, InputFile *file,
                         InputChunk *segment, uint64_t address, uint64_t size);
  Symbol *addDefinedGlobal(StringRef name, uint32_t flags, InputFile *file,
                           InputGlobal *g);
  Symbol *addDefinedTag(StringRef name, uint32_t flags, InputFile *file,
                        InputTag *t);
  Symbol *addDefinedTable(StringRef name, uint32_t flags, InputFile *file,
                          InputTable *t);

  Symbol *addUndefinedFunction(StringRef name,
                               std::optional<StringRef> importName,
                               std::optional<StringRef> importModule,
                               uint32_t flags, InputFile *file,
                               const WasmSignature *signature,
                               bool isCalledDirectly);
  Symbol *addUndefinedData(StringRef name, uint32_t flags, InputFile *file);
  Symbol *addUndefinedGlobal(StringRef name,
                             std::optional<StringRef> importName,
                             std::optional<StringRef> importModule,
                             uint32_t flags, InputFile *file,
                             const WasmGlobalType *type);
  Symbol *addUndefinedTable(StringRef name, std::optional<StringRef> importName,
                            std::optional<StringRef> importModule,
                            uint32_t flags, InputFile *file,
                            const WasmTableType *type);
  Symbol *addUndefinedTag(StringRef name, std::optional<StringRef> importName,
                          std::optional<StringRef> importModule, uint32_t flags,
                          InputFile *file, const WasmSignature *sig);

  TableSymbol *resolveIndirectFunctionTable(bool required);

  void addLazy(StringRef name, InputFile *f);

  // FIREBOX PATCH (firebox#7JX): an undefined symbol of an input shared
  // library, as ELF lld's SharedFile::parse adds one: a definition in this
  // link is exported for the library to bind to, and a non-weak reference
  // extracts the archive member that defines it, whichever of the two comes
  // first on the command line (a weak one extracts nothing, as a weak
  // undefined symbol does not).
  void addSharedReference(StringRef name, InputFile *file, bool weak);
  void exportSharedReferences();

  bool addComdat(StringRef name);

  DefinedData *addSyntheticDataSymbol(StringRef name, uint32_t flags);
  DefinedGlobal *addSyntheticGlobal(StringRef name, uint32_t flags,
                                    InputGlobal *global);
  DefinedFunction *addSyntheticFunction(StringRef name, uint32_t flags,
                                        InputFunction *function);
  DefinedData *addOptionalDataSymbol(StringRef name, uint64_t value = 0);
  DefinedGlobal *addOptionalGlobalSymbol(StringRef name, InputGlobal *global);
  DefinedTable *addSyntheticTable(StringRef name, uint32_t flags,
                                  InputTable *global);

  void handleSymbolVariants();

  // FIREBOX PATCH (firebox#8ZY): a call site whose declared signature differs
  // from its function's definition calls the definition through an adapter
  // (see SymbolTable::handleSymbolVariants). The Writer writes each adapter's
  // body once function indices are known.
  struct SignatureAdapter {
    DefinedFunction *adapter;
    FunctionSymbol *target;
    // FIREBOX PATCH (firebox#J38): for an adapter to a program's main that
    // takes envp the caller does not pass, the function whose result it
    // passes instead (see envpProvider).
    FunctionSymbol *envp = nullptr;
  };
  ArrayRef<SignatureAdapter> signatureAdapters() const { return adapters; }
  Symbol *getSignatureAdapterTarget(const Symbol *sym) const {
    return adapterTargets.lookup(sym);
  }
  Symbol *getSignatureAdapterEnvp(const Symbol *sym) const {
    return adapterEnvp.lookup(sym);
  }
  void handleWeakUndefines();
  DefinedFunction *createUndefinedStub(const WasmSignature &sig);

  // FIREBOX PATCH (firebox#J38): the program's main, under the start file's
  // name and Linux's (see the definitions). extractProgramMain and
  // reconcileProgramMain run before LTO, adaptProgramMain after it and before
  // handleSymbolVariants, and resolveProgramMain after that.
  bool isFireboxLinuxLink();
  bool isProgramMainLink();
  void extractProgramMain();
  void reconcileProgramMain();
  void redemoteProgramMain();
  void checkProgramMainThunk();
  void bindThunkCallToMain(); // FIREBOX PATCH (firebox#MFJ)
  void exportModuleMain();
  void adaptProgramMain();
  void wrapProgramMain(Symbol *wrapSym);
  void addWrappedName(StringRef name);
  void bindWrappedReferences(ArrayRef<StringRef> names);
  void extractEnvpProvider();
  void resolveProgramMain();
  bool bindsLocally(const Symbol *sym);
  void settleWrapSymbol(Symbol *wrap, Symbol *sym, Symbol *real);
  void separateAdapterAddresses();

private:
  std::pair<Symbol *, bool> insert(StringRef name, const InputFile *file);
  std::pair<Symbol *, bool> insertName(StringRef name);

  bool getFunctionVariant(Symbol* sym, const WasmSignature *sig,
                          const InputFile *file, Symbol **out);
  InputFunction *replaceWithUnreachable(Symbol *sym, const WasmSignature &sig,
                                        StringRef debugName);
  void replaceWithUndefined(Symbol *sym);
  void replaceWithAdapter(Symbol *sym, FunctionSymbol *target,
                          StringRef debugName, Symbol *address = nullptr);
  void replaceWithEntryAdapter(FunctionSymbol *sym, FunctionSymbol *target);
  Symbol *bindBySignature(FunctionSymbol *target, const WasmSignature &sig,
                          StringRef name, bool programMain);
  Symbol *bindReference(FunctionSymbol *target, const WasmSignature &sig,
                        StringRef name, bool calledDirectly, bool programMain);
  FunctionSymbol *ownDefinition(DefinedFunction *def);
  FunctionSymbol *localAlias(DefinedFunction *def);
  void bindRelocatableRealMain(ObjFile *file, Symbol *&slot,
                               const WasmSignature &sig);
  bool mainDefinedAsEntry();
  void dropDemotedVariants(StringRef name);
  FunctionSymbol *envpProvider(const WasmSignature &from,
                               const WasmSignature &to);
  void addAdapter(DefinedFunction *adapter, FunctionSymbol *target,
                  bool programMain);
  DefinedFunction *prevailingFunction(StringRef name);
  void demoteFunction(StringRef name);

  TableSymbol *createDefinedIndirectFunctionTable(StringRef name);
  TableSymbol *createUndefinedIndirectFunctionTable(StringRef name);

  // Maps symbol names to index into the symVector.  -1 means that symbols
  // is to not yet in the vector but it should have tracing enabled if it is
  // ever added.
  llvm::DenseMap<llvm::CachedHashStringRef, int> symMap;
  std::vector<Symbol *> symVector;

  // For certain symbols types, e.g. function symbols, we allow for multiple
  // variants of the same symbol with different signatures.
  llvm::DenseMap<llvm::CachedHashStringRef, std::vector<Symbol *>> symVariants;
  llvm::DenseMap<WasmSignature, DefinedFunction *> stubFunctions;

  // FIREBOX PATCH (firebox#J38): see InputFile::linkOrder and
  // reconcileProgramMain.
  uint32_t nextLinkOrder = 0;
  StringRef demotedMain; // FIREBOX PATCH (firebox#J38): reconcileProgramMain
  bool checkThunkAfterLTO = false; // FIREBOX PATCH (firebox#J38): the same

  // FIREBOX PATCH (firebox#8ZY): see SignatureAdapter.
  llvm::SmallVector<SignatureAdapter, 0> adapters;
  llvm::DenseMap<const Symbol *, FunctionSymbol *> adapterTargets;
  // FIREBOX PATCH (firebox#J38): see SignatureAdapter::envp and
  // bindBySignature.
  llvm::DenseMap<const Symbol *, FunctionSymbol *> adapterEnvp;
  struct BoundReference {
    FunctionSymbol *target;
    const WasmSignature *sig;
    Symbol *adapter;
  };
  llvm::SmallVector<BoundReference, 0> boundReferences;
  // FIREBOX PATCH (firebox#J38): see addWrappedName.
  llvm::DenseSet<llvm::CachedHashStringRef> wrappedReals;
  // FIREBOX PATCH (firebox#J38): see localAlias.
  llvm::DenseMap<const Symbol *, FunctionSymbol *> localAliases;
  // FIREBOX PATCH (firebox#8ZY, #J38): see separateAdapterAddresses. Each
  // call adapter, with the symbol whose address its name has.
  llvm::DenseMap<const Symbol *, Symbol *> adapterAddresses;

  // FIREBOX PATCH (firebox#7JX): see addSharedReference. Each name, with the
  // first shared library that references it non-weakly (for --why-extract),
  // or null while every reference is weak.
  llvm::MapVector<llvm::CachedHashStringRef, InputFile *> sharedReferences;

  // Comdat groups define "link once" sections. If two comdat groups have the
  // same name, only one of them is linked, and the other is ignored. This set
  // is used to uniquify them.
  llvm::DenseSet<llvm::CachedHashStringRef> comdatGroups;

  // For LTO.
  std::unique_ptr<BitcodeCompiler> lto;
};

extern SymbolTable *symtab;

} // namespace lld::wasm

#endif
