// A basic clang -cc1 command-line. WebAssembly is somewhat special in
// enabling -fvisibility=hidden by default.

// RUN: %clang -### %s --target=wasm32-unknown-unknown 2>&1 \
// RUN:   | FileCheck -check-prefix=CC1 %s
// CC1: "-cc1" "-triple" "wasm32-unknown-unknown" {{.*}} "-fvisibility=hidden" {{.*}}

// Ditto, but ensure that a user -fvisibility=default disables the default
// -fvisibility=hidden.

// RUN: %clang -### %s --target=wasm32-unknown-unknown -fvisibility=default 2>&1 \
// RUN:   | FileCheck -check-prefix=FVISIBILITY_DEFAULT %s
// FVISIBILITY_DEFAULT-NOT: hidden

// A basic C link command-line with unknown OS.

// RUN: %clang -### --target=wasm32-unknown-unknown --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK %s
// LINK: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK: wasm-ld{{.*}}" "-L/foo/lib" "crt1.o" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// A basic C link command-line with optimization with unknown OS.

// RUN: %clang -### -O2 --target=wasm32-unknown-unknown --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_OPT %s
// LINK_OPT: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_OPT: wasm-ld{{.*}}" "-L/foo/lib" "crt1.o" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// A basic C link command-line with known OS.

// RUN: %clang -### --target=wasm32-wasi --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_KNOWN %s
// LINK_KNOWN: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_KNOWN: wasm-ld{{.*}}" "-L/foo/lib/wasm32-wasi" "crt1.o" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// -shared should be passed through to `wasm-ld` and include crt1-reactor.o with a known OS.

// RUN: %clang -### -shared -mexec-model=reactor --target=wasm32-wasi --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_KNOWN_SHARED %s
// LINK_KNOWN_SHARED: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_KNOWN_SHARED: wasm-ld{{.*}}" "-L/foo/lib/wasm32-wasi" "crt1-reactor.o" "--entry" "_initialize" "-shared" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// -shared should be passed through to `wasm-ld` and include crt1-reactor.o with an unknown OS.

// RUN: %clang -### -shared -mexec-model=reactor --target=wasm32-unknown-unknown --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_UNKNOWN_SHARED %s
// LINK_UNKNOWN_SHARED: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_UNKNOWN_SHARED: wasm-ld{{.*}}" "crt1-reactor.o" "--entry" "_initialize" "-shared" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// A basic C link command-line with optimization with known OS.

// RUN: %clang -### -O2 --target=wasm32-wasi --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_OPT_KNOWN %s
// LINK_OPT_KNOWN: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_OPT_KNOWN: wasm-ld{{.*}}" "-L/foo/lib/wasm32-wasi" "crt1.o" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// A basic C compile command-line with known OS.

// RUN: %clang -### --target=wasm32-wasi --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=COMPILE %s
// COMPILE: "-cc1" {{.*}} "-internal-isystem" "/foo/include/wasm32-wasi" "-internal-isystem" "/foo/include"

// -fPIC should work on a known OS

// RUN: %clang -### -fPIC --target=wasm32-wasi --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=COMPILE_KNOWN_PIC %s
// COMPILE_KNOWN_PIC: "-cc1" {{.*}} "-mrelocation-model" "pic" "-pic-level" "2" {{.*}} "-internal-isystem" "/foo/include/wasm32-wasi" "-internal-isystem" "/foo/include"

// -fPIC should work on an unknown OS

// RUN: %clang -### -fPIC --target=wasm32-unknown-unknown --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=COMPILE_UNKNOWN_PIC %s
// COMPILE_UNKNOWN_PIC: "-cc1" {{.*}} "-mrelocation-model" "pic" "-pic-level" "2"

// Thread-related command line tests.

// '-pthread' sets +atomics, +bulk-memory, +mutable-globals, +sign-ext, and --shared-memory
// RUN: %clang -### --target=wasm32-unknown-unknown --sysroot=/foo %s -pthread 2>&1 \
// RUN:  | FileCheck -check-prefix=PTHREAD %s
// PTHREAD: "-cc1" {{.*}} "-target-feature" "+atomics" "-target-feature" "+bulk-memory" "-target-feature" "+mutable-globals" "-target-feature" "+sign-ext"
// PTHREAD: wasm-ld{{.*}}" "--shared-memory" "-lpthread"
//
// '-pthread' with '-nostdlib' should still set '--shared-memory' but not include '-lpthread'
// RUN: %clang -### --target=wasm32-unknown-unknown --sysroot=/foo %s -pthread -nostdlib 2>&1 \
// RUN:  | FileCheck -check-prefix=PTHREAD-NOSTDLIB %s
// PTHREAD-NOSTDLIB: "-cc1" {{.*}} "-target-feature" "+atomics" "-target-feature" "+bulk-memory" "-target-feature" "+mutable-globals" "-target-feature" "+sign-ext"
// PTHREAD-NOSTDLIB: wasm-ld{{.*}}" "--shared-memory" "-o" "a.out"

// '-pthread' not allowed with '-mno-atomics'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -pthread -mno-atomics 2>&1 \
// RUN:   | FileCheck -check-prefix=PTHREAD_NO_ATOMICS %s
// PTHREAD_NO_ATOMICS: invalid argument '-pthread' not allowed with '-mno-atomics'

// '-pthread' not allowed with '-mno-bulk-memory'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -pthread -mno-bulk-memory 2>&1 \
// RUN:   | FileCheck -check-prefix=PTHREAD_NO_BULK_MEM %s
// PTHREAD_NO_BULK_MEM: invalid argument '-pthread' not allowed with '-mno-bulk-memory'

// '-pthread' not allowed with '-mno-mutable-globals'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -pthread -mno-mutable-globals 2>&1 \
// RUN:   | FileCheck -check-prefix=PTHREAD_NO_MUT_GLOBALS %s
// PTHREAD_NO_MUT_GLOBALS: invalid argument '-pthread' not allowed with '-mno-mutable-globals'

// '-pthread' not allowed with '-mno-sign-ext'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -pthread -mno-sign-ext 2>&1 \
// RUN:   | FileCheck -check-prefix=PTHREAD_NO_SIGN_EXT %s
// PTHREAD_NO_SIGN_EXT: invalid argument '-pthread' not allowed with '-mno-sign-ext'

// 'wasm32-wasi-threads' does the same thing as '-pthread'
// RUN: %clang -### --target=wasm32-wasi-threads --sysroot=/foo %s 2>&1 \
// RUN:  | FileCheck -check-prefix=WASI_THREADS %s
// WASI_THREADS: "-cc1" {{.*}} "-target-feature" "+atomics" "-target-feature" "+bulk-memory" "-target-feature" "+mutable-globals" "-target-feature" "+sign-ext"
// WASI_THREADS: wasm-ld{{.*}}" "--shared-memory" "-lpthread"

