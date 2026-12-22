//===- Driver.cpp ---------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lld/Common/Driver.h"
#include "Config.h"
#include "InputChunks.h"
#include "InputElement.h"
#include "MarkLive.h"
#include "SymbolTable.h"
#include "Writer.h"
#include "lld/Common/Args.h"
#include "lld/Common/CommonLinkerContext.h"
#include "lld/Common/ErrorHandler.h"
#include "lld/Common/Filesystem.h"
#include "lld/Common/Memory.h"
#include "lld/Common/Reproduce.h"
#include "lld/Common/Strings.h"
#include "lld/Common/Version.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/Magic.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/Object/Archive.h"
#include "llvm/Object/Wasm.h"
#include "llvm/Config/llvm-config.h"
#include "llvm/Option/Arg.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/GlobPattern.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/RandomNumberGenerator.h"
#include "llvm/Support/SHA256.h"
#include "llvm/Support/TarWriter.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/TargetParser/Host.h"
#include <map>
#include "llvm/TargetParser/Triple.h"
#include <optional>
#include <set>

#define DEBUG_TYPE "lld"

using namespace llvm;
using namespace llvm::object;
using namespace llvm::opt;
using namespace llvm::sys;
using namespace llvm::wasm;

namespace lld::wasm {
Ctx ctx;

void errorOrWarn(const llvm::Twine &msg) {
  if (ctx.arg.noinhibitExec)
    warn(msg);
  else
    error(msg);
}

Ctx::Ctx() {}

void Ctx::reset() {
  arg.~Config();
  new (&arg) Config();
  objectFiles.clear();
  stubFiles.clear();
  sharedFiles.clear();
  bitcodeFiles.clear();
  lazyBitcodeFiles.clear();
  syntheticFunctions.clear();
  syntheticGlobals.clear();
  syntheticTables.clear();
  whyExtractRecords.clear();
  isPic = false;
  legacyFunctionTable = false;
  emitBssSegments = false;
  sym = WasmSym{};
}

namespace {

// Create enum with OPT_xxx values for each option in Options.td
enum {
  OPT_INVALID = 0,
#define OPTION(...) LLVM_MAKE_OPT_ID(__VA_ARGS__),
#include "Options.inc"
#undef OPTION
};

// This function is called on startup. We need this for LTO since
// LTO calls LLVM functions to compile bitcode files to native code.
// Technically this can be delayed until we read bitcode files, but
// we don't bother to do lazily because the initialization is fast.
static void initLLVM() {
  InitializeAllTargets();
  InitializeAllTargetMCs();
  InitializeAllAsmPrinters();
  InitializeAllAsmParsers();
}

class LinkerDriver {
public:
  LinkerDriver(Ctx &);
  void linkerMain(ArrayRef<const char *> argsArr);

private:
  void createFiles(opt::InputArgList &args);
  void addFile(StringRef path);
  void addLibrary(StringRef name);

  Ctx &ctx;

  // True if we are in --whole-archive and --no-whole-archive.
  bool inWholeArchive = false;

  // True if we are in --start-lib and --end-lib.
  bool inLib = false;

  // FIREBOX PATCH (firebox#4AK): true between --as-needed and
  // --no-as-needed. Positional, as in GNU ld: it applies to the shared
  // libraries that follow it on the command line.
  bool asNeeded = false;

  std::vector<InputFile *> files;
};

static bool hasZOption(opt::InputArgList &args, StringRef key) {
  bool ret = false;
  for (const auto *arg : args.filtered(OPT_z))
    if (key == arg->getValue()) {
      ret = true;
      arg->claim();
    }
  return ret;
}
} // anonymous namespace

static void finishLinkRecord(bool exiting); // FIREBOX PATCH (firebox#B16 R4a)

bool link(ArrayRef<const char *> args, llvm::raw_ostream &stdoutOS,
          llvm::raw_ostream &stderrOS, bool exitEarly, bool disableOutput) {
  // This driver-specific context will be freed later by unsafeLldMain().
  auto *context = new CommonLinkerContext;

  context->e.initialize(stdoutOS, stderrOS, exitEarly, disableOutput);
  context->e.cleanupCallback = []() { ctx.reset(); };
  context->e.logName = args::getFilenameWithoutExe(args[0]);
  context->e.errorLimitExceededMsg =
      "too many errors emitted, stopping now (use "
      "-error-limit=0 to see all errors)";

  symtab = make<SymbolTable>();

  initLLVM();
  // FIREBOX PATCH (firebox#B16 R4a): the link record is written when the link
  // ends, whichever way it ends (see finishLinkRecord).
  lld::exitCallback = []() { finishLinkRecord(/*exiting=*/true); };
  LinkerDriver(ctx).linkerMain(args);
  lld::exitCallback = nullptr;
  finishLinkRecord(/*exiting=*/false);

  return errorCount() == 0;
}

#define OPTTABLE_STR_TABLE_CODE
#include "Options.inc"
#undef OPTTABLE_STR_TABLE_CODE

#define OPTTABLE_PREFIXES_TABLE_CODE
#include "Options.inc"
#undef OPTTABLE_PREFIXES_TABLE_CODE

// Create table mapping all options defined in Options.td
static constexpr opt::OptTable::Info optInfo[] = {
#define OPTION(PREFIX, NAME, ID, KIND, GROUP, ALIAS, ALIASARGS, FLAGS,         \
               VISIBILITY, PARAM, HELPTEXT, HELPTEXTSFORVARIANTS, METAVAR,     \
               VALUES, SUBCOMMANDIDS_OFFSET)                                   \
  {PREFIX,                                                                     \
   NAME,                                                                       \
   HELPTEXT,                                                                   \
   HELPTEXTSFORVARIANTS,                                                       \
   METAVAR,                                                                    \
   OPT_##ID,                                                                   \
   opt::Option::KIND##Class,                                                   \
   PARAM,                                                                      \
   FLAGS,                                                                      \
   VISIBILITY,                                                                 \
   OPT_##GROUP,                                                                \
   OPT_##ALIAS,                                                                \
   ALIASARGS,                                                                  \
   VALUES,                                                                     \
   SUBCOMMANDIDS_OFFSET},
#include "Options.inc"
#undef OPTION
};

namespace {
class WasmOptTable : public opt::GenericOptTable {
public:
  WasmOptTable()
      : opt::GenericOptTable(OptionStrTable, OptionPrefixesTable, optInfo) {}
  opt::InputArgList parse(ArrayRef<const char *> argv);
};
} // namespace

// Set color diagnostics according to -color-diagnostics={auto,always,never}
// or -no-color-diagnostics flags.
static void handleColorDiagnostics(opt::InputArgList &args) {
  auto *arg = args.getLastArg(OPT_color_diagnostics, OPT_color_diagnostics_eq,
                              OPT_no_color_diagnostics);
  if (!arg)
    return;
  auto &errs = errorHandler().errs();
  if (arg->getOption().getID() == OPT_color_diagnostics) {
    errs.enable_colors(true);
  } else if (arg->getOption().getID() == OPT_no_color_diagnostics) {
    errs.enable_colors(false);
  } else {
    StringRef s = arg->getValue();
    if (s == "always")
      errs.enable_colors(true);
    else if (s == "never")
      errs.enable_colors(false);
    else if (s != "auto")
      error("unknown option: --color-diagnostics=" + s);
  }
}

static cl::TokenizerCallback getQuotingStyle(opt::InputArgList &args) {
  if (auto *arg = args.getLastArg(OPT_rsp_quoting)) {
    StringRef s = arg->getValue();
    if (s != "windows" && s != "posix")
      error("invalid response file quoting: " + s);
    if (s == "windows")
      return cl::TokenizeWindowsCommandLine;
    return cl::TokenizeGNUCommandLine;
  }
  if (Triple(sys::getProcessTriple()).isOSWindows())
    return cl::TokenizeWindowsCommandLine;
  return cl::TokenizeGNUCommandLine;
}

// Find a file by concatenating given paths.
static std::optional<std::string> findFile(StringRef path1,
                                           const Twine &path2) {
  SmallString<128> s;
  path::append(s, path1, path2);
  if (fs::exists(s))
    return std::string(s);
  return std::nullopt;
}

opt::InputArgList WasmOptTable::parse(ArrayRef<const char *> argv) {
  SmallVector<const char *, 256> vec(argv.data(), argv.data() + argv.size());

  unsigned missingIndex;
  unsigned missingCount;

  // We need to get the quoting style for response files before parsing all
  // options so we parse here before and ignore all the options but
  // --rsp-quoting.
  opt::InputArgList args = this->ParseArgs(vec, missingIndex, missingCount);

  // Expand response files (arguments in the form of @<filename>)
  // and then parse the argument again.
  cl::ExpandResponseFiles(saver(), getQuotingStyle(args), vec);
  args = this->ParseArgs(vec, missingIndex, missingCount);

  handleColorDiagnostics(args);
  if (missingCount)
    error(Twine(args.getArgString(missingIndex)) + ": missing argument");

  for (auto *arg : args.filtered(OPT_UNKNOWN))
    error("unknown argument: " + arg->getAsString(args));
  return args;
}

// Currently we allow a ".imports" to live alongside a library. This can
// be used to specify a list of symbols which can be undefined at link
// time (imported from the environment.  For example libc.a include an
// import file that lists the syscall functions it relies on at runtime.
// In the long run this information would be better stored as a symbol
// attribute/flag in the object file itself.
// See: https://github.com/WebAssembly/tool-conventions/issues/35
static void readImportFile(StringRef filename) {
  if (std::optional<MemoryBufferRef> buf = readFile(filename))
    for (StringRef sym : args::getLines(*buf))
      ctx.arg.allowUndefinedSymbols.insert(sym);
}

// Returns slices of MB by parsing MB as an archive file.
// Each slice consists of a member file in the archive.
std::vector<std::pair<MemoryBufferRef, uint64_t>> static getArchiveMembers(
    MemoryBufferRef mb) {
  std::unique_ptr<Archive> file =
      CHECK(Archive::create(mb),
            mb.getBufferIdentifier() + ": failed to parse archive");

  std::vector<std::pair<MemoryBufferRef, uint64_t>> v;
  Error err = Error::success();
  for (const Archive::Child &c : file->children(err)) {
    MemoryBufferRef mbref =
        CHECK(c.getMemoryBufferRef(),
              mb.getBufferIdentifier() +
                  ": could not get the buffer for a child of the archive");
    v.push_back(std::make_pair(mbref, c.getChildOffset()));
  }
  if (err)
    fatal(mb.getBufferIdentifier() +
          ": Archive::children failed: " + toString(std::move(err)));

  // Take ownership of memory buffers created for members of thin archives.
  for (std::unique_ptr<MemoryBuffer> &mb : file->takeThinBuffers())
    make<std::unique_ptr<MemoryBuffer>>(std::move(mb));

  return v;
}

// FIREBOX PATCH (firebox#B16 R, R4a): the link-input recorder.
//
// With FIREBOX_LINK_RECORD_DIR (an absolute directory), FIREBOX_LINK_BUILD_ID
// and FIREBOX_LINK_RECORD_PACKAGE set (a recipe build, #B16 R4b exports them;
// every user's build sets none, and then nothing here runs), and with
// $FIREBOX_LINK_RECORD_DIR/../begin naming that build (R4b's bracket writes
// it, `firebox-build-begin 1` then `build <id>`; a guest that does not mount
// the directory at its host path sees no begin, so writes nothing and the
// package forces), wasm-ld records EVERY link it is asked to make, direct
// invocations (a cargo linker shim, a recipe's own `wasm-ld`) as well as
// the clang driver's, a failed one and a `-r` one included:
// configure probes are links, and a probe that failed to find `foo` is exactly
// what a libc change that adds `foo` flips (#B16 R review r3). The record is
// written when the link ends, on success, on error, and on a fatal error
// (ErrorHandler::exitCallback); a link that never reaches its end (a crash, a
// kill) leaves its `<nonce>.link` marker and no record, and a reader takes
// that as a link it cannot see. --help, and -v or --version without a link,
// are no link: they are not recorded and exit as they would unrecorded. The
// planner (scripts/libc-abi-manifest.py
// `read_link_record`) predicts from the records whether a fresh build against
// a changed libc could differ; per-member bytes cannot answer that (#B16 P1:
// an added member earlier in the search order, two definers reordered, a
// provider that now exports a name a member supplied), so a record also says,
// for every name the link looked up, how it resolved, and lists every file on
// the line, used or not. Only the linker knows these: a recorder outside it
// would re-implement symbol resolution.
//
// Layout under FIREBOX_LINK_RECORD_DIR (each file written whole under
// .pending/ and renamed in, so a reader never sees a partial one):
//   <build id>/<nonce>.link   created when the link starts, removed after its
//                             record is in; one left alone is a link that
//                             never ended
//   <build id>/<nonce>.rec    the record; <nonce> is 32 random hex digits, so
//                             the concurrent links of one build never collide
//   defines/<input sha256>    the sorted non-local names that input defines,
//                             one per line, then `end <count> <sha256 of every
//                             byte before this line>`; it depends only on the
//                             input's bytes, so the first link to load an input
//                             writes it and every later one finds it
// A record, `firebox-link-record 3`:
//   firebox-link-record 3
//   build <build id>
//   link <nonce>
//   package <the recipe's package>
//   writer <sha256 of this wasm-ld's executable>|none <its path>
//   version <this wasm-ld's version line>  (a recipe can run another linker
//                             than the one its launcher resolved)
//   status ok|failed
//   output <sha256 of the file wasm-ld wrote>|none   (none unless ok; a later
//                             rewrite of it, the clang driver's wasm-opt or a
//                             recipe's strip, is not seen)
//   <body lines>
//   end <number of body lines> <sha256 of every byte before this line>
// Body lines, in this order:
//   input <sha256> <file>     each object the link LOADED (what --trace
//                             prints: loose objects, extracted and
//                             --whole-archive members, bitcode, and members
//                             LTO's output extracted), by its bytes; the n-th
//                             is input n, from 0
//   archive <sha256> <path>   each file on the line but a loose object, in
//   whole-archive ...         line order, loaded from or not: an archive, one
//   lazy <sha256> <path>      under --whole-archive (every member loads), an
//   shared <sha256> <path>    object between --start-lib and --end-lib, a
//   stub <sha256> <path>      shared library, a stub library; the n-th is
//                             file n, from 0
//   missing <spec>            a `-l<name>` the search did not find, or a path
//                             that could not be read
//   name <how> <symbol>       each name a loaded object (or LTO's output)
//                             references undefined, or that -u, --export,
//                             --entry, -wrap, a libcall, a stub library or the
//                             linker's own undefined globals look up (every
//                             path that can extract an archive member); <how>:
//     obj=<i>                 loaded input i, no member of a listed file,
//                             defines it
//     member=<f>:<i>          input i, a member of file f (an archive, or a
//                             --start-lib object), defines it
//     import=<f>              shared library f exports it, and the module
//                             imports it from there
//     lto                     LTO's output defines it and no bitcode input did
//                             before LTO (a libcall LTO created)
//     linker                  the linker synthesizes it
//     lazy                    a member of a listed archive defines it and the
//                             link did not extract it (a libcall lookup, which
//                             extracts only bitcode, or a link that stopped)
//     weak                    unresolved, and every reference is weak
//     undefined               unresolved: an error of a failed link, or an
//                             import the link allows (-shared, --allow-undefined,
//                             --unresolved-symbols=import-dynamic)
namespace {
struct LinkRecordFile {
  std::string kind, sha, path;
  const InputFile *file = nullptr; // a shared or stub library's InputFile
};
struct LinkRecordState {
  bool on = false;
  std::string dir, build, nonce, package, begun, writer;
  std::vector<LinkRecordFile> files;
  std::vector<std::string> missing;
  std::set<std::string> roots;
  // review r2 (F2): BitcodeCompiler::add moves each BitcodeFile's
  // lto::InputFile away, so what the record needs of bitcode is taken first
  struct Bitcode {
    std::string sha;
    std::vector<std::string> undefined, defined;
  };
  std::map<const InputFile *, Bitcode> bitcode;
  // review r2 (F3): LTO's output objects, which no input names; every other
  // object in ctx.objectFiles was loaded, members LTO's output extracted too
  std::set<const InputFile *> ltoOutputs;
  // the bitcode input that defined each name before LTO replaced it
  std::map<std::string, const InputFile *> bitcodeDefiner;
  // weak undefined functions handleWeakUndefines replaced with a trap stub
  std::set<std::string> weakStubbed;
};
} // namespace
static LinkRecordState linkRecord;

