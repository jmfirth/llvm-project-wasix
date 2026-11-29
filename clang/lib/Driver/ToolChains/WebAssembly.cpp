//===--- WebAssembly.cpp - WebAssembly ToolChain Implementation -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "WebAssembly.h"
#include "Gnu.h"
#include "clang/Config/config.h"
#include "clang/Driver/CommonArgs.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Options/Options.h"
#include "llvm/Config/llvm-config.h" // for LLVM_VERSION_STRING
#include "llvm/ADT/StringExtras.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SHA256.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/VirtualFileSystem.h"

using namespace clang::driver;
using namespace clang::driver::tools;
using namespace clang::driver::toolchains;
using namespace clang;
using namespace llvm::opt;

/// Following the conventions in https://wiki.debian.org/Multiarch/Tuples,
/// we remove the vendor field to form the multiarch triple.
std::string WebAssembly::getMultiarchTriple(const Driver &D,
                                            const llvm::Triple &TargetTriple,
                                            StringRef SysRoot) const {
    return (TargetTriple.getArchName() + "-" +
            TargetTriple.getOSAndEnvironmentName()).str();
}

std::string wasm::Linker::getLinkerPath(const ArgList &Args) const {
  const ToolChain &ToolChain = getToolChain();
  if (const Arg* A = Args.getLastArg(options::OPT_fuse_ld_EQ)) {
    StringRef UseLinker = A->getValue();
    if (!UseLinker.empty()) {
      if (llvm::sys::path::is_absolute(UseLinker) &&
          llvm::sys::fs::can_execute(UseLinker))
        return std::string(UseLinker);

      // Interpret 'lld' as explicitly requesting `wasm-ld`, so look for that
      // linker. Note that for `wasm32-wasip2` this overrides the default linker
      // of `wasm-component-ld`.
      if (UseLinker == "lld") {
        return ToolChain.GetProgramPath("wasm-ld");
      }

      // Allow 'ld' as an alias for the default linker
      if (UseLinker != "ld")
        ToolChain.getDriver().Diag(diag::err_drv_invalid_linker_name)
            << A->getAsString(Args);
    }
  }

  return ToolChain.GetProgramPath(ToolChain.getDefaultLinker());
}

static bool TargetBuildsComponents(const llvm::Triple &TargetTriple) {
  // WASIp2 and above are all based on components, so test for WASI but exclude
  // the original `wasi` target in addition to the `wasip1` name.
  return TargetTriple.isOSWASI() && TargetTriple.getOSName() != "wasip1" &&
         TargetTriple.getOSName() != "wasi" && TargetTriple.getOSName() != "wasix";
}

static bool WantsPthread(const llvm::Triple &Triple, const ArgList &Args) {
  bool WantsPthread =
      Args.hasFlag(options::OPT_pthread, options::OPT_no_pthread, false);

  // If the WASI environment is "threads" then enable pthreads support
  // without requiring -pthread, in order to prevent user error
  if (Triple.isOSWASI() && Triple.getEnvironmentName() == "threads")
    WantsPthread = true;

  // Firebox Linux is always threaded, as Linux is: musl has no single-threaded
  // build, and every module shares the one threaded libc provider's memory.
  if (Triple.isFireboxLinux())
    WantsPthread = true;

  return WantsPthread;
}

// Firebox Linux (firebox#B16): libc is a shared provider recorded under its
// qualified soname, the ld-musl-<arch>.so.1 analogue. The linux multiarch
// directory holds no libc.so and no libc.a, so a bare `-lc` that reaches
// wasm-ld fails "unable to find library -lc" instead of silently binding the
// legacy libc. The driver therefore names libc itself: it rewrites a user `-lc`
// and appends the provider to every link that takes the default libraries.
static const char *fireboxLinuxProvider(const llvm::Triple &Triple) {
  return Triple.isArch64Bit() ? "libc.musl-wasm64.so.1"
                              : "libc.musl-wasm32.so.1";
}

// The static-only directory, the only home of the linux libc.a. Only -static
// links search it, ahead of the multiarch directory, so a static start file
// there wins over the dynamic one of the same name.
static std::string fireboxLinuxStaticLibDir(StringRef SysRoot,
                                            StringRef MultiarchTriple) {
  return (SysRoot + "/lib/" + MultiarchTriple + "/static").str();
}

static bool isFireboxLinuxStatic(const ArgList &Args) {
  return Args.hasArg(options::OPT_static) &&
         !Args.hasArg(options::OPT_shared);
}

// Does this linker argument (at index I) name libc as Spec does? Spec is a
// path, or `-l:<name>` when the driver found no file to name. Every spelling
// wasm-ld would resolve to the same file counts, so that libc is recorded in
// NEEDED once (wasm-ld records a provider passed twice twice).
static bool namesFireboxLinuxLibc(const ArgStringList &CmdArgs, size_t I,
                                  StringRef LibcName) {
  StringRef A = CmdArgs[I];
  StringRef Prev = I ? StringRef(CmdArgs[I - 1]) : StringRef();
  if (A == ("-l:" + LibcName).str() || A == ("--library=:" + LibcName).str())
    return true;
  if (A == (":" + LibcName).str() && (Prev == "-l" || Prev == "--library"))
    return true;
  return !A.starts_with("-") && llvm::sys::path::filename(A) == LibcName;
}

static bool hasFireboxLinuxLibc(const ArgStringList &CmdArgs,
                                StringRef LibcName) {
  for (size_t I = 0; I < CmdArgs.size(); ++I)
    if (namesFireboxLinuxLibc(CmdArgs, I, LibcName))
      return true;
  return false;
}