// '-mllvm -emscripten-cxx-exceptions-allowed=foo,bar' sets
// '-mllvm --force-attribute=foo:noinline -mllvm --force-attribute=bar:noinline'
// RUN: %clang -### --target=wasm32-unknown-unknown \
// RUN:    --sysroot=/foo %s -mllvm -enable-emscripten-cxx-exceptions \
// RUN:    -mllvm -emscripten-cxx-exceptions-allowed=foo,bar 2>&1 \
// RUN:  | FileCheck -check-prefix=EMSCRIPTEN_EH_ALLOWED_NOINLINE %s
// EMSCRIPTEN_EH_ALLOWED_NOINLINE: "-cc1" {{.*}} "-mllvm" "--force-attribute=foo:noinline" "-mllvm" "--force-attribute=bar:noinline"

// '-mllvm -emscripten-cxx-exceptions-allowed' only allowed with
// '-mllvm -enable-emscripten-cxx-exceptions'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -emscripten-cxx-exceptions-allowed 2>&1 \
// RUN:   | FileCheck -check-prefix=EMSCRIPTEN_EH_ALLOWED_WO_ENABLE %s
// EMSCRIPTEN_EH_ALLOWED_WO_ENABLE: invalid argument '-mllvm -emscripten-cxx-exceptions-allowed' only allowed with '-mllvm -enable-emscripten-cxx-exceptions'

// '-fwasm-exceptions' sets +exception-handling, -multivalue, -reference-types,
// "-exception-model=wasm", and '-mllvm -wasm-enable-eh'
// RUN: %clang -### --target=wasm32-unknown-unknown \
// RUN:    --sysroot=/foo %s -fwasm-exceptions 2>&1 \
// RUN:  | FileCheck -check-prefix=WASM_EXCEPTIONS %s
// WASM_EXCEPTIONS: "-cc1" {{.*}} "-target-feature" "+exception-handling" "-target-feature" "+multivalue" "-target-feature" "+reference-types" "-exception-model=wasm" "-mllvm" "-wasm-enable-eh"

// '-fwasm-exceptions' not allowed with
// '-mllvm -enable-emscripten-cxx-exceptions'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -fwasm-exceptions \
// RUN:     -mllvm -enable-emscripten-cxx-exceptions 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_EXCEPTIONS_EMSCRIPTEN_EH %s
// WASM_EXCEPTIONS_EMSCRIPTEN_EH: invalid argument '-fwasm-exceptions' not allowed with '-enable-emscripten-cxx-exceptions'

// '-fwasm-exceptions' not allowed with '-mllvm -enable-emscripten-sjlj'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -fwasm-exceptions \
// RUN:     -mllvm -enable-emscripten-sjlj 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_EXCEPTIONS_EMSCRIPTEN_SJLJ %s
// WASM_EXCEPTIONS_EMSCRIPTEN_SJLJ: invalid argument '-fwasm-exceptions' not allowed with '-enable-emscripten-sjlj'

// '-fwasm-exceptions' not allowed with '-mno-exception-handling'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -fwasm-exceptions -mno-exception-handling 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_EXCEPTIONS_NO_EH %s
// WASM_EXCEPTIONS_NO_EH: invalid argument '-fwasm-exceptions' not allowed with '-mno-exception-handling'

// '-fwasm-exceptions' not allowed with '-mno-multivalue'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -fwasm-exceptions -mno-multivalue 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_EXCEPTIONS_NO_MULTIVALUE %s
// WASM_EXCEPTIONS_NO_MULTIVALUE: invalid argument '-fwasm-exceptions' not allowed with '-mno-multivalue'

// '-fwasm-exceptions' not allowed with '-mno-reference-types'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -fwasm-exceptions -mno-reference-types 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_EXCEPTIONS_NO_REFERENCE_TYPES %s
// WASM_EXCEPTIONS_NO_REFERENCE_TYPES: invalid argument '-fwasm-exceptions' not allowed with '-mno-reference-types'

// '-mllvm -wasm-enable-sjlj' sets +exception-handling, +multivalue,
// +reference-types and '-exception-model=wasm'
// RUN: %clang -### --target=wasm32-unknown-unknown \
// RUN:    --sysroot=/foo %s -mllvm -wasm-enable-sjlj 2>&1 \
// RUN:  | FileCheck -check-prefix=WASM_SJLJ %s
// WASM_SJLJ: "-cc1" {{.*}} "-target-feature" "+exception-handling" "-target-feature" "+multivalue" "-target-feature" "+reference-types" "-exception-model=wasm"

// '-mllvm -wasm-enable-sjlj' not allowed with
// '-mllvm -enable-emscripten-cxx-exceptions'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-enable-sjlj \
// RUN:     -mllvm -enable-emscripten-cxx-exceptions 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_SJLJ_EMSCRIPTEN_EH %s
// WASM_SJLJ_EMSCRIPTEN_EH: invalid argument '-wasm-enable-sjlj' not allowed with '-enable-emscripten-cxx-exceptions'

// '-mllvm -wasm-enable-sjlj' not allowed with '-mllvm -enable-emscripten-sjlj'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-enable-sjlj \
// RUN:     -mllvm -enable-emscripten-sjlj 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_SJLJ_EMSCRIPTEN_SJLJ %s
// WASM_SJLJ_EMSCRIPTEN_SJLJ: invalid argument '-wasm-enable-sjlj' not allowed with '-enable-emscripten-sjlj'

// '-mllvm -wasm-enable-sjlj' not allowed with '-mno-exception-handling'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-enable-sjlj -mno-exception-handling \
// RUN:     2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_SJLJ_NO_EH %s
// WASM_SJLJ_NO_EH: invalid argument '-wasm-enable-sjlj' not allowed with '-mno-exception-handling'

// '-mllvm -wasm-enable-sjlj' not allowed with '-mno-multivalue'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-enable-sjlj -mno-multivalue 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_SJLJ_NO_MULTIVALUE %s
// WASM_SJLJ_NO_MULTIVALUE: invalid argument '-wasm-enable-sjlj' not allowed with '-mno-multivalue'

// '-mllvm -wasm-enable-sjlj' not allowed with '-mno-reference-types'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-enable-sjlj \
// RUN:     -mno-reference-types 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_SJLJ_NO_REFERENCE_TYPES %s
// WASM_SJLJ_NO_REFERENCE_TYPES: invalid argument '-wasm-enable-sjlj' not allowed with '-mno-reference-types'

// '-mllvm -wasm-use-legacy-eh' not allowed with
// '-mllvm -enable-emscripten-cxx-exceptions'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-use-legacy-eh \
// RUN:     -mllvm -enable-emscripten-cxx-exceptions 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_LEGACY_EH_EMSCRIPTEN_EH %s
// WASM_LEGACY_EH_EMSCRIPTEN_EH: invalid argument '-wasm-use-legacy-eh' not allowed with '-enable-emscripten-cxx-exceptions'

