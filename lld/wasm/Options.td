include "llvm/Option/OptParser.td"

// Convenience classes for long options which only accept two dashes. For lld
// specific or newer long options, we prefer two dashes to avoid collision with
// short options. For many others, we have to accept both forms to be compatible
// with GNU ld.
class FF<string name> : Flag<["--"], name>;
class JJ<string name>: Joined<["--"], name>;

multiclass EEq<string name, string help> {
  def NAME: Separate<["--"], name>;
  def NAME # _eq: Joined<["--"], name # "=">, Alias<!cast<Separate>(NAME)>,
    HelpText<help>;
}

multiclass BB<string name, string help1, string help2> {
  def NAME: Flag<["--"], name>, HelpText<help1>;
  def no_ # NAME: Flag<["--"], "no-" # name>, HelpText<help2>;
}

// For options whose names are multiple letters, either one dash or
// two can precede the option name except those that start with 'o'.
class F<string name>: Flag<["--", "-"], name>;
class J<string name>: Joined<["--", "-"], name>;
class S<string name>: Separate<["--", "-"], name>;

multiclass Eq<string name, string help> {
  def NAME: Separate<["--", "-"], name>;
  def NAME # _eq: Joined<["--", "-"], name # "=">, Alias<!cast<Separate>(NAME)>,
    HelpText<help>;
}

multiclass B<string name, string help1, string help2> {
  def NAME: Flag<["--", "-"], name>, HelpText<help1>;
  def no_ # NAME: Flag<["--", "-"], "no-" # name>, HelpText<help2>;
}

// The following flags are shared with the ELF linker
def Bsymbolic: F<"Bsymbolic">, HelpText<"Bind defined symbols locally">;

// FIREBOX PATCH (firebox#J38)
def Bsymbolic_functions: F<"Bsymbolic-functions">,
  HelpText<"Bind defined functions locally (Firebox Linux targets only)">;

def Bdynamic: F<"Bdynamic">, HelpText<"Link against shared libraries">;

def Bstatic: F<"Bstatic">, HelpText<"Do not link against shared libraries (default)">;

defm allow_multiple_definition: B<"allow-multiple-definition",
    "Allow multiple definitions",
    "Do not allow multiple definitions (default)">;

def build_id: F<"build-id">, HelpText<"Alias for --build-id=fast">;

def build_id_eq: J<"build-id=">, HelpText<"Generate build ID note">,
  MetaVarName<"[fast,sha1,uuid,0x<hexstring>]">;

defm color_diagnostics: B<"color-diagnostics",
  "Alias for --color-diagnostics=always",
  "Alias for --color-diagnostics=never">;
def color_diagnostics_eq: J<"color-diagnostics=">,
  HelpText<"Use colors in diagnostics (default: auto)">,
  MetaVarName<"[auto,always,never]">;

def compress_relocations: F<"compress-relocations">,
  HelpText<"Compress the relocation targets in the code section.">;

defm demangle: B<"demangle",
    "Demangle symbol names (default)",
    "Do not demangle symbol names">;

def emit_relocs: F<"emit-relocs">, HelpText<"Generate relocations in output">;

def error_unresolved_symbols: F<"error-unresolved-symbols">,
  HelpText<"Report unresolved symbols as errors">;

defm export_dynamic: B<"export-dynamic",
    "Put symbols in the dynamic symbol table",
    "Do not put symbols in the dynamic symbol table (default)">;

def end_lib: F<"end-lib">,
  HelpText<"End a grouping of objects that should be treated as if they were together in an archive">;

def entry: S<"entry">, MetaVarName<"<entry>">,
  HelpText<"Name of entry point symbol">;

defm error_limit:
  EEq<"error-limit", "Maximum number of errors to emit before stopping (0 = no limit)">;

defm fatal_warnings: B<"fatal-warnings",
    "Treat warnings as errors",
    "Do not treat warnings as errors (default)">;

