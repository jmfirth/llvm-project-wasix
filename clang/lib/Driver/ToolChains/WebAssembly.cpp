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
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Config/llvm-config.h" // for LLVM_VERSION_STRING
#include "llvm/Option/ArgList.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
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
  std::string Leaf = ("/lib/" + MultiarchTriple + "/static").str();
  std::string UnderUsr = (SysRoot + "/usr" + Leaf).str();
  return llvm::sys::fs::exists(UnderUsr) ? UnderUsr : (SysRoot + Leaf).str();
}

// Firebox Linux (firebox#TZZ): every module the driver links can fork, as on
// Linux, where `cc foo.c && ./a.out` gives a program that can fork(), vfork()
// and longjmp() out of a signal handler. The runtime captures a stack with
// Asyncify, which must instrument each module whose frames may be live when
// it does: a main, PIE or -static, and every -shared module, since a
// dlopen'd extension may call fork() (python's _posixsubprocess). So after
// the link the driver runs the same pass the legacy family's cc wrapper runs
// (#PNT), Binaryen's Asyncify from `fbx-transform`. The transform is part of the
// link: when the tool is missing the link fails (the program could not fork,
// and nothing would say so), and when it fails the driver's output is not a
// program. A -r link makes no module, so it is not transformed.
//
// Not named here, on purpose: wasm-opt. A stock wasm-opt (Homebrew's is on
// many PATHs) cannot instrument an exnref try_table, which every module of
// this family that uses setjmp or C++ exceptions has.
static bool fireboxLinuxForkTransform(const llvm::Triple &Triple,
                                      const ArgList &Args) {
  if (!Triple.isFireboxLinux() || Args.hasArg(options::OPT_r))
    return false;
  // A run that only asks the linker for its version writes no module.
  for (const Arg *A :
       Args.filtered(options::OPT_Wl_COMMA, options::OPT_Xlinker))
    for (StringRef V : A->getValues())
      if (V == "--version" || V == "-v" || V == "--help")
        return false;
  return true;
}

// Whether the output is a regular file, or a path the link creates one at:
// one the fork transform can rewrite in place. A symlink is not (/dev/stdout
// is one, to the stream), and nor is `-`.
static bool fireboxLinuxOutputIsFile(StringRef Path) {
  if (Path == "-")
    return false;
  llvm::sys::fs::file_status Status;
  if (llvm::sys::fs::status(Path, Status, /*Follow=*/false))
    return true; // Nothing there yet: the link creates a regular file.
  return llvm::sys::fs::is_regular_file(Status);
}

// Whether the link strips all symbol information: the driver's -s, or the
// linker's own -s / --strip-all through -Wl or -Xlinker, which GNU ld treats
// the same. The fork transform must then strip as well: run with -g, Binaryen
// writes a name section of its own, and the module would keep the
// target_features section the link keeps for the transform. (-S /
// --strip-debug removes only debug sections, which the link has done and the
// transform does not bring back; the names stay, as GNU ld keeps the symtab.)
static bool fireboxLinuxLinkStripsAll(const ArgList &Args) {
  if (Args.hasArg(options::OPT_s))
    return true;
  for (const Arg *A :
       Args.filtered(options::OPT_Wl_COMMA, options::OPT_Xlinker))
    for (StringRef V : A->getValues())
      if (V == "-s" || V == "--strip-all" || V == "-strip-all")
        return true;
  return false;
}