// '-mllvm -wasm-use-legacy-eh' not allowed with '-mllvm -enable-emscripten-sjlj'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-use-legacy-eh \
// RUN:     -mllvm -enable-emscripten-sjlj 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_LEGACY_EH_EMSCRIPTEN_SJLJ %s
// WASM_LEGACY_EH_EMSCRIPTEN_SJLJ: invalid argument '-wasm-use-legacy-eh' not allowed with '-enable-emscripten-sjlj'

// '-mllvm -wasm-use-legacy-eh' not allowed with '-mno-exception-handling'
// RUN: not %clang -### --target=wasm32-unknown-unknown \
// RUN:     --sysroot=/foo %s -mllvm -wasm-use-legacy-eh \
// RUN:     -mno-exception-handling 2>&1 \
// RUN:   | FileCheck -check-prefix=WASM_LEGACY_EH_NO_EH %s
// WASM_LEGACY_EH_NO_EH: invalid argument '-wasm-use-legacy-eh' not allowed with '-mno-exception-handling'

// When invoking clang with multiple files in a single command line, target
// feature flags should be equally added to the multiple clang-cc1 command lines
// RUN: %clang -### --target=wasm32-unknown-unknown \
// RUN:    --sysroot=/foo %s %s -mllvm -wasm-enable-sjlj 2>&1 \
// RUN:  | FileCheck -check-prefix=WASM_SJLJ_MULTI_FILES %s
// WASM_SJLJ_MULTI_FILES: "-cc1" {{.*}} "-target-feature" "+exception-handling" "-target-feature" "+multivalue" "-target-feature" "+reference-types" "-exception-model=wasm"
// WASM_SJLJ_MULTI_FILES: "-cc1" {{.*}} "-target-feature" "+exception-handling" "-target-feature" "+multivalue" "-target-feature" "+reference-types" "-exception-model=wasm"

// RUN: %clang -### %s -fsanitize=address --target=wasm32-unknown-emscripten 2>&1 | FileCheck -check-prefix=CHECK-ASAN-EMSCRIPTEN %s
// CHECK-ASAN-EMSCRIPTEN: "-fsanitize=address"
// CHECK-ASAN-EMSCRIPTEN: "-fsanitize-address-globals-dead-stripping"

// RUN: not %clang -### %s -fsanitize=function --target=wasm32-unknown-emscripten 2>&1 | FileCheck --check-prefix=FUNCTION %s
// FUNCTION: error: unsupported option '-fsanitize=function' for target 'wasm32-unknown-emscripten'

// Basic exec-model tests.

// RUN: %clang -### %s --target=wasm32-unknown-unknown --sysroot=%s/no-sysroot-there -mexec-model=command 2>&1 \
// RUN:   | FileCheck -check-prefix=CHECK-COMMAND %s
// CHECK-COMMAND: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// CHECK-COMMAND: wasm-ld{{.*}}" "crt1.o" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// RUN: %clang -### %s --target=wasm32-unknown-unknown --sysroot=%s/no-sysroot-there -mexec-model=reactor 2>&1 \
// RUN:   | FileCheck -check-prefix=CHECK-REACTOR %s
// CHECK-REACTOR: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// CHECK-REACTOR: wasm-ld{{.*}}" "crt1-reactor.o" "--entry" "_initialize" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// -fPIC implies +mutable-globals

// RUN: %clang -### %s --target=wasm32-unknown-unknown --sysroot=%s/no-sysroot-there -fPIC 2>&1 \
// RUN:   | FileCheck -check-prefix=CHECK-PIC %s
// CHECK-PIC: "-cc1" {{.*}} "-target-feature" "+mutable-globals"

// '-mno-mutable-globals' is not allowed with '-fPIC'
// RUN: not %clang -### %s --target=wasm32-unknown-unknown --sysroot=%s/no-sysroot-there -fPIC -mno-mutable-globals %s 2>&1 \
// RUN:   | FileCheck -check-prefix=PIC_NO_MUTABLE_GLOBALS %s
// PIC_NO_MUTABLE_GLOBALS: error: invalid argument '-fPIC' not allowed with '-mno-mutable-globals'

// Test that `wasm32-wasip2` invokes the `wasm-component-ld` linker by default
// instead of `wasm-ld`.

// RUN: %clang -### -O2 --target=wasm32-wasip2 %s --sysroot /foo 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_WASIP2 %s
// LINK_WASIP2: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_WASIP2: wasm-component-ld{{.*}}" "-L/foo/lib/wasm32-wasip2" "crt1.o" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// Test that on `wasm32-wasip2` the `wasm-component-ld` programs is told where
// to find `wasm-ld` by default.

// RUN: %clang -### -O2 --target=wasm32-wasip2 %s --sysroot /foo 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_WASIP2_FIND_WASMLD %s
// LINK_WASIP2_FIND_WASMLD: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_WASIP2_FIND_WASMLD: wasm-component-ld{{.*}}" {{.*}} "--wasm-ld-path" "{{.*}}wasm-ld{{.*}}" {{.*}} "[[temp]]" {{.*}}

// If `wasm32-wasip2` is configured with `wasm-ld` as a linker then don't pass
// the `--wasm-ld-path` flag.

// RUN: %clang -### -O2 --target=wasm32-wasip2 -fuse-ld=lld %s --sysroot /foo 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_WASIP2_USE_WASMLD %s
// LINK_WASIP2_USE_WASMLD: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_WASIP2_USE_WASMLD: wasm-ld{{.*}}" "-m" "wasm32" {{.*}} "[[temp]]" {{.*}}

// Basic `wasm32-linux-muslwali` compile-link test.

// RUN: %clang -### --target=wasm32-linux-muslwali --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LINK_WALI_BASIC %s
// LINK_WALI_BASIC: "-cc1" {{.*}} "-o" "[[temp:[^"]*]]"
// LINK_WALI_BASIC: wasm-ld{{.*}}" "-L/foo/lib/wasm32-linux-muslwali" "crt1.o" "[[temp]]" "-lc" "{{.*[/\\]}}libclang_rt.builtins.a" "-o" "a.out"

// `__wali__` belongs to the muslwali environment alone (firebox#B16): a plain
// wasm32 Linux triple keeps __linux__ and its 32-bit long without claiming it.

// RUN: %clang -E -dM --target=wasm32-linux-muslwali -x c /dev/null 2>&1 \
// RUN:   | FileCheck -check-prefix=WALI_MACROS %s
// WALI_MACROS: #define __wali__ 1
// RUN: %clang -E -dM --target=wasm32-unknown-linux-musl -x c /dev/null 2>&1 \
// RUN:   | FileCheck -check-prefix=LINUX_MUSL_MACROS %s
// LINUX_MUSL_MACROS-NOT: #define __wali__
// LINUX_MUSL_MACROS: #define __linux__ 1

// Firebox Linux, `wasm{32,64}-unknown-linux-muslfirebox` (firebox#B16): Linux
// on a wasm architecture. Linux's macros and none of WASI's or WALI's; the
// wasm C ABI's widths (ILP32/LP64) with musl's type identities; threaded.