// Rewrites every `-lc` that reached the linker line, from the command line or
// through -Wl/-Xlinker, to LibcSpec. A `-lc` after libc is already named is
// dropped rather than rewritten, so libc is named once.
static void rewriteFireboxLinuxLibc(ArgStringList &CmdArgs, const char *LibcSpec,
                                    StringRef LibcName) {
  bool Named = false;
  for (size_t I = 0; I < CmdArgs.size();) {
    StringRef A = CmdArgs[I];
    size_t Width = 0;
    if (A == "-lc" || A == "--library=c")
      Width = 1;
    else if ((A == "-l" || A == "--library") && I + 1 < CmdArgs.size() &&
             StringRef(CmdArgs[I + 1]) == "c")
      Width = 2;
    if (!Width) {
      Named |= namesFireboxLinuxLibc(CmdArgs, I, LibcName);
      ++I;
      continue;
    }
    CmdArgs.erase(CmdArgs.begin() + I, CmdArgs.begin() + I + Width);
    if (!Named) {
      CmdArgs.insert(CmdArgs.begin() + I, LibcSpec);
      Named = true;
      ++I;
    }
  }
}


// Firebox link records (firebox#B16 R). A recipe build sets
// FIREBOX_LINK_RECORD_DIR and FIREBOX_LINK_RECORD_PACKAGE; with them unset
// (every user's build) the driver adds nothing to a link. With them set,
// wasm-ld's hidden --firebox-link-record writes what the link loaded and how
// it resolved each name, and this job, run after the link and after wasm-opt,
// files it as a `firebox-link-record 2` record under
// <dir>/<sha256 of the final module>/, the bytes the package ships unless a
// later recipe step rewrites them (scripts/libc-abi-manifest.py
// `read_link_record` has the grammar). The flags a user may pass themselves
// (--trace, --why-extract, -Map) are left alone, and none is added. A
// relocatable (`-r`) link is recorded too, keyed by the object it writes: a
// later link that loads that object is judged on what it copied (review r2).
//
// On a Firebox Linux link the job also refuses an archive member taken from a
// legacy-family directory (firebox#B16 P1-4): a linux module must not hold a
// legacy object. The test is exact equality of the member's directory with
// one of /lib, /usr/lib and /usr/local/lib (bare and under the sysroot) or a
// legacy multiarch subdirectory of one, so .../wasm32-linux-muslfirebox is
// not refused for lying under /usr/local/lib.
static const char *const FireboxLinkRecordDirEnv = "FIREBOX_LINK_RECORD_DIR";
static const char *const FireboxLinkRecordPackageEnv =
    "FIREBOX_LINK_RECORD_PACKAGE";

static std::string fireboxCanonicalDir(StringRef Dir) {
  llvm::SmallString<256> Abs(Dir);
  llvm::sys::fs::make_absolute(Abs);
  llvm::sys::path::remove_dots(Abs, /*remove_dot_dot=*/true);
  llvm::SmallString<256> Real;
  if (!llvm::sys::fs::real_path(Abs, Real))
    return std::string(Real);
  return std::string(Abs);
}

static bool isFireboxLegacyLibDir(StringRef Dir, StringRef SysRoot) {
  std::string Canon = fireboxCanonicalDir(Dir);
  StringRef Parent = llvm::sys::path::parent_path(Canon);
  StringRef Leaf = llvm::sys::path::filename(Canon);
  // a multiarch directory's LTO subdirectory (<dir>/llvm-lto/<version>, which
  // the driver searches under LTO) belongs to that directory's family
  if (llvm::sys::path::filename(Parent) == "llvm-lto")
    return isFireboxLegacyLibDir(llvm::sys::path::parent_path(Parent), SysRoot);
  // a legacy multiarch leaf: any wasm triple but the Firebox Linux ones
  bool LegacyLeaf = (Leaf.starts_with("wasm32-") || Leaf.starts_with("wasm64-")) &&
                    !Leaf.ends_with("-linux-muslfirebox");
  for (const char *Base : {"/lib", "/usr/lib", "/usr/local/lib"}) {
    for (const std::string &Legacy :
         {fireboxCanonicalDir(Base),
          fireboxCanonicalDir((SysRoot.empty() ? "/" : SysRoot).str() + Base)})
      if (Canon == Legacy || (LegacyLeaf && Parent == Legacy))
        return true;
  }
  return false;
}

namespace {
class FireboxLinkRecordCommand : public Command {
  std::string Body, Module, Dir, Package, SysRoot;
  bool Linux;

public:
  FireboxLinkRecordCommand(const Action &Source, const Tool &Creator,
                           const llvm::opt::ArgStringList &Arguments,
                           ArrayRef<InputInfo> Inputs, const InputInfo &Output,
                           StringRef Body, StringRef Dir, StringRef Package,
                           StringRef SysRoot, bool Linux)
      : Command(Source, Creator, ResponseFileSupport::None(),
                "firebox-link-record", Arguments, Inputs, Output),
        Body(Body), Module(Output.getFilename()), Dir(Dir), Package(Package),
        SysRoot(SysRoot), Linux(Linux) {}