static const char *const linkRecordDirEnv = "FIREBOX_LINK_RECORD_DIR";
static const char *const linkRecordBuildEnv = "FIREBOX_LINK_BUILD_ID";
static const char *const linkRecordPackageEnv = "FIREBOX_LINK_RECORD_PACKAGE";

static std::string linkRecordDigest(StringRef bytes) {
  return toHex(SHA256::hash(arrayRefFromStringRef(bytes)), /*LowerCase=*/true);
}

// One word, so each header line has one parse.
static bool isLinkRecordWord(StringRef s) {
  return !s.empty() &&
         llvm::all_of(s, [](char c) { return isPrint(c) && c != ' '; });
}

// A build id names a directory beside `defines` and `.pending`.
static bool isLinkRecordBuildId(StringRef s) {
  return !s.empty() && s.front() != '.' && s != "defines" &&
         llvm::all_of(s, [](char c) {
           return isAlnum(c) || c == '.' || c == '_' || c == '-' || c == '+';
         });
}

// $FIREBOX_LINK_RECORD_DIR/../begin is R4b's begin marker of this build.
static bool linkRecordBuildBegun(StringRef dir, StringRef build) {
  SmallString<256> begin(dir);
  path::append(begin, "..", "begin");
  auto mb = MemoryBuffer::getFile(begin, /*IsText=*/true);
  if (!mb)
    return false;
  SmallVector<StringRef, 8> lines;
  (*mb)->getBuffer().split(lines, '\n', /*MaxSplit=*/8);
  return lines.size() > 2 && lines[0] == "firebox-build-begin 1" &&
         llvm::is_contained(ArrayRef(lines).drop_front().drop_back(),
                            ("build " + build).str());
}

static void beginLinkRecord(const char *argv0) {
  linkRecord = LinkRecordState();
  std::optional<std::string> dir = sys::Process::GetEnv(linkRecordDirEnv);
  std::optional<std::string> build = sys::Process::GetEnv(linkRecordBuildEnv);
  if (!dir || dir->empty() || !build || build->empty() ||
      !linkRecordBuildBegun(*dir, *build))
    return;
  std::string package =
      sys::Process::GetEnv(linkRecordPackageEnv).value_or("");
  if (!path::is_absolute(*dir)) {
    error(Twine(linkRecordDirEnv) + "=" + *dir +
          " must be an absolute directory (firebox#B16)");
    return;
  }
  if (!isLinkRecordBuildId(*build)) {
    error(Twine(linkRecordBuildEnv) + "=" + *build +
          " is no build id: letters, digits and ._+- only, not starting with "
          "'.', not 'defines' (firebox#B16)");
    return;
  }
  if (!isLinkRecordWord(package)) {
    error(Twine(linkRecordDirEnv) + " and " + linkRecordBuildEnv +
          " are set, so " + linkRecordPackageEnv +
          " must name the recipe's package (one word)");
    return;
  }
  uint8_t raw[16];
  if (std::error_code ec = getRandomBytes(raw, sizeof(raw))) {
    error("firebox link record: no random nonce: " + ec.message());
    return;
  }
  SmallString<256> buildDir(*dir), pending(*dir), defines(*dir);
  path::append(buildDir, *build);
  path::append(pending, ".pending");
  path::append(defines, "defines");
  for (const SmallString<256> &d : {buildDir, pending, defines})
    if (std::error_code ec = fs::create_directories(d)) {
      error("firebox link record: cannot create " + d + ": " + ec.message());
      return;
    }
  linkRecord.dir = *dir;
  linkRecord.build = *build;
  linkRecord.package = package;
  linkRecord.nonce = toHex(raw, /*LowerCase=*/true);
  SmallString<256> begun(buildDir);
  path::append(begun, linkRecord.nonce + ".link");
  int fd;
  if (std::error_code ec =
          fs::openFileForWrite(begun, fd, fs::CD_CreateNew, fs::OF_None)) {
    error("firebox link record: cannot create " + begun + ": " + ec.message());
    return;
  }
  sys::Process::SafelyCloseFileDescriptor(fd);
  linkRecord.begun = std::string(begun);
  // the writer's identity: its executable's bytes, and its version line
  std::string exe = sys::fs::getMainExecutable(
      argv0, reinterpret_cast<void *>(&beginLinkRecord));
  std::string exeSha = "none";
  if (!exe.empty())
    if (auto mb = MemoryBuffer::getFile(exe, /*IsText=*/false,
                                        /*RequiresNullTerminator=*/false))
      exeSha = linkRecordDigest((*mb)->getBuffer());
  std::string version = getLLDVersion();
  std::replace(version.begin(), version.end(), '\n', ' ');
  linkRecord.writer = "writer " + exeSha + " " +
                      (exe.empty() ? std::string(argv0) : exe) +
                      "\nversion " + version + "\n";
  linkRecord.on = true;
}

// Write `bytes` to `to` by write-then-rename through <dir>/.pending/.
static bool writeLinkRecordFile(StringRef to, StringRef bytes) {
  SmallString<256> model(linkRecord.dir), tmp;
  path::append(model, ".pending", "%%%%%%%%%%%%%%%%.tmp");
  int fd;
  if (std::error_code ec = fs::createUniqueFile(model, fd, tmp)) {
    error("firebox link record: cannot create a file in " +
          path::parent_path(model) + ": " + ec.message());
    return false;
  }
  {
    raw_fd_ostream os(fd, /*shouldClose=*/true);
    os << bytes;
    os.close();
    if (os.has_error()) {
      os.clear_error();
      fs::remove(tmp);
      error("firebox link record: cannot write " + tmp);
      return false;
    }
  }
  if (std::error_code ec = fs::rename(tmp, to)) {
    fs::remove(tmp);
    error("firebox link record: cannot file " + to + ": " + ec.message());
    return false;
  }
  return true;
}

// `lines` then the `end` line that seals them.
static std::string sealLinkRecord(std::string text, size_t lines) {
  return text + "end " + std::to_string(lines) + " " +
         linkRecordDigest(text) + "\n";
}

static const LinkRecordState::Bitcode *linkRecordBitcode(BitcodeFile *f) {
  auto it = linkRecord.bitcode.find(f);
  if (it != linkRecord.bitcode.end())
    return &it->second;
  if (!f->obj)
    return nullptr;
  LinkRecordState::Bitcode &b = linkRecord.bitcode[f];
  b.sha = linkRecordDigest(f->obj->getFileBuffer().getBuffer());
  for (const lto::InputFile::Symbol &sym : f->obj->symbols()) {
    if (sym.isUndefined())
      b.undefined.push_back(std::string(sym.getName()));
    else if (sym.isGlobal())
      b.defined.push_back(std::string(sym.getName()));
  }
  return &b;
}

// Called once when the link ends: by link() after linkerMain returns, or by
// exitLld (`exiting`) when a fatal error ends the process first.
static void finishLinkRecord(bool exiting) {
  if (!linkRecord.on)
    return;
  linkRecord.on = false;
  const LinkRecordState &r = linkRecord;
  bool ok = !exiting && errorCount() == 0;
  std::string output = "none";
  if (ok && ctx.arg.outputFile != "-")
    if (auto mb = MemoryBuffer::getFile(ctx.arg.outputFile, /*IsText=*/false,
                                        /*RequiresNullTerminator=*/false))
      output = linkRecordDigest((*mb)->getBuffer());

  std::string body;
  raw_string_ostream os(body);
  size_t lines = 0;

  // inputs, in load order; each one's defined names go to its sidecar
  std::map<const InputFile *, size_t> inputIndex;
  std::map<std::string, std::vector<std::string>> sidecars;
  auto addInput = [&](const InputFile *f, const std::string &sha,
                      std::vector<std::string> defined) {
    inputIndex.emplace(f, inputIndex.size());
    os << "input " << sha << ' ' << toString(f) << '\n';
    ++lines;
    llvm::sort(defined);
    defined.erase(std::unique(defined.begin(), defined.end()), defined.end());
    sidecars.emplace(sha, std::move(defined));
  };
  for (ObjFile *f : ctx.objectFiles) {
    if (r.ltoOutputs.count(f))
      continue;
    const WasmObjectFile *obj = f->getWasmObj();
    std::vector<std::string> defined;
    for (const SymbolRef &sym : obj->symbols()) {
      const WasmSymbol &ws = obj->getWasmSymbol(sym.getRawDataRefImpl());
      if (ws.isDefined() && !ws.isBindingLocal() &&
          ws.Info.Kind != llvm::wasm::WASM_SYMBOL_TYPE_SECTION)
        defined.push_back(std::string(ws.Info.Name));
    }
    addInput(f, linkRecordDigest(obj->getMemoryBufferRef().getBuffer()),
             std::move(defined));
  }
  for (BitcodeFile *f : ctx.bitcodeFiles)
    if (const LinkRecordState::Bitcode *b = linkRecordBitcode(f))
      addInput(f, b->sha, b->defined);

  // every file on the line but loose objects, in line order
  std::map<std::string, size_t> memberOf, lazyOf; // path -> file index
  std::map<const InputFile *, size_t> fileIndex;
  for (size_t i = 0; i < r.files.size(); ++i) {
    const LinkRecordFile &f = r.files[i];
    os << f.kind << ' ' << f.sha << ' ' << f.path << '\n';
    ++lines;
    if (f.kind == "archive" || f.kind == "whole-archive")
      memberOf.emplace(f.path, i);
    else if (f.kind == "lazy")
      lazyOf.emplace(f.path, i);
    if (f.file)
      fileIndex.emplace(f.file, i);
  }
  for (const std::string &spec : r.missing) {
    os << "missing " << spec << '\n';
    ++lines;
  }

  std::set<std::string> names = r.roots;
  for (ObjFile *f : ctx.objectFiles) {
    const WasmObjectFile *obj = f->getWasmObj();
    for (const SymbolRef &sym : obj->symbols()) {
      const WasmSymbol &ws = obj->getWasmSymbol(sym.getRawDataRefImpl());
      if (ws.isUndefined())
        names.insert(std::string(ws.Info.Name));
    }
  }
  for (BitcodeFile *f : ctx.bitcodeFiles)
    if (const LinkRecordState::Bitcode *b = linkRecordBitcode(f))
      names.insert(b->undefined.begin(), b->undefined.end());
  for (StubFile *f : ctx.stubFiles)
    for (auto &[name, deps] : f->symbolDependencies)
      for (StringRef dep : deps)
        names.insert(std::string(dep));
  auto how = [&](const std::string &name) -> std::string {
    if (r.weakStubbed.count(name))
      return "weak";
    Symbol *sym = symtab->find(name);
    if (!sym)
      return "undefined";
    if (sym->isLazy())
      return "lazy";
    if (sym->isUndefined())
      return sym->isWeak() ? "weak" : "undefined";
    const InputFile *file = sym->getFile();
    if (!file)
      return "linker";
    if (isa<SharedFile>(file)) {
      auto it = fileIndex.find(file);
      return it == fileIndex.end() ? "undefined"
                                   : "import=" + std::to_string(it->second);
    }
    if (r.ltoOutputs.count(file)) {
      auto it = r.bitcodeDefiner.find(name);
      if (it == r.bitcodeDefiner.end())
        return "lto";
      file = it->second;
    }
    auto in = inputIndex.find(file);
    if (in == inputIndex.end())
      return "lto";
    std::string i = std::to_string(in->second);
    if (!file->archiveName.empty()) {
      if (auto m = memberOf.find(file->archiveName); m != memberOf.end())
        return "member=" + std::to_string(m->second) + ":" + i;
    } else if (auto l = lazyOf.find(std::string(file->getName()));
               l != lazyOf.end()) {
      return "member=" + std::to_string(l->second) + ":" + i;
    }
    return "obj=" + i;
  };
  for (const std::string &name : names) {
    os << "name " << how(name) << ' ' << name << '\n';
    ++lines;
  }

  // the sidecars first, so a record never names one that is not there
  for (auto &[sha, defined] : sidecars) {
    SmallString<256> to(r.dir);
    path::append(to, "defines", sha);
    if (fs::exists(to))
      continue;
    std::string text;
    for (const std::string &name : defined)
      text += name + "\n";
    if (!writeLinkRecordFile(to, sealLinkRecord(text, defined.size())))
      return;
  }
  std::string head = "firebox-link-record 3\nbuild " + r.build + "\nlink " +
                     r.nonce + "\npackage " + r.package + "\n" + r.writer +
                     "status " +
                     (ok ? "ok" : "failed") + "\noutput " + output + "\n";
  SmallString<256> to(r.dir);
  path::append(to, r.build, r.nonce + ".rec");
  if (writeLinkRecordFile(to, sealLinkRecord(head + body, lines)))
    fs::remove(r.begun);
}

// FIREBOX PATCH (firebox#B16 P1-4, R4a): on a Firebox Linux recipe link the
// clang driver passes --firebox-refuse-legacy-members=<sysroot>, and the link
// fails on a member it loaded from an archive in a legacy-family directory: a
// linux module must not hold a legacy object. The test is exact equality of
// the archive's directory with one of /lib, /usr/lib and /usr/local/lib (bare
// and under the sysroot) or a legacy multiarch subdirectory of one, so
// .../wasm32-linux-muslfirebox is not refused for lying under /usr/local/lib.
// (Moved here from the clang driver's record job, which R4a retired: a refused
// link is now a failed link, and recorded as one.)
static std::optional<std::string> refuseLegacySysroot;

static std::string fireboxCanonicalDir(StringRef dir) {
  SmallString<256> abs(dir);
  fs::make_absolute(abs);
  path::remove_dots(abs, /*remove_dot_dot=*/true);
  SmallString<256> real;
  if (!fs::real_path(abs, real))
    return std::string(real);
  return std::string(abs);
}

static bool isFireboxLegacyLibDir(StringRef dir, StringRef sysroot) {
  std::string canon = fireboxCanonicalDir(dir);
  StringRef parent = path::parent_path(canon);
  StringRef leaf = path::filename(canon);
  // a multiarch directory's LTO subdirectory (<dir>/llvm-lto/<version>, which
  // the driver searches under LTO) belongs to that directory's family
  if (path::filename(parent) == "llvm-lto")
    return isFireboxLegacyLibDir(path::parent_path(parent), sysroot);
  // a legacy multiarch leaf: any wasm triple but the Firebox Linux ones
  bool legacyLeaf = (leaf.starts_with("wasm32-") || leaf.starts_with("wasm64-")) &&
                    !leaf.ends_with("-linux-muslfirebox");
  for (const char *base : {"/lib", "/usr/lib", "/usr/local/lib"})
    for (const std::string &legacy :
         {fireboxCanonicalDir(base),
          fireboxCanonicalDir((sysroot.empty() ? "/" : sysroot).str() + base)})
      if (canon == legacy || (legacyLeaf && parent == legacy))
        return true;
  return false;
}

static void refuseLegacyMembers() {
  if (!refuseLegacySysroot)
    return;
  auto check = [](const InputFile *f) {
    if (f->archiveName.empty())
      return;
    StringRef dir = path::parent_path(f->archiveName);
    if (isFireboxLegacyLibDir(dir, *refuseLegacySysroot))
      error("refusing a Firebox Linux link of " + toString(f) +
            ", an archive member from the legacy-family directory " + dir +
            " (firebox#B16)");
  };
  for (ObjFile *f : ctx.objectFiles)
    check(f);
  for (BitcodeFile *f : ctx.bitcodeFiles)
    check(f);
}