// RUN: %clang -E -dM --target=wasm32-unknown-linux-muslfirebox -x c /dev/null 2>&1 \
// RUN:   | FileCheck -check-prefixes=FBX_MACROS,FBX_MACROS32 %s
// RUN: %clang -E -dM --target=wasm64-unknown-linux-muslfirebox -x c /dev/null 2>&1 \
// RUN:   | FileCheck -check-prefixes=FBX_MACROS,FBX_MACROS64 %s
// FBX_MACROS-NOT: #define __wasi__
// FBX_MACROS-NOT: #define __wali__
// FBX_MACROS32: #define __INT64_TYPE__ long long int
// FBX_MACROS64: #define __INT64_TYPE__ long int
// FBX_MACROS32: #define __INTMAX_TYPE__ long long int
// FBX_MACROS64: #define __INTMAX_TYPE__ long int
// FBX_MACROS32: #define __INTPTR_TYPE__ long int
// FBX_MACROS64: #define __INT_LEAST64_TYPE__ long int
// FBX_MACROS32: #define __LONG_WIDTH__ 32
// FBX_MACROS64: #define __LONG_WIDTH__ 64
// FBX_MACROS: #define __SIG_ATOMIC_WIDTH__ 32
// FBX_MACROS32: #define __SIZE_TYPE__ long unsigned int
// FBX_MACROS64: #define __SIZE_TYPE__ long unsigned int
// FBX_MACROS: #define __WINT_TYPE__ unsigned int
// FBX_MACROS: #define __gnu_linux__ 1
// FBX_MACROS: #define __linux 1
// FBX_MACROS: #define __linux__ 1
// FBX_MACROS: #define __unix 1
// FBX_MACROS: #define __unix__ 1
// FBX_MACROS32: #define __wasm32__ 1
// FBX_MACROS64: #define __wasm64__ 1
// FBX_MACROS: #define __wasm__ 1
// FBX_MACROS: #define __wasm_atomics__ 1

// A sysroot holding the linux providers, as wasm-ld finds them by path.
// RUN: rm -rf %t && mkdir -p %t/lib/wasm32-linux-muslfirebox/static %t/lib/wasm64-linux-muslfirebox
// RUN: touch %t/lib/wasm32-linux-muslfirebox/libc.musl-wasm32.so.1 %t/lib/wasm64-linux-muslfirebox/libc.musl-wasm64.so.1

// The default main is a threaded PIE that names the provider once, as `-lc`
// (a Linux driver's spelling, which build systems read off this line), which
// wasm-ld resolves to the provider in the multiarch directory (firebox#4PH).
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_PIE %s
// FBX_PIE: "-cc1" {{.*}} "-pic-level" "2" "-pic-is-pie" {{.*}} "-target-feature" "+atomics" {{.*}} "-o" "[[temp:[^"]*]]"
// FBX_PIE: wasm-ld{{.*}}" "-m" "wasm32" "-pie" "--experimental-pic" "--firebox-linux" {{.*}} "--import-memory" "--max-memory=4294967296" "--export-if-defined=__main_argc_argv" "--export-dynamic" "-L[[SYSROOT:[^"]*]]/lib/wasm32-linux-muslfirebox" "-L[[SYSROOT]]/lib" "Scrt1.o" "[[temp]]" "--shared-memory" "-lc" "{{.*[/\\]}}libclang_rt.builtins{{.*}}.a" "-o" "a.out"
// FBX_PIE-NOT: libc.musl
// FBX_PIE-NOT: "-lc"
// FBX_PIE-NOT: "-lpthread"
// FBX_PIE-NOT: --table-base
// FBX_PIE-NOT: --export-table

// -no-pie links the same program (firebox#KGC): the loader supplies its memory
// and table and puts it at an address the program itself fixes. -fno-pie code
// is compiled relocatable for it, except for a -static link.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -no-pie -fno-pie -static-libgcc -march=native -mtune=native %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_NOPIE %s
// FBX_NOPIE-NOT: warning:
// FBX_NOPIE: "-cc1" {{.*}} "-pic-level" "2" "-pic-is-pie"
// FBX_NOPIE: wasm-ld{{.*}}" "-m" "wasm32" "-pie" "--experimental-pic" "--firebox-linux" {{.*}} "-L{{[^"]*}}/lib/wasm32-linux-muslfirebox" {{.*}} "Scrt1.o" "{{[^"]*}}" "--shared-memory" "-lc"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -static -fno-pie -no-pie %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STATIC_NOPIE %s
// FBX_STATIC_NOPIE: "-cc1" {{.*}} "-mrelocation-model" "static"
// FBX_STATIC_NOPIE: wasm-ld{{.*}}" "-m" "wasm32" "-static" "--table-base=3"

// Any other processor is one this machine is not.
// RUN: not %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -march=x86-64 %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_MARCH %s
// FBX_MARCH: error: unsupported option '-march=' for target 'wasm32-unknown-linux-muslfirebox'

// The search order is a Linux driver's (firebox#J2N): headers from /usr/local
// before /usr; libraries from the multiarch directory, then /usr, then
// /usr/local, with lib64 for a 64-bit link only.
// RUN: rm -rf %t.root && mkdir -p %t.root/usr/include %t.root/usr/local/include %t.root/usr/local/lib %t.root/usr/local/lib64
// RUN: mkdir -p %t.root/usr/lib/wasm32-linux-muslfirebox %t.root/usr/lib/wasm64-linux-muslfirebox
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t.root %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_LOCAL %s
// FBX_LOCAL: "-internal-isystem" "[[R:[^"]*]]/usr/local/include" "-internal-isystem" "[[R]]/usr/include"
// FBX_LOCAL: "-L[[R]]/usr/lib/wasm32-linux-muslfirebox" "-L[[R]]/usr/lib" "-L[[R]]/usr/local/lib" "Scrt1.o"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox -m64 --sysroot=%t.root %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_LOCAL64 %s
// FBX_LOCAL64: "-m" "wasm64"
// FBX_LOCAL64-SAME: "-L[[R:[^"]*]]/usr/lib/wasm64-linux-muslfirebox" "-L[[R]]/usr/lib" "-L[[R]]/usr/local/lib64" "-L[[R]]/usr/local/lib" "Scrt1.o"

// -static-libstdc++ takes the C++ runtime's archives and nothing else's
// (firebox#Q59).
// RUN: %clangxx -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -static-libstdc++ %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STATICCXX %s
// FBX_STATICCXX: "-Bstatic" "-lc++" {{.*}}"-Bdynamic" {{.*}}"-lc"

// A shared object links no start file and names the provider once.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -shared %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_SHARED %s
// FBX_SHARED: wasm-ld{{.*}}" "-m" "wasm32" "--experimental-pic" "--firebox-linux" "--unresolved-symbols=import-dynamic" "--export-if-defined=__tls_size" "--export-if-defined=__tls_align" "--export-if-defined=__tls_base" "--export-if-defined=__wasm_init_tls" "--export-if-defined=__wasm_apply_tls_relocs" "--export-if-defined=__wasm_apply_data_relocs" "-L{{[^"]*}}/lib/wasm32-linux-muslfirebox" "-L{{[^"]*}}/lib" "-shared" "{{[^"]*}}" "--shared-memory" "-lc" "{{.*}}libclang_rt.builtins{{.*}}.a" "-o" "a.out"
// FBX_SHARED-NOT: crt1
// FBX_SHARED-NOT: --table-base
// FBX_SHARED-NOT: --entry
// FBX_SHARED-NOT: --import-memory
// FBX_SHARED-NOT: --export-dynamic