defm gc_sections: B<"gc-sections",
    "Enable garbage collection of unused sections (defualt)",
    "Disable garbage collection of unused sections">;

defm merge_data_segments: BB<"merge-data-segments",
    "Enable merging data segments (default)",
    "Disable merging data segments">;

def help: F<"help">, HelpText<"Print option help">;

def library: JoinedOrSeparate<["-"], "l">, MetaVarName<"<libName>">,
  HelpText<"Root name of library to use">;

def library_path: JoinedOrSeparate<["-"], "L">, MetaVarName<"<dir>">,
  HelpText<"Add a directory to the library search path">;

def m: JoinedOrSeparate<["-"], "m">, HelpText<"Set target emulation">;

defm mllvm: Eq<"mllvm", "Additional arguments to forward to LLVM's option processing">;

defm Map: Eq<"Map", "Print a link map to the specified file">;

def noinhibit_exec: F<"noinhibit-exec">,
  HelpText<"Retain the executable output file whenever it is still usable">;

def o: JoinedOrSeparate<["-"], "o">, MetaVarName<"<path>">,
  HelpText<"Path to file to write output">;

def O: JoinedOrSeparate<["-"], "O">, HelpText<"Optimize output file size">;

defm pie: B<"pie",
    "Create a position independent executable",
    "Do not create a position independent executable (default)">;

defm print_gc_sections: B<"print-gc-sections",
    "List removed unused sections",
    "Do not list removed unused sections (default)">;

def print_map: F<"print-map">,
  HelpText<"Print a link map to the standard output">;

def relocatable: F<"relocatable">, HelpText<"Create relocatable object file">;

defm reproduce: EEq<"reproduce", "Dump linker invocation and input files for debugging">;

defm rpath: Eq<"rpath", "Add a DT_RUNPATH to the output">;

defm rsp_quoting: Eq<"rsp-quoting", "Quoting style for response files">,
  MetaVarName<"[posix,windows]">;

def shared: F<"shared">, HelpText<"Build a shared object">;

def start_lib: F<"start-lib">,
  HelpText<"Start a grouping of objects that should be treated as if they were together in an archive">;

def strip_all: F<"strip-all">, HelpText<"Strip all symbols">;

def strip_debug: F<"strip-debug">, HelpText<"Strip debugging information">;

defm threads
    : Eq<"threads", "Number of threads. '1' disables multi-threading. By "
                    "default all available hardware threads are used">;

def trace: F<"trace">, HelpText<"Print the names of the input files">;

defm trace_symbol: Eq<"trace-symbol", "Trace references to symbols">;

defm undefined: Eq<"undefined", "Force undefined symbol during linking">;

defm unresolved_symbols:
  Eq<"unresolved-symbols", "Determine how to handle unresolved symbols">;

def v: Flag<["-"], "v">, HelpText<"Display the version number">;

def verbose: F<"verbose">, HelpText<"Verbose mode">;

def version: F<"version">, HelpText<"Display the version number and exit">;

def warn_unresolved_symbols: F<"warn-unresolved-symbols">,
  HelpText<"Report unresolved symbols as warnings">;

defm wrap: Eq<"wrap", "Use wrapper functions for symbol">,
  MetaVarName<"<symbol>=<symbol>">;

def z: JoinedOrSeparate<["-"], "z">, MetaVarName<"<option>">,
  HelpText<"Linker option extensions">;

// FIREBOX PATCH (firebox#4AK, #E2H): the GNU ld options Linux build systems
// pass on shared links, spelled as ELF lld spells them. Each one either has a
// wasm meaning, implemented in Driver.cpp, or is accepted because the property
// it asks for is already what every wasm module has; the reason is at each
// use. An ELF option that would change the program (a linker script, an
// address, --defsym, -init) and that wasm-ld cannot carry out stays unknown,
// so it is refused loudly.
defm allow_shlib_undefined: B<"allow-shlib-undefined",
    "Allow unresolved references in shared libraries (wasm-ld never checks "
    "them; the loader binds them)",
    "Diagnose unresolved references in shared libraries (not supported)">;