  int Execute(ArrayRef<std::optional<StringRef>>, std::string *ErrMsg,
              bool *ExecutionFailed) const override {
    if (ExecutionFailed)
      *ExecutionFailed = false;
    auto Fail = [&](const Twine &Why) {
      llvm::errs() << "error: firebox link record: " << Why << "\n";
      llvm::sys::fs::remove(Module);
      return 1;
    };
    auto BodyBuf = llvm::MemoryBuffer::getFile(Body);
    if (!BodyBuf)
      return Fail("wasm-ld wrote no record body " + Body);
    auto ModuleBuf = llvm::MemoryBuffer::getFile(Module, /*IsText=*/false,
                                                 /*RequiresNullTerminator=*/false);
    if (!ModuleBuf)
      return Fail("cannot read the linked module " + Module);
    StringRef BodyText = (*BodyBuf)->getBuffer();

    llvm::SmallVector<StringRef, 64> Lines, Archives;
    BodyText.split(Lines, '\n', -1, /*KeepEmpty=*/false);
    for (StringRef L : Lines)
      if ((L.consume_front("archive ") || L.consume_front("whole-archive ")) &&
          L.size() > 65)
        Archives.push_back(L.drop_front(65));
    for (StringRef L : Lines) {
      if (!L.consume_front("input "))
        continue;
      if (!Linux || L.size() < 65)
        continue;
      StringRef Name = L.drop_front(65);
      for (StringRef A : Archives) {
        if (Name.size() > A.size() + 2 && Name.starts_with(A) &&
            Name[A.size()] == '(' && Name.ends_with(")") &&
            isFireboxLegacyLibDir(llvm::sys::path::parent_path(A), SysRoot))
          return Fail("refusing a Firebox Linux link of " + Name +
                      ", an archive member from the legacy-family directory " +
                      llvm::sys::path::parent_path(A) + " (firebox#B16)");
      }
    }

    std::string Sha = llvm::toHex(
        llvm::SHA256::hash(llvm::arrayRefFromStringRef((*ModuleBuf)->getBuffer())),
        /*LowerCase=*/true);
    std::string Head = "firebox-link-record 2\noutput " + Sha + "\npackage " +
                       Package + "\n";
    std::string Record = Head + BodyText.str();
    std::string End = llvm::toHex(
        llvm::SHA256::hash(llvm::arrayRefFromStringRef(Record)), true);
    Record += "end " + std::to_string(Lines.size()) + " " + End + "\n";
    std::string Name =
        llvm::toHex(llvm::SHA256::hash(llvm::arrayRefFromStringRef(Record)),
                    true) + ".rec";

    // Written beside the buckets and renamed in, so a reader never sees a
    // partial record (a stray file in a bucket voids every record in it).
    llvm::SmallString<256> Pending(Dir), Bucket(Dir), Tmp;
    llvm::sys::path::append(Pending, ".pending");
    llvm::sys::path::append(Bucket, Sha);
    if (auto EC = llvm::sys::fs::create_directories(Pending))
      return Fail("cannot create " + Pending + ": " + EC.message());
    if (auto EC = llvm::sys::fs::create_directories(Bucket))
      return Fail("cannot create " + Bucket + ": " + EC.message());
    llvm::SmallString<256> Model(Pending);
    llvm::sys::path::append(Model, "%%%%%%%%%%%%%%%%.rec");
    int FD;
    if (auto EC = llvm::sys::fs::createUniqueFile(Model, FD, Tmp))
      return Fail("cannot create a file in " + Pending + ": " + EC.message());
    {
      llvm::raw_fd_ostream OS(FD, /*shouldClose=*/true);
      OS << Record;
      OS.close();
      if (OS.has_error())
        return Fail("cannot write " + Tmp);
    }
    llvm::SmallString<256> Final(Bucket);
    llvm::sys::path::append(Final, Name);
    if (auto EC = llvm::sys::fs::rename(Tmp, Final)) {
      llvm::sys::fs::remove(Tmp);
      return Fail("cannot file " + Final + ": " + EC.message());
    }
    (void)ErrMsg;
    return 0;
  }
};
} // namespace