// A user -lc, however it reaches the linker, becomes the provider, and the
// provider is named once whatever spelling already names it.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s -lc -Wl,-lc 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_LC %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s -l:libc.musl-wasm32.so.1 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_LC_COLON %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s %t/lib/wasm32-linux-muslfirebox/libc.musl-wasm32.so.1 -lc 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_LC_PATH %s
// FBX_LC: wasm-ld{{.*}}" "-lc"
// FBX_LC-NOT: libc.musl-wasm32.so.1"
// FBX_LC-NOT: "-lc"
// FBX_LC_PATH: wasm-ld{{.*}}libc.musl-wasm32.so.1"
// FBX_LC_PATH-NOT: libc.musl-wasm32.so.1"
// FBX_LC_PATH-NOT: "-lc"
// FBX_LC_COLON: wasm-ld{{.*}}"-l:libc.musl-wasm32.so.1"
// FBX_LC_COLON-NOT: libc.musl-wasm32.so.1"

// -nostdlib names no libc, until the user asks for one.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -nostdlib %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_NOSTDLIB %s
// FBX_NOSTDLIB: wasm-ld
// FBX_NOSTDLIB-NOT: libc.musl
// FBX_NOSTDLIB-NOT: "-lc"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -nostdlib %s -lc 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_LC %s

// -static links the static-only libc.a, searched only by -static, and no
// provider; a user -lc becomes the same archive, named once.
// RUN: touch %t/lib/wasm32-linux-muslfirebox/static/crt1.o
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -static %s -lc 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STATIC %s
// FBX_STATIC: wasm-ld{{.*}}" "-m" "wasm32" "-static" "--table-base=3" "--firebox-linux" {{.*}} "--import-memory" "--max-memory=4294967296" "--export-if-defined=__main_argc_argv" "-z" "stack-size=8388608" "--export-table" "-L[[SYSROOT:[^"]*]]/lib/wasm32-linux-muslfirebox/static" "-L[[SYSROOT]]/lib/wasm32-linux-muslfirebox" "-L[[SYSROOT]]/lib" "[[SYSROOT]]/lib/wasm32-linux-muslfirebox/static/crt1.o" {{.*}} "[[SYSROOT]]/lib/wasm32-linux-muslfirebox/static/libc.a"
// FBX_STATIC-NOT: libc.musl
// FBX_STATIC-NOT: "-lc"
// FBX_STATIC-NOT: libc.a"
// FBX_STATIC-NOT: "-pie"
// FBX_STATIC-NOT: --export-dynamic
// FBX_STATIC-NOT: firebox-loader.stub

// With no provider in the sysroot, wasm-ld is asked to search for the same
// qualified name, never for a bare libc.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=/foo %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_NOTFOUND %s
// FBX_NOTFOUND: wasm-ld{{.*}}" "-l:libc.musl-wasm32.so.1"
// FBX_NOTFOUND-NOT: "-lc"

// wasm64 names its own provider.
// RUN: %clang -### --target=wasm64-unknown-linux-muslfirebox --sysroot=%t %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_PIE64 %s
// FBX_PIE64: wasm-ld{{.*}}" "-m" "wasm64" "-pie" "--experimental-pic" {{.*}} "--max-memory=8589934592" {{.*}} "-L{{[^"]*}}/lib/wasm64-linux-muslfirebox" {{.*}} "-lc"
// FBX_PIE64-NOT: libc.musl-wasm32

// Firebox Linux takes the WebAssembly toolchain's EH and SjLj path, so
// -fwasm-exceptions and -wasm-enable-sjlj get the features and backend flags
// they need. (A triple routed to toolchains::Linux, such as plain
// wasm32-unknown-linux-musl, gets neither, and its backend refuses
// -exception-model=wasm.)
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox -fwasm-exceptions -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_EH %s
// RUN: %clang -### --target=wasm64-unknown-linux-muslfirebox -fwasm-exceptions -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_EH %s
// FBX_EH: "-cc1" {{.*}} "-target-feature" "+exception-handling" {{.*}} "-exception-model=wasm" "-mllvm" "-wasm-enable-eh"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox -mllvm -wasm-enable-sjlj -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_SJLJ %s
// FBX_SJLJ: "-cc1" {{.*}} "-target-feature" "+exception-handling" {{.*}} "-exception-model=wasm"

// firebox#B16 L10: the exception model is the platform's, so plain clang
// gets wasm EH (exnref) with SjLj lowered onto it, each default only where the
// command line has not set it (a cl::opt given twice is an error), and
// -mno-exception-handling opts out.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_EHDEF %s
// RUN: %clang -### --target=wasm64-unknown-linux-muslfirebox -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_EHDEF %s
// FBX_EHDEF: "-cc1" {{.*}} "-target-feature" "+exception-handling" {{.*}} "-exception-model=wasm" "-mllvm" "-wasm-enable-eh" "-mllvm" "-wasm-enable-sjlj" "-mllvm" "-wasm-use-legacy-eh=false"
// FBX_EHDEF-NOT: "-fvisibility=hidden"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox -fwasm-exceptions -mllvm -wasm-enable-sjlj=false -mllvm -wasm-use-legacy-eh=true -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_EHUSER %s
// FBX_EHUSER-COUNT-1: "-wasm-enable-eh"
// FBX_EHUSER-NOT: "-wasm-enable-sjlj"{{$| }}
// FBX_EHUSER-NOT: "-wasm-use-legacy-eh=false"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox -mno-exception-handling -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_EHOFF %s
// FBX_EHOFF-NOT: "-exception-model=wasm"
// FBX_EHOFF-NOT: -wasm-enable-sjlj
// The legacy triples keep wasm's hidden default.
// RUN: %clang -### --target=wasm32-wasip1 -c %s 2>&1 | FileCheck -check-prefix=WASI_VIS %s
// WASI_VIS: "-fvisibility=hidden"