// GNU ld's -f NAME, also joined (-fNAME), which bfd's getopt accepts and ELF
// lld's Separate alias does not: perl's Configure passes ccflags'
// -fstack-protector-strong to a bare `ld` (firebox#H3V).
// FIREBOX PATCH (firebox#H3V): the root GNU ld's default search directories
// are under (its SEARCH_DIR("=...") entries); see Driver.cpp.
defm sysroot: Eq<"sysroot", "Set the system root">;
defm auxiliary: Eq<"auxiliary",
    "Set DT_AUXILIARY (ignored with a warning: a wasm module has no filters)">;
def: JoinedOrSeparate<["-"], "f">, Alias<auxiliary>,
  HelpText<"Alias for --auxiliary">;

defm as_needed: B<"as-needed",
    "Only record NEEDED for shared libraries if used",
    "Always record NEEDED for shared libraries (default)">;

def enable_new_dtags: F<"enable-new-dtags">,
  HelpText<"Record runtime paths with DT_RUNPATH semantics (default; the only "
           "kind dylink.0 has)">;

defm exclude_libs: Eq<"exclude-libs",
    "Exclude static libraries from automatic export">;

def disable_new_dtags: F<"disable-new-dtags">,
  HelpText<"Record runtime paths with DT_RPATH semantics (not supported: "
           "recorded as DT_RUNPATH, with a warning)">;

def push_state: F<"push-state">,
  HelpText<"Save the current state of --as-needed, -static and --whole-archive">;
def pop_state: F<"pop-state">,
  HelpText<"Restore the states saved by --push-state">;

def nostdlib: F<"nostdlib">,
  HelpText<"Only search directories specified on the command line">;
def no_warnings: F<"no-warnings">,
  HelpText<"Suppress warnings and cancel --fatal-warnings">;

defm dynamic_list: Eq<"dynamic-list",
    "Export the listed symbols of a program (a Firebox Linux program exports "
    "every symbol it defines; not supported with -shared)">;

// GNU ld's other names for options above.
def: Flag<["-"], "Bshareable">, Alias<shared>, HelpText<"Alias for --shared">;
def: F<"pic-executable">, Alias<pie>, HelpText<"Alias for --pie">;
def: JoinedOrSeparate<["-"], "R">, Alias<rpath>, HelpText<"Alias for --rpath">;
def: Separate<["--", "-"], "output">, Alias<o>, HelpText<"Alias for -o">;
def: Joined<["--", "-"], "output=">, Alias<o>, HelpText<"Alias for -o">;
def: Flag<["-"], "q">, Alias<emit_relocs>, HelpText<"Alias for --emit-relocs">;
def: Flag<["-"], "w">, Alias<no_warnings>, HelpText<"Alias for --no-warnings">;