void wasm::Linker::ConstructJob(Compilation &C, const JobAction &JA,
                                const InputInfo &Output,
                                const InputInfoList &Inputs,
                                const ArgList &Args,
                                const char *LinkingOutput) const {

  const ToolChain &ToolChain = getToolChain();
  const char *Linker = Args.MakeArgString(getLinkerPath(Args));
  ArgStringList CmdArgs;

  CmdArgs.push_back("-m");
  if (ToolChain.getTriple().isArch64Bit())
    CmdArgs.push_back("wasm64");
  else
    CmdArgs.push_back("wasm32");

  if (Args.hasArg(options::OPT_s))
    CmdArgs.push_back("--strip-all");

  // Firebox Linux links the way a Linux driver does: PIE by default, -shared
  // and -static on request, and libc named through its provider.
  const bool IsFireboxLinux = ToolChain.getTriple().isFireboxLinux();
  const bool IsShared = Args.hasArg(options::OPT_shared);
  const bool IsRelocatable = Args.hasArg(options::OPT_r);
  const bool IsStatic = IsFireboxLinux && isFireboxLinuxStatic(Args);
  const bool IsPIE = IsFireboxLinux && !IsShared && !IsStatic &&
                     !IsRelocatable &&
                     Args.hasFlag(options::OPT_pie, options::OPT_no_pie,
                                  ToolChain.isPIEDefault(Args));
  if (IsFireboxLinux) {
    if (IsPIE)
      CmdArgs.push_back("-pie");
    // Dynamic linking is the platform's model here, so the "not yet stable"
    // warnings wasm-ld gives without this flag are noise on every link.
    if (IsPIE || IsShared)
      CmdArgs.push_back("--experimental-pic");
    if (IsStatic)
      CmdArgs.push_back("-static");
    // Table slots 0-2 are SIG_DFL, SIG_IGN and SIG_HOLD (firebox#B16 F), so no
    // function may sit there. The loader places a PIE's or a DSO's table at
    // base 3; a non-PIE main fixes its own, and wasm-ld refuses the flag on
    // -pie and -shared.
    if (!IsPIE && !IsShared && !IsRelocatable)
      CmdArgs.push_back("--table-base=3");
    if (Args.hasArg(options::OPT_rdynamic) && !IsShared)
      CmdArgs.push_back("--export-dynamic");
  }

  // On `wasip2` the default linker is `wasm-component-ld` which wraps the
  // execution of `wasm-ld`. Find `wasm-ld` and pass it as an argument of where
  // to find it to avoid it needing to hunt and rediscover or search `PATH` for
  // where it is.
  if (llvm::sys::path::stem(Linker).ends_with_insensitive(
          "wasm-component-ld")) {
    CmdArgs.push_back("--wasm-ld-path");
    CmdArgs.push_back(Args.MakeArgString(ToolChain.GetProgramPath("wasm-ld")));
  }

  Args.addAllArgs(CmdArgs, {options::OPT_L, options::OPT_u});

  ToolChain.AddFilePathLibArgs(Args, CmdArgs);

  bool IsCommand = true;
  const char *Crt1 = nullptr;
  const char *Entry = nullptr;

  // When -shared is specified, use the reactor exec model unless
  // specified otherwise.
  if (Args.hasArg(options::OPT_shared))
    IsCommand = false;

  if (const Arg *A = Args.getLastArg(options::OPT_mexec_model_EQ)) {
    StringRef CM = A->getValue();
    if (CM == "command") {
      IsCommand = true;
    } else if (CM == "reactor") {
      IsCommand = false;
    } else {
      ToolChain.getDriver().Diag(diag::err_drv_invalid_argument_to_option)
          << CM << A->getOption().getName();
    }
  }

  if (IsFireboxLinux && !Args.hasArg(options::OPT_mexec_model_EQ)) {
    // musl's start files: crt1.o for a non-PIE main (dynamic or -static,
    // where the static-only directory is searched first), Scrt1.o for a PIE,
    // and none for a shared object, whose constructors the loader runs.
    Crt1 = IsShared ? nullptr : IsPIE ? "Scrt1.o" : "crt1.o";
  } else if (IsCommand) {
    // If crt1-command.o exists, it supports new-style commands, so use it.
    // Otherwise, use the old crt1.o. This is a temporary transition measure.
    // Once WASI libc no longer needs to support LLVM versions which lack
    // support for new-style command, it can make crt1.o the same as
    // crt1-command.o. And once LLVM no longer needs to support WASI libc
    // versions before that, it can switch to using crt1-command.o.
    Crt1 = "crt1.o";
    if (ToolChain.GetFilePath("crt1-command.o") != "crt1-command.o")
      Crt1 = "crt1-command.o";
  } else {
    Crt1 = "crt1-reactor.o";
    Entry = "_initialize";
  }

  if (Crt1 && !Args.hasArg(options::OPT_nostdlib, options::OPT_nostartfiles))
    CmdArgs.push_back(Args.MakeArgString(ToolChain.GetFilePath(Crt1)));
  if (Entry) {
    CmdArgs.push_back(Args.MakeArgString("--entry"));
    CmdArgs.push_back(Args.MakeArgString(Entry));
  }

  if (Args.hasArg(options::OPT_shared))
    CmdArgs.push_back(Args.MakeArgString("-shared"));

  AddLinkerInputs(ToolChain, Inputs, Args, CmdArgs, JA);

  // What names libc on a Firebox Linux line: the static-only libc.a under
  // -static, else the provider. The provider is named by its path when the
  // driver finds it, so the soname it records is the file's own; otherwise
  // `-l:<soname>` lets wasm-ld search the -L directories for the same name.
  const char *LibcSpec = nullptr;
  StringRef LibcName;
  if (IsFireboxLinux) {
    if (IsStatic) {
      LibcName = "libc.a";
      const Driver &D = ToolChain.getDriver();
      LibcSpec = Args.MakeArgString(
          fireboxLinuxStaticLibDir(
              D.SysRoot,
              ToolChain.getMultiarchTriple(D, ToolChain.getTriple(),
                                           D.SysRoot)) +
          "/libc.a");
    } else {
      LibcName = fireboxLinuxProvider(ToolChain.getTriple());
      std::string Path = ToolChain.GetFilePath(LibcName.data());
      LibcSpec = Path == LibcName ? Args.MakeArgString(Twine("-l:") + LibcName)
                                  : Args.MakeArgString(Path);
    }
    rewriteFireboxLinuxLibc(CmdArgs, LibcSpec, LibcName);
  }

  if (WantsPthread(ToolChain.getTriple(), Args))
    CmdArgs.push_back("--shared-memory");

  if (!Args.hasArg(options::OPT_nostdlib, options::OPT_nodefaultlibs)) {
    if (ToolChain.ShouldLinkCXXStdlib(Args))
      ToolChain.AddCXXStdlibLibArgs(Args, CmdArgs);

    // Firebox Linux threads are in libc, so like a Linux driver it passes
    // -lpthread only for an explicit -pthread, not for its threaded default.
    if (IsFireboxLinux ? Args.hasArg(options::OPT_pthread)
                       : WantsPthread(ToolChain.getTriple(), Args))
      CmdArgs.push_back("-lpthread");

    if (!IsFireboxLinux)
      CmdArgs.push_back("-lc");
    else if (!hasFireboxLinuxLibc(CmdArgs, LibcName))
      CmdArgs.push_back(LibcSpec);
    AddRunTimeLibs(ToolChain, ToolChain.getDriver(), CmdArgs, Args);
  }

  ToolChain.addProfileRTLibs(Args, CmdArgs);

  CmdArgs.push_back("-o");
  CmdArgs.push_back(Output.getFilename());

  // Don't use wasm-opt by default on `wasip2` as it doesn't have support for
  // components at this time. Retain the historical default otherwise, though,
  // of running `wasm-opt` by default.
  bool WasmOptDefault = !TargetBuildsComponents(ToolChain.getTriple());
  bool RunWasmOpt = Args.hasFlag(options::OPT_wasm_opt,
                                 options::OPT_no_wasm_opt, WasmOptDefault);

  // If wasm-opt is enabled and optimizations are happening look for the
  // `wasm-opt` program. If it's not found auto-disable it.
  std::string WasmOptPath;
  if (RunWasmOpt && Args.getLastArg(options::OPT_O_Group)) {
    WasmOptPath = ToolChain.GetProgramPath("wasm-opt");
    if (WasmOptPath == "wasm-opt") {
      WasmOptPath = {};
    }
  }

  if (!WasmOptPath.empty()) {
    CmdArgs.push_back("--keep-section=target_features");
  }

  // firebox#B16 R: a recipe build's link record (see FireboxLinkRecordCommand).
  // Only wasm-ld has the flag. A relocatable link ships no module but may copy
  // libc members into a package object, so it is recorded as well.
  std::optional<std::string> RecordDir =
      llvm::sys::Process::GetEnv(FireboxLinkRecordDirEnv);
  const char *RecordBody = nullptr;
  std::string RecordPackage;
  if (RecordDir && !RecordDir->empty() &&
      llvm::sys::path::stem(Linker).ends_with_insensitive("wasm-ld")) {
    const Driver &D = ToolChain.getDriver();
    RecordPackage =
        llvm::sys::Process::GetEnv(FireboxLinkRecordPackageEnv).value_or("");
    if (RecordPackage.empty() ||
        RecordPackage.find_first_of(" \t\n") != std::string::npos)
      D.Diag(D.getDiags().getCustomDiagID(
          DiagnosticsEngine::Error,
          "%0 is set, so %1 must name the recipe's package (one word)"))
          << FireboxLinkRecordDirEnv << FireboxLinkRecordPackageEnv;
    RecordBody = C.addTempFile(
        Args.MakeArgString(D.GetTemporaryPath("link-record", "body")));
    CmdArgs.push_back(
        Args.MakeArgString(Twine("--firebox-link-record=") + RecordBody));
  }

  C.addCommand(std::make_unique<Command>(JA, *this,
                                         ResponseFileSupport::AtFileCurCP(),
                                         Linker, CmdArgs, Inputs, Output));

  if (Arg *A = Args.getLastArg(options::OPT_O_Group)) {
    if (!WasmOptPath.empty()) {
      StringRef OOpt = "s";
      if (A->getOption().matches(options::OPT_O4) ||
          A->getOption().matches(options::OPT_Ofast))
        OOpt = "4";
      else if (A->getOption().matches(options::OPT_O0))
        OOpt = "0";
      else if (A->getOption().matches(options::OPT_O))
        OOpt = A->getValue();

      if (OOpt != "0") {
        const char *WasmOpt = Args.MakeArgString(WasmOptPath);
        ArgStringList OptArgs;
        OptArgs.push_back(Output.getFilename());
        OptArgs.push_back(Args.MakeArgString(llvm::Twine("-O") + OOpt));
        OptArgs.push_back("-o");
        OptArgs.push_back(Output.getFilename());
        C.addCommand(std::make_unique<Command>(
            JA, *this, ResponseFileSupport::AtFileCurCP(), WasmOpt, OptArgs,
            Inputs, Output));
      }
    }
  }

  if (RecordBody) {
    const Driver &D = ToolChain.getDriver();
    ArgStringList RecordArgs = {RecordBody, Output.getFilename()};
    C.addCommand(std::make_unique<FireboxLinkRecordCommand>(
        JA, *this, RecordArgs, Inputs, Output, RecordBody, *RecordDir,
        RecordPackage, D.SysRoot, IsFireboxLinux));
  }
}