// Every dynamic link imports the loader's tags through the sysroot's stub
// library, when the sysroot has one: a PIE, a -shared library, a -no-pie
// dynamic main, and under -nostdlib/-nodefaultlibs too, because the tags are
// the loader's, not libc's. A -static main (libc.a defines them) and -r do
// not. C++ links libunwind after libc++abi.
// RUN: touch %t/lib/wasm32-linux-muslfirebox/firebox-loader.stub
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STUB %s
// FBX_STUB: wasm-ld{{.*}}" "Scrt1.o" "{{[^"]*}}" "[[SYSROOT:[^"]*]]/lib/wasm32-linux-muslfirebox/firebox-loader.stub" "--shared-memory"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -shared %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STUB_SHARED %s
// FBX_STUB_SHARED: wasm-ld{{.*}}" "-shared" {{.*}} "{{[^"]*}}/lib/wasm32-linux-muslfirebox/firebox-loader.stub" "--shared-memory" "-lc"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -no-pie %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STUB_NOPIE %s
// FBX_STUB_NOPIE: wasm-ld{{.*}}" "Scrt1.o" "{{[^"]*}}" "[[SYSROOT:[^"]*]]/lib/wasm32-linux-muslfirebox/firebox-loader.stub"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -shared -nostdlib %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STUB_NOSTD %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -nodefaultlibs %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_STUB_NOSTD %s
// FBX_STUB_NOSTD: wasm-ld{{.*}}" "{{[^"]*}}/lib/wasm32-linux-muslfirebox/firebox-loader.stub"
// FBX_STUB_NOSTD-NOT: libc.musl
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -static %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_NOSTUB %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -r %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_NOSTUB %s
// FBX_NOSTUB: wasm-ld
// FBX_NOSTUB-NOT: firebox-loader.stub

// Every Firebox Linux link says it is one (firebox#J38), -r included; other
// wasm targets' links do not.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -r %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_LINUX_R %s
// FBX_LINUX_R: wasm-ld{{.*}}" "--firebox-linux"
// RUN: %clang -### --target=wasm32-wasip1 --sysroot=%t %s 2>&1 \
// RUN:   | FileCheck -check-prefix=NOT_FBX_LINUX %s
// RUN: %clang -### --target=wasm32-unknown-unknown %s 2>&1 \
// RUN:   | FileCheck -check-prefix=NOT_FBX_LINUX %s
// NOT_FBX_LINUX: wasm-ld
// NOT_FBX_LINUX-NOT: "--firebox-linux"
// RUN: %clangxx -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_CXX %s
// FBX_CXX: wasm-ld{{.*}}" "-lc++" "-lc++abi" "-lunwind"

// The link-input recorder (firebox#B16 R, R4a) lives in wasm-ld, which reads
// FIREBOX_LINK_RECORD_DIR, FIREBOX_LINK_BUILD_ID and FIREBOX_LINK_RECORD_PACKAGE
// itself, so the driver adds no record flag and no job of its own after the
// link, ever: a failed link would never reach one. With the record directory unset (every
// user's build) it adds no recording flag at all. (--firebox-linux, on every
// link, is not one: see FBX_PIE.)
// RUN: env -u FIREBOX_LINK_RECORD_DIR -u FIREBOX_LINK_RECORD_PACKAGE \
// RUN:   %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_REC_OFF %s
// FBX_REC_OFF-NOT: "--firebox-refuse-legacy-members
// FBX_REC_OFF-NOT: --why-extract
// FBX_REC_OFF-NOT: "-Map

// A Firebox Linux link of a recipe build: wasm-ld refuses a member of a
// legacy-family archive (firebox#B16 P1-4), told the sysroot to judge by. The
// user's own --why-extract, -Map and --trace are passed once, unchanged.
// RUN: env FIREBOX_LINK_RECORD_DIR=%t.rec FIREBOX_LINK_RECORD_PACKAGE=probe \
// RUN:   %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s \
// RUN:   -Wl,--why-extract=user.why -Wl,-Map=user.map -Wl,--trace 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_REC_ON -DSYSROOT=%t %s
// FBX_REC_ON: wasm-ld{{.*}}" "--why-extract=user.why" "-Map=user.map" "--trace"
// FBX_REC_ON-SAME: "--firebox-refuse-legacy-members=[[SYSROOT]]"
// FBX_REC_ON-NOT: --why-extract
// FBX_REC_ON-NOT: firebox-link-record
// RUN: env FIREBOX_LINK_RECORD_DIR=%t.rec FIREBOX_LINK_RECORD_PACKAGE=probe \
// RUN:   %clang -### --target=wasm32-wasip1 %s 2>&1 | FileCheck -check-prefix=FBX_REC_WASI %s
// FBX_REC_WASI-NOT: "--firebox-

// A relocatable link is refused the same way (it may copy members into a
// package object). The package is wasm-ld's to check, not the driver's.
// RUN: env -u FIREBOX_LINK_RECORD_PACKAGE FIREBOX_LINK_RECORD_DIR=%t.rec \
// RUN:   %clang -### --target=wasm32-unknown-linux-muslfirebox -r %s -o %t.part.o 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_REC_R %s
// FBX_REC_R: wasm-ld{{.*}}" "-r"{{.*}}"--firebox-refuse-legacy-members=
// FBX_REC_R-NOT: firebox-link-record
// FBX_REC_R-NOT: error:

// A post-link rewrite (firebox#B16 R4c). Under wasm-ld's recording conditions
// (the three variables set, and ../begin naming the build) the driver runs
// wasm-opt through its own --firebox-record-rewrite, which records the sha of
// the module before and after the rewrite; in every other build the wasm-opt
// job is today's, byte for byte.
// RUN: rm -rf %t.rw && mkdir -p %t.rw/bin %t.rw/rec
// RUN: echo '#!/bin/sh' > %t.rw/bin/wasm-opt
// RUN: echo 'echo rewritten > "$4"' >> %t.rw/bin/wasm-opt
// RUN: echo '#!/bin/sh' > %t.rw/bin/fail
// RUN: echo 'exit 3' >> %t.rw/bin/fail
// RUN: chmod +x %t.rw/bin/wasm-opt %t.rw/bin/fail
// RUN: echo 'firebox-build-begin 1' > %t.rw/begin
// RUN: echo 'build b' >> %t.rw/begin
// RUN: echo 'package t' >> %t.rw/begin
// RUN: env FIREBOX_LINK_RECORD_DIR=%t.rw/rec FIREBOX_LINK_BUILD_ID=b FIREBOX_LINK_RECORD_PACKAGE=t \
// RUN:   %clang -### -O2 --target=wasm32-unknown-unknown -B%t.rw/bin %s -o %t.rw/a.wasm 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_RW_ON %s
// FBX_RW_ON: wasm-ld{{.*}}" "--keep-section=target_features"
// FBX_RW_ON-NEXT: "{{[^"]*}}clang{{[^"]*}}" "--firebox-record-rewrite" "[[OUT:[^"]*a.wasm]]" "[[OUT]]" "--" "{{[^"]*}}wasm-opt" "[[OUT]]" "-O2" "-o" "[[OUT]]"{{$}}
// RUN: env -u FIREBOX_LINK_RECORD_DIR -u FIREBOX_LINK_BUILD_ID -u FIREBOX_LINK_RECORD_PACKAGE \
// RUN:   %clang -### -O2 --target=wasm32-unknown-unknown -B%t.rw/bin %s -o %t.rw/a.wasm 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_RW_OFF --implicit-check-not=--firebox-record-rewrite %s
// RUN: env FIREBOX_LINK_RECORD_DIR=%t.rw/rec FIREBOX_LINK_BUILD_ID=other FIREBOX_LINK_RECORD_PACKAGE=t \
// RUN:   %clang -### -O2 --target=wasm32-unknown-unknown -B%t.rw/bin %s -o %t.rw/a.wasm 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_RW_OFF --implicit-check-not=--firebox-record-rewrite %s
// RUN: env -u FIREBOX_LINK_RECORD_PACKAGE FIREBOX_LINK_RECORD_DIR=%t.rw/rec FIREBOX_LINK_BUILD_ID=b \
// RUN:   %clang -### -O2 --target=wasm32-unknown-unknown -B%t.rw/bin %s -o %t.rw/a.wasm 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_RW_OFF --implicit-check-not=--firebox-record-rewrite %s
// RUN: env FIREBOX_LINK_RECORD_DIR=%t.rw/none FIREBOX_LINK_BUILD_ID=b FIREBOX_LINK_RECORD_PACKAGE=t \
// RUN:   %clang -### -O2 --target=wasm32-unknown-unknown -B%t.rw/bin %s -o %t.rw/a.wasm 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_RW_OFF --implicit-check-not=--firebox-record-rewrite %s
// FBX_RW_OFF: wasm-ld{{.*}}" "--keep-section=target_features"
// FBX_RW_OFF-NEXT: {{^}} "{{[^"]*}}wasm-opt" "[[OUT:[^"]*a.wasm]]" "-O2" "-o" "[[OUT]]"{{$}}