void LinkerDriver::addFile(StringRef path) {
  std::optional<MemoryBufferRef> buffer = readFile(path);
  if (!buffer) {
    if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R4a)
      linkRecord.missing.push_back(std::string(path));
    return;
  }
  MemoryBufferRef mbref = *buffer;

  switch (identify_magic(mbref.getBuffer())) {
  case file_magic::archive: {
    SmallString<128> importFile = path;
    path::replace_extension(importFile, ".imports");
    if (fs::exists(importFile))
      readImportFile(importFile.str());

    if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R)
      linkRecord.files.push_back({inWholeArchive ? "whole-archive" : "archive",
                                  linkRecordDigest(mbref.getBuffer()),
                                  std::string(path)});

    auto members = getArchiveMembers(mbref);

    // Handle -whole-archive.
    if (inWholeArchive) {
      for (const auto &[m, offset] : members) {
        auto *object = createObjectFile(m, path, offset);
        files.push_back(object);
      }

      return;
    }

    std::unique_ptr<Archive> file =
        CHECK(Archive::create(mbref), path + ": failed to parse archive");

    for (const auto &[m, offset] : members) {
      auto magic = identify_magic(m.getBuffer());
      if (magic == file_magic::wasm_object || magic == file_magic::bitcode)
        files.push_back(createObjectFile(m, path, offset, true));
      else
        warn(path + ": archive member '" + m.getBufferIdentifier() +
             "' is neither Wasm object file nor LLVM bitcode");
    }

    return;
  }
  case file_magic::bitcode:
  case file_magic::wasm_object: {
    auto obj = createObjectFile(mbref, "", 0, inLib);
    // FIREBOX PATCH (firebox#B16 R): a --start-lib object and a shared
    // library are files on the line; a loose object is an input once loaded
    if (linkRecord.on && (inLib || isa<SharedFile>(obj)))
      linkRecord.files.push_back({isa<SharedFile>(obj) ? "shared" : "lazy",
                                  linkRecordDigest(mbref.getBuffer()),
                                  std::string(path), obj});
    if (ctx.arg.isStatic && isa<SharedFile>(obj)) {
      error("attempted static link of dynamic object " + path);
      break;
    }
    if (auto *so = dyn_cast<SharedFile>(obj))
      so->isNeeded = !asNeeded; // FIREBOX PATCH (firebox#4AK)
    files.push_back(obj);
    break;
  }
  case file_magic::unknown:
    if (mbref.getBuffer().starts_with("#STUB")) {
      files.push_back(make<StubFile>(mbref));
      if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R)
        linkRecord.files.push_back({"stub", linkRecordDigest(mbref.getBuffer()),
                                    std::string(path), files.back()});
      break;
    }
    [[fallthrough]];
  default:
    error("unknown file type: " + mbref.getBufferIdentifier());
  }
}

static std::optional<std::string> findFromSearchPaths(StringRef path) {
  for (StringRef dir : ctx.arg.searchPaths)
    if (std::optional<std::string> s = findFile(dir, path))
      return s;
  return std::nullopt;
}

// This is for -l<basename>. We'll look for lib<basename>.a from
// search paths.
// FIREBOX PATCH (firebox#QET): whether the shared library at `path` is of the
// Firebox legacy family, which a Linux process cannot load: it needs that
// family's libc (libc.so or libc-g<generation>.so), or is it. As ELF lld skips
// a library of another machine, a Linux link passes it over and searches on.
static bool isLegacyFamilyLibrary(StringRef path) {
  auto isLegacyLibc = [](StringRef name) {
    return name == "libc.so" ||
           (name.starts_with("libc-g") && name.ends_with(".so"));
  };
  if (isLegacyLibc(path::filename(path)))
    return true;
  auto mb = MemoryBuffer::getFile(path);
  if (!mb || identify_magic((*mb)->getBuffer()) != file_magic::wasm_object)
    return false;
  Expected<std::unique_ptr<ObjectFile>> obj =
      ObjectFile::createWasmObjectFile((*mb)->getMemBufferRef());
  if (!obj) {
    consumeError(obj.takeError());
    return false;
  }
  return any_of(cast<WasmObjectFile>(**obj).dylinkInfo().Needed, isLegacyLibc);
}

static std::optional<std::string> searchLibraryBaseName(StringRef name) {
  bool isLinux = ctx.arg.fireboxLinux;
  for (StringRef dir : ctx.arg.searchPaths) {
    if (!ctx.arg.isStatic)
      if (std::optional<std::string> s = findFile(dir, "lib" + name + ".so")) {
        if (!isLinux || !isLegacyFamilyLibrary(*s))
          return s;
        log("skipping " + *s + ": a library of the legacy libc family");
      }
    if (std::optional<std::string> s = findFile(dir, "lib" + name + ".a"))
      return s;
  }
  return std::nullopt;
}

// This is for -l<namespec>.
static std::optional<std::string> searchLibrary(StringRef name) {
  if (name.starts_with(":"))
    return findFromSearchPaths(name.substr(1));
  return searchLibraryBaseName(name);
}

// FIREBOX PATCH (firebox#25T): the Linux family's libc provider, under the
// name its modules record in NEEDED (the ld-musl-<arch>.so.1 analogue).
static StringRef gnuDialectLibcProvider() {
  return ctx.arg.is64.value_or(false) ? "libc.musl-wasm64.so.1"
                                      : "libc.musl-wasm32.so.1";
}

// Add a given library by searching it from input search paths.
void LinkerDriver::addLibrary(StringRef name) {
  // FIREBOX PATCH (firebox#25T, #4PH): a dynamic -lc is the family's libc
  // provider when a search directory holds one, as -lc on a musl Linux finds
  // libc.so, the development link to libc.musl-<arch>.so.1. The multiarch
  // directory holds the provider under its runtime name only, and only a
  // linux-family link searches it, so a link of any other family finds no
  // provider here and -lc means what it always did. Every spelling of a linux
  // link resolves -lc so: a direct `ld ... -lc`, and the muslfirebox driver's
  // own link, which names libc as `-lc` as a Linux driver does (#4PH: build
  // systems read libc's name off the driver's verbose link line).
  if (name == "c" && !ctx.arg.isStatic)
    if (std::optional<std::string> path =
            findFromSearchPaths(gnuDialectLibcProvider())) {
      addFile(saver().save(*path));
      return;
    }
  if (std::optional<std::string> path = searchLibrary(name))
    addFile(saver().save(*path));
  else {
    if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R4a)
      linkRecord.missing.push_back("-l" + std::string(name));
    error("unable to find library -l" + name, ErrorTag::LibNotFound, {name});
  }
}

void LinkerDriver::createFiles(opt::InputArgList &args) {
  std::vector<std::tuple<bool, bool, bool>> states;
  for (auto *arg : args) {
    switch (arg->getOption().getID()) {
    case OPT_library:
      addLibrary(arg->getValue());
      break;
    case OPT_INPUT:
      addFile(arg->getValue());
      break;
    case OPT_Bstatic:
      ctx.arg.isStatic = true;
      break;
    case OPT_Bdynamic:
      if (!ctx.arg.relocatable)
        ctx.arg.isStatic = false;
      break;
    case OPT_whole_archive:
      inWholeArchive = true;
      break;
    case OPT_no_whole_archive:
      inWholeArchive = false;
      break;
    case OPT_start_lib:
      if (inLib)
        error("nested --start-lib");
      inLib = true;
      break;
    case OPT_end_lib:
      if (!inLib)
        error("stray --end-lib");
      inLib = false;
      break;
    case OPT_as_needed: // FIREBOX PATCH (firebox#4AK)
      asNeeded = true;
      break;
    case OPT_no_as_needed:
      asNeeded = false;
      break;
    case OPT_push_state: // FIREBOX PATCH (firebox#GAZ)
      states.emplace_back(asNeeded, ctx.arg.isStatic, inWholeArchive);
      break;
    case OPT_pop_state:
      if (states.empty()) {
        error("unbalanced --push-state/--pop-state");
        break;
      }
      std::tie(asNeeded, ctx.arg.isStatic, inWholeArchive) = states.back();
      states.pop_back();
      break;
    }
  }
  // FIREBOX PATCH (firebox#25T): what the loader supplies to every dynamic
  // module, as ld.so supplies its own symbols: the __c_longjmp and
  // __cpp_exception tags, named in the family's wasm-ld stub library. The
  // muslfirebox driver adds it to every dynamic link (#B16 L10); the dialect
  // finds it in its default directories, so a direct `ld` link of an object
  // that uses setjmp or C++ exceptions imports the tags as a driver link
  // does. A stub entry imports a name only when the module references it.
  if (ctx.arg.gnuDialect && !ctx.arg.relocatable &&
      (ctx.arg.pie || ctx.arg.shared) && !files.empty())
    if (std::optional<std::string> stub =
            findFromSearchPaths("firebox-loader.stub"))
      addFile(saver().save(*stub));
  if (files.empty() && errorCount() == 0)
    error("no input files");
}

static StringRef getAliasSpelling(opt::Arg *arg) {
  if (const opt::Arg *alias = arg->getAlias())
    return alias->getSpelling();
  return arg->getSpelling();
}

static std::pair<StringRef, StringRef> getOldNewOptions(opt::InputArgList &args,
                                                        unsigned id) {
  auto *arg = args.getLastArg(id);
  if (!arg)
    return {"", ""};

  StringRef s = arg->getValue();
  std::pair<StringRef, StringRef> ret = s.split(';');
  if (ret.second.empty())
    error(getAliasSpelling(arg) + " expects 'old;new' format, but got " + s);
  return ret;
}

// Parse options of the form "old;new[;extra]".
static std::tuple<StringRef, StringRef, StringRef>
getOldNewOptionsExtra(opt::InputArgList &args, unsigned id) {
  auto [oldDir, second] = getOldNewOptions(args, id);
  auto [newDir, extraDir] = second.split(';');
  return {oldDir, newDir, extraDir};
}

static StringRef getEntry(opt::InputArgList &args) {
  auto *arg = args.getLastArg(OPT_entry, OPT_no_entry);
  if (!arg) {
    if (args.hasArg(OPT_relocatable))
      return "";
    if (args.hasArg(OPT_shared))
      return "__wasm_call_ctors";
    return "_start";
  }
  if (arg->getOption().getID() == OPT_no_entry)
    return "";
  return arg->getValue();
}

// Determines what we should do if there are remaining unresolved
// symbols after the name resolution.
static UnresolvedPolicy getUnresolvedSymbolPolicy(opt::InputArgList &args) {
  UnresolvedPolicy errorOrWarn = args.hasFlag(OPT_error_unresolved_symbols,
                                              OPT_warn_unresolved_symbols, true)
                                     ? UnresolvedPolicy::ReportError
                                     : UnresolvedPolicy::Warn;

  // FIREBOX PATCH (firebox#E2H, #4AK): --no-undefined and -z defs are GNU
  // ld's spellings of report-all, and -z undefs of leaving undefined symbols
  // to the loader (import-dynamic, which is what an ELF output does with
  // them). As in ELF lld, all of them and --unresolved-symbols are one
  // setting and the last one on the command line wins, so a Linux build's
  // `-Wl,-z,defs` overrides a compiler driver's -shared default of
  // import-dynamic, which the driver places before the user's arguments.
  //
  // FIREBOX PATCH (firebox#H3V): in the family's GNU dialect, -shared leaves
  // undefined symbols to the loader by default, as GNU ld and ELF lld do
  // (only -z defs / --no-undefined refuse them), so a bare `ld -shared`
  // links what `cc -shared` links.
  UnresolvedPolicy policy = ctx.arg.gnuDialect && args.hasArg(OPT_shared)
                                ? UnresolvedPolicy::ImportDynamic
                                : errorOrWarn;
  for (opt::Arg *arg : args) {
    switch (arg->getOption().getID()) {
    case OPT_unresolved_symbols: {
      StringRef s = arg->getValue();
      if (s == "ignore-all")
        policy = UnresolvedPolicy::Ignore;
      else if (s == "import-dynamic")
        policy = UnresolvedPolicy::ImportDynamic;
      else if (s == "report-all")
        policy = errorOrWarn;
      else
        error("unknown --unresolved-symbols value: " + s);
      break;
    }
    case OPT_no_undefined:
      policy = errorOrWarn;
      break;
    case OPT_z: {
      StringRef v = arg->getValue();
      if (v == "defs")
        policy = errorOrWarn;
      else if (v == "undefs")
        policy = UnresolvedPolicy::ImportDynamic;
      else
        break;
      arg->claim();
      break;
    }
    }
  }
  return policy;
}

// Parse --build-id or --build-id=<style>. We handle "tree" as a
// synonym for "sha1" because all our hash functions including
// -build-id=sha1 are actually tree hashes for performance reasons.
static std::pair<BuildIdKind, SmallVector<uint8_t, 0>>
getBuildId(opt::InputArgList &args) {
  auto *arg = args.getLastArg(OPT_build_id, OPT_build_id_eq);
  if (!arg)
    return {BuildIdKind::None, {}};

  if (arg->getOption().getID() == OPT_build_id)
    return {BuildIdKind::Fast, {}};

  StringRef s = arg->getValue();
  if (s == "fast")
    return {BuildIdKind::Fast, {}};
  if (s == "sha1" || s == "tree")
    return {BuildIdKind::Sha1, {}};
  if (s == "uuid")
    return {BuildIdKind::Uuid, {}};
  if (s.starts_with("0x"))
    return {BuildIdKind::Hexstring, parseHex(s.substr(2))};

  if (s != "none")
    error("unknown --build-id style: " + s);
  return {BuildIdKind::None, {}};
}

// FIREBOX PATCH (firebox#4AK): GNU ld version scripts (--version-script).
//
// What a version script means on wasm. A script does two things on ELF: it
// sets which defined symbols the output exports (`global:` keeps a symbol in
// the dynamic symbol table, `local:` takes it out), and it tags each exported
// symbol with a version node (VERS_1.0 { ... }). The first has an exact wasm
// meaning, and wasm-ld implements it: a symbol a script makes local is hidden,
// so the module does not export it and its own references to it bind locally,
// as ELF's do. The second has no wasm equivalent: dylink.0 has no version
// tables, and the Firebox loader binds imports by name. Version node names (and
// their parent lists) are therefore parsed and dropped. Lookup by name is what
// ELF gives an unversioned reference, so a program binds the same definitions
// it would on Linux; what is lost is ld.so's load-time check that the library
// provides the version a program was linked against. What cannot be honored is
// a library that defines one name at SEVERAL versions (`foo@V1` and `foo@@V2`,
// from .symver or an asm label): wasm has one export per name, so a defined
// symbol named for a version in the script is an error, not a guess.
//
// The grammar and the precedence are ELF lld's (ELF/ScriptParser.cpp and
// SymbolTable::scanVersionScript): exact names first, then wildcards with the
// last version node winning, then `*`, lowest.
namespace {
class VersionScriptParser {
public:
  VersionScriptParser(MemoryBufferRef mb) : mb(mb), s(mb.getBuffer()) {}
  void parse();

private:
  StringRef next();
  StringRef peek();
  bool consume(StringRef tok);
  void expect(StringRef tok);
  void setError(const Twine &msg);
  bool atEOF();
  void readSymbols(Config::VersionDefinition &def);
  void readExtern(SmallVectorImpl<Config::VersionPattern> &out);
  Config::VersionPattern makePattern(StringRef tok, bool isExternCpp);

  MemoryBufferRef mb;
  StringRef s;
  StringRef peeked;
  bool havePeeked = false;
  bool failed = false;
};
} // namespace