/// Given a base library directory, append path components to form the
/// LTO directory.
static std::string AppendLTOLibDir(const std::string &Dir) {
    // The version allows the path to be keyed to the specific version of
    // LLVM in used, as the bitcode format is not stable.
    return Dir + "/llvm-lto/" LLVM_VERSION_STRING;
}

WebAssembly::WebAssembly(const Driver &D, const llvm::Triple &Triple,
                         const llvm::opt::ArgList &Args)
    : ToolChain(D, Triple, Args) {

  assert(Triple.isArch32Bit() != Triple.isArch64Bit());

  getProgramPaths().push_back(getDriver().Dir);

  auto SysRoot = getDriver().SysRoot;
  if (getTriple().getOS() == llvm::Triple::UnknownOS) {
    // Theoretically an "unknown" OS should mean no standard libraries, however
    // it could also mean that a custom set of libraries is in use, so just add
    // /lib to the search path. Disable multiarch in this case, to discourage
    // paths containing "unknown" from acquiring meanings.
    getFilePaths().push_back(SysRoot + "/lib");
  } else {
    const std::string MultiarchTriple =
        getMultiarchTriple(getDriver(), Triple, SysRoot);
    if (D.isUsingLTO()) {
      // For LTO, enable use of lto-enabled sysroot libraries too, if available.
      // Note that the directory is keyed to the LLVM revision, as LLVM's
      // bitcode format is not stable.
      auto Dir = AppendLTOLibDir(SysRoot + "/lib/" + MultiarchTriple);
      getFilePaths().push_back(Dir);
    }
    if (Triple.isFireboxLinux() && isFireboxLinuxStatic(Args))
      getFilePaths().push_back(
          fireboxLinuxStaticLibDir(SysRoot, MultiarchTriple));
    getFilePaths().push_back(SysRoot + "/lib/" + MultiarchTriple);
  }

  if (getTriple().getOS() == llvm::Triple::WASI) {
    D.Diag(diag::warn_drv_deprecated_custom)
        << "--target=wasm32-wasi"
        << "use --target=wasm32-wasip1 instead";
  }
}

