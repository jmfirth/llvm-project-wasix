//===-- WasmDump.cpp - wasm-specific dumper ---------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// This file implements the wasm-specific dumper for llvm-objdump.
///
//===----------------------------------------------------------------------===//

#include "WasmDump.h"

#include "llvm-objdump.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Object/Wasm.h"
#include "llvm/Support/Format.h"

using namespace llvm;
using namespace llvm::object;

namespace {
class WasmDumper : public objdump::Dumper {
  const WasmObjectFile &Obj;

public:
  WasmDumper(const WasmObjectFile &O) : Dumper(O), Obj(O) {}
  void printPrivateHeaders() override;

private:
  void printDynamicSection();
};
} // namespace

std::unique_ptr<objdump::Dumper>
objdump::createWasmDumper(const object::WasmObjectFile &Obj) {
  return std::make_unique<WasmDumper>(Obj);
}

void WasmDumper::printPrivateHeaders() {
  outs() << "Program Header:\n";
  outs() << "Version: 0x";
  outs().write_hex(Obj.getHeader().Version);
  outs() << "\n";
  printDynamicSection();
}

// A module that links dynamically records in dylink.0 what an ELF module
// records in .dynamic: the libraries it needs and where to search for them.
// They are printed as ELF's dynamic section is, in its vocabulary (NEEDED,
// RUNPATH), so that what reads that output reads these facts. Like DT_RUNPATH,
// the search paths form one entry, joined with ':'.
void WasmDumper::printDynamicSection() {
  if (!Obj.isSharedObject() || Obj.isRelocatableObject())
    return;
  const wasm::WasmDylinkInfo &Info = Obj.dylinkInfo();
  SmallVector<std::pair<StringRef, std::string>, 8> Entries;
  for (StringRef Needed : Info.Needed)
    Entries.push_back({"NEEDED", Needed.str()});
  // FIREBOX PATCH (firebox#1EE): ELF's DT_SONAME (see
  // WasmObjectFile::fireboxSoname).
  if (!Obj.fireboxSoname().empty())
    Entries.push_back({"SONAME", Obj.fireboxSoname().str()});
  if (!Info.RuntimePath.empty())
    Entries.push_back({"RUNPATH", join(Info.RuntimePath, ":")});

  size_t MaxLen = 0;
  for (const auto &E : Entries)
    MaxLen = std::max(MaxLen, E.first.size());
  std::string TagFmt = "  %-" + std::to_string(MaxLen) + "s ";
  outs() << "\nDynamic Section:\n";
  for (const auto &E : Entries)
    outs() << format(TagFmt.c_str(), E.first.str().c_str()) << E.second
           << "\n";
}

Error objdump::getWasmRelocationValueString(const WasmObjectFile *Obj,
                                            const RelocationRef &RelRef,
                                            SmallVectorImpl<char> &Result) {
  const wasm::WasmRelocation &Rel = Obj->getWasmRelocation(RelRef);
  symbol_iterator SI = RelRef.getSymbol();
  std::string FmtBuf;
  raw_string_ostream Fmt(FmtBuf);
  if (SI == Obj->symbol_end()) {
    // Not all wasm relocations have symbols associated with them.
    // In particular R_WASM_TYPE_INDEX_LEB.
    Fmt << Rel.Index;
  } else {
    Expected<StringRef> SymNameOrErr = SI->getName();
    if (!SymNameOrErr)
      return SymNameOrErr.takeError();
    StringRef SymName = *SymNameOrErr;
    Result.append(SymName.begin(), SymName.end());
  }
  Fmt << (Rel.Addend < 0 ? "" : "+") << Rel.Addend;
  Fmt.flush();
  Result.append(FmtBuf.begin(), FmtBuf.end());
  return Error::success();
}
