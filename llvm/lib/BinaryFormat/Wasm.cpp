//===-- llvm/BinaryFormat/Wasm.cpp -------------------------------*- C++-*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "llvm/BinaryFormat/Wasm.h"
#include "llvm/ADT/STLExtras.h"

llvm::StringRef llvm::wasm::toString(wasm::WasmSymbolType Type) {
  switch (Type) {
  case wasm::WASM_SYMBOL_TYPE_FUNCTION:
    return "WASM_SYMBOL_TYPE_FUNCTION";
  case wasm::WASM_SYMBOL_TYPE_GLOBAL:
    return "WASM_SYMBOL_TYPE_GLOBAL";
  case wasm::WASM_SYMBOL_TYPE_TABLE:
    return "WASM_SYMBOL_TYPE_TABLE";
  case wasm::WASM_SYMBOL_TYPE_DATA:
    return "WASM_SYMBOL_TYPE_DATA";
  case wasm::WASM_SYMBOL_TYPE_SECTION:
    return "WASM_SYMBOL_TYPE_SECTION";
  case wasm::WASM_SYMBOL_TYPE_TAG:
    return "WASM_SYMBOL_TYPE_TAG";
  }
  llvm_unreachable("unknown symbol type");
}

llvm::StringRef llvm::wasm::relocTypetoString(uint32_t Type) {
  switch (Type) {
#define WASM_RELOC(NAME, VALUE)                                                \
  case VALUE:                                                                  \
    return #NAME;
#include "llvm/BinaryFormat/WasmRelocs.def"
#undef WASM_RELOC
  default:
    llvm_unreachable("unknown reloc type");
  }
}

llvm::StringRef llvm::wasm::sectionTypeToString(uint32_t Type) {
#define ECase(X)                                                               \
  case wasm::WASM_SEC_##X:                                                     \
    return #X;
  switch (Type) {
    ECase(CUSTOM);
    ECase(TYPE);
    ECase(IMPORT);
    ECase(FUNCTION);
    ECase(TABLE);
    ECase(MEMORY);
    ECase(GLOBAL);
    ECase(EXPORT);
    ECase(START);
    ECase(ELEM);
    ECase(CODE);
    ECase(DATA);
    ECase(DATACOUNT);
    ECase(TAG);
  default:
    llvm_unreachable("unknown section type");
  }
#undef ECase
}

bool llvm::wasm::relocTypeHasAddend(uint32_t Type) {
  switch (Type) {
  case R_WASM_MEMORY_ADDR_LEB:
  case R_WASM_MEMORY_ADDR_LEB64:
  case R_WASM_MEMORY_ADDR_SLEB:
  case R_WASM_MEMORY_ADDR_SLEB64:
  case R_WASM_MEMORY_ADDR_REL_SLEB:
  case R_WASM_MEMORY_ADDR_REL_SLEB64:
  case R_WASM_MEMORY_ADDR_I32:
  case R_WASM_MEMORY_ADDR_I64:
  case R_WASM_MEMORY_ADDR_TLS_SLEB:
  case R_WASM_MEMORY_ADDR_TLS_SLEB64:
  case R_WASM_FUNCTION_OFFSET_I32:
  case R_WASM_FUNCTION_OFFSET_I64:
  case R_WASM_SECTION_OFFSET_I32:
  case R_WASM_MEMORY_ADDR_LOCREL_I32:
    return true;
  default:
    return false;
  }
}

// FIREBOX PATCH (firebox#RWZ): the exports a Firebox host calls on ONE
// instance, which are therefore no dynamic symbol: the loader never binds an
// import to one or returns one from dlsym, wasm-ld never lets a shared
// library's satisfy a reference (SharedFile::parse), and nm and objdump show
// a Firebox Linux module's as local (WasmObjectFile). Linux has no such
// symbols: ld.so runs a module's relocations, TLS setup and constructors from
// its dynamic section, and there is no Asyncify. Upstream wasm-ld already
// treats two of them, __wasm_call_ctors and __wasm_apply_data_relocs, as
// DSO-local in a shared library.
//
// The list is the host's: wasmer-types capability_names.rs
// FBX_HOST_ONLY_EXPORTS, in the firebox wasmer fork, which records why each
// name is in it (no linked module the tree ships imports one) and why its
// neighbours are not (__wasi_init_tp, __wasm_call_dtors and the __tls_*
// globals are imported across modules). The two are kept equal by hand.
//
// RETIRES when Binaryen and wasm-ld mark these exports as no symbol
// themselves (for example, hidden visibility in dylink.0's export info, which
// the loader already honours for dlsym), so that no consumer needs the names.
bool llvm::wasm::isFireboxHostOnlyExport(llvm::StringRef Name) {
  static constexpr llvm::StringLiteral HostOnly[] = {
      // Binaryen Asyncify's controls, and the firebox fork's no-unwind count.
      "asyncify_start_unwind", "asyncify_stop_unwind", "asyncify_start_rewind",
      "asyncify_stop_rewind", "asyncify_get_state", "__fbx_asyncify_nounwind",
      // The initializers wasm-ld synthesizes.
      "__wasm_init_memory", "__wasm_apply_data_relocs",
      "__wasm_apply_tls_relocs", "__wasm_call_ctors",
      "__wasm_apply_global_relocs", "__wasm_init_tls",
      // The rest of wasm-ld's bookkeeping, which a module linked with
      // --export-all (the libc providers) exports too.
      "__wasm_start", "__wasm_init_memory_flag", "__wasm_first_page_end"};
  return llvm::is_contained(HostOnly, Name);
}

bool llvm::wasm::isFireboxLinuxProvider(llvm::StringRef Soname) {
  return Soname == "libc.musl-wasm32.so.1" || Soname == "libc.musl-wasm64.so.1";
}