void VersionScriptParser::setError(const Twine &msg) {
  if (failed)
    return;
  failed = true;
  size_t line = StringRef(mb.getBufferStart(), s.data() - mb.getBufferStart())
                    .count('\n');
  error(mb.getBufferIdentifier() + ":" + Twine(line + 1) + ": " + msg);
}

bool VersionScriptParser::atEOF() { return failed || peek().empty(); }

StringRef VersionScriptParser::peek() {
  if (havePeeked)
    return peeked;
  havePeeked = true;
  peeked = "";
  for (;;) {
    if (s.starts_with("/*")) {
      size_t e = s.find("*/", 2);
      if (e == StringRef::npos) {
        setError("unclosed comment in a version script");
        s = "";
        return peeked;
      }
      s = s.substr(e + 2);
      continue;
    }
    if (s.starts_with("#")) {
      size_t e = s.find('\n');
      s = e == StringRef::npos ? StringRef() : s.substr(e + 1);
      continue;
    }
    StringRef t = s.ltrim();
    if (t.size() == s.size())
      break;
    s = t;
  }
  if (s.empty())
    return peeked;
  // A quoted token keeps its quotes: quoted patterns are literal, not globs.
  if (s.starts_with("\"")) {
    size_t e = s.find('"', 1);
    if (e == StringRef::npos) {
      setError("unclosed quote");
      s = "";
      return peeked;
    }
    peeked = s.take_front(e + 1);
    s = s.substr(e + 1);
    return peeked;
  }
  // ELF lld's VersionNode token: `:` ends a token unless it is a C++ `::`.
  static constexpr StringRef chars =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
      "0123456789_.$/\\~=+[]*?-!^";
  size_t pos = 0;
  while (pos != s.size()) {
    if (s[pos] == ':') {
      if (pos + 1 != s.size() && s[pos + 1] == ':') {
        pos += 2;
        continue;
      }
      break;
    }
    if (!chars.contains(s[pos]))
      break;
    ++pos;
  }
  if (pos == 0)
    pos = 1;
  peeked = s.take_front(pos);
  s = s.substr(pos);
  return peeked;
}

StringRef VersionScriptParser::next() {
  StringRef tok = peek();
  havePeeked = false;
  return tok;
}

bool VersionScriptParser::consume(StringRef tok) {
  if (failed || peek() != tok)
    return false;
  next();
  return true;
}

void VersionScriptParser::expect(StringRef tok) {
  if (failed)
    return;
  StringRef got = next();
  if (got != tok)
    setError(tok + " expected, but got " + (got.empty() ? "EOF" : got));
}

Config::VersionPattern VersionScriptParser::makePattern(StringRef tok,
                                                        bool isExternCpp) {
  bool quoted = tok.size() >= 2 && tok.starts_with("\"") && tok.ends_with("\"");
  StringRef name = quoted ? tok.substr(1, tok.size() - 2) : tok;
  return {saver().save(name), isExternCpp,
          !quoted && name.find_first_of("?*[") != StringRef::npos};
}

// extern "C++" { ns::*; "f(int)"; };  (the last `;` inside is optional)
void VersionScriptParser::readExtern(
    SmallVectorImpl<Config::VersionPattern> &out) {
  StringRef lang = next();
  bool isCxx = lang == "\"C++\"";
  if (!isCxx && lang != "\"C\"") {
    setError("unknown language in extern: " + lang);
    return;
  }
  expect("{");
  while (!atEOF()) {
    if (consume("}"))
      return;
    out.push_back(makePattern(next(), isCxx));
    if (consume("}"))
      return;
    expect(";");
  }
  setError("unexpected EOF in extern block");
}

// Reads the patterns of one node, through its closing `}`.
void VersionScriptParser::readSymbols(Config::VersionDefinition &def) {
  SmallVectorImpl<Config::VersionPattern> *v = &def.globals;
  while (!atEOF()) {
    if (consume("}"))
      return;
    StringRef tok = next();
    if (tok == "extern") {
      readExtern(*v);
    } else {
      if (tok == "local" && consume(":")) {
        v = &def.locals;
        continue;
      }
      if (tok == "global" && consume(":")) {
        v = &def.globals;
        continue;
      }
      v->push_back(makePattern(tok, false));
    }
    expect(";");
  }
  setError("unexpected EOF in version node");
}

void VersionScriptParser::parse() {
  if (consume("{")) {
    // Anonymous: visibility only, no version node.
    Config::VersionDefinition def;
    readSymbols(def);
    expect(";");
    ctx.arg.versionDefinitions.push_back(std::move(def));
  } else {
    if (atEOF())
      setError("unexpected EOF");
    while (!atEOF() && peek() != "}") {
      StringRef name = next();
      if (name == "{") {
        setError("anonymous version definition is used in combination with "
                 "other version definitions");
        return;
      }
      expect("{");
      Config::VersionDefinition def;
      def.name = saver().save(name);
      readSymbols(def);
      ctx.arg.versionDefinitions.push_back(std::move(def));
      // An optional parent node name: a hint to readers, ignored by ELF's
      // runtime and by lld, and so here.
      if (next() != ";")
        expect(";");
    }
  }
  if (!failed && !peek().empty())
    setError("EOF expected, but got " + peek());
}

static void readVersionScript(StringRef path) {
  if (std::optional<MemoryBufferRef> buf = readFile(path))
    VersionScriptParser(*buf).parse();
}

// Initializes Config members by the command line options.
static void readConfigs(opt::InputArgList &args) {
  ctx.arg.allowMultipleDefinition =
      hasZOption(args, "muldefs") ||
      args.hasFlag(OPT_allow_multiple_definition,
                   OPT_no_allow_multiple_definition, false);
  ctx.arg.bsymbolic = args.hasArg(OPT_Bsymbolic);
  // FIREBOX PATCH (firebox#J38): of -Bsymbolic and -Bsymbolic-functions the
  // last given wins, as in ELF's linker. Only a Firebox Linux link accepts
  // -Bsymbolic-functions (checked once the link is known to be one).
  ctx.arg.bsymbolicFunctions = false;
  if (auto *arg = args.getLastArg(OPT_Bsymbolic, OPT_Bsymbolic_functions)) {
    ctx.arg.bsymbolicFunctions =
        arg->getOption().getID() == OPT_Bsymbolic_functions;
    ctx.arg.bsymbolic = !ctx.arg.bsymbolicFunctions;
  }
  ctx.arg.bsymbolicFunctionsGiven = args.hasArg(OPT_Bsymbolic_functions);
  ctx.arg.checkFeatures =
      args.hasFlag(OPT_check_features, OPT_no_check_features, true);
  ctx.arg.compressRelocations = args.hasArg(OPT_compress_relocations);
  ctx.arg.demangle = args.hasFlag(OPT_demangle, OPT_no_demangle, true);
  ctx.arg.disableVerify = args.hasArg(OPT_disable_verify);
  ctx.arg.emitRelocs = args.hasArg(OPT_emit_relocs);
  ctx.arg.experimentalPic = args.hasArg(OPT_experimental_pic);
  // FIREBOX PATCH (firebox#H3V): dynamic linking is the family's model, not
  // an experiment, and every process has one shared memory that each module
  // imports (the driver passes both for every link it makes; a bare `ld`
  // gets them here). An object built without atomics cannot share it, and
  // the link says so.
  bool gnuShared = ctx.arg.gnuDialect && args.hasArg(OPT_shared);
  // FIREBOX PATCH (firebox#25T): an executable the dialect links is a PIE,
  // the family's dynamic executable, as the muslfirebox driver's default
  // executable is and as GNU ld's default executable is dynamic.
  // -static/-Bstatic keeps wasm-ld's non-PIC link. -no-pie does not
  // (firebox#KGC): the loader places every program at an address the program
  // itself fixes (its data alignment), which is all -no-pie asks for.
  bool gnuPie = ctx.arg.gnuDialect && !gnuShared &&
                !args.hasArg(OPT_relocatable) && !args.hasArg(OPT_Bstatic);
  if (gnuShared || gnuPie)
    ctx.arg.experimentalPic = true;
  ctx.arg.entry = getEntry(args);
  ctx.arg.exportAll = args.hasArg(OPT_export_all);
  ctx.arg.exportTable = args.hasArg(OPT_export_table);
  ctx.arg.growableTable = args.hasArg(OPT_growable_table);
  ctx.arg.noinhibitExec = args.hasArg(OPT_noinhibit_exec);

  if (args.hasArg(OPT_import_memory_with_name)) {
    auto argValue = args.getLastArgValue(OPT_import_memory_with_name);
    if (argValue.contains(','))
      ctx.arg.memoryImport = argValue.split(",");
    else
      ctx.arg.memoryImport = {defaultModule, argValue};
  } else if (args.hasArg(OPT_import_memory)) {
    ctx.arg.memoryImport = {defaultModule, memoryName};
  } else if (gnuPie && !args.hasArg(OPT_export_memory) &&
             !args.hasArg(OPT_export_memory_with_name)) {
    // FIREBOX PATCH (firebox#25T): a main imports the process's one memory,
    // which every module of the process shares (a PIE without it fails to
    // load), as the driver passes --import-memory for every main.
    ctx.arg.memoryImport = {defaultModule, memoryName};
  }

  if (args.hasArg(OPT_export_memory_with_name)) {
    ctx.arg.memoryExport = args.getLastArgValue(OPT_export_memory_with_name);
  } else if (args.hasArg(OPT_export_memory)) {
    ctx.arg.memoryExport = memoryName;
  }

  ctx.arg.sharedMemory = args.hasArg(OPT_shared_memory) || gnuShared || gnuPie;
  ctx.arg.soName = args.getLastArgValue(OPT_soname);
  ctx.arg.fireboxOutputName = args.getLastArgValue(OPT_firebox_output_name);
  ctx.arg.importTable = args.hasArg(OPT_import_table);
  ctx.arg.importUndefined = args.hasArg(OPT_import_undefined);
  ctx.arg.ltoo = args::getInteger(args, OPT_lto_O, 2);
  if (ctx.arg.ltoo > 3)
    error("invalid optimization level for LTO: " + Twine(ctx.arg.ltoo));
  unsigned ltoCgo =
      args::getInteger(args, OPT_lto_CGO, args::getCGOptLevel(ctx.arg.ltoo));
  if (auto level = CodeGenOpt::getLevel(ltoCgo))
    ctx.arg.ltoCgo = *level;
  else
    error("invalid codegen optimization level for LTO: " + Twine(ltoCgo));
  ctx.arg.ltoPartitions = args::getInteger(args, OPT_lto_partitions, 1);
  ctx.arg.ltoObjPath = args.getLastArgValue(OPT_lto_obj_path_eq);
  ctx.arg.ltoDebugPassManager = args.hasArg(OPT_lto_debug_pass_manager);
  ctx.arg.mapFile = args.getLastArgValue(OPT_Map);
  ctx.arg.optimize = args::getInteger(args, OPT_O, 1);
  ctx.arg.outputFile = args.getLastArgValue(OPT_o);
  ctx.arg.relocatable = args.hasArg(OPT_relocatable);
  ctx.arg.rpath = args::getStrings(args, OPT_rpath);
  ctx.arg.gcSections =
      args.hasFlag(OPT_gc_sections, OPT_no_gc_sections, !ctx.arg.relocatable);
  for (auto *arg : args.filtered(OPT_keep_section))
    ctx.arg.keepSections.insert(arg->getValue());
  ctx.arg.mergeDataSegments =
      args.hasFlag(OPT_merge_data_segments, OPT_no_merge_data_segments,
                   !ctx.arg.relocatable);
  ctx.arg.pie = args.hasFlag(OPT_pie, OPT_no_pie, false) || gnuPie;
  ctx.arg.printGcSections =
      args.hasFlag(OPT_print_gc_sections, OPT_no_print_gc_sections, false);
  ctx.arg.saveTemps = args.hasArg(OPT_save_temps);
  ctx.arg.searchPaths = args::getStrings(args, OPT_library_path);
  ctx.arg.shared = args.hasArg(OPT_shared);
  // FIREBOX PATCH: in a Firebox Linux link the output's type is the last of
  // -pie, -no-pie and -shared, as GNU ld takes it: `ld -pie -shared` makes a
  // shared library and `ld -shared -pie` a PIE. The family's driver passes
  // -pie for every program it links, as a Linux driver does, so a -shared
  // that reaches only the linker (-Xlinker -shared, -Wl,-shared) comes after
  // it and makes the library, where wasm-ld (and ELF lld) refused the pair.
  if (args.hasArg(OPT_firebox_linux))
    if (auto *a = args.getLastArg(OPT_pie, OPT_no_pie, OPT_shared)) {
      ctx.arg.shared = a->getOption().matches(OPT_shared);
      // The driver's -pie before a -no-pie marks a dynamic program.
      ctx.arg.pie = !ctx.arg.shared && args.hasArg(OPT_pie);
    }
  ctx.arg.shlibSigCheck = !args.hasArg(OPT_no_shlib_sigcheck);
  ctx.arg.stripAll = args.hasArg(OPT_strip_all);
  ctx.arg.stripDebug = args.hasArg(OPT_strip_debug);
  ctx.arg.stackFirst = args.hasFlag(OPT_stack_first, OPT_no_stack_first, true);
  ctx.arg.trace = args.hasArg(OPT_trace);
  ctx.arg.thinLTOCacheDir = args.getLastArgValue(OPT_thinlto_cache_dir);
  ctx.arg.thinLTOCachePolicy = CHECK(
      parseCachePruningPolicy(args.getLastArgValue(OPT_thinlto_cache_policy)),
      "--thinlto-cache-policy: invalid cache policy");
  ctx.arg.thinLTOEmitImportsFiles = args.hasArg(OPT_thinlto_emit_imports_files);
  ctx.arg.thinLTOEmitIndexFiles = args.hasArg(OPT_thinlto_emit_index_files) ||
                                  args.hasArg(OPT_thinlto_index_only) ||
                                  args.hasArg(OPT_thinlto_index_only_eq);
  ctx.arg.thinLTOIndexOnly = args.hasArg(OPT_thinlto_index_only) ||
                             args.hasArg(OPT_thinlto_index_only_eq);
  ctx.arg.thinLTOIndexOnlyArg = args.getLastArgValue(OPT_thinlto_index_only_eq);
  ctx.arg.thinLTOObjectSuffixReplace =
      getOldNewOptions(args, OPT_thinlto_object_suffix_replace_eq);
  std::tie(ctx.arg.thinLTOPrefixReplaceOld, ctx.arg.thinLTOPrefixReplaceNew,
           ctx.arg.thinLTOPrefixReplaceNativeObject) =
      getOldNewOptionsExtra(args, OPT_thinlto_prefix_replace_eq);
  if (ctx.arg.thinLTOEmitIndexFiles && !ctx.arg.thinLTOIndexOnly) {
    if (args.hasArg(OPT_thinlto_object_suffix_replace_eq))
      error("--thinlto-object-suffix-replace is not supported with "
            "--thinlto-emit-index-files");
    else if (args.hasArg(OPT_thinlto_prefix_replace_eq))
      error("--thinlto-prefix-replace is not supported with "
            "--thinlto-emit-index-files");
  }
  if (!ctx.arg.thinLTOPrefixReplaceNativeObject.empty() &&
      ctx.arg.thinLTOIndexOnlyArg.empty()) {
    error("--thinlto-prefix-replace=old_dir;new_dir;obj_dir must be used with "
          "--thinlto-index-only=");
  }
  ctx.arg.unresolvedSymbols = getUnresolvedSymbolPolicy(args);

  // FIREBOX PATCH (firebox#4AK): GNU ld options with no wasm effect, which
  // are accepted only where GNU ld accepts them.
  //   --enable-new-dtags: DT_RUNPATH rather than DT_RPATH. dylink.0 has one
  //     runtime path, which the loader searches after LD_LIBRARY_PATH and for
  //     the importing module only, which is DT_RUNPATH, so this is already so.
  //     --disable-new-dtags asks for DT_RPATH, searched before
  //     LD_LIBRARY_PATH. The path is still recorded, so the link goes on with
  //     a warning.
  //   --allow-shlib-undefined: wasm-ld never checks the undefined references
  //     of the shared libraries it links against; the loader binds them.
  //     --no-allow-shlib-undefined asks for that check, which wasm-ld does not
  //     have, so it is refused rather than accepted and ignored.
  if (args.hasFlag(OPT_disable_new_dtags, OPT_enable_new_dtags, false))
    warn("--disable-new-dtags: runtime paths are recorded as DT_RUNPATH, which "
         "the loader searches after LD_LIBRARY_PATH");
  // FIREBOX PATCH (firebox#GAZ): a program of the family exports every symbol
  // it defines, so a list of what to export asks for nothing more. For a
  // shared library the list also binds every other symbol locally.
  if (args.hasArg(OPT_dynamic_list) && args.hasArg(OPT_shared))
    error("--dynamic-list is not supported with -shared");
  if (args.hasArg(OPT_no_allow_shlib_undefined))
    error("--no-allow-shlib-undefined is not supported: wasm-ld does not "
          "check the undefined symbols of shared libraries");
  // FIREBOX PATCH (firebox#H3V): --auxiliary / -f NAME makes an ELF shared
  // object an auxiliary filter of NAME (DT_AUXILIARY): ld.so prefers NAME's
  // definitions when NAME loads, and ignores the entry when it does not.
  // dylink.0 has no filters, so the entry is dropped, which is the Linux
  // outcome whenever NAME is not a library (perl's Configure hands a bare
  // `ld` -fstack-protector-strong, which GNU ld reads as `-f
  // stack-protector-strong`); the warning says so for the other case.
  for (auto *arg : args.filtered(OPT_auxiliary))
    warn("--auxiliary " + StringRef(arg->getValue()) +
         " ignored: a wasm module has no auxiliary filters");

  // FIREBOX PATCH (firebox#4AK): GNU ld permits a version script to name a
  // symbol nothing defines; ELF lld's --no-undefined-version refuses it.
  ctx.arg.undefinedVersion =
      args.hasFlag(OPT_undefined_version, OPT_no_undefined_version, true);
  for (auto *arg : args.filtered(OPT_version_script))
    readVersionScript(arg->getValue());
  ctx.arg.whyExtract = args.getLastArgValue(OPT_why_extract);
  errorHandler().verbose = args.hasArg(OPT_verbose);
  LLVM_DEBUG(errorHandler().verbose = true);

  ctx.arg.tableBase = args::getInteger(args, OPT_table_base, 0);
  ctx.arg.globalBase = args::getInteger(args, OPT_global_base, 0);
  ctx.arg.initialHeap = args::getInteger(args, OPT_initial_heap, 0);
  ctx.arg.initialMemory = args::getInteger(args, OPT_initial_memory, 0);
  ctx.arg.maxMemory = args::getInteger(args, OPT_max_memory, 0);
  ctx.arg.noGrowableMemory = args.hasArg(OPT_no_growable_memory);
  ctx.arg.zStackSize =
      args::getZOptionValue(args, OPT_z, "stack-size", WasmDefaultPageSize);
  ctx.arg.pageSize = args::getInteger(args, OPT_page_size, WasmDefaultPageSize);
  if (ctx.arg.pageSize != 1 && ctx.arg.pageSize != WasmDefaultPageSize)
    error("--page_size=N must be either 1 or 65536");

  // -Bdynamic by default if -pie or -shared is specified.
  if (ctx.arg.pie || ctx.arg.shared)
    ctx.arg.isStatic = false;

  if (ctx.arg.maxMemory != 0 && ctx.arg.noGrowableMemory) {
    // Erroring out here is simpler than defining precedence rules.
    error("--max-memory is incompatible with --no-growable-memory");
  }

  // Default value of exportDynamic depends on `-shared`
  // FIREBOX PATCH (firebox#25T): the dialect's PIE exports what it defines,
  // as the driver's does (a Linux PIE's symbols are what the libraries it
  // loads bind to; wasm has no dynamic symbol table to fill selectively).
  ctx.arg.exportDynamic = args.hasFlag(OPT_export_dynamic, OPT_no_export_dynamic,
                                       ctx.arg.shared || gnuPie);

  // Parse wasm32/64.
  if (auto *arg = args.getLastArg(OPT_m)) {
    StringRef s = arg->getValue();
    if (s == "wasm32")
      ctx.arg.is64 = false;
    else if (s == "wasm64")
      ctx.arg.is64 = true;
    else
      error("invalid target architecture: " + s);
  }

  // FIREBOX PATCH (firebox#25T): a main's memory may grow to the provider's
  // maximum (wasm-ld's default maximum is the initial size), as the driver
  // passes for every main. After -m: the maximum is the width's.
  if (gnuPie && !ctx.arg.maxMemory && !ctx.arg.noGrowableMemory)
    ctx.arg.maxMemory =
        ctx.arg.is64.value_or(false) ? 8589934592ULL : 4294967296ULL;

  // FIREBOX PATCH (firebox#H3V, #J2N): as the Linux family's system linker,
  // `ld` searches GNU ld's default directories after every -L, as GNU ld does
  // from its emulation script's SEARCH_DIR("=...") entries, unless -nostdlib:
  // the multiarch directories, then lib64 for a 64-bit link, then lib, each
  // under --sysroot. A shared library of the legacy family in one of them is
  // passed over (see searchLibrary). The driver passes its own -L, which comes
  // first.
  if (ctx.arg.gnuDialect && !args.hasArg(OPT_nostdlib)) {
    StringRef root = args.getLastArgValue(OPT_sysroot);
    bool is64 = ctx.arg.is64.value_or(false);
    SmallVector<StringRef, 3> leaves = {is64 ? "lib/wasm64-linux-muslfirebox"
                                             : "lib/wasm32-linux-muslfirebox"};
    if (is64)
      leaves.push_back("lib64");
    leaves.push_back("lib");
    for (StringRef leaf : leaves)
      for (StringRef dir : {"/usr/local/", "/", "/usr/"})
        ctx.arg.searchPaths.push_back(saver().save(root + dir + leaf));
  }

  // --threads= takes a positive integer and provides the default value for
  // --thinlto-jobs=.
  if (auto *arg = args.getLastArg(OPT_threads)) {
    StringRef v(arg->getValue());
    unsigned threads = 0;
    if (!llvm::to_integer(v, threads, 0) || threads == 0)
      error(arg->getSpelling() + ": expected a positive integer, but got '" +
            arg->getValue() + "'");
    parallel::strategy = hardware_concurrency(threads);
    ctx.arg.thinLTOJobs = v;
  }
  if (auto *arg = args.getLastArg(OPT_thinlto_jobs))
    ctx.arg.thinLTOJobs = arg->getValue();

  if (auto *arg = args.getLastArg(OPT_features)) {
    ctx.arg.features =
        std::optional<std::vector<std::string>>(std::vector<std::string>());
    for (StringRef s : arg->getValues())
      ctx.arg.features->push_back(std::string(s));
  }

  if (auto *arg = args.getLastArg(OPT_extra_features)) {
    ctx.arg.extraFeatures =
        std::optional<std::vector<std::string>>(std::vector<std::string>());
    for (StringRef s : arg->getValues())
      ctx.arg.extraFeatures->push_back(std::string(s));
  }

  // Legacy --allow-undefined flag which is equivalent to
  // --unresolve-symbols=ignore + --import-undefined
  if (args.hasArg(OPT_allow_undefined)) {
    ctx.arg.importUndefined = true;
    ctx.arg.unresolvedSymbols = UnresolvedPolicy::Ignore;
  }

  if (args.hasArg(OPT_print_map))
    ctx.arg.mapFile = "-";

  std::tie(ctx.arg.buildId, ctx.arg.buildIdVector) = getBuildId(args);
}