// The mode itself: one sealed `firebox-link-rewrite 1` filed through .pending/.
// RUN: echo a > %t.rw/m.wasm
// RUN: env FIREBOX_LINK_RECORD_DIR=%t.rw/rec FIREBOX_LINK_BUILD_ID=b FIREBOX_LINK_RECORD_PACKAGE=t \
// RUN:   %clang --firebox-record-rewrite %t.rw/m.wasm %t.rw/m.wasm -- \
// RUN:   %t.rw/bin/wasm-opt %t.rw/m.wasm -O2 -o %t.rw/m.wasm
// RUN: ls %t.rw/rec/b | count 1
// RUN: ls %t.rw/rec/.pending | count 0
// RUN: cat %t.rw/rec/b/*.rewrite | FileCheck -check-prefix=FBX_RW_FILE -DTOOL=%t.rw/bin/wasm-opt %s
// FBX_RW_FILE:      {{^}}firebox-link-rewrite 1{{$}}
// FBX_RW_FILE-NEXT: {{^}}build b{{$}}
// FBX_RW_FILE-NEXT: {{^}}package t{{$}}
// FBX_RW_FILE-NEXT: {{^}}rewrite 87428fc522803d31065e7bce3cf03fe475096631e5e07bbd7a0fde60c4cf25c7 352ba0d353cfab371075ce46e61ebd848e7148b2f3f0459e99200ce354e0a7fa [[TOOL]]{{$}}
// FBX_RW_FILE-NEXT: {{^}}end 3 {{[0-9a-f]{64}$}}
// FBX_RW_FILE-NOT: {{.}}

// A rewrite that fails files nothing and fails the job; a variable wasm-ld
// would refuse fails the mode before the tool runs.
// RUN: rm -rf %t.rw/rec/b && mkdir -p %t.rw/rec/b
// RUN: env FIREBOX_LINK_RECORD_DIR=%t.rw/rec FIREBOX_LINK_BUILD_ID=b FIREBOX_LINK_RECORD_PACKAGE=t \
// RUN:   not %clang --firebox-record-rewrite %t.rw/m.wasm %t.rw/m.wasm -- %t.rw/bin/fail
// RUN: ls %t.rw/rec/b | count 0
// RUN: env FIREBOX_LINK_RECORD_DIR=rec FIREBOX_LINK_BUILD_ID=b FIREBOX_LINK_RECORD_PACKAGE=t \
// RUN:   not %clang --firebox-record-rewrite %t.rw/m.wasm %t.rw/m.wasm -- %t.rw/bin/wasm-opt 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_RW_BAD %s
// FBX_RW_BAD: error: firebox link rewrite: FIREBOX_LINK_RECORD_DIR=rec must be an absolute directory
// RUN: ls %t.rw/rec/b | count 0
// firebox#E2H: as `gcc -shared` leaves them to ld.so, a shared object's
// undefined symbols are imports the loader binds (against the executable, for
// a Python/Perl/Node extension). The default precedes every user argument, so
// Linux's opt-in to refuse them, -z defs or --no-undefined, still wins: wasm-ld
// takes the last of them. Executables keep report-all.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -shared %s -Wl,-z,defs 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_SHARED_UNDEF %s
// FBX_SHARED_UNDEF: wasm-ld{{.*}}" "--unresolved-symbols=import-dynamic" {{.*}} "-shared" {{.*}} "-z" "defs"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_MAIN_UNDEF %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -static %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_MAIN_UNDEF %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -r %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_MAIN_UNDEF %s
// FBX_MAIN_UNDEF: wasm-ld
// FBX_MAIN_UNDEF-NOT: --unresolved-symbols
// RUN: %clang -### --target=wasm32-wasip1 --sysroot=%t -shared %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LEGACY_SHARED_UNDEF %s
// LEGACY_SHARED_UNDEF: wasm-ld
// LEGACY_SHARED_UNDEF-NOT: --unresolved-symbols

// firebox#2T7: the linux libc++ lives only under the multiarch directory, and
// the generic <sysroot>/include/c++ (in-guest, /usr/include/c++/v1: the legacy
// family's libc++) is neither probed for the version nor searched.
// RUN: rm -rf %t.cxx && mkdir -p %t.cxx/include/wasm32-linux-muslfirebox/c++/v1 %t.cxx/include/c++/v1
// RUN: %clangxx -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t.cxx -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_CXX_INC %s
// FBX_CXX_INC: "-internal-isystem" "[[SYSROOT:[^"]+]]/include/wasm32-linux-muslfirebox/c++/v1"
// FBX_CXX_INC-NOT: "[[SYSROOT]]/include/c++/v1"
// FBX_CXX_INC: "-internal-isystem" "[[SYSROOT]]/include/wasm32-linux-muslfirebox"
// FBX_CXX_INC-NOT: "[[SYSROOT]]/include/c++/v1"
// With only the multiarch copy (no generic dir at all) it is still found.
// RUN: rm -rf %t.cxx/include/c++
// RUN: %clangxx -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t.cxx -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_CXX_INC %s
// With only a generic libc++, the linux family finds none.
// RUN: rm -rf %t.cxx && mkdir -p %t.cxx/include/c++/v1
// RUN: %clangxx -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t.cxx -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_CXX_NOINC %s
// FBX_CXX_NOINC: "-cc1"
// FBX_CXX_NOINC-NOT: c++/v1
// The legacy family's search is unchanged: target dir, then the generic one.
// RUN: rm -rf %t.cxx && mkdir -p %t.cxx/include/wasm32-wasip1/c++/v1 %t.cxx/include/c++/v1
// RUN: %clangxx -### --target=wasm32-wasip1 --sysroot=%t.cxx -c %s 2>&1 \
// RUN:   | FileCheck -check-prefix=LEGACY_CXX_INC %s
// LEGACY_CXX_INC: "-internal-isystem" "[[SYSROOT:[^"]+]]/include/wasm32-wasip1/c++/v1"
// LEGACY_CXX_INC: "-internal-isystem" "[[SYSROOT]]/include/c++/v1"