const char *WebAssembly::getDefaultLinker() const {
  if (TargetBuildsComponents(getTriple()))
    return "wasm-component-ld";
  return "wasm-ld";
}

bool WebAssembly::IsMathErrnoDefault() const { return false; }

bool WebAssembly::IsObjCNonFragileABIDefault() const { return true; }

bool WebAssembly::UseObjCMixedDispatch() const { return true; }

bool WebAssembly::isPICDefault() const { return false; }

bool WebAssembly::isPIEDefault(const llvm::opt::ArgList &Args) const {
  // Firebox Linux mains are PIEs by default, as on Linux distributions.
  return getTriple().isFireboxLinux();
}

bool WebAssembly::isPICDefaultForced() const { return false; }

bool WebAssembly::hasBlocksRuntime() const { return false; }

// TODO: Support profiling.
bool WebAssembly::SupportsProfiling() const { return false; }

bool WebAssembly::HasNativeLLVMSupport() const { return true; }

void WebAssembly::addClangTargetOptions(const ArgList &DriverArgs,
                                        ArgStringList &CC1Args,
                                        Action::OffloadKind) const {
  if (!DriverArgs.hasFlag(options::OPT_fuse_init_array,
                          options::OPT_fno_use_init_array, true))
    CC1Args.push_back("-fno-use-init-array");

  // '-pthread' implies atomics, bulk-memory, mutable-globals, and sign-ext
  if (WantsPthread(getTriple(), DriverArgs)) {
    if (DriverArgs.hasFlag(options::OPT_mno_atomics, options::OPT_matomics,
                           false))
      getDriver().Diag(diag::err_drv_argument_not_allowed_with)
          << "-pthread"
          << "-mno-atomics";
    if (DriverArgs.hasFlag(options::OPT_mno_bulk_memory,
                           options::OPT_mbulk_memory, false))
      getDriver().Diag(diag::err_drv_argument_not_allowed_with)
          << "-pthread"
          << "-mno-bulk-memory";
    if (DriverArgs.hasFlag(options::OPT_mno_mutable_globals,
                           options::OPT_mmutable_globals, false))
      getDriver().Diag(diag::err_drv_argument_not_allowed_with)
          << "-pthread"
          << "-mno-mutable-globals";
    if (DriverArgs.hasFlag(options::OPT_mno_sign_ext, options::OPT_msign_ext,
                           false))
      getDriver().Diag(diag::err_drv_argument_not_allowed_with)
          << "-pthread"
          << "-mno-sign-ext";
    CC1Args.push_back("-target-feature");
    CC1Args.push_back("+atomics");
    CC1Args.push_back("-target-feature");
    CC1Args.push_back("+bulk-memory");
    CC1Args.push_back("-target-feature");
    CC1Args.push_back("+mutable-globals");
    CC1Args.push_back("-target-feature");
    CC1Args.push_back("+sign-ext");
  }

  if (!DriverArgs.hasFlag(options::OPT_mmutable_globals,
                          options::OPT_mno_mutable_globals, false)) {
    // -fPIC implies +mutable-globals because the PIC ABI used by the linker
    // depends on importing and exporting mutable globals.
    llvm::Reloc::Model RelocationModel;
    unsigned PICLevel;
    bool IsPIE;
    std::tie(RelocationModel, PICLevel, IsPIE) =
        ParsePICArgs(*this, DriverArgs);
    if (RelocationModel == llvm::Reloc::PIC_) {
      if (DriverArgs.hasFlag(options::OPT_mno_mutable_globals,
                             options::OPT_mmutable_globals, false)) {
        getDriver().Diag(diag::err_drv_argument_not_allowed_with)
            << "-fPIC"
            << "-mno-mutable-globals";
      }
      CC1Args.push_back("-target-feature");
      CC1Args.push_back("+mutable-globals");
    }
  }

  bool HasBannedIncompatibleOptionsForWasmEHSjLj = false;
  bool HasEnabledFeaturesForWasmEHSjLj = false;

  // Bans incompatible options for Wasm EH / SjLj. We don't allow using
  // different modes for EH and SjLj.
  auto BanIncompatibleOptionsForWasmEHSjLj = [&](StringRef CurOption) {
    if (HasBannedIncompatibleOptionsForWasmEHSjLj)
      return;
    HasBannedIncompatibleOptionsForWasmEHSjLj = true;
    if (DriverArgs.hasFlag(options::OPT_mno_exception_handing,
                           options::OPT_mexception_handing, false))
      getDriver().Diag(diag::err_drv_argument_not_allowed_with)
          << CurOption << "-mno-exception-handling";
    // The standardized Wasm EH spec requires multivalue and reference-types.
    if (DriverArgs.hasFlag(options::OPT_mno_multivalue,
                           options::OPT_mmultivalue, false))
      getDriver().Diag(diag::err_drv_argument_not_allowed_with)
          << CurOption << "-mno-multivalue";
    if (DriverArgs.hasFlag(options::OPT_mno_reference_types,
                           options::OPT_mreference_types, false))
      getDriver().Diag(diag::err_drv_argument_not_allowed_with)
          << CurOption << "-mno-reference-types";

    for (const Arg *A : DriverArgs.filtered(options::OPT_mllvm)) {
      for (const auto *Option :
           {"-enable-emscripten-cxx-exceptions", "-enable-emscripten-sjlj",
            "-emscripten-cxx-exceptions-allowed"}) {
        if (StringRef(A->getValue(0)) == Option)
          getDriver().Diag(diag::err_drv_argument_not_allowed_with)
              << CurOption << Option;
      }
    }
  };

  // Enable necessary features for Wasm EH / SjLj in the backend.
  auto EnableFeaturesForWasmEHSjLj = [&]() {
    if (HasEnabledFeaturesForWasmEHSjLj)
      return;
    HasEnabledFeaturesForWasmEHSjLj = true;
    CC1Args.push_back("-target-feature");
    CC1Args.push_back("+exception-handling");
    // The standardized Wasm EH spec requires multivalue and reference-types.
    CC1Args.push_back("-target-feature");
    CC1Args.push_back("+multivalue");
    CC1Args.push_back("-target-feature");
    CC1Args.push_back("+reference-types");
    // Backend needs '-exception-model=wasm' to use Wasm EH instructions
    CC1Args.push_back("-exception-model=wasm");
  };

  if (DriverArgs.getLastArg(options::OPT_fwasm_exceptions)) {
    BanIncompatibleOptionsForWasmEHSjLj("-fwasm-exceptions");
    EnableFeaturesForWasmEHSjLj();
    // Backend needs -wasm-enable-eh to enable Wasm EH
    CC1Args.push_back("-mllvm");
    CC1Args.push_back("-wasm-enable-eh");
  }

  for (const Arg *A : DriverArgs.filtered(options::OPT_mllvm)) {
    StringRef Opt = A->getValue(0);
    if (Opt.starts_with("-emscripten-cxx-exceptions-allowed")) {
      // '-mllvm -emscripten-cxx-exceptions-allowed' should be used with
      // '-mllvm -enable-emscripten-cxx-exceptions'
      bool EmEHArgExists = false;
      for (const Arg *A : DriverArgs.filtered(options::OPT_mllvm)) {
        if (StringRef(A->getValue(0)) == "-enable-emscripten-cxx-exceptions") {
          EmEHArgExists = true;
          break;
        }
      }
      if (!EmEHArgExists)
        getDriver().Diag(diag::err_drv_argument_only_allowed_with)
            << "-mllvm -emscripten-cxx-exceptions-allowed"
            << "-mllvm -enable-emscripten-cxx-exceptions";

      // Prevent functions specified in -emscripten-cxx-exceptions-allowed list
      // from being inlined before reaching the wasm backend.
      StringRef FuncNamesStr = Opt.split('=').second;
      SmallVector<StringRef, 4> FuncNames;
      FuncNamesStr.split(FuncNames, ',');
      for (auto Name : FuncNames) {
        CC1Args.push_back("-mllvm");
        CC1Args.push_back(DriverArgs.MakeArgString("--force-attribute=" + Name +
                                                   ":noinline"));
      }
    }

    for (const auto *Option :
         {"-wasm-enable-eh", "-wasm-enable-sjlj", "-wasm-use-legacy-eh"}) {
      if (Opt.starts_with(Option)) {
        BanIncompatibleOptionsForWasmEHSjLj(Option);
        EnableFeaturesForWasmEHSjLj();
      }
    }
  }
}