// Some Config members do not directly correspond to any particular
// command line options, but computed based on other Config values.
// This function initialize such members. See Config.h for the details
// of these values.
static void setConfigs() {
  ctx.isPic = ctx.arg.pie || ctx.arg.shared;

  if (ctx.isPic) {
    if (ctx.arg.exportTable)
      error("-shared/-pie is incompatible with --export-table");
    ctx.arg.importTable = true;
  } else {
    // Default table base.  Defaults to 1, reserving 0 for the NULL function
    // pointer.
    if (!ctx.arg.tableBase)
      ctx.arg.tableBase = 1;
    // The default offset for static/global data, for when --global-base is
    // not specified on the command line.  The precise value of 1024 is
    // somewhat arbitrary, and pre-dates wasm-ld (Its the value that
    // emscripten used prior to wasm-ld).
    if (!ctx.arg.globalBase && !ctx.arg.relocatable && !ctx.arg.stackFirst)
      ctx.arg.globalBase = 1024;
  }

  if (ctx.arg.relocatable) {
    if (ctx.arg.exportTable)
      error("--relocatable is incompatible with --export-table");
    if (ctx.arg.growableTable)
      error("--relocatable is incompatible with --growable-table");
    // Ignore any --import-table, as it's redundant.
    ctx.arg.importTable = true;
  }

  if (ctx.arg.shared) {
    if (ctx.arg.memoryExport.has_value()) {
      error("--export-memory is incompatible with --shared");
    }
    if (!ctx.arg.memoryImport.has_value()) {
      ctx.arg.memoryImport = {defaultModule, memoryName};
    }
  }

  // If neither export-memory nor import-memory is specified, default to
  // exporting memory under its default name.
  if (!ctx.arg.memoryExport.has_value() && !ctx.arg.memoryImport.has_value()) {
    ctx.arg.memoryExport = memoryName;
  }
}

// Some command line options or some combinations of them are not allowed.
// This function checks for such errors.
static void checkOptions(opt::InputArgList &args) {
  if (!ctx.arg.stripDebug && !ctx.arg.stripAll && ctx.arg.compressRelocations)
    error("--compress-relocations is incompatible with output debug"
          " information. Please pass --strip-debug or --strip-all");

  if (ctx.arg.ltoPartitions == 0)
    error("--lto-partitions: number of threads must be > 0");
  if (!get_threadpool_strategy(ctx.arg.thinLTOJobs))
    error("--thinlto-jobs: invalid job count: " + ctx.arg.thinLTOJobs);

  if (ctx.arg.pie && ctx.arg.shared)
    error("-shared and -pie may not be used together");

  if (ctx.arg.outputFile.empty() && !ctx.arg.thinLTOIndexOnly)
    error("no output file specified");

  if (ctx.arg.importTable && ctx.arg.exportTable)
    error("--import-table and --export-table may not be used together");

  if (ctx.arg.relocatable) {
    if (!ctx.arg.entry.empty())
      error("entry point specified for relocatable output file");
    if (ctx.arg.gcSections)
      error("-r and --gc-sections may not be used together");
    if (ctx.arg.compressRelocations)
      error("-r -and --compress-relocations may not be used together");
    if (args.hasArg(OPT_undefined))
      error("-r -and --undefined may not be used together");
    if (ctx.arg.pie)
      error("-r and -pie may not be used together");
    if (ctx.arg.sharedMemory)
      error("-r and --shared-memory may not be used together");
    if (ctx.arg.globalBase)
      error("-r and --global-base may not by used together");
    // FIREBOX PATCH (firebox#4AK): both decide what an output module
    // exports, which a relocatable output does not yet have.
    if (args.hasArg(OPT_version_script))
      error("-r and --version-script may not be used together");
    if (args.hasArg(OPT_exclude_libs))
      error("-r and --exclude-libs may not be used together");
  }

  // To begin to prepare for Module Linking-style shared libraries, start
  // warning about uses of `-shared` and related flags outside of Experimental
  // mode, to give anyone using them a heads-up that they will be changing.
  //
  // Also, warn about flags which request explicit exports.
  if (!ctx.arg.experimentalPic) {
    // -shared will change meaning when Module Linking is implemented.
    if (ctx.arg.shared) {
      warn("creating shared libraries, with -shared, is not yet stable");
    }

    // -pie will change meaning when Module Linking is implemented.
    if (ctx.arg.pie) {
      warn("creating PIEs, with -pie, is not yet stable");
    }

    if (ctx.arg.unresolvedSymbols == UnresolvedPolicy::ImportDynamic) {
      warn("dynamic imports are not yet stable "
           "(--unresolved-symbols=import-dynamic)");
    }
  }

  if (ctx.arg.bsymbolic && !ctx.arg.shared) {
    warn("-Bsymbolic is only meaningful when combined with -shared");
  }

  if (ctx.isPic) {
    if (ctx.arg.globalBase)
      error("--global-base may not be used with -shared/-pie");
    if (ctx.arg.tableBase)
      error("--table-base may not be used with -shared/-pie");
  }
}

static const char *getReproduceOption(opt::InputArgList &args) {
  if (auto *arg = args.getLastArg(OPT_reproduce))
    return arg->getValue();
  return getenv("LLD_REPRODUCE");
}

// Force Sym to be entered in the output. Used for -u or equivalent.
static Symbol *handleUndefined(StringRef name, const char *option) {
  if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R)
    linkRecord.roots.insert(std::string(name));
  Symbol *sym = symtab->find(name);
  if (!sym)
    return nullptr;

  // Since symbol S may not be used inside the program, LTO may
  // eliminate it. Mark the symbol as "used" to prevent it.
  sym->isUsedInRegularObj = true;
  // FIREBOX PATCH (firebox#4AK): as an ELF -u does, a forced reference
  // makes the shared library that defines the symbol needed (--as-needed).
  sym->nonWeakRef = true;

  if (auto *lazySym = dyn_cast<LazySymbol>(sym)) {
    lazySym->extract();
    if (!ctx.arg.whyExtract.empty())
      ctx.whyExtractRecords.emplace_back(option, sym->getFile(), *sym);
  }

  return sym;
}

static void handleLibcall(StringRef name) {
  if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R)
    linkRecord.roots.insert(std::string(name));
  Symbol *sym = symtab->find(name);
  if (sym && sym->isLazy() && isa<BitcodeFile>(sym->getFile())) {
    if (!ctx.arg.whyExtract.empty())
      ctx.whyExtractRecords.emplace_back("<libcall>", sym->getFile(), *sym);
    cast<LazySymbol>(sym)->extract();
  }
}

static void writeWhyExtract() {
  if (ctx.arg.whyExtract.empty())
    return;

  std::error_code ec;
  raw_fd_ostream os(ctx.arg.whyExtract, ec, sys::fs::OF_None);
  if (ec) {
    error("cannot open --why-extract= file " + ctx.arg.whyExtract + ": " +
          ec.message());
    return;
  }

  os << "reference\textracted\tsymbol\n";
  for (auto &entry : ctx.whyExtractRecords) {
    os << std::get<0>(entry) << '\t' << toString(std::get<1>(entry)) << '\t'
       << toString(std::get<2>(entry)) << '\n';
  }
}

// Equivalent of demote demoteSharedAndLazySymbols() in the ELF linker
static void demoteLazySymbols() {
  for (Symbol *sym : symtab->symbols()) {
    if (auto* s = dyn_cast<LazySymbol>(sym)) {
      if (s->signature) {
        LLVM_DEBUG(llvm::dbgs()
                   << "demoting lazy func: " << s->getName() << "\n");
        replaceSymbol<UndefinedFunction>(s, s->getName(), std::nullopt,
                                         std::nullopt, WASM_SYMBOL_BINDING_WEAK,
                                         s->getFile(), s->signature);
      }
    }
  }
}

static UndefinedGlobal *
createUndefinedGlobal(StringRef name, llvm::wasm::WasmGlobalType *type) {
  if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R)
    linkRecord.roots.insert(std::string(name));
  auto *sym = cast<UndefinedGlobal>(symtab->addUndefinedGlobal(
      name, std::nullopt, std::nullopt, WASM_SYMBOL_UNDEFINED, nullptr, type));
  ctx.arg.allowUndefinedSymbols.insert(sym->getName());
  sym->isUsedInRegularObj = true;
  return sym;
}