// Every module is linked with the fork transform (firebox#TZZ): after the link,
// fbx-transform runs Asyncify, and the driver's own wasm-opt
// does not run. A -static main also exports the globals the runtime reads to
// capture its stack; a PIE's and a DSO's are the loader's.
// RUN: mkdir -p %t/bin && touch %t/bin/fbx-transform && chmod +x %t/bin/fbx-transform
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -O2 %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_PIE %s
// FBX_FORK_PIE: wasm-ld{{.*}}" "-pie" {{.*}} "-o" "a.out" "--keep-section=target_features"
// FBX_FORK_PIE-NEXT: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-O2" "-g" "-o" "a.out"
// FBX_FORK_PIE-NOT: wasm-opt
// FBX_FORK_PIE-NOT: __stack_pointer
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -static %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STATIC %s
// FBX_FORK_STATIC: wasm-ld{{.*}}" "-static" {{.*}} "-o" "a.out" "--export-if-defined=__stack_pointer" "--export-if-defined=__stack_low" "--export-if-defined=__stack_high" "--export-if-defined=__data_end" "--export-if-defined=__heap_base" "--export-if-defined=__heap_end" "--keep-section=target_features"
// FBX_FORK_STATIC-NEXT: fbx-transform" "a.out" "--asyncify"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -shared -s %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_SHARED %s
// FBX_FORK_SHARED: wasm-ld{{.*}}" "--strip-all" {{.*}} "-shared" {{.*}} "-o" "a.out" "--keep-section=target_features"
// FBX_FORK_SHARED-NEXT: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-O2" "--strip-target-features" "-o" "a.out"
// RUN: %clang -### --target=wasm64-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_64 %s
// FBX_FORK_64: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-O2" "--enable-memory64" "-g" "-o" "a.out"
// The transform hears of -Os and -Oz, the last level given counts, and every
// other one goes as -O2 (firebox#Y8G).
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -O2 -Os %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_OS %s
// FBX_FORK_OS: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-Os" "-g" "-o" "a.out"
// RUN: %clang -### --target=wasm64-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -Oz -s %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_OZ %s
// FBX_FORK_OZ: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-Oz" "--enable-memory64" "--strip-target-features" "-o" "a.out"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -Oz -O0 %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_LEVEL %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -O3 %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_LEVEL %s
// FBX_FORK_LEVEL: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-O2" "-g" "-o" "a.out"
// An output that is not a regular file (`-o -`, /dev/stdout, /dev/fd/N, a
// FIFO, a device) is linked to a temporary file, which the transform reads
// and writes out: linked to the output, the transform would read back the
// stream the linker wrote, or standard input, and append a second module.
// The output's name stays the name section's module name. A regular file is
// rewritten in place, so it keeps the linker's executable mode.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -o - 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STDOUT %s
// FBX_FORK_STDOUT: wasm-ld{{.*}}" "--firebox-output-name=-" "-o" "[[TMP:[^"]*link-[^"]*\.wasm]]" "--keep-section=target_features"
// FBX_FORK_STDOUT-NEXT: fbx-transform" "[[TMP]]" "--asyncify" "--no-inline=*" "-O2" "-g" "-o" "-"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -o /dev/stdout 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_DEVSTDOUT %s
// FBX_FORK_DEVSTDOUT: wasm-ld{{.*}}" "--firebox-output-name=/dev/stdout" "-o" "[[TMP:[^"]*link-[^"]*\.wasm]]" "--keep-section=target_features"
// FBX_FORK_DEVSTDOUT-NEXT: fbx-transform" "[[TMP]]" "--asyncify" "--no-inline=*" "-O2" "-g" "-o" "/dev/stdout"
// RUN: rm -rf %t/fifo && mkfifo %t/fifo
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -o %t/fifo 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_FIFO %s
// FBX_FORK_FIFO: wasm-ld{{.*}}" "--firebox-output-name=[[FIFO:[^"]*fifo]]" "-o" "[[TMP:[^"]*link-[^"]*\.wasm]]" "--keep-section=target_features"
// FBX_FORK_FIFO-NEXT: fbx-transform" "[[TMP]]" "--asyncify" "--no-inline=*" "-O2" "-g" "-o" "[[FIFO]]"
// RUN: rm -f %t/reg && touch %t/reg
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -o %t/reg 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_REG %s
// FBX_FORK_REG-NOT: --firebox-output-name
// FBX_FORK_REG: wasm-ld{{.*}}" "-o" "[[REG:[^"]*reg]]" "--keep-section=target_features"
// FBX_FORK_REG-NEXT: fbx-transform" "[[REG]]" "--asyncify" "--no-inline=*" "-O2" "-g" "-o" "[[REG]]"
// The linker's own --strip-all (-s), through -Wl or -Xlinker, strips as the
// driver's -s does, so the transform strips too. -S / --strip-debug removes
// only debug sections, and the transform keeps the names (-g).
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -Wl,--strip-all 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STRIP %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -Wl,-s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STRIP %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -Xlinker --strip-all 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STRIP %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -Xlinker -s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STRIP %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -Wl,-O1,-strip-all 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STRIP %s
// FBX_FORK_STRIP: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-O2" "--strip-target-features" "-o" "a.out"
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -g -Wl,-S 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STRIPDEBUG %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin %s -g -Xlinker --strip-debug 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_STRIPDEBUG %s
// FBX_FORK_STRIPDEBUG: fbx-transform" "a.out" "--asyncify" "--no-inline=*" "-O2" "-g" "-o" "a.out"
// -r makes no module, and a run that only asks wasm-ld its version writes none.
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -r %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_NONE %s
// RUN: %clang -### --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/bin -Wl,--version %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_NONE %s
// FBX_FORK_NONE: wasm-ld
// FBX_FORK_NONE-NOT: fbx-transform
// FBX_FORK_NONE-NOT: --keep-section=target_features
// The legacy family is not transformed by the driver (its cc wrapper does it).
// RUN: %clang -### --target=wasm32-wasip1-threads --sysroot=%t -B%t/bin %s 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_NONE %s
// Without the tool, a link fails rather than make a program that cannot fork.
// RUN: not %clang --target=wasm32-unknown-linux-muslfirebox --sysroot=%t -B%t/nobin %s -o %t/out 2>&1 \
// RUN:   | FileCheck -check-prefix=FBX_FORK_MISSING %s
// FBX_FORK_MISSING: error: fbx-transform not found: every Firebox Linux module is linked with the fork transform