// FIREBOX PATCH (firebox#GAZ, #F67): options Linux links pass that ask
// nothing of a wasm module, so they are accepted and ignored, most of them as
// ELF lld ignores them. Either the linker already does it whatever the order
// (archive groups), or it finds what the option would help it find without
// help (-rpath-link: the loader, not the link, resolves a library's own
// libraries), or the option is about the layout, relocations, tables,
// compression or diagnostics of an ELF file.
class Ignored<string name>: F<name>, HelpText<"Ignored for compatibility with GNU ld">;
multiclass IgnoredEq<string name> {
  def NAME: Separate<["--", "-"], name>, HelpText<"Ignored for compatibility with GNU ld">;
  def NAME # _eq: Joined<["--", "-"], name # "=">, Alias<!cast<Separate>(NAME)>;
}
def start_group: Ignored<"start-group">;
def end_group: Ignored<"end-group">;
def: Flag<["-"], "(">, Alias<start_group>;
def: Flag<["-"], ")">, Alias<end_group>;
foreach name = ["rpath-link", "hash-style", "dynamic-linker",
                "compress-debug-sections", "symbol-ordering-file",
                "sort-section", "orphan-handling", "pack-dyn-relocs",
                "export-dynamic-symbol", "export-dynamic-symbol-list",
                "plugin", "warn-backrefs-exclude", "keep-unique"] in {
  defm ignored_eq_ # !subst("-", "_", name): IgnoredEq<name>;
}
foreach name = ["no-dynamic-linker", "eh-frame-hdr", "no-eh-frame-hdr",
                "relax", "no-relax", "icf=all", "icf=safe", "icf=none",
                "gdb-index", "no-gdb-index", "rosegment", "no-rosegment",
                "sort-common", "stats", "warn-once", "warn-common",
                "no-warn-common", "warn-execstack", "warn-shared-textrel",
                "warn-backrefs", "no-warn-backrefs", "warn-symbol-ordering",
                "no-warn-symbol-ordering", "no-warn-mismatch",
                "warn-ifunc-textrel", "no-warn-ifunc-textrel",
                "check-sections", "no-check-sections", "discard-all",
                "discard-locals", "discard-none", "no-keep-memory",
                "no-add-needed", "no-copy-dt-needed-entries",
                "no-ctors-in-init-array", "fortran-common",
                "no-fortran-common", "gnu-unique", "no-gnu-unique",
                "mmap-output-file", "no-mmap-output-file",
                "secure-plt", "long-plt"] in
  def ignored_ # !subst("=", "_", !subst("-", "_", name)): Ignored<name>;
foreach name = ["g", "d", "x", "X"] in
  def ignored_dash_ # name: Flag<["-"], name>, HelpText<"Ignored for compatibility with GNU ld">;
def ignored_plugin_opt: Joined<["--", "-"], "plugin-opt=">,
  HelpText<"Ignored for compatibility with GNU ld">;
def ignored_G: JoinedOrSeparate<["-"], "G">,
  HelpText<"Ignored for compatibility with GNU ld">;

def no_undefined: F<"no-undefined">,
  HelpText<"Report unresolved symbols even if the linker is creating a shared "
           "library">;

defm undefined_version: B<"undefined-version",
    "Allow unused version in version script (default, as GNU ld)",
    "Report version scripts that refer to undefined symbols">;

defm version_script: Eq<"version-script", "Read a version script">;

// The follow flags are unique to wasm

def allow_undefined: F<"allow-undefined">,
  HelpText<"Allow undefined symbols in linked binary. "
           "This options is equivalent to --import-undefined "
           "and --unresolved-symbols=ignore-all">;

def import_undefined: F<"import-undefined">,
  HelpText<"Turn undefined symbols into imports where possible">;

def allow_undefined_file: J<"allow-undefined-file=">,
  HelpText<"Allow symbols listed in <file> to be undefined in linked binary">;

def allow_undefined_file_s: Separate<["-"], "allow-undefined-file">,
  Alias<allow_undefined_file>;

defm export: Eq<"export", "Force a symbol to be exported">;

defm export_if_defined: Eq<"export-if-defined",
     "Force a symbol to be exported, if it is defined in the input">;

def export_all: FF<"export-all">,
  HelpText<"Export all symbols (normally combined with --no-gc-sections)">;

def export_table: FF<"export-table">,
  HelpText<"Export function table to the environment">;

def growable_table: FF<"growable-table">,
  HelpText<"Remove maximum size from function table, allowing table to grow">;

def global_base: JJ<"global-base=">,
  HelpText<"Memory offset at which to place global data (Defaults to 1024)">;

defm keep_section: Eq<"keep-section",
     "Preserve a section even when --strip-all is given. This is useful for compiler drivers such as clang or emcc that, for example, depend on the features section for post-link processing. Can be specified multiple times to keep multiple sections">;