ToolChain::RuntimeLibType WebAssembly::GetDefaultRuntimeLibType() const {
  return ToolChain::RLT_CompilerRT;
}

ToolChain::CXXStdlibType
WebAssembly::GetCXXStdlibType(const ArgList &Args) const {
  if (Arg *A = Args.getLastArg(options::OPT_stdlib_EQ)) {
    StringRef Value = A->getValue();
    if (Value == "libc++")
      return ToolChain::CST_Libcxx;
    else if (Value == "libstdc++")
      return ToolChain::CST_Libstdcxx;
    else
      getDriver().Diag(diag::err_drv_invalid_stdlib_name)
          << A->getAsString(Args);
  }
  return ToolChain::CST_Libcxx;
}

void WebAssembly::AddClangSystemIncludeArgs(const ArgList &DriverArgs,
                                            ArgStringList &CC1Args) const {
  if (DriverArgs.hasArg(options::OPT_nostdinc))
    return;

  const Driver &D = getDriver();

  if (!DriverArgs.hasArg(options::OPT_nobuiltininc)) {
    SmallString<128> P(D.ResourceDir);
    llvm::sys::path::append(P, "include");
    addSystemInclude(DriverArgs, CC1Args, P);
  }

  if (DriverArgs.hasArg(options::OPT_nostdlibinc))
    return;

  // Check for configure-time C include directories.
  StringRef CIncludeDirs(C_INCLUDE_DIRS);
  if (CIncludeDirs != "") {
    SmallVector<StringRef, 5> dirs;
    CIncludeDirs.split(dirs, ":");
    for (StringRef dir : dirs) {
      StringRef Prefix =
          llvm::sys::path::is_absolute(dir) ? "" : StringRef(D.SysRoot);
      addExternCSystemInclude(DriverArgs, CC1Args, Prefix + dir);
    }
    return;
  }

  if (getTriple().getOS() != llvm::Triple::UnknownOS) {
    const std::string MultiarchTriple =
        getMultiarchTriple(D, getTriple(), D.SysRoot);
    addSystemInclude(DriverArgs, CC1Args, D.SysRoot + "/include/" + MultiarchTriple);
  }
  addSystemInclude(DriverArgs, CC1Args, D.SysRoot + "/include");
}