static InputGlobal *createGlobal(StringRef name, bool isMutable) {
  llvm::wasm::WasmGlobal wasmGlobal;
  bool is64 = ctx.arg.is64.value_or(false);
  wasmGlobal.Type = {uint8_t(is64 ? WASM_TYPE_I64 : WASM_TYPE_I32), isMutable};
  wasmGlobal.InitExpr = intConst(0, is64);
  wasmGlobal.SymbolName = name;
  return make<InputGlobal>(wasmGlobal, nullptr);
}

static GlobalSymbol *createGlobalVariable(StringRef name, bool isMutable,
                                          uint32_t flags = 0) {
  InputGlobal *g = createGlobal(name, isMutable);
  return symtab->addSyntheticGlobal(name, flags, g);
}

static GlobalSymbol *createOptionalGlobal(StringRef name, bool isMutable) {
  InputGlobal *g = createGlobal(name, isMutable);
  return symtab->addOptionalGlobalSymbol(name, g);
}

// Create ABI-defined synthetic symbols
static void createSyntheticSymbols() {
  if (ctx.arg.relocatable)
    return;

  static WasmSignature nullSignature = {{}, {}};
  static WasmSignature i32ArgSignature = {{}, {ValType::I32}};
  static WasmSignature i64ArgSignature = {{}, {ValType::I64}};
  static llvm::wasm::WasmGlobalType globalTypeI32 = {WASM_TYPE_I32, false};
  static llvm::wasm::WasmGlobalType globalTypeI64 = {WASM_TYPE_I64, false};
  static llvm::wasm::WasmGlobalType mutableGlobalTypeI32 = {WASM_TYPE_I32,
                                                            true};
  static llvm::wasm::WasmGlobalType mutableGlobalTypeI64 = {WASM_TYPE_I64,
                                                            true};
  ctx.sym.callCtors = symtab->addSyntheticFunction(
      "__wasm_call_ctors", WASM_SYMBOL_VISIBILITY_HIDDEN,
      make<SyntheticFunction>(nullSignature, "__wasm_call_ctors"));

  bool is64 = ctx.arg.is64.value_or(false);

  if (ctx.isPic) {
    ctx.sym.stackPointer =
        createUndefinedGlobal("__stack_pointer", ctx.arg.is64.value_or(false)
                                                     ? &mutableGlobalTypeI64
                                                     : &mutableGlobalTypeI32);
    // For PIC code, we import two global variables (__memory_base and
    // __table_base) from the environment and use these as the offset at
    // which to load our static data and function table.
    // See:
    // https://github.com/WebAssembly/tool-conventions/blob/main/DynamicLinking.md
    auto *globalType = is64 ? &globalTypeI64 : &globalTypeI32;
    ctx.sym.memoryBase = createUndefinedGlobal("__memory_base", globalType);
    ctx.sym.tableBase = createUndefinedGlobal("__table_base", globalType);
    ctx.sym.memoryBase->markLive();
    ctx.sym.tableBase->markLive();
  } else {
    // For non-PIC code
    ctx.sym.stackPointer = createGlobalVariable("__stack_pointer", true);
    ctx.sym.stackPointer->markLive();
  }

  if (ctx.arg.sharedMemory) {
    // TLS symbols are all hidden/dso-local
    ctx.sym.tlsBase =
        createGlobalVariable("__tls_base", true, WASM_SYMBOL_VISIBILITY_HIDDEN);
    ctx.sym.tlsSize = createGlobalVariable("__tls_size", false,
                                           WASM_SYMBOL_VISIBILITY_HIDDEN);
    ctx.sym.tlsAlign = createGlobalVariable("__tls_align", false,
                                            WASM_SYMBOL_VISIBILITY_HIDDEN);
    ctx.sym.initTLS = symtab->addSyntheticFunction(
        "__wasm_init_tls", WASM_SYMBOL_VISIBILITY_HIDDEN,
        make<SyntheticFunction>(is64 ? i64ArgSignature : i32ArgSignature,
                                "__wasm_init_tls"));
  }
}

static void createOptionalSymbols() {
  if (ctx.arg.relocatable)
    return;

  ctx.sym.dsoHandle = symtab->addOptionalDataSymbol("__dso_handle");

  if (!ctx.arg.shared)
    ctx.sym.dataEnd = symtab->addOptionalDataSymbol("__data_end");

  if (!ctx.isPic) {
    ctx.sym.stackLow = symtab->addOptionalDataSymbol("__stack_low");
    ctx.sym.stackHigh = symtab->addOptionalDataSymbol("__stack_high");
    ctx.sym.globalBase = symtab->addOptionalDataSymbol("__global_base");
    ctx.sym.heapBase = symtab->addOptionalDataSymbol("__heap_base");
    ctx.sym.heapEnd = symtab->addOptionalDataSymbol("__heap_end");
    ctx.sym.definedMemoryBase = symtab->addOptionalDataSymbol("__memory_base");
    ctx.sym.definedTableBase = symtab->addOptionalDataSymbol("__table_base");
  }

  ctx.sym.firstPageEnd = symtab->addOptionalDataSymbol("__wasm_first_page_end");
  if (ctx.sym.firstPageEnd)
    ctx.sym.firstPageEnd->setVA(ctx.arg.pageSize);

  // For non-shared memory programs we still need to define __tls_base since we
  // allow object files built with TLS to be linked into single threaded
  // programs, and such object files can contain references to this symbol.
  //
  // However, in this case __tls_base is immutable and points directly to the
  // start of the `.tdata` static segment.
  //
  // __tls_size and __tls_align are not needed in this case since they are only
  // needed for __wasm_init_tls (which we do not create in this case).
  if (!ctx.arg.sharedMemory)
    ctx.sym.tlsBase = createOptionalGlobal("__tls_base", false);
}

static void processStubLibrariesPreLTO() {
  log("-- processStubLibrariesPreLTO");
  for (auto &stub_file : ctx.stubFiles) {
    LLVM_DEBUG(llvm::dbgs()
               << "processing stub file: " << stub_file->getName() << "\n");
    for (auto [name, deps]: stub_file->symbolDependencies) {
      auto* sym = symtab->find(name);
      // If the symbol is not present at all (yet), or if it is present but
      // undefined, then mark the dependent symbols as used by a regular
      // object so they will be preserved and exported by the LTO process.
      if (!sym || sym->isUndefined()) {
        for (const auto dep : deps) {
          auto* needed = symtab->find(dep);
          if (needed ) {
            needed->isUsedInRegularObj = true;
            // Like with handleLibcall we have to extract any LTO archive
            // members that might need to be exported due to stub library
            // symbols being referenced.  Without this the LTO object could be
            // extracted during processStubLibraries, which is too late since
            // LTO has already being performed at that point.
            if (needed->isLazy() && isa<BitcodeFile>(needed->getFile())) {
              if (!ctx.arg.whyExtract.empty())
                ctx.whyExtractRecords.emplace_back(toString(stub_file),
                                                   needed->getFile(), *needed);
              cast<LazySymbol>(needed)->extract();
            }
          }
        }
      }
    }
  }
}

static bool addStubSymbolDeps(const StubFile *stub_file, Symbol *sym,
                              ArrayRef<StringRef> deps) {
  // The first stub library to define a given symbol sets this and
  // definitions in later stub libraries are ignored.
  if (sym->forceImport)
    return false; // Already handled
  sym->forceImport = true;
  if (sym->traced)
    message(toString(stub_file) + ": importing " + sym->getName());
  else
    LLVM_DEBUG(llvm::dbgs() << toString(stub_file) << ": importing "
                            << sym->getName() << "\n");
  bool depsAdded = false;
  for (const auto dep : deps) {
    auto *needed = symtab->find(dep);
    if (!needed) {
      error(toString(stub_file) + ": undefined symbol: " + dep +
            ". Required by " + toString(*sym));
    } else if (needed->isUndefined()) {
      error(toString(stub_file) + ": undefined symbol: " + toString(*needed) +
            ". Required by " + toString(*sym));
    } else {
      if (needed->traced)
        message(toString(stub_file) + ": exported " + toString(*needed) +
                " due to import of " + sym->getName());
      else
        LLVM_DEBUG(llvm::dbgs()
                   << "force export: " << toString(*needed) << "\n");
      needed->forceExport = true;
      if (auto *lazy = dyn_cast<LazySymbol>(needed)) {
        depsAdded = true;
        lazy->extract();
        if (!ctx.arg.whyExtract.empty())
          ctx.whyExtractRecords.emplace_back(toString(stub_file),
                                             sym->getFile(), *sym);
      }
    }
  }
  return depsAdded;
}

static void processStubLibraries() {
  log("-- processStubLibraries");
  bool depsAdded = false;
  do {
    depsAdded = false;
    for (auto &stub_file : ctx.stubFiles) {
      LLVM_DEBUG(llvm::dbgs()
                 << "processing stub file: " << stub_file->getName() << "\n");

      // First look for any imported symbols that directly match
      // the names of the stub imports
      for (auto [name, deps]: stub_file->symbolDependencies) {
        auto* sym = symtab->find(name);
        if (sym && sym->isUndefined() && sym->isUsedInRegularObj) {
          depsAdded |= addStubSymbolDeps(stub_file, sym, deps);
        } else {
          if (sym && sym->traced)
            message(toString(stub_file) + ": stub symbol not needed: " + name);
          else
            LLVM_DEBUG(llvm::dbgs()
                       << "stub symbol not needed: `" << name << "`\n");
        }
      }

      // Secondly looks for any symbols with an `importName` that matches
      for (Symbol *sym : symtab->symbols()) {
        if (sym->isUndefined() && sym->importName.has_value()) {
          auto it = stub_file->symbolDependencies.find(sym->importName.value());
          if (it != stub_file->symbolDependencies.end()) {
            depsAdded |= addStubSymbolDeps(stub_file, sym, it->second);
          }
        }
      }
    }
  } while (depsAdded);

  log("-- done processStubLibraries");
}

// Reconstructs command line arguments so that so that you can re-run
// the same command with the same inputs. This is for --reproduce.
static std::string createResponseFile(const opt::InputArgList &args) {
  SmallString<0> data;
  raw_svector_ostream os(data);

  // Copy the command line to the output while rewriting paths.
  for (auto *arg : args) {
    switch (arg->getOption().getID()) {
    case OPT_reproduce:
      break;
    case OPT_INPUT:
      os << quote(relativeToRoot(arg->getValue())) << "\n";
      break;
    case OPT_o:
      // If -o path contains directories, "lld @response.txt" will likely
      // fail because the archive we are creating doesn't contain empty
      // directories for the output path (-o doesn't create directories).
      // Strip directories to prevent the issue.
      os << "-o " << quote(sys::path::filename(arg->getValue())) << "\n";
      break;
    default:
      os << toString(*arg) << "\n";
    }
  }
  return std::string(data);
}

// The --wrap option is a feature to rename symbols so that you can write
// wrappers for existing functions. If you pass `-wrap=foo`, all
// occurrences of symbol `foo` are resolved to `wrap_foo` (so, you are
// expected to write `wrap_foo` function as a wrapper). The original
// symbol becomes accessible as `real_foo`, so you can call that from your
// wrapper.
//
// This data structure is instantiated for each -wrap option.
struct WrappedSymbol {
  Symbol *sym;
  Symbol *real;
  Symbol *wrap;
  // FIREBOX PATCH (firebox#J38): the wrapped name; `sym` may be replaced in
  // place by then (SymbolTable::handleSymbolVariants).
  StringRef name;
};

static Symbol *addUndefined(StringRef name,
                            const WasmSignature *signature = nullptr) {
  if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R)
    linkRecord.roots.insert(std::string(name));
  return symtab->addUndefinedFunction(name, std::nullopt, std::nullopt,
                                      WASM_SYMBOL_UNDEFINED, nullptr, signature,
                                      false);
}

// Handles -wrap option.
//
// This function instantiates wrapper symbols. At this point, they seem
// like they are not being used at all, so we explicitly set some flags so
// that LTO won't eliminate them.
static std::vector<WrappedSymbol> addWrappedSymbols(opt::InputArgList &args) {
  std::vector<WrappedSymbol> v;
  DenseSet<StringRef> seen;

  for (auto *arg : args.filtered(OPT_wrap)) {
    StringRef name = arg->getValue();
    if (!seen.insert(name).second)
      continue;

    // FIREBOX PATCH (firebox#J38): __main_argc_argv is the name the family
    // gives the program's main, not one Linux has; --wrap=main wraps it
    // (SymbolTable::wrapProgramMain), and wrapping it as a name of its own
    // would reach main around __wrap_main, or wrap it twice.
    if (name == "__main_argc_argv" && symtab->isFireboxLinuxLink()) {
      warn("--wrap=__main_argc_argv ignored: it names the program's main, "
           "which --wrap=main wraps");
      continue;
    }
    Symbol *sym = symtab->find(name);
    // FIREBOX PATCH (firebox#J38): a program's main may be defined only as
    // __main_argc_argv (a C main(int, char **)), or not at all; the name is
    // wrapped all the same, in a -r link too, so __real_main becomes a
    // reference to `main` as on ELF. In a program link
    // SymbolTable::wrapProgramMain binds the references to main's names, and
    // its __wrap_main may take envp, which the adapters get from libc
    // (SymbolTable::extractEnvpProvider).
    if (name == "main" && symtab->isFireboxLinuxLink()) {
      if (!sym)
        sym = addUndefined("main");
      if (!ctx.arg.relocatable)
        symtab->extractEnvpProvider();
    }
    if (!sym)
      continue;

    Symbol *real = addUndefined(saver().save("__real_" + name));
    Symbol *wrap =
        addUndefined(saver().save("__wrap_" + name), sym->getSignature());
    v.push_back({sym, real, wrap, name});
    // FIREBOX PATCH (firebox#J38): see SymbolTable::bindWrappedReferences.
    if (symtab->isFireboxLinuxLink() && !ctx.arg.relocatable && name != "main")
      symtab->addWrappedName(name);

    // We want to tell LTO not to inline symbols to be overwritten
    // because LTO doesn't know the final symbol contents after renaming.
    real->canInline = false;
    sym->canInline = false;

    // Tell LTO not to eliminate these symbols.
    sym->isUsedInRegularObj = true;
    wrap->isUsedInRegularObj = true;
    real->isUsedInRegularObj = false;
  }
  return v;
}

// Do renaming for -wrap by updating pointers to symbols.
//
// When this function is executed, only InputFiles and symbol table
// contain pointers to symbol objects. We visit them to replace pointers,
// so that wrapped symbols are swapped as instructed by the command line.
static void wrapSymbols(ArrayRef<WrappedSymbol> wrapped) {
  DenseMap<Symbol *, Symbol *> map;
  for (const WrappedSymbol &w : wrapped) {
    map[w.sym] = w.wrap;
    map[w.real] = w.sym;
  }

  // Update pointers in input files.
  parallelForEach(ctx.objectFiles, [&](InputFile *file) {
    MutableArrayRef<Symbol *> syms = file->getMutableSymbols();
    for (Symbol *&sym : syms)
      if (Symbol *s = map.lookup(sym))
        sym = s;
  });

  // Update pointers in the symbol table.
  for (const WrappedSymbol &w : wrapped)
    symtab->wrap(w.sym, w.real, w.wrap);
}

static void splitSections() {
  // splitIntoPieces needs to be called on each MergeInputChunk
  // before calling finalizeContents().
  LLVM_DEBUG(llvm::dbgs() << "splitSections\n");
  parallelForEach(ctx.objectFiles, [](ObjFile *file) {
    for (InputChunk *seg : file->segments) {
      if (auto *s = dyn_cast<MergeInputChunk>(seg))
        s->splitIntoPieces();
    }
    for (InputChunk *sec : file->customSections) {
      if (auto *s = dyn_cast<MergeInputChunk>(sec))
        s->splitIntoPieces();
    }
  });
}