def import_memory: FF<"import-memory">,
  HelpText<"Import the module's memory from the default module of \"env\" with the name \"memory\".">;
def import_memory_with_name: JJ<"import-memory=">,
  HelpText<"Import the module's memory from the passed module with the passed name.">,
  MetaVarName<"<module>,<name>">;

def export_memory: FF<"export-memory">,
  HelpText<"Export the module's memory with the default name of \"memory\"">;
def export_memory_with_name: JJ<"export-memory=">,
  HelpText<"Export the module's memory with the passed name">;

def shared_memory: FF<"shared-memory">,
  HelpText<"Use shared linear memory">;

defm soname: Eq<"soname", "Set the module name in the generated name section, and write the firebox.soname section that modules linking against this one record as NEEDED">;
def: JoinedOrSeparate<["-"], "h">, Alias<soname>, HelpText<"Alias for --soname">;

def import_table: FF<"import-table">,
  HelpText<"Import function table from the environment">;

def initial_heap: JJ<"initial-heap=">,
  HelpText<"Initial size of the heap">;

def page_size: JJ<"page-size=">,
  HelpText<"The Wasm page size (Defaults to 65536)">;

def initial_memory: JJ<"initial-memory=">,
  HelpText<"Initial size of the linear memory">;

def max_memory: JJ<"max-memory=">,
  HelpText<"Maximum size of the linear memory">;

def no_growable_memory: FF<"no-growable-memory">,
  HelpText<"Set maximum size of the linear memory to its initial size">;

def no_entry: FF<"no-entry">,
  HelpText<"Do not output any entry point">;

def no_shlib_sigcheck: FF<"no-shlib-sigcheck">,
  HelpText<"Do not check signatures of functions defined in shared libraries.">;

defm stack_first: B<"stack-first",
    "Place stack at start of linear memory (default)",
    "Place the stack after static data region">;

def table_base: JJ<"table-base=">,
  HelpText<"Table offset at which to place address taken functions (Defaults to 1)">;

defm whole_archive: B<"whole-archive",
    "Force load of all members in a static library",
    "Do not force load of all members in a static library (default)">;

def why_extract: JJ<"why-extract=">, HelpText<"Print to a file about why archive members are extracted">;

// FIREBOX PATCH (firebox#B16 P1-4, R4a): the clang driver passes it on a
// Firebox Linux link of a recipe build; see refuseLegacyMembers in Driver.cpp.
// (The link recorder itself takes no flag: FIREBOX_LINK_RECORD_DIR,
// FIREBOX_LINK_BUILD_ID and FIREBOX_LINK_RECORD_PACKAGE turn it on; see
// finishLinkRecord.)
// FIREBOX PATCH (firebox#J38): see Config::fireboxLinux. The clang driver
// passes it on every Firebox Linux link, -shared and -r included.
def firebox_linux: FF<"firebox-linux">, Flags<[HelpHidden]>,
  HelpText<"This is a Firebox Linux link: resolve symbols as ELF does, and a program's main as Linux does">;

// FIREBOX PATCH (firebox#PNT): the clang driver links a module the fork
// transform rewrites to a temporary file, and names the real output here.
def firebox_output_name: JJ<"firebox-output-name=">, Flags<[HelpHidden]>,
  MetaVarName<"<file>">,
  HelpText<"The file -o's module is finally written to: its name is the name section's module name">;

def firebox_refuse_legacy_members: JJ<"firebox-refuse-legacy-members=">,
  Flags<[HelpHidden]>, MetaVarName<"<sysroot>">,
  HelpText<"Fail on an archive member from a legacy-family library directory">;

defm check_features: BB<"check-features",
    "Check feature compatibility of linked objects (default)",
    "Ignore feature compatibility of linked objects">;

def features: CommaJoined<["--", "-"], "features=">,
  HelpText<"Comma-separated used features, inferred from input objects by default.">;