void WebAssembly::AddClangCXXStdlibIncludeArgs(const ArgList &DriverArgs,
                                               ArgStringList &CC1Args) const {

  if (DriverArgs.hasArg(options::OPT_nostdlibinc, options::OPT_nostdinc,
                        options::OPT_nostdincxx))
    return;

  switch (GetCXXStdlibType(DriverArgs)) {
  case ToolChain::CST_Libcxx:
    addLibCxxIncludePaths(DriverArgs, CC1Args);
    break;
  case ToolChain::CST_Libstdcxx:
    addLibStdCXXIncludePaths(DriverArgs, CC1Args);
    break;
  }
}

void WebAssembly::AddCXXStdlibLibArgs(const llvm::opt::ArgList &Args,
                                      llvm::opt::ArgStringList &CmdArgs) const {

  switch (GetCXXStdlibType(Args)) {
  case ToolChain::CST_Libcxx:
    CmdArgs.push_back("-lc++");
    if (Args.hasArg(options::OPT_fexperimental_library))
      CmdArgs.push_back("-lc++experimental");
    CmdArgs.push_back("-lc++abi");
    break;
  case ToolChain::CST_Libstdcxx:
    CmdArgs.push_back("-lstdc++");
    break;
  }
}

SanitizerMask WebAssembly::getSupportedSanitizers() const {
  SanitizerMask Res = ToolChain::getSupportedSanitizers();
  if (getTriple().isOSEmscripten()) {
    Res |= SanitizerKind::Vptr | SanitizerKind::Leak;
  }

  if (getTriple().isOSEmscripten() || getTriple().isOSWASI()) {
    Res |= SanitizerKind::Address;
  }

  // -fsanitize=function places two words before the function label, which are
  // -unsupported.
  Res &= ~SanitizerKind::Function;
  return Res;
}

Tool *WebAssembly::buildLinker() const {
  return new tools::wasm::Linker(*this);
}

void WebAssembly::addLibCxxIncludePaths(
    const llvm::opt::ArgList &DriverArgs,
    llvm::opt::ArgStringList &CC1Args) const {
  const Driver &D = getDriver();
  std::string SysRoot = computeSysRoot();
  std::string LibPath = SysRoot + "/include";
  const std::string MultiarchTriple =
      getMultiarchTriple(D, getTriple(), SysRoot);
  bool IsKnownOs = (getTriple().getOS() != llvm::Triple::UnknownOS);

  std::string Version = detectLibcxxVersion(LibPath);
  if (Version.empty())
    return;

  // First add the per-target include path if the OS is known.
  if (IsKnownOs) {
    std::string TargetDir = LibPath + "/" + MultiarchTriple + "/c++/" + Version;
    addSystemInclude(DriverArgs, CC1Args, TargetDir);
  }

  // Second add the generic one.
  addSystemInclude(DriverArgs, CC1Args, LibPath + "/c++/" + Version);
}

void WebAssembly::addLibStdCXXIncludePaths(
    const llvm::opt::ArgList &DriverArgs,
    llvm::opt::ArgStringList &CC1Args) const {
  // We cannot use GCCInstallationDetector here as the sysroot usually does
  // not contain a full GCC installation.
  // Instead, we search the given sysroot for /usr/include/xx, similar
  // to how we do it for libc++.
  const Driver &D = getDriver();
  std::string SysRoot = computeSysRoot();
  std::string LibPath = SysRoot + "/include";
  const std::string MultiarchTriple =
      getMultiarchTriple(D, getTriple(), SysRoot);
  bool IsKnownOs = (getTriple().getOS() != llvm::Triple::UnknownOS);

  // This is similar to detectLibcxxVersion()
  std::string Version;
  {
    std::error_code EC;
    Generic_GCC::GCCVersion MaxVersion =
        Generic_GCC::GCCVersion::Parse("0.0.0");
    SmallString<128> Path(LibPath);
    llvm::sys::path::append(Path, "c++");
    for (llvm::vfs::directory_iterator LI = getVFS().dir_begin(Path, EC), LE;
         !EC && LI != LE; LI = LI.increment(EC)) {
      StringRef VersionText = llvm::sys::path::filename(LI->path());
      if (VersionText[0] != 'v') {
        auto Version = Generic_GCC::GCCVersion::Parse(VersionText);
        if (Version > MaxVersion)
          MaxVersion = Version;
      }
    }
    if (MaxVersion.Major > 0)
      Version = MaxVersion.Text;
  }

  if (Version.empty())
    return;

  // First add the per-target include path if the OS is known.
  if (IsKnownOs) {
    std::string TargetDir = LibPath + "/c++/" + Version + "/" + MultiarchTriple;
    addSystemInclude(DriverArgs, CC1Args, TargetDir);
  }

  // Second add the generic one.
  addSystemInclude(DriverArgs, CC1Args, LibPath + "/c++/" + Version);
  // Third the backward one.
  addSystemInclude(DriverArgs, CC1Args, LibPath + "/c++/" + Version + "/backward");
}