// FIREBOX PATCH (firebox#4AK): --exclude-libs, ELF lld's excludeLibs. The
// symbols that members of the named archives define are not exported (they
// are hidden, as a version script's `local:` makes a symbol), unless a version
// script assigns them to a version node. "ALL" names every archive. Collected
// before LTO, while a bitcode member still owns its symbols, and applied after
// it (applyExcludeLibs), when LTO has replaced those symbols in place.
static SmallVector<Symbol *, 0> collectExcludedLibSymbols(
    opt::InputArgList &args) {
  SmallVector<Symbol *, 0> ret;
  DenseSet<StringRef> libs;
  for (auto *arg : args.filtered(OPT_exclude_libs)) {
    // Names are delimited by commas or colons.
    StringRef rest = arg->getValue();
    for (;;) {
      size_t pos = rest.find_first_of(",:");
      libs.insert(rest.substr(0, pos));
      if (pos == StringRef::npos)
        break;
      rest = rest.substr(pos + 1);
    }
  }
  if (libs.empty())
    return ret;
  bool all = libs.count("ALL");
  auto visit = [&](InputFile *file) {
    if (file->archiveName.empty() ||
        !(all || libs.count(path::filename(file->archiveName))))
      return;
    for (Symbol *sym : file->getSymbols())
      if (sym && sym->isDefined() && !sym->isLocal() && sym->getFile() == file)
        ret.push_back(sym);
  };
  for (ObjFile *file : ctx.objectFiles)
    visit(file);
  for (BitcodeFile *file : ctx.bitcodeFiles)
    visit(file);
  return ret;
}

// Applies the version scripts (see VersionScriptParser for what that means on
// wasm), after --exclude-libs, which they can override.
static void scanVersionScript(ArrayRef<Symbol *> excluded) {
  for (Symbol *sym : excluded)
    if (sym->isDefined())
      sym->setHidden(true);
  auto &defs = ctx.arg.versionDefinitions;
  if (defs.empty())
    return;

  StringSet<> versionNames;
  for (const Config::VersionDefinition &def : defs)
    if (!def.name.empty())
      versionNames.insert(def.name);

  SmallVector<Symbol *, 0> syms;
  for (Symbol *sym : symtab->symbols()) {
    if (!sym->isDefined() || sym->isShared() || sym->isLocal() ||
        !sym->getFile())
      continue;
    StringRef name = sym->getName();
    size_t at = name.find('@');
    if (at != StringRef::npos) {
      StringRef ver = name.substr(at + 1);
      ver.consume_front("@");
      if (versionNames.count(ver)) {
        error(toString(sym->getFile()) + ": " + name +
              " defines a symbol at version " + ver +
              ", but wasm has no symbol versioning: a module exports one "
              "definition per name");
        continue;
      }
    }
    syms.push_back(sym);
  }

  std::vector<std::string> demangled;
  auto getDemangled = [&](size_t i) -> StringRef {
    if (demangled.empty()) {
      demangled.reserve(syms.size());
      for (Symbol *sym : syms)
        demangled.push_back(llvm::demangle(sym->getName()));
    }
    return demangled[i];
  };
  auto findMatches = [&](const Config::VersionPattern &pat) {
    SmallVector<Symbol *, 0> ret;
    std::optional<GlobPattern> glob;
    if (pat.hasWildcard) {
      Expected<GlobPattern> g = GlobPattern::create(pat.name);
      if (!g) {
        error("invalid version script pattern '" + pat.name +
              "': " + toString(g.takeError()));
        return ret;
      }
      glob = std::move(*g);
    }
    for (size_t i = 0; i < syms.size(); ++i) {
      StringRef name = pat.isExternCpp ? getDemangled(i) : syms[i]->getName();
      if (glob ? glob->match(name) : name == pat.name)
        ret.push_back(syms[i]);
    }
    return ret;
  };

  // A version node index, or -1 for local.
  DenseMap<Symbol *, int> assigned;
  auto describe = [&](int id) -> std::string {
    if (id < 0)
      return "local";
    if (defs[id].name.empty())
      return "global";
    return ("version '" + defs[id].name + "'").str();
  };
  // First, exact names: the first assignment stands, as in ELF lld.
  auto assignExact = [&](const Config::VersionPattern &pat, int id) {
    SmallVector<Symbol *, 0> found = findMatches(pat);
    if (found.empty() && !ctx.arg.undefinedVersion)
      error("version script assignment of '" + describe(id) + "' to symbol '" +
            pat.name + "' failed: symbol not defined");
    for (Symbol *sym : found) {
      auto [it, inserted] = assigned.try_emplace(sym, id);
      if (!inserted && it->second != id)
        warn("attempt to reassign symbol '" + pat.name + "' of " +
             describe(it->second) + " to " + describe(id));
    }
  };
  for (size_t d = 0; d < defs.size(); ++d) {
    for (const Config::VersionPattern &pat : defs[d].globals)
      if (!pat.hasWildcard)
        assignExact(pat, d);
    for (const Config::VersionPattern &pat : defs[d].locals)
      if (!pat.hasWildcard)
        assignExact(pat, -1);
  }
  // Then wildcards other than `*`, the last version node first; then `*`,
  // which GNU ld ranks below every other pattern.
  auto assignWildcard = [&](const Config::VersionPattern &pat, int id) {
    for (Symbol *sym : findMatches(pat))
      assigned.try_emplace(sym, id);
  };
  for (bool asterisk : {false, true}) {
    bool globalStar = false, localStar = false;
    for (int d = defs.size() - 1; d >= 0; --d) {
      for (const Config::VersionPattern &pat : defs[d].globals)
        if (pat.hasWildcard && (pat.name == "*") == asterisk) {
          globalStar |= asterisk;
          assignWildcard(pat, d);
        }
      for (const Config::VersionPattern &pat : defs[d].locals)
        if (pat.hasWildcard && (pat.name == "*") == asterisk) {
          localStar |= asterisk;
          assignWildcard(pat, -1);
        }
    }
    if (globalStar && localStar)
      warn("wildcard pattern '*' is used for both 'local' and 'global' scopes "
           "in version script");
  }

  DenseSet<Symbol *> wasExcluded(excluded.begin(), excluded.end());
  for (auto [sym, id] : assigned) {
    if (id < 0)
      sym->setHidden(true);
    else if (wasExcluded.count(sym))
      sym->setHidden(false);
  }
}

// FIREBOX PATCH (firebox#4AK): --as-needed. A library given under it is
// recorded in NEEDED only if a live, non-weak reference from a regular object
// binds to one of its symbols (ELF lld's markLive), or a -u names one: ELF
// makes -u a liveness root, which wasm-ld's markLive does not.
static void markNeededSharedFiles(opt::InputArgList &args) {
  for (Symbol *sym : symtab->symbols())
    if (sym->isShared() && sym->nonWeakRef && sym->isLive())
      cast<SharedFile>(sym->getFile())->isNeeded = true;
  for (auto *arg : args.filtered(OPT_undefined))
    if (Symbol *sym = symtab->find(arg->getValue()))
      if (sym->isShared())
        cast<SharedFile>(sym->getFile())->isNeeded = true;
}

static bool isKnownZFlag(StringRef s) {
  // For now, we only support a very limited set of -z flags
  if (s.starts_with("stack-size=") || s.starts_with("muldefs"))
    return true;
  // FIREBOX PATCH (firebox#4AK, #E2H): GNU ld keywords Linux builds pass.
  // defs and undefs are implemented (getUnresolvedSymbolPolicy). The rest
  // ask for a property every wasm module already has, so accepting them
  // changes nothing:
  //   nodelete     never unload at dlclose: neither family's dlclose unloads
  //                (musl's src/ldso/dlclose.c only validates the handle).
  //   now          bind every symbol at load: the loader resolves all
  //                imports when it instantiates a module; there is no lazy
  //                binding.
  //   noexecstack  a non-executable stack: wasm never executes memory.
  //   relro        a GOT no store can reach: it is made of wasm globals, not
  //                memory. (norelro gives that up; nothing depends on it.)
  //   text, combreloc, separate-code, their opposites, and the page sizes:
  //                the layout of an ELF file (firebox#GAZ).
  // A keyword that would ask for something wasm cannot provide (lazy,
  // execstack) stays unknown and warns.
  if (s.starts_with("max-page-size=") || s.starts_with("common-page-size="))
    return true;
  return llvm::is_contained({"defs", "undefs", "nodelete", "now",
                             "noexecstack", "relro", "norelro", "text",
                             "notext", "combreloc", "nocombreloc",
                             "separate-code", "noseparate-code"},
                            s);
}

// Report a warning for an unknown -z option.
static void checkZOptions(opt::InputArgList &args) {
  for (auto *arg : args.filtered(OPT_z))
    if (!isKnownZFlag(arg->getValue()))
      warn("unknown -z value: " + StringRef(arg->getValue()));
}

// FIREBOX PATCH (firebox#25T): the width a GNU-dialect link without -m is
// for. The triple-named linker is its triple's; a bare `ld` reads its first
// input that is a wasm object (or the first wasm member of an archive), as
// ELF lld infers its emulation from its first object file. Nothing readable:
// unset, and wasm-ld's own default and diagnostics apply.
static std::optional<bool> inferGnuDialectWidth(StringRef progName,
                                                opt::InputArgList &args) {
  if (progName.starts_with("wasm64-"))
    return true;
  if (progName.starts_with("wasm32-"))
    return false;
  for (auto *arg : args.filtered(OPT_INPUT)) {
    ErrorOr<std::unique_ptr<MemoryBuffer>> mb =
        MemoryBuffer::getFile(arg->getValue(), /*IsText=*/false,
                              /*RequiresNullTerminator=*/false);
    if (!mb)
      continue;
    MemoryBufferRef ref = (*mb)->getMemBufferRef();
    switch (identify_magic(ref.getBuffer())) {
    case file_magic::wasm_object: {
      Expected<std::unique_ptr<WasmObjectFile>> obj =
          WasmObjectFile::createWasmObjectFile(ref);
      if (!obj) {
        consumeError(obj.takeError());
        continue;
      }
      return (*obj)->getArch() == Triple::wasm64;
    }
    case file_magic::archive: {
      Expected<std::unique_ptr<Archive>> ar = Archive::create(ref);
      if (!ar) {
        consumeError(ar.takeError());
        continue;
      }
      Error err = Error::success();
      for (const Archive::Child &c : (*ar)->children(err)) {
        Expected<MemoryBufferRef> member = c.getMemoryBufferRef();
        if (!member) {
          consumeError(member.takeError());
          continue;
        }
        if (identify_magic(member->getBuffer()) != file_magic::wasm_object)
          continue;
        Expected<std::unique_ptr<WasmObjectFile>> obj =
            WasmObjectFile::createWasmObjectFile(*member);
        if (!obj) {
          consumeError(obj.takeError());
          continue;
        }
        consumeError(std::move(err));
        return (*obj)->getArch() == Triple::wasm64;
      }
      consumeError(std::move(err));
      continue;
    }
    default:
      continue;
    }
  }
  return std::nullopt;
}

// FIREBOX PATCH (firebox#25T): every module the family's GNU dialect links
// can fork, as every module the muslfirebox driver links can (firebox#TZZ):
// the runtime captures a stack with Asyncify, which must instrument each
// module whose frames may be live when it does, a dlopen'd XS module's
// included. A direct `ld` link is a link like the driver's, so the dialect
// runs the pass the driver runs after it, with the driver's flags:
// `fbx-transform <out> --asyncify --no-inline=* -O2 [--enable-memory64]
// (-g | --strip-target-features)`. A -r link makes no module and is not
// transformed; an output that is not a regular file (`-o /dev/null`, the
// ctypes find_library probe) has nothing to transform. The tool is found
// beside the linker as invoked, then on PATH. Missing, the link fails, as the
// driver's does: the module could not fork, and nothing would say so.
static void runGnuDialectForkTransform(const char *argv0) {
  StringRef out = ctx.arg.outputFile;
  if (!sys::fs::is_regular_file(out))
    return;
  std::string tool;
  StringRef dir = sys::path::parent_path(argv0);
  if (!dir.empty())
    if (ErrorOr<std::string> p = sys::findProgramByName("fbx-transform", {dir}))
      tool = *p;
  if (tool.empty())
    if (ErrorOr<std::string> p = sys::findProgramByName("fbx-transform"))
      tool = *p;
  if (tool.empty()) {
    error("fbx-transform not found: every Firebox Linux module is linked with "
          "the fork transform, so '" +
          out + "' cannot be made to fork(); install the fbx-transform package");
    sys::fs::remove(out);
    return;
  }
  SmallVector<StringRef, 12> targs = {tool, out, "--asyncify", "--no-inline=*",
                                      "-O2"};
  if (ctx.arg.is64.value_or(false))
    targs.push_back("--enable-memory64");
  targs.push_back(ctx.arg.stripAll ? "--strip-target-features" : "-g");
  targs.push_back("-o");
  targs.push_back(out);
  std::string errMsg;
  int rc = sys::ExecuteAndWait(tool, targs, /*Env=*/std::nullopt,
                               /*Redirects=*/{}, /*SecondsToWait=*/0,
                               /*MemoryLimit=*/0, &errMsg);
  if (rc != 0) {
    error("fork transform failed (" + tool + " exited " + Twine(rc) +
          (errMsg.empty() ? "" : ": " + errMsg) + "): '" + out +
          "' is not a program");
    sys::fs::remove(out);
  }
}

LinkerDriver::LinkerDriver(Ctx &ctx) : ctx(ctx) {}