def extra_features: CommaJoined<["--", "-"], "extra-features=">,
  HelpText<"Comma-separated list of features to add to the default set of features inferred from input objects.">;

// Aliases
def: JoinedOrSeparate<["-"], "e">, Alias<entry>;
def: J<"entry=">, Alias<entry>;
def: F<"call_shared">, Alias<Bdynamic>, HelpText<"Alias for --Bdynamic">;
def: F<"dy">, Alias<Bdynamic>, HelpText<"Alias for --Bdynamic">;
def: F<"dn">, Alias<Bstatic>, HelpText<"Alias for --Bstatic">;
def: F<"non_shared">, Alias<Bstatic>, HelpText<"Alias for --Bstatic">;
def: F<"static">, Alias<Bstatic>, HelpText<"Alias for --Bstatic">;
def: Flag<["-"], "E">, Alias<export_dynamic>, HelpText<"Alias for --export-dynamic">;
def: Flag<["-"], "i">, Alias<initial_memory>;
def: Separate<["--", "-"], "library">, Alias<library>;
def: Joined<["--", "-"], "library=">, Alias<library>;
def: Separate<["--", "-"], "library-path">, Alias<library_path>;
def: Joined<["--", "-"], "library-path=">, Alias<library_path>;
def: Flag<["-"], "M">, Alias<print_map>, HelpText<"Alias for --print-map">;
def: Flag<["-"], "r">, Alias<relocatable>;
def: Flag<["-"], "s">, Alias<strip_all>, HelpText<"Alias for --strip-all">;
def: Flag<["-"], "S">, Alias<strip_debug>, HelpText<"Alias for --strip-debug">;
def: Flag<["-"], "t">, Alias<trace>, HelpText<"Alias for --trace">;
def: JoinedOrSeparate<["-"], "y">, Alias<trace_symbol>, HelpText<"Alias for --trace-symbol">;
def: JoinedOrSeparate<["-"], "u">, Alias<undefined>;
def: Flag<["-"], "V">, Alias<v>, HelpText<"Alias for -v">;

// LTO-related options.
def lto_O: JJ<"lto-O">, MetaVarName<"<opt-level>">,
  HelpText<"Optimization level for LTO">;
def lto_CGO: JJ<"lto-CGO">, MetaVarName<"<cgopt-level>">,
  HelpText<"Codegen optimization level for LTO">;
def lto_partitions: JJ<"lto-partitions=">,
  HelpText<"Number of LTO codegen partitions">;
def lto_obj_path_eq: JJ<"lto-obj-path=">;
def disable_verify: F<"disable-verify">;
def save_temps: F<"save-temps">, HelpText<"Save intermediate LTO compilation results">;
def thinlto_cache_dir: JJ<"thinlto-cache-dir=">,
  HelpText<"Path to ThinLTO cached object file directory">;
defm thinlto_cache_policy: EEq<"thinlto-cache-policy", "Pruning policy for the ThinLTO cache">;
def thinlto_emit_index_files: FF<"thinlto-emit-index-files">;
def thinlto_emit_imports_files: FF<"thinlto-emit-imports-files">;
def thinlto_index_only: FF<"thinlto-index-only">;
def thinlto_index_only_eq: JJ<"thinlto-index-only=">;
def thinlto_jobs: JJ<"thinlto-jobs=">,
  HelpText<"Number of ThinLTO jobs. Default to --threads=">;
def thinlto_object_suffix_replace_eq: JJ<"thinlto-object-suffix-replace=">;
def thinlto_prefix_replace_eq: JJ<"thinlto-prefix-replace=">;
def lto_debug_pass_manager: FF<"lto-debug-pass-manager">,
  HelpText<"Debug new pass manager">;

// Experimental PIC mode.
def experimental_pic: FF<"experimental-pic">,
  HelpText<"Enable Experimental PIC">;