// The directories a Firebox Linux link searches, in order. The sysroot may be
// the root of a Linux tree (as on Linux: `/` when none is given) or its /usr
// (`--sysroot=/usr`, and the family's own sysroots, which hold include/ and
// lib/ directly), so each directory is looked for under both and only one
// that exists is named. lib64 is where CMake installs a 64-bit library on a
// Linux that is not Debian, Alpine or Arch.
static SmallVector<std::string, 8>
fireboxLinuxLibDirs(const Driver &D, const llvm::Triple &Triple,
                    StringRef SysRoot, StringRef MultiarchTriple) {
  SmallVector<std::string, 8> Dirs;
  auto Add = [&](StringRef Prefix) {
    SmallVector<std::string, 3> Leaves = {("/lib/" + MultiarchTriple).str()};
    if (Triple.isArch64Bit())
      Leaves.push_back("/lib64");
    Leaves.push_back("/lib");
    for (const std::string &Leaf : Leaves) {
      std::string Dir = (SysRoot + Prefix + Leaf).str();
      if (D.getVFS().exists(Dir) && !llvm::is_contained(Dirs, Dir))
        Dirs.push_back(Dir);
    }
  };
  Add("");
  Add("/usr");
  Add("/local");
  Add("/usr/local");
  // The multiarch directory is named even when it is absent, so that what a
  // broken sysroot lacks shows on the link line.
  std::string Multiarch = (SysRoot + "/lib/" + MultiarchTriple).str();
  if (Dirs.empty())
    Dirs.push_back(Multiarch);
  return Dirs;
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
  // The provider when libc is spelled -lc (firebox#4PH): -lc resolves to it.
  if (A == "-lc" && LibcName != "libc.a")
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

// Firebox link records (firebox#B16 R, R4a). wasm-ld itself records every
// link of a recipe build, a failed one included, when FIREBOX_LINK_RECORD_DIR,
// FIREBOX_LINK_BUILD_ID and FIREBOX_LINK_RECORD_PACKAGE are set (see
// finishLinkRecord in lld/wasm/Driver.cpp, and docs/guides/rebuild.md in
// Firebox). The driver adds nothing for that: a failed link never reaches a
// job after it, and a link that does not go through this driver (a direct
// wasm-ld, a `-r` of a build system's own) is recorded the same way. On a
// Firebox Linux link of a recipe build the driver passes wasm-ld
// --firebox-refuse-legacy-members=<sysroot> (firebox#B16 P1-4): a linux module
// must not hold a member of an archive in a legacy-family directory, and
// wasm-ld, which knows which members it loaded, fails the link on one.
//
// A record's `output` is the sha of what wasm-ld wrote, and the driver then
// rewrites that file in place with wasm-opt, so the module a package ships is
// not the one the record names (firebox#B16 R4c). Under the conditions wasm-ld
// records on, the driver therefore runs each post-link rewrite through itself,
// `clang --firebox-record-rewrite <in> <out> -- <tool argv>` (see
// ExecuteFireboxRecordRewrite in clang/tools/driver/driver.cpp), which hashes
// the input, runs the tool, hashes the output and files a
// `firebox-link-rewrite 1` beside the build's records, so a reader can chain
// a shipped module back to its link. A build that does not record (every
// user's) keeps today's command line byte for byte.
static const char *const FireboxLinkRecordDirEnv = "FIREBOX_LINK_RECORD_DIR";
static const char *const FireboxLinkBuildEnv = "FIREBOX_LINK_BUILD_ID";
static const char *const FireboxLinkPackageEnv = "FIREBOX_LINK_RECORD_PACKAGE";

// wasm-ld's recording conditions (linkRecordBuildBegun and beginLinkRecord in
// lld/wasm/Driver.cpp): the three variables set, and
// $FIREBOX_LINK_RECORD_DIR/../begin naming this build. The variables' values
// are wasm-ld's to judge; a bad one fails the link before any rewrite.
static bool fireboxLinkRecording() {
  std::string Dir =
      llvm::sys::Process::GetEnv(FireboxLinkRecordDirEnv).value_or("");
  std::string Build =
      llvm::sys::Process::GetEnv(FireboxLinkBuildEnv).value_or("");
  if (Dir.empty() || Build.empty() ||
      llvm::sys::Process::GetEnv(FireboxLinkPackageEnv).value_or("").empty())
    return false;
  llvm::SmallString<256> Begin(Dir);
  llvm::sys::path::append(Begin, "..", "begin");
  auto MB = llvm::MemoryBuffer::getFile(Begin, /*IsText=*/true);
  if (!MB)
    return false;
  llvm::SmallVector<StringRef, 8> Lines;
  (*MB)->getBuffer().split(Lines, '\n', /*MaxSplit=*/8);
  return Lines.size() > 2 && Lines[0] == "firebox-build-begin 1" &&
         llvm::is_contained(ArrayRef(Lines).drop_front().drop_back(),
                            "build " + Build);
}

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
  // Every dynamic program is a PIE, -no-pie or not (firebox#KGC): the loader
  // supplies its memory, table and stack, and places it at an address the
  // program itself fixes (its data alignment), so a -no-pie program has the
  // constant addresses it asked for.
  const bool IsPIE =
      IsFireboxLinux && !IsShared && !IsStatic && !IsRelocatable;
  if (IsFireboxLinux) {
    Args.claimAllArgs(options::OPT_pie, options::OPT_no_pie);
    // compiler-rt is always linked statically (as with -rtlib=compiler-rt on
    // any Linux), and it is this family's libgcc.
    Args.claimAllArgs(options::OPT_static_libgcc, options::OPT_shared_libgcc);
  }
  const bool ForkTransform =
      fireboxLinuxForkTransform(ToolChain.getTriple(), Args);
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
    // This is a Firebox Linux link (firebox#J38): wasm-ld resolves a symbol's
    // definitions of different signatures as ELF does, a strong one over a
    // weak one, and in a program link resolves `main` and the start file's
    // __main_argc_argv as Linux resolves its one `main`. On every link,
    // -shared and -r included; wasm-ld limits the main rules to programs. The
    // start file's mark (__fbx_linux_crt1) tells wasm-ld the same where no
    // driver runs it, but a sysroot's start files and this driver ship on
    // different clocks, so the driver says it too.
    CmdArgs.push_back("--firebox-linux");
    if (Args.hasArg(options::OPT_rdynamic) && !IsShared)
      CmdArgs.push_back("--export-dynamic");
    // A Linux DSO's undefined symbols are the loader's to resolve: ld.so
    // binds them against the executable and the DSOs loaded before it, which
    // is how every Python, Perl and Node extension finds its host's API.
    // `-z defs` / `--no-undefined` is the opt-in to refuse them at link time;
    // this precedes the user's inputs, so that -Wl spelling still wins
    // (wasm-ld: the last of --unresolved-symbols, --no-undefined and
    // -z defs/undefs wins, as in ELF lld). firebox#E2H.
    if (IsShared)
      CmdArgs.push_back("--unresolved-symbols=import-dynamic");
    // The module shape the Firebox loader runs (firebox#B16 L10), each one
    // MEASURED by its removal under `firebox run`. They precede the user's
    // inputs, so a -Wl spelling of the same option still wins.
    if (!IsRelocatable) {
      // Every module's TLS and relocation entry points, kept through
      // --gc-sections for the loader: without __wasm_init_tls a PIE's spawned
      // threads start with a zeroed TLS block (`_Thread_local int t = 7` read
      // 0 in a pthread). -if-defined: a module may have none of them.
      for (const char *Name :
           {"__tls_size", "__tls_align", "__tls_base", "__wasm_init_tls",
            "__wasm_apply_tls_relocs", "__wasm_apply_data_relocs"})
        CmdArgs.push_back(
            Args.MakeArgString(Twine("--export-if-defined=") + Name));
    }
    if (IsPIE || IsStatic) {
      // A main imports the process's one shared memory, which every module of
      // the process shares (a PIE without it fails to load; a -static main
      // that owns its memory faults when a second thread touches it), with the
      // provider's maximum (wasm-ld's default maximum is the initial size, so
      // a -static main's first pthread_create fails).
      CmdArgs.push_back("--import-memory");
      CmdArgs.push_back(ToolChain.getTriple().isArch64Bit()
                            ? "--max-memory=8589934592"
                            : "--max-memory=4294967296");
      // libc's __main_void calls main through this export; without it a
      // PIE's main is garbage-collected and the program is a no-op.
      CmdArgs.push_back("--export-if-defined=__main_argc_argv");
    }
    if (IsPIE) {
      // A Linux PIE's symbols are what the DSOs it loads bind to (ld.so
      // resolves a library's undefined symbols against the executable
      // first). wasm has no dynamic symbol table to fill selectively, so a
      // PIE exports what it defines, which is what -rdynamic gives on Linux.
      if (!Args.hasArg(options::OPT_rdynamic))
        CmdArgs.push_back("--export-dynamic");
    }
    if (IsStatic) {
      // A -static main owns its stack (a PIE's is the loader's: it imports
      // __stack_pointer): Linux's default 8 MiB, not wasm-ld's 64 KiB.
      CmdArgs.push_back("-z");
      CmdArgs.push_back("stack-size=8388608");
      // A -static main defines the process's function table (a PIE imports
      // env.__indirect_function_table, so the host already sees it), and the
      // host reads it to call through a function pointer: call_dynamic checks
      // the callee's wasm type there, and refuses every libffi ffi_call when
      // the table is not exported. firebox#YR3.
      CmdArgs.push_back("--export-table");
    }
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
      // firebox#4PH: `-lc`, as a Linux driver names libc, when the provider
      // lies in a directory the line searches: wasm-ld resolves -lc to it
      // there (LinkerDriver::addLibrary). Build systems read libc's name off
      // this line (libtool's C++ postdeps, cmake's implicit link libraries)
      // and keep only -l and -L arguments: a path would drop libc from every
      // library they link with -nostdlib.
      LibcName = fireboxLinuxProvider(ToolChain.getTriple());
      std::string Path = ToolChain.GetFilePath(LibcName.data());
      StringRef Dir = llvm::sys::path::parent_path(Path);
      if (Path == LibcName)
        LibcSpec = Args.MakeArgString(Twine("-l:") + LibcName);
      else if (llvm::is_contained(ToolChain.getFilePaths(), Dir))
        LibcSpec = "-lc";
      else
        LibcSpec = Args.MakeArgString(Path);
    }
    rewriteFireboxLinuxLibc(CmdArgs, LibcSpec, LibcName);
  }

  // What the loader supplies to every module of a process, as ld.so supplies
  // its own symbols: the __c_longjmp and __cpp_exception tags, which #NAT
  // sizes to the main module's memory. The provider imports them, and wasm-ld
  // binds no tag through a shared library, so any dynamic module that uses
  // setjmp or wasm EH (a PIE, a -shared library, a -no-pie dynamic main)
  // fails `undefined symbol: __c_longjmp` without this: the sysroot names the
  // two tags in a wasm-ld stub library, so only they become imports and any
  // other undefined symbol still fails the link. It goes on EVERY dynamic
  // link (firebox#B16 L10), -nostdlib and -nodefaultlibs included: the tags
  // are the loader's, not libc's, so opting out of libc does not change who
  // owns them, and a stub entry imports a name only when the module
  // references it, so a module that uses neither tag is byte-identical. A
  // -static main owns the process, and its libc.a defines both; -r defers.
  if (IsFireboxLinux && !IsStatic && !IsRelocatable) {
    std::string Stub = ToolChain.GetFilePath("firebox-loader.stub");
    if (Stub != "firebox-loader.stub")
      CmdArgs.push_back(Args.MakeArgString(Stub));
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

  // The file the linker writes. The fork transform rewrites a regular file
  // in place: it reads all of it before it writes, and the file keeps the
  // executable mode the linker gave it. Any other output (`-o -`,
  // /dev/stdout, /dev/fd/N, a FIFO, a device) is linked to a temporary file,
  // and the transform alone writes the output: linked to it, the transform
  // would read standard input, or back the stream the linker wrote, and
  // write a second module after the first, which no loader accepts.
  // --firebox-output-name keeps the output's name as the name section's
  // module name, as a direct link writes it.
  const char *LinkOutput = Output.getFilename();
  if (ForkTransform && !fireboxLinuxOutputIsFile(LinkOutput)) {
    LinkOutput = C.addTempFile(Args.MakeArgString(
        ToolChain.getDriver().GetTemporaryPath("link", "wasm")));
    CmdArgs.push_back(Args.MakeArgString(Twine("--firebox-output-name=") +
                                         Output.getFilename()));
  }
  CmdArgs.push_back("-o");
  CmdArgs.push_back(LinkOutput);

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

  if (ForkTransform) {
    // The fork transform optimizes the module once, after Asyncify; a
    // wasm-opt run before it would optimize twice and drop the name section.
    WasmOptPath = {};
    // The globals the runtime reads to capture a -static main's stack (a
    // PIE's are the loader's, and a DSO has none). They go only on a module
    // the transform instruments: one that exports __stack_pointer without it
    // gets far enough into fork() to leave a child holding its descriptors
    // (packages/clang/cfg/fbx-fork-link.cfg).
    if (IsStatic)
      for (const char *Name : {"__stack_pointer", "__stack_low", "__stack_high",
                               "__data_end", "__heap_base", "__heap_end"})
        CmdArgs.push_back(
            Args.MakeArgString(Twine("--export-if-defined=") + Name));
    // The transform reads the module's features from this section, which
    // --strip-all would remove; under -s (or the linker's own --strip-all)
    // the transform strips it after.
    CmdArgs.push_back("--keep-section=target_features");
  }

  if (!WasmOptPath.empty()) {
    CmdArgs.push_back("--keep-section=target_features");
  }

  // firebox#B16 P1-4 (R4a): see FireboxLinkRecordDirEnv. Only wasm-ld has
  // the flag.
  if (IsFireboxLinux &&
      !llvm::sys::Process::GetEnv(FireboxLinkRecordDirEnv).value_or("").empty() &&
      llvm::sys::path::stem(Linker).ends_with_insensitive("wasm-ld"))
    CmdArgs.push_back(Args.MakeArgString(
        Twine("--firebox-refuse-legacy-members=") +
        ToolChain.getDriver().SysRoot));

  C.addCommand(std::make_unique<Command>(JA, *this,
                                         ResponseFileSupport::AtFileCurCP(),
                                         Linker, CmdArgs, Inputs, Output));

  if (ForkTransform) {
    std::string Tool = ToolChain.GetProgramPath("fbx-transform");
    // `-###` prints the link this run would make, found or not.
    if (Tool == "fbx-transform" &&
        !C.getArgs().hasArg(options::OPT__HASH_HASH_HASH)) {
      DiagnosticsEngine &Diags = ToolChain.getDriver().getDiags();
      Diags.Report(Diags.getCustomDiagID(
          DiagnosticsEngine::Error,
          "fbx-transform not found: every Firebox Linux module is linked "
          "with the fork transform, so '%0' cannot be made to fork(); install "
          "the fbx-transform package"))
          << Output.getFilename();
      return;
    }
    ArgStringList TArgs;
    TArgs.push_back(LinkOutput);
    TArgs.push_back("--asyncify");
    // Binaryen does not see a function's noinline, and LLVM has already
    // inlined what it chose to, so a second inliner would make noinline
    // functions vanish, as no Linux cc does (#PNT).
    TArgs.push_back("--no-inline=*");
    // The level tells the tool what the user asked for: -Os or -Oz is a small
    // file, and anything else goes as -O2. What it cleans up for each is the
    // tool's choice; the engine removes the code Asyncify adds when it compiles
    // the module (#Y8G). An fbx-transform that does not know -Os and -Oz here
    // optimizes the whole module with them, as a wasm-opt would.
    StringRef Level = "-O2";
    if (const Arg *A = Args.getLastArg(options::OPT_O_Group))
      if (A->getOption().matches(options::OPT_O))
        Level = llvm::StringSwitch<StringRef>(A->getValue())
                    .Case("s", "-Os")
                    .Case("z", "-Oz")
                    .Default(Level);
    TArgs.push_back(Args.MakeArgString(Level));
    if (ToolChain.getTriple().isArch64Bit())
      TArgs.push_back("--enable-memory64");
    // Keep the name section and DWARF the link produced, as wasm-opt -g
    // does, unless the link stripped them.
    if (fireboxLinuxLinkStripsAll(Args))
      TArgs.push_back("--strip-target-features");
    else
      TArgs.push_back("-g");
    TArgs.push_back("-o");
    TArgs.push_back(Output.getFilename());
    C.addCommand(std::make_unique<Command>(
        JA, *this, ResponseFileSupport::AtFileCurCP(), Args.MakeArgString(Tool),
        TArgs, Inputs, Output));
  }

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
        if (fireboxLinkRecording()) {
          // firebox#B16 R4c: see FireboxLinkRecordDirEnv. No response file:
          // the mode is recognized before clang expands one, so the tool's
          // argv reaches it verbatim.
          ArgStringList RecArgs = {"--firebox-record-rewrite",
                                   Output.getFilename(), Output.getFilename(),
                                   "--", WasmOpt};
          RecArgs.append(OptArgs.begin(), OptArgs.end());
          C.addCommand(std::make_unique<Command>(
              JA, *this, ResponseFileSupport::None(),
              ToolChain.getDriver().getClangProgramPath(), RecArgs, Inputs,
              Output));
        } else {
          C.addCommand(std::make_unique<Command>(
              JA, *this, ResponseFileSupport::AtFileCurCP(), WasmOpt, OptArgs,
              Inputs, Output));
        }
      }
    }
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
    if (Triple.isFireboxLinux())
      // The Linux driver's order, multiarch first in each directory, and after
      // them /usr/local, where `make install` puts a library (firebox#J2N).
      for (const std::string &Dir : fireboxLinuxLibDirs(D, Triple, SysRoot,
                                                        MultiarchTriple))
        getFilePaths().push_back(Dir);
    else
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
  // Firebox Linux: a build may ask for this machine's processor, as on any
  // Linux. There is one, and it is the default.
  if (getTriple().isFireboxLinux())
    for (const Arg *A :
         DriverArgs.filtered(options::OPT_march_EQ, options::OPT_mtune_EQ))
      if (StringRef(A->getValue()) == "native")
        A->claim();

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

  // Firebox Linux (firebox#B16 L10) has one exception model, as a Linux
  // target has one ABI for unwinding: wasm exceptions in the standard (exnref)
  // encoding, with setjmp/longjmp lowered onto them. Its libc and its C++
  // runtime are built that way and its loader supplies the __c_longjmp and
  // __cpp_exception tags, so the driver defaults it, as a Linux driver
  // defaults DWARF unwinding: a program built with plain `clang` whose setjmp
  // took any other lowering would abort at its first longjmp. Each default is
  // added only where the command line has not already set it (a cl::opt given
  // twice is an error), and -mno-exception-handling opts out.
  if (getTriple().isFireboxLinux() &&
      !DriverArgs.hasFlag(options::OPT_mno_exception_handing,
                          options::OPT_mexception_handing, false)) {
    auto Given = [&](StringRef Option) {
      for (const Arg *A : DriverArgs.filtered(options::OPT_mllvm))
        if (StringRef(A->getValue(0)).starts_with(Option))
          return true;
      return false;
    };
    BanIncompatibleOptionsForWasmEHSjLj("--target=" + getTriple().str());
    EnableFeaturesForWasmEHSjLj();
    if (!DriverArgs.getLastArg(options::OPT_fwasm_exceptions) &&
        !Given("-wasm-enable-eh")) {
      CC1Args.push_back("-mllvm");
      CC1Args.push_back("-wasm-enable-eh");
    }
    if (!Given("-wasm-enable-sjlj")) {
      CC1Args.push_back("-mllvm");
      CC1Args.push_back("-wasm-enable-sjlj");
    }
    if (!Given("-wasm-use-legacy-eh")) {
      CC1Args.push_back("-mllvm");
      CC1Args.push_back("-wasm-use-legacy-eh=false");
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

  // Firebox Linux: a Linux driver's order, /usr/local before /usr, and each
  // under the two forms of sysroot fireboxLinuxLibDirs describes
  // (firebox#J2N).
  if (getTriple().isFireboxLinux()) {
    const std::string MultiarchTriple =
        getMultiarchTriple(D, getTriple(), D.SysRoot);
    for (StringRef Prefix : {"/usr/local", "/local", "/usr", ""})
      for (const std::string &Leaf :
           {"/include/" + MultiarchTriple, std::string("/include")}) {
        std::string Dir = D.SysRoot + Prefix.str() + Leaf;
        if (D.getVFS().exists(Dir))
          addSystemInclude(DriverArgs, CC1Args, Dir);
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

  // -static-libstdc++ links the C++ runtime from its archives, as the GNU
  // driver does (firebox#Q59). A -static link has nothing dynamic to return to.
  const bool StaticCXX = getTriple().isFireboxLinux() &&
                         Args.hasArg(options::OPT_static_libstdcxx) &&
                         !Args.hasArg(options::OPT_static);
  if (StaticCXX)
    CmdArgs.push_back("-Bstatic");

  switch (GetCXXStdlibType(Args)) {
  case ToolChain::CST_Libcxx:
    CmdArgs.push_back("-lc++");
    if (Args.hasArg(options::OPT_fexperimental_library))
      CmdArgs.push_back("-lc++experimental");
    CmdArgs.push_back("-lc++abi");
    // Firebox Linux unwinds C++ exceptions through LLVM's libunwind (its
    // wasm EH entry points, _Unwind_RaiseException and the personality
    // trampoline), as a Linux driver links it under --unwindlib=libunwind.
    // The generic AddUnwindLibrary skips every wasm target (firebox#B16 L10).
    if (getTriple().isFireboxLinux())
      CmdArgs.push_back("-lunwind");
    break;
  case ToolChain::CST_Libstdcxx:
    CmdArgs.push_back("-lstdc++");
    break;
  }
  if (StaticCXX)
    CmdArgs.push_back("-Bdynamic");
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

  // Firebox Linux's libc++ is the family's own, installed only under its
  // multiarch directory: <sysroot>/include/<multiarch>/c++/v1 (firebox#2T7).
  // The generic <sysroot>/include/c++ belongs to another family in-guest
  // (--sysroot=/usr, where /usr/include/c++/v1 is the legacy family's
  // libc++), so it is neither probed for the version nor searched: a header
  // the linux libc++ lacks must fail to be found, not resolve to the legacy
  // family's. The C headers' generic /usr/include is still searched
  // (AddClangSystemIncludeArgs), because the Linux uapi lives there.
  if (getTriple().isFireboxLinux()) {
    for (StringRef Usr : {"/usr", ""}) {
      std::string TargetLib =
          SysRoot + Usr.str() + "/include/" + MultiarchTriple;
      std::string Version = detectLibcxxVersion(TargetLib);
      if (Version.empty())
        continue;
      addSystemInclude(DriverArgs, CC1Args, TargetLib + "/c++/" + Version);
      break;
    }
    return;
  }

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