void LinkerDriver::linkerMain(ArrayRef<const char *> argsArr) {
  WasmOptTable parser;
  opt::InputArgList args = parser.parse(argsArr.slice(1));

  // Interpret these flags early because error()/warn() depend on them.
  auto &errHandler = errorHandler();
  errHandler.errorLimit = args::getInteger(args, OPT_error_limit, 20);
  // FIREBOX PATCH (firebox#GAZ)
  errHandler.suppressWarnings = args.hasArg(OPT_no_warnings);
  errHandler.fatalWarnings =
      args.hasFlag(OPT_fatal_warnings, OPT_no_fatal_warnings, false);
  checkZOptions(args);

  // FIREBOX PATCH (firebox#B16 R4a): every link is recorded, set before
  // createFiles, which records the files on the line. --help, and -v or
  // --version without a link, are no link (the returns below).
  linkRecord = LinkRecordState();
  if (!args.hasArg(OPT_help) && !args.hasArg(OPT_version) &&
      !(args.hasArg(OPT_v) && !args.hasArg(OPT_INPUT)))
    beginLinkRecord(argsArr[0]);
  refuseLegacySysroot.reset();
  if (auto *arg = args.getLastArg(OPT_firebox_refuse_legacy_members))
    refuseLegacySysroot = std::string(arg->getValue());
  // FIREBOX PATCH (firebox#B43): the Firebox Linux family's linker is
  // invoked as <arch>-unknown-linux-muslfirebox-ld (the binutils `<triple>-ld`
  // a Linux cross toolchain has, which `cc -print-prog-name=ld` finds next to
  // the driver), and under that name it identifies itself as ELF lld does: a
  // GNU-compatible linker that builds shared libraries. Libtool decides both
  // from text alone, `ld -v` matching /GNU/ and `ld --help` matching
  // /: supported targets:.* elf/, and without them builds every library
  // static-only. Both claims are true of this family's dialect: it takes GNU
  // ld's shared-library options (-shared, -soname, -rpath, --version-script,
  // --as-needed, -z defs, --whole-archive). Under any other name the output is
  // unchanged, so the legacy family's libtool probes keep their answers.
  //
  // FIREBOX PATCH (firebox#H3V): on a wasm host (in-guest), `ld` and `ld.lld`
  // are the system linker, which on Linux is the GNU dialect of the native
  // object format; DriverDispatcher routes both names here on a wasm host. A
  // Linux build that calls bare `ld` (perl's Configure does, for a non-ELF
  // a.out) gets the same linker as <arch>-unknown-linux-muslfirebox-ld.
  StringRef progName = args::getFilenameWithoutExe(argsArr[0]);
  bool gnuIdentity =
      progName.contains("-linux-muslfirebox") ||
      ((progName == "ld" || progName == "ld.lld") &&
       Triple(sys::getProcessTriple()).isWasm());
  ctx.arg.gnuDialect = gnuIdentity;

  // Handle --help
  if (args.hasArg(OPT_help)) {
    parser.printHelp(errHandler.outs(),
                     (std::string(argsArr[0]) + " [options] file...").c_str(),
                     "LLVM Linker", false);
    if (gnuIdentity)
      errHandler.outs() << progName
                        << ": supported targets: wasm32 wasm64 (shared "
                           "objects in the elf model: -shared, -soname, "
                           "NEEDED)\n";
    return;
  }

  // Handle -v or -version.
  if (args.hasArg(OPT_v) || args.hasArg(OPT_version))
    errHandler.outs() << getLLDVersion()
                      << (gnuIdentity ? " (compatible with GNU linkers)" : "")
                      << "\n";

  // Handle --reproduce
  if (const char *path = getReproduceOption(args)) {
    Expected<std::unique_ptr<TarWriter>> errOrWriter =
        TarWriter::create(path, path::stem(path));
    if (errOrWriter) {
      tar = std::move(*errOrWriter);
      tar->append("response.txt", createResponseFile(args));
      tar->append("version.txt", getLLDVersion() + "\n");
    } else {
      error("--reproduce: " + toString(errOrWriter.takeError()));
    }
  }

  // Parse and evaluate -mllvm options.
  std::vector<const char *> v;
  v.push_back("wasm-ld (LLVM option parsing)");
  for (auto *arg : args.filtered(OPT_mllvm))
    v.push_back(arg->getValue());
  cl::ResetAllOptionOccurrences();
  cl::ParseCommandLineOptions(v.size(), v.data());

  // FIREBOX PATCH (firebox#25T): the dialect knows the width without -m, as
  // a Linux linker knows its emulation: <arch>-unknown-linux-muslfirebox-ld
  // is that width's linker (`cc -print-prog-name=ld` names it, and libtool's
  // `$LD -r` passes no -m), and a bare `ld` takes the width of its first
  // input object, as ELF lld takes its emulation. -m still wins.
  if (gnuIdentity && !args.hasArg(OPT_m))
    ctx.arg.is64 = inferGnuDialectWidth(progName, args);

  readConfigs(args);
  setConfigs();
  // FIREBOX PATCH (firebox#J38): see Config::fireboxLinux.
  ctx.arg.fireboxLinux = args.hasArg(OPT_firebox_linux) || ctx.arg.gnuDialect;

  // The behavior of -v or --version is a bit strange, but this is
  // needed for compatibility with GNU linkers.
  if (args.hasArg(OPT_v) && !args.hasArg(OPT_INPUT))
    return;
  if (args.hasArg(OPT_version))
    return;

  createFiles(args);
  if (errorCount())
    return;

  checkOptions(args);
  if (errorCount())
    return;

  if (auto *arg = args.getLastArg(OPT_allow_undefined_file))
    readImportFile(arg->getValue());

  // Fail early if the output file or map file is not writable. If a user has a
  // long link, e.g. due to a large LTO link, they do not wish to run it and
  // find that it failed because there was a mistake in their command-line.
  if (auto e = tryCreateFile(ctx.arg.outputFile))
    error("cannot open output file " + ctx.arg.outputFile + ": " + e.message());
  if (auto e = tryCreateFile(ctx.arg.mapFile))
    error("cannot open map file " + ctx.arg.mapFile + ": " + e.message());
  if (errorCount())
    return;

  // Handle --trace-symbol.
  for (auto *arg : args.filtered(OPT_trace_symbol))
    symtab->trace(arg->getValue());

  for (auto *arg : args.filtered(OPT_export_if_defined))
    ctx.arg.exportedSymbols.insert(arg->getValue());
  // FIREBOX PATCH (firebox#H3V): a module's TLS and relocation entry points,
  // which the Firebox loader calls; the muslfirebox driver passes the same
  // list as --export-if-defined (#B16 L10) for the links it makes.
  // FIREBOX PATCH (firebox#25T): a PIE's too, and its __main_argc_argv,
  // which libc's __main_void calls main through (without the export a PIE's
  // main is garbage-collected and the program is a no-op).
  if (ctx.arg.gnuDialect && (ctx.arg.shared || ctx.arg.pie) &&
      !ctx.arg.relocatable)
    for (const char *name :
         {"__tls_size", "__tls_align", "__tls_base", "__wasm_init_tls",
          "__wasm_apply_tls_relocs", "__wasm_apply_data_relocs"})
      ctx.arg.exportedSymbols.insert(name);
  if (ctx.arg.gnuDialect && ctx.arg.pie && !ctx.arg.shared &&
      !ctx.arg.relocatable)
    ctx.arg.exportedSymbols.insert("__main_argc_argv");

  for (auto *arg : args.filtered(OPT_export)) {
    ctx.arg.exportedSymbols.insert(arg->getValue());
    ctx.arg.requiredExports.push_back(arg->getValue());
  }

  createSyntheticSymbols();

  // Add all files to the symbol table. This will add almost all
  // symbols that we need to the symbol table.
  for (InputFile *f : files)
    symtab->addFile(f);
  if (errorCount())
    return;
  // FIREBOX PATCH (firebox#J38): see SymbolTable::isProgramMainLink.
  ctx.arg.programMain = symtab->isProgramMainLink();

  // Handle the `--undefined <sym>` options.
  for (auto *arg : args.filtered(OPT_undefined))
    handleUndefined(arg->getValue(), "<internal>");

  // Handle the `--export <sym>` options
  // This works like --undefined but also exports the symbol if its found
  for (auto &iter : ctx.arg.exportedSymbols)
    handleUndefined(iter.first(), "--export");

  Symbol *entrySym = nullptr;
  if (!ctx.arg.relocatable && !ctx.arg.entry.empty()) {
    entrySym = handleUndefined(ctx.arg.entry, "--entry");
    if (entrySym && entrySym->isDefined())
      entrySym->forceExport = true;
    else
      error("entry symbol not defined (pass --no-entry to suppress): " +
            ctx.arg.entry);
  }

  // FIREBOX PATCH (firebox#J38): see SymbolTable::extractProgramMain and
  // reconcileProgramMain, which a Firebox Linux -r link runs too. Before LTO,
  // which must see which definitions of `main` and __main_argc_argv prevail.
  bool programMain = ctx.arg.programMain;
  bool fireboxLinux = symtab->isFireboxLinuxLink();
  // FIREBOX PATCH (firebox#J38): -Bsymbolic-functions is a Firebox Linux
  // option; elsewhere it is refused as upstream refuses it, never accepted
  // and ignored.
  if (ctx.arg.bsymbolicFunctionsGiven && !fireboxLinux) {
    error("unknown argument: -Bsymbolic-functions");
    return;
  }
  bool reconcileMain =
      programMain || (ctx.arg.relocatable && fireboxLinux);
  if (programMain)
    symtab->extractProgramMain();
  if (reconcileMain)
    symtab->reconcileProgramMain();

  // If the user code defines a `__wasm_call_dtors` function, remember it so
  // that we can call it from the command export wrappers. Unlike
  // `__wasm_call_ctors` which we synthesize, `__wasm_call_dtors` is defined
  // by libc/etc., because destructors are registered dynamically with
  // `__cxa_atexit` and friends.
  if (!ctx.arg.relocatable && !ctx.arg.shared &&
      !ctx.sym.callCtors->isUsedInRegularObj &&
      ctx.sym.callCtors->getName() != ctx.arg.entry &&
      !ctx.arg.exportedSymbols.count(ctx.sym.callCtors->getName())) {
    if (Symbol *callDtors =
            handleUndefined("__wasm_call_dtors", "<internal>")) {
      if (auto *callDtorsFunc = dyn_cast<DefinedFunction>(callDtors)) {
        if (callDtorsFunc->signature &&
            (!callDtorsFunc->signature->Params.empty() ||
             !callDtorsFunc->signature->Returns.empty())) {
          error("__wasm_call_dtors must have no argument or return values");
        }
        ctx.sym.callDtors = callDtorsFunc;
      } else {
        error("__wasm_call_dtors must be a function");
      }
    }
  }

  if (errorCount())
    return;

  // Create wrapped symbols for -wrap option.
  std::vector<WrappedSymbol> wrapped = addWrappedSymbols(args);

  // If any of our inputs are bitcode files, the LTO code generator may create
  // references to certain library functions that might not be explicit in the
  // bitcode file's symbol table. If any of those library functions are defined
  // in a bitcode file in an archive member, we need to arrange to use LTO to
  // compile those archive members by adding them to the link beforehand.
  //
  // We only need to add libcall symbols to the link before LTO if the symbol's
  // definition is in bitcode. Any other required libcall symbols will be added
  // to the link after LTO when we add the LTO object file to the link.
  if (!ctx.bitcodeFiles.empty()) {
    llvm::Triple TT(ctx.bitcodeFiles.front()->obj->getTargetTriple());
    for (auto *s : lto::LTO::getRuntimeLibcallSymbols(TT))
      handleLibcall(s);
  }
  if (errorCount())
    return;

  // FIREBOX PATCH (firebox#4AK): see collectExcludedLibSymbols.
  SmallVector<Symbol *, 0> excludedLibSymbols;
  if (!ctx.arg.relocatable)
    excludedLibSymbols = collectExcludedLibSymbols(args);

  // We process the stub libraries once beofore LTO to ensure that any possible
  // required exports are preserved by the LTO process.
  processStubLibrariesPreLTO();

  // Do link-time optimization if given files are LLVM bitcode files.
  // This compiles bitcode files into real object files.
  if (linkRecord.on) { // FIREBOX PATCH (firebox#B16 R review r2, F2; R4a)
    for (BitcodeFile *f : ctx.bitcodeFiles)
      linkRecordBitcode(f);
    for (Symbol *sym : symtab->symbols())
      if (sym->isDefined() && sym->getFile() &&
          isa<BitcodeFile>(sym->getFile()))
        linkRecord.bitcodeDefiner.emplace(std::string(sym->getName()),
                                          sym->getFile());
  }
  std::vector<ObjFile *> ltoOutputs = symtab->compileBitcodeFiles();
  linkRecord.ltoOutputs.insert(ltoOutputs.begin(), ltoOutputs.end());
  if (errorCount())
    return;
  // FIREBOX PATCH (firebox#J38): see SymbolTable::redemoteProgramMain.
  if (reconcileMain)
    symtab->redemoteProgramMain();

  // The LTO process can generate new undefined symbols, specifically libcall
  // functions.  Because those symbols might be declared in a stub library we
  // need the process the stub libraries once again after LTO to handle all
  // undefined symbols, including ones that didn't exist prior to LTO.
  processStubLibraries();

  writeWhyExtract();

  // Bail out if normal linked output is skipped due to LTO.
  if (ctx.arg.thinLTOIndexOnly)
    return;

  createOptionalSymbols();

  // FIREBOX PATCH (firebox#J38): see SymbolTable::adaptProgramMain. Before
  // the variants, which are adapted to it.
  if (programMain)
    symtab->adaptProgramMain();

  // Resolve any variant symbols that were created due to signature
  // mismatchs.
  symtab->handleSymbolVariants();
  if (errorCount())
    return;

  // FIREBOX PATCH (firebox#J38): see SymbolTable::exportModuleMain.
  if (ctx.arg.shared && symtab->isFireboxLinuxLink())
    symtab->exportModuleMain();

  // FIREBOX PATCH (firebox#J38): see SymbolTable::resolveProgramMain. After
  // the variants, so `main` is its prevailing definition; before the exports,
  // so a synthesized __main_argc_argv is exported as a compiled one is.
  if (programMain) {
    symtab->resolveProgramMain();
    if (errorCount())
      return;
  }

  // FIREBOX PATCH (firebox#MFJ): see SymbolTable::bindThunkCallToMain.
  if (fireboxLinux)
    for (const WrappedSymbol &w : wrapped)
      if (w.name == "main")
        symtab->bindThunkCallToMain();

  // Apply symbol renames for -wrap.
  if (!wrapped.empty())
    wrapSymbols(wrapped);
  // FIREBOX PATCH (firebox#J38): see SymbolTable::wrapProgramMain,
  // bindWrappedReferences and settleWrapSymbol.
  if (fireboxLinux) {
    for (const WrappedSymbol &w : wrapped)
      if (w.name == "main")
        symtab->wrapProgramMain(w.wrap);
    if (!wrapped.empty()) {
      SmallVector<StringRef, 4> names;
      for (const WrappedSymbol &w : wrapped)
        names.push_back(w.name);
      symtab->bindWrappedReferences(names);
    }
    for (const WrappedSymbol &w : wrapped)
      symtab->settleWrapSymbol(w.wrap, w.sym, w.real);
  }
  if (errorCount())
    return;
  // FIREBOX PATCH (firebox#8ZY, #J38): see
  // SymbolTable::separateAdapterAddresses. After every adapter is made.
  if (!ctx.arg.relocatable)
    symtab->separateAdapterAddresses();

  // FIREBOX PATCH (firebox#4AK): what the output exports, before the
  // exports become GC roots (markLive).
  if (!ctx.arg.relocatable)
    scanVersionScript(excludedLibSymbols);
  if (errorCount())
    return;

  for (auto &iter : ctx.arg.exportedSymbols) {
    Symbol *sym = symtab->find(iter.first());
    if (sym && sym->isDefined())
      sym->forceExport = true;
  }

  // FIREBOX PATCH (firebox#7JX): see SymbolTable::exportSharedReferences.
  if (!ctx.arg.relocatable)
    symtab->exportSharedReferences();

  if (!ctx.arg.relocatable && !ctx.isPic) {
    // Add synthetic dummies for weak undefined functions.  Must happen
    // after LTO otherwise functions may not yet have signatures.
    if (linkRecord.on) // FIREBOX PATCH (firebox#B16 R4a): still unresolved
      for (Symbol *sym : symtab->symbols())
        if (sym->isUndefWeak() && sym->isUsedInRegularObj)
          linkRecord.weakStubbed.insert(std::string(sym->getName()));
    symtab->handleWeakUndefines();
  }

  if (entrySym)
    entrySym->setHidden(false);

  if (errorCount())
    return;

  // Split WASM_SEG_FLAG_STRINGS sections into pieces in preparation for garbage
  // collection.
  splitSections();

  // Any remaining lazy symbols should be demoted to Undefined
  demoteLazySymbols();

  // Do size optimizations: garbage collection
  markLive();

  // FIREBOX PATCH (firebox#4AK): which --as-needed libraries were used.
  markNeededSharedFiles(args);

  // Provide the indirect function table if needed.
  ctx.sym.indirectFunctionTable =
      symtab->resolveIndirectFunctionTable(/*required =*/false);

  refuseLegacyMembers(); // FIREBOX PATCH (firebox#B16 P1-4, R4a)
  if (errorCount())
    return;

  // FIREBOX PATCH (firebox#25T): see runGnuDialectForkTransform.
  bool forkTransform = ctx.arg.gnuDialect && !ctx.arg.relocatable &&
                       !ctx.arg.outputFile.empty();
  if (forkTransform)
    ctx.arg.keepSections.insert("target_features");

  // Write the result to the file.
  writeResult();

  if (forkTransform && errorCount() == 0)
    runGnuDialectForkTransform(argsArr[0]);
}

} // namespace lld::wasm
