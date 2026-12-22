# FIREBOX PATCH (firebox#J38): the Linux family's program entry. The start
# file references __main_argc_argv (int, char **), which clang defines for
# the C mains it compiles; a program has one main, as on Linux, and it may
# define only `main` (Rust's #![no_main], assembly, a main clang gives no
# thunk). Where the two names' definitions come from different files, the one
# ELF would pick for `main` is the program's main (a strong one over a weak
# one, else the first linked), the other name becomes an adapter to it, and
# two strong ones are a duplicate main, as on Linux. This is decided before
# LTO, which then drops the losing bitcode definitions. A family program link
# is one whose start file defines the mark __fbx_linux_crt1 (start.s here),
# or one made by the family's dialect name; elsewhere nothing changes.
#
# UNSUPPORTED: system-windows

# RUN: rm -rf %t && split-file %s %t
# RUN: mkdir -p %t/bin
# RUN: ln -sf wasm-ld %t/bin/wasm32-unknown-linux-muslfirebox-ld
# RUN: cp %t/transform.sh %t/bin/fbx-transform && chmod +x %t/bin/fbx-transform
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/start.s -o %t/start.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/foreign.s -o %t/foreign.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/plainstart.s -o %t/plainstart.o
# RUN: llc -filetype=obj %t/weakthunkobj.ll -o %t/weakthunk.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/weakforeign.s -o %t/weakforeign.o
# RUN: llc -filetype=obj %t/one.ll -o %t/one.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/argv.s -o %t/argv.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/charmain.s -o %t/charmain.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/caller.s -o %t/caller.o
# RUN: llc -filetype=obj %t/weakvoid.ll -o %t/weakvoid.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wrapmain.s -o %t/wrapmain.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/datamain.s -o %t/datamain.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/refv.s -o %t/refv.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wrapnr.s -o %t/wrapnr.o
# RUN: llc -filetype=obj %t/ra1.ll -o %t/ra1.o
# RUN: llc -filetype=obj %t/ra1s.ll -o %t/ra1s.o
# RUN: llc -filetype=obj %t/ra2.ll -o %t/ra2.o
# RUN: llvm-as %t/rb.ll -o %t/rb.bc
# RUN: llvm-as %t/rbs.ll -o %t/rbs.bc
# RUN: llvm-as %t/voidmv.ll -o %t/voidmv.bc
# RUN: llc -filetype=obj %t/rthunk.ll -o %t/rthunk.o
# RUN: llc -filetype=obj %t/voidmv.ll -o %t/voidmv.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/startmv.s -o %t/startmv.o
# RUN: opt -module-summary %t/thinweak.ll -o %t/thinweak.thin.bc
# RUN: opt -module-summary %t/thinargv.ll -o %t/thinargv.thin.bc
# RUN: opt -module-summary %t/thinusev.ll -o %t/thinusev.thin.bc
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/archmain.s -o %t/archmain.o
# RUN: rm -f %t/libmain.a %t/libargv.a
# RUN: llvm-ar rc %t/libmain.a %t/archmain.o
# RUN: llvm-ar rc %t/libargv.a %t/argv.o
# RUN: llvm-as %t/weakthunk.ll -o %t/weakthunk.bc
# RUN: llvm-as %t/charmain.ll -o %t/charmain.bc
# RUN: opt -module-summary %t/weakthunk.ll -o %t/weakthunk.thin.bc
# RUN: opt -module-summary %t/charmain.ll -o %t/charmain.thin.bc

## Only `main` is defined (Rust's shape): __main_argc_argv is synthesized and
## calls it with the start file's arguments.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/foreign.o -o %t/foreign.wasm
# RUN: obj2yaml %t/foreign.wasm | FileCheck %s --check-prefix=FORWARD
# FORWARD: Body: 2000200110{{[0-9A-F][0-9A-F]}}0B
# FORWARD: Name: 'main_adapter:__main_argc_argv'

## A weak C main's thunk beside a strong `main` with none, in both orders: the
## strong main runs, through a synthesized __main_argc_argv.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.o %t/foreign.o -o %t/wf.wasm
# RUN: obj2yaml %t/wf.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/foreign.o %t/weakthunk.o -o %t/fw.wasm
# RUN: obj2yaml %t/fw.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK
## Neither weak body (i32.const 98, 99) is reached, so both are collected.
# NOWEAK-NOT: Body: 41E2000B
# NOWEAK-NOT: Body: 41E3000B

## `char main(void)` (no parameters) beside the weak thunk: the arguments are
## dropped.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.o %t/charmain.o -o %t/wc.wasm 2>&1 | FileCheck %s --check-prefix=MISMATCH
# RUN: obj2yaml %t/wc.wasm | FileCheck %s --check-prefixes=DROP,NOWEAK
# MISMATCH: warning: function signature mismatch: main
# DROP: Body: 10{{[0-9A-F][0-9A-F]}}0B
# DROP: Name: 'main_adapter:__main_argc_argv'

## A main that takes envp too (no clang C front end compiled it, so no thunk
## supplies environ) is refused: the adapter would pass it a NULL
## environment, where Linux passes the real one.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/envpmain.s -o %t/envpmain.o
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/envpmain.o -o %t/envp.wasm 2>&1 | FileCheck %s --check-prefix=ENVP
# ENVP: error: main in {{.*}}envpmain.o has signature (i32, i32, i32) -> i32: the start file passes it argc and argv only

## A weak `main` beside a strong __main_argc_argv (a C main(int, char **)): a
## call to `main` by name reaches the strong one.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.o %t/argv.o --export=main -o %t/wa.wasm
# RUN: obj2yaml %t/wa.wasm | FileCheck %s --check-prefix=BYNAME
# BYNAME: Name: 'main_adapter:main'

## Two strong mains of different shapes in different files are a duplicate.
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/one.o %t/foreign.o -o %t/dup1.wasm 2>&1 | FileCheck %s --check-prefix=DUP
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/argv.o %t/foreign.o -o %t/dup2.wasm 2>&1 | FileCheck %s --check-prefix=DUP
# DUP: error: duplicate symbol: main

## A strong main and a caller of `main` by name of its signature, beside a
## weak main of another signature: the caller reaches the strong main.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.o %t/one.o %t/caller.o --export=call_main -o %t/caller.wasm
# RUN: obj2yaml %t/caller.wasm | FileCheck %s --check-prefix=CALLER
## Neither weak body (i32.const 98, 99) is reached.
# CALLER-NOT: Body: 41E2000B
# CALLER-NOT: Body: 41E3000B
# CALLER: Name: call_main

## Two weak mains in different files: the first linked is the program's, in
## either order, as on Linux. Linked first, the thunk's file defines both
## names and nothing is adapted: its thunk calls its weak main (i32.const
## 98); linked second, its __main_argc_argv gives way to an adapter that
## calls the weak foreign main (i32.const 44).
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.o %t/weakforeign.o -o %t/ww.wasm
# RUN: obj2yaml %t/ww.wasm | FileCheck %s --check-prefix=WEAKFIRST
# WEAKFIRST: Body: 41E2000B
# WEAKFIRST-NOT: main_adapter
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakforeign.o %t/weakthunk.o -o %t/ww2.wasm
# RUN: obj2yaml %t/ww2.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK

## An archive's main(int, char **) (it defines only __main_argc_argv) is not
## extracted for a program that defines `main`, as crt1's reference to `main`
## does not extract it on Linux. Ahead of the program's main it is extracted,
## and the two are a duplicate, as on Linux.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/foreign.o %t/libargv.a -o %t/fa.wasm
# RUN: obj2yaml %t/fa.wasm | FileCheck %s --check-prefix=FORWARD
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/libargv.a %t/foreign.o -o %t/af.wasm 2>&1 | FileCheck %s --check-prefix=DUP

## Under LTO, the weak C main(void) and its thunk beside a strong `char main(void)`,
## all bitcode, so after LTO both could sit in one object. The thunk is
## dropped, and __main_argc_argv calls the strong main (i32.const 7).
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.bc %t/charmain.bc -o %t/lto.wasm
# RUN: obj2yaml %t/lto.wasm | FileCheck %s --check-prefixes=LTO
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/charmain.bc %t/weakthunk.bc -o %t/lto2.wasm
# RUN: obj2yaml %t/lto2.wasm | FileCheck %s --check-prefixes=LTO
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.thin.bc %t/charmain.thin.bc -o %t/thin.wasm
# RUN: obj2yaml %t/thin.wasm | FileCheck %s --check-prefixes=LTO
## And beside an object's strong main(argc, argv).
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/weakthunk.bc %t/foreign.o -o %t/ltof.wasm
# RUN: obj2yaml %t/ltof.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK
# LTO-NOT: Body: 41E2000B
# LTO: Body: 41070B
# LTO-NOT: Body: 41E2000B
# LTO: Name: 'main_adapter:__main_argc_argv'

## An archive member that defines only `main` is extracted when the program
## defines no main, as crt1's reference to `main` extracts it on Linux.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/start.o %t/libmain.a -o %t/ar.wasm
# RUN: obj2yaml %t/ar.wasm | FileCheck %s --check-prefix=FORWARD

## The start file's mark makes a link a family program's under any linker
## name (the clang driver runs `wasm-ld`). Without the mark or the dialect
## name, and in -r links, __main_argc_argv is not synthesized.
# RUN: wasm-ld %t/start.o %t/foreign.o -o %t/mark.wasm
# RUN: obj2yaml %t/mark.wasm | FileCheck %s --check-prefix=FORWARD
# RUN: wasm-ld %t/start.o %t/weakthunk.bc %t/charmain.bc -o %t/marklto.wasm
# RUN: obj2yaml %t/marklto.wasm | FileCheck %s --check-prefix=LTO
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/plainstart.o %t/foreign.o -o %t/dialect.wasm
# RUN: obj2yaml %t/dialect.wasm | FileCheck %s --check-prefix=FORWARD
# RUN: not wasm-ld %t/plainstart.o %t/foreign.o -o %t/plain.wasm 2>&1 | FileCheck %s --check-prefix=PLAIN
# RUN: wasm-ld -r %t/start.o %t/foreign.o -o %t/r.o
# RUN: obj2yaml %t/r.o | FileCheck %s --check-prefix=NOSYNTH
# PLAIN: undefined symbol: main
# NOSYNTH-NOT: main_adapter

## A call to `main` by name where the program's main defines only
## __main_argc_argv (a C main(int, char **)): it reaches that main, as on
## Linux, where it linked "undefined symbol: main".
# RUN: wasm-ld %t/start.o %t/argv.o %t/caller.o --export=call_main -o %t/argvcall.wasm
# RUN: obj2yaml %t/argvcall.wasm | FileCheck %s --check-prefix=BYNAME

## The same call beside a weak main(void) that the strong main replaces: the
## call reaches the program's main with its argument (argc 7), through an
## adapter of its own signature to __main_argc_argv, not through `main`'s,
## which takes no arguments.
# RUN: wasm-ld %t/start.o %t/weakvoid.o %t/argv.o %t/caller.o --export=call_main -o %t/argvweak.wasm
# RUN: obj2yaml %t/argvweak.wasm | FileCheck %s --check-prefix=DIRECT
# DIRECT: Body: 2000410010{{[0-9A-F][0-9A-F]}}0B
# DIRECT: Name: 'signature_adapter:main'

## --export=main where LTO dropped the losing weak bitcode main: `main` is
## an adapter to the program's main, of __main_argc_argv's signature.
# RUN: wasm-ld %t/start.o %t/weakthunk.bc %t/argv.o --export=main -o %t/ltoexp.wasm
# RUN: obj2yaml %t/ltoexp.wasm | FileCheck %s --check-prefix=BYNAME
# RUN: obj2yaml %t/ltoexp.wasm | FileCheck %s --check-prefix=EXPMAIN
# EXPMAIN: Name: main
# EXPMAIN-NEXT: Kind: FUNCTION

## Two archives that define main, the first only as `main`: the first is
## the one extracted, as on Linux (crt1's reference to `main` reaches it
## first), and __main_argc_argv calls it.
# RUN: rm -f %t/libcharmain.a && llvm-ar rc %t/libcharmain.a %t/charmain.o
# RUN: wasm-ld %t/start.o %t/libcharmain.a %t/libargv.a -o %t/arar.wasm
# RUN: obj2yaml %t/arar.wasm | FileCheck %s --check-prefix=DROP

## --firebox-linux, which the clang driver passes, makes a link a Firebox
## Linux one without the start file's mark (a sysroot older than the mark).
# RUN: wasm-ld --firebox-linux %t/plainstart.o %t/foreign.o -o %t/flag.wasm
# RUN: obj2yaml %t/flag.wasm | FileCheck %s --check-prefix=FORWARD
# RUN: wasm-ld --firebox-linux -r %t/plainstart.o %t/foreign.o -o %t/flagr.o
# RUN: obj2yaml %t/flagr.o | FileCheck %s --check-prefix=NOSYNTH

## All ThinLTO: the losing weak main(void), which the thunk TU aliases (as
## __main_argc_argv.body and __main_void), survives ThinLTO, which keeps an
## aliasee. It must not fill the `main` the strong main replaced: the call
## through `int main(void)` reaches the strong main.
# RUN: wasm-ld %t/start.o %t/thinweak.thin.bc %t/thinargv.thin.bc %t/thinusev.thin.bc --export=use_main -o %t/thin3.wasm
# RUN: obj2yaml %t/thin3.wasm | FileCheck %s --check-prefix=BYNAME
# RUN: wasm-ld %t/start.o %t/thinweak.thin.bc %t/thinargv.thin.bc %t/thinusev.thin.bc --export=use_main --lto-O0 -o %t/thin3o0.wasm
# RUN: obj2yaml %t/thin3o0.wasm | FileCheck %s --check-prefix=BYNAME

## A -r partial link can hold one TU's __main_argc_argv and another's
## `main`. The weak main(void)'s thunk does not call the strong char main
## that replaced its main, so the program's main is the strong one, as on
## Linux; two strong mains in one -r output are a duplicate.
# RUN: wasm-ld -r %t/rthunk.o %t/charmain.o -o %t/rtc.o
# RUN: wasm-ld %t/start.o %t/rtc.o -o %t/rtc.wasm
# RUN: obj2yaml %t/rtc.wasm | FileCheck %s --check-prefix=RDROP
# RUN: wasm-ld -r %t/charmain.o %t/rthunk.o -o %t/rct.o
# RUN: wasm-ld %t/start.o %t/rct.o -o %t/rct.wasm
# RUN: obj2yaml %t/rct.wasm | FileCheck %s --check-prefix=RDROP
# RDROP: Name: 'main_adapter:__main_argc_argv'
# RUN: wasm-ld -r %t/argv.o %t/charmain.o -o %t/rac.o
# RUN: not wasm-ld %t/start.o %t/rac.o -o %t/rac.wasm 2>&1 | FileCheck %s --check-prefix=DUP
## A thunk in its own TU is not a duplicate of its main.
# RUN: wasm-ld %t/start.o %t/rthunk.o -o %t/rthunk.wasm
# RUN: obj2yaml %t/rthunk.wasm | FileCheck %s --check-prefix=NOSYNTH
## Nor in the shape clang gave a main(void) before round 4, which objects
## and archives it built still have: the body renamed __original_main, `main`
## a wrapper calling it, and the thunk calling it through its local alias.
# RUN: llc -filetype=obj %t/oldshape.ll -o %t/oldshape.o
# RUN: obj2yaml %t/oldshape.o | FileCheck %s --check-prefix=OLDSHAPE
# OLDSHAPE: Name: __original_main
# RUN: wasm-ld %t/start.o %t/oldshape.o -o %t/oldshape.wasm
# RUN: obj2yaml %t/oldshape.wasm | FileCheck %s --check-prefix=NOSYNTH
## Nor once the optimiser has had the thunk (firebox#MFJ). Where main cannot
## be interposed (hidden or protected, non-PIC, LTO) it resolves the local
## alias and the thunk calls `main` itself, as clang of r14 left it in
## objects already built; where main has no effects it deletes the call, and
## clang's alias, kept in llvm.compiler.used, is what is left.
# RUN: llc -filetype=obj %t/mfjcall.ll -o %t/mfjcall.o
# RUN: wasm-ld %t/start.o %t/mfjcall.o -o %t/mfjcall.wasm
# RUN: obj2yaml %t/mfjcall.wasm | FileCheck %s --check-prefix=NOSYNTH
# RUN: llc -filetype=obj %t/mfjalias.ll -o %t/mfjalias.o
# RUN: obj2yaml %t/mfjalias.o | FileCheck %s --check-prefix=MFJALIAS
# MFJALIAS: Name: __main_argc_argv.body
# RUN: wasm-ld %t/start.o %t/mfjalias.o -o %t/mfjalias.wasm
# RUN: obj2yaml %t/mfjalias.wasm | FileCheck %s --check-prefix=NOSYNTH
# RUN: llvm-as %t/mfjalias.ll -o %t/mfjalias.bc
# RUN: wasm-ld %t/start.o %t/mfjalias.bc -o %t/mfjaliaslto.wasm
# RUN: obj2yaml %t/mfjaliaslto.wasm | FileCheck %s --check-prefix=NOSYNTH
# RUN: opt -module-summary %t/mfjalias.ll -o %t/mfjalias.thin.bc
# RUN: wasm-ld %t/start.o %t/mfjalias.thin.bc -o %t/mfjaliasthin.wasm
# RUN: obj2yaml %t/mfjaliasthin.wasm | FileCheck %s --check-prefix=NOSYNTH
## Under --wrap=main the thunk's call to `main` itself still reaches main's
## function: renamed to __wrap_main, it would call __wrap_main again from
## __real_main, forever. In an object and under LTO.
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/mfjcall.o --wrap=main -o %t/mfjwrap.wasm
# RUN: llvm-objdump -d %t/mfjwrap.wasm | FileCheck %s --check-prefix=MFJWRAP
# RUN: llvm-as %t/mfjcall.ll -o %t/mfjcall.bc
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/mfjcall.bc --wrap=main -o %t/mfjwrapl.wasm
# RUN: llvm-objdump -d %t/mfjwrapl.wasm | FileCheck %s --check-prefix=MFJWRAP
# MFJWRAP: <_start>:
# MFJWRAP: call 1
# MFJWRAP: <__wrap_main>:
# MFJWRAP: call 3
# MFJWRAP: i32.const 97
# MFJWRAP-NOT: call
# MFJWRAP: call 2
## Through a -r link too, which keeps the local alias.
# RUN: wasm-ld -r %t/mfjalias.o -o %t/mfjaliasr.o
# RUN: wasm-ld %t/start.o %t/mfjaliasr.o -o %t/mfjaliasr.wasm
## A strong __main_argc_argv tied to its file's `main` by neither a call nor
## the alias is no thunk of it: the shape of a -r link of a `main` no clang C
## front end compiled and another TU's C main(int, char **) whose body calls
## nothing. On Linux the -r link itself refuses the two mains.
# RUN: llc -filetype=obj %t/mfjnone.ll -o %t/mfjnone.o
# RUN: not wasm-ld %t/start.o %t/mfjnone.o -o %t/mfjnone.wasm 2>&1 | FileCheck %s --check-prefix=DUP
# RUN: llvm-as %t/mfjnone.ll -o %t/mfjnone.bc
# RUN: not wasm-ld %t/start.o %t/mfjnone.bc -o %t/mfjnonelto.wasm 2>&1 | FileCheck %s --check-prefix=DUP
## The alias of a weak thunk is not enough: a weak __main_argc_argv in a -r
## output may be another TU's, which ELF -r kept by order. A weak main is
## never resolved under the thunk's call, so a weak thunk keeps its call.
## Here the weak one linked first in the file, `main`, is the program's main.
# RUN: llc -filetype=obj %t/mfjweak.ll -o %t/mfjweak.o
# RUN: wasm-ld %t/start.o %t/mfjweak.o -o %t/mfjweak.wasm
# RUN: obj2yaml %t/mfjweak.wasm | FileCheck %s --check-prefix=RDROP

## --wrap=main: the start file calls __wrap_main, and __real_main is the
## program's main, whatever its shape: a C main(int, char **) (only
## __main_argc_argv), a main with a thunk, a main with none.
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/argv.o --wrap=main -o %t/wrapargv.wasm
# RUN: obj2yaml %t/wrapargv.wasm | FileCheck %s --check-prefix=WRAP
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/rthunk.o --wrap=main -o %t/wrapthunk.wasm
# RUN: obj2yaml %t/wrapthunk.wasm | FileCheck %s --check-prefix=WRAP
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/foreign.o --wrap=main -o %t/wrapforeign.wasm
# RUN: obj2yaml %t/wrapforeign.wasm | FileCheck %s --check-prefix=WRAP
# WRAP: Name: __wrap_main
## A main(void) TU's own __main_void (an alias of its main) does not bypass
## the wrap: the start file's __main_void bridge (i32.const 0 twice, then
## the call) is kept and reaches __wrap_main.
# RUN: wasm-ld %t/startmv.o %t/wrapmain.o %t/voidmv.o --wrap=main -o %t/wrapmv.wasm
# RUN: obj2yaml %t/wrapmv.wasm | FileCheck %s --check-prefix=WRAP
# RUN: obj2yaml %t/wrapmv.wasm | FileCheck %s --check-prefix=MVBRIDGE
# MVBRIDGE: Body: 4100410010{{[0-9A-F]+}}0B
# RUN: not wasm-ld %t/start.o %t/argv.o --wrap=main -o %t/wrapnone.wasm 2>&1 | FileCheck %s --check-prefix=WRAPNONE
# WRAPNONE: error: undefined symbol: __wrap_main (the program's main, under --wrap=main)

## __real_main is the program's main as the start file calls it, so it gets
## argc and argv, beside a reference to `main` through `int main(void)` (in
## either order): __wrap_main calls __main_argc_argv itself, not an adapter
## of the other reference's signature. The `main(void)` call reaches
## __wrap_main through an adapter of its own signature.
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/refv.o %t/argv.o --wrap=main --export=__wrap_main --export=__main_argc_argv --export=use_main -o %t/wraprefv.wasm
# RUN: obj2yaml %t/wraprefv.wasm | FileCheck %s --check-prefixes=REALARGV,REFVADAPT
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/argv.o %t/refv.o --wrap=main --export=__wrap_main --export=__main_argc_argv --export=use_main -o %t/wrapargvrefv.wasm
# RUN: obj2yaml %t/wrapargvrefv.wasm | FileCheck %s --check-prefixes=REALARGV,REFVADAPT
# REALARGV:      - Name: _start
# REALARGV-NEXT:   Kind: FUNCTION
# REALARGV-NEXT:   Index: [[#SIDX:]]
# REALARGV:      - Name: __main_argc_argv
# REALARGV-NEXT:   Kind: FUNCTION
# REALARGV-NEXT:   Index: [[#EIDX:]]
# REALARGV:      - Name: __wrap_main
# REALARGV-NEXT:   Kind: FUNCTION
# REALARGV-NEXT:   Index: [[#WIDX:]]
# REALARGV:      - Index: [[#SIDX]]
# REALARGV-NEXT:   Locals: []
# REALARGV-NEXT:   Body: 4100410010[[#%X,WIDX+128]]808080001A0B
# REALARGV:      - Index: [[#WIDX]]
# REALARGV-NEXT:   Locals: []
# REALARGV-NEXT:   Body: 2000200110[[#%X,EIDX+128]]8080800041E4006A0B
# REFVADAPT: Name: 'main_adapter:main'
## Under LTO too, where __real_main's reference to a main(void) TU's main
## was a call of two arguments to a function of none.
# RUN: wasm-ld %t/start.o %t/wrapmain.o %t/voidmv.bc --wrap=main --export=__wrap_main --export=__main_argc_argv -o %t/wraplto.wasm
# RUN: obj2yaml %t/wraplto.wasm | FileCheck %s --check-prefix=REALARGV
## With no main, a __wrap_main that never calls __real_main links, as on
## Linux; one that does fails on the undefined `main`.
# RUN: wasm-ld %t/start.o %t/wrapnr.o --wrap=main -o %t/wrapnr.wasm
# RUN: obj2yaml %t/wrapnr.wasm | FileCheck %s --check-prefix=WRAPNR
# WRAPNR: Body: 41E5000B
# RUN: not wasm-ld %t/start.o %t/wrapmain.o --wrap=main -o %t/wrapnoreal.wasm 2>&1 | FileCheck %s --check-prefix=WRAPNOREAL
# WRAPNOREAL: error: {{.*}}wrapmain.o: undefined symbol: main
## A -r link renames as ELF -r does: __real_main becomes a reference to
## `main`, which the program link resolves to the program's main.
# RUN: wasm-ld -r --firebox-linux --wrap=main %t/wrapmain.o %t/argv.o -o %t/wrapr.o
# RUN: wasm-ld %t/start.o %t/wrapr.o --export=__wrap_main -o %t/wrapr.wasm
# RUN: obj2yaml %t/wrapr.wasm | FileCheck %s --check-prefix=BYNAME

## The thunk and main must be one TU's: clang gives the thunk main's binding
## and visibility and has it call main through a TU-local alias. A weak
## C main(int, char **) that calls a function through a local alias, -r
## linked with another TU's strong `main` that calls the same function, is
## not that: the strong main is the program's (a strong main(int, char **)
## is a duplicate). Nor is a module with a weak __main_argc_argv and a
## strong `main` (llvm-link's output); two strong ones in one module are a
## duplicate after LTO, when the thunk is found not to call main.
# RUN: wasm-ld -r %t/ra1.o %t/ra2.o -o %t/ra.o
# RUN: wasm-ld %t/start.o %t/ra.o -o %t/ra.wasm
# RUN: obj2yaml %t/ra.wasm | FileCheck %s --check-prefix=RDROP
# RUN: wasm-ld -r %t/ra1s.o %t/ra2.o -o %t/ras.o
# RUN: not wasm-ld %t/start.o %t/ras.o -o %t/ras.wasm 2>&1 | FileCheck %s --check-prefix=DUP
# RUN: wasm-ld %t/start.o %t/rb.bc -o %t/rb.wasm
# RUN: obj2yaml %t/rb.wasm | FileCheck %s --check-prefix=RDROP
# RUN: not wasm-ld %t/start.o %t/rbs.bc -o %t/rbs.wasm 2>&1 | FileCheck %s --check-prefix=DUP

## A shared library's main does not replace the program's, as ELF binds a
## name to the executable's definition over any shared library's: not as
## the start file's __main_argc_argv (a library's C main(int, char **) beside
## the program's char main), nor as `main` (a library's main(void) beside the
## program's C main(int, char **)).
# RUN: llc -filetype=obj -relocation-model=pic %t/soargv.ll -o %t/soargv.o
# RUN: wasm-ld --experimental-pic -shared %t/soargv.o -o %t/libsoargv.so
# RUN: llc -filetype=obj -relocation-model=pic %t/somain.ll -o %t/somain.o
# RUN: wasm-ld --experimental-pic -shared %t/somain.o -o %t/libsomain.so
# RUN: wasm-ld --experimental-pic -pie %t/start.o %t/charmain.o %t/libsoargv.so -o %t/dsoentry.wasm
# RUN: obj2yaml %t/dsoentry.wasm | FileCheck %s --check-prefixes=NODSO,DROP
# RUN: wasm-ld --experimental-pic -pie %t/start.o %t/argv.o %t/refv.o %t/libsomain.so --export=use_main -o %t/dsomain.wasm
# RUN: obj2yaml %t/dsomain.wasm | FileCheck %s --check-prefixes=NODSO,BYNAME
# NODSO-NOT: Field: __main_argc_argv
# NODSO-NOT: Field: main
## A weak main of the program's own, linked after the library, too.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/weakargv.s -o %t/weakargv.o
# RUN: wasm-ld --experimental-pic -pie %t/start.o %t/libsoargv.so %t/weakargv.o -o %t/dsoweak.wasm
# RUN: obj2yaml %t/dsoweak.wasm | FileCheck %s --check-prefixes=NODSO,DSOWEAK
# DSOWEAK: Body: 41E1000B
## A program with no main runs a library's `main`, as crt1's reference to
## `main` binds to it on Linux.
# RUN: wasm-ld --experimental-pic -pie %t/start.o %t/libsomain.so -o %t/dsoonly.wasm
# RUN: obj2yaml %t/dsoonly.wasm | FileCheck %s --check-prefix=DSOONLY
# DSOONLY: Field: main
# DSOONLY: Name: 'main_adapter:__main_argc_argv'

## A Firebox Linux shared library that defines a main exports `main` as
## main(int, char **) (what dlsym(h, "main") is called through), an adapter
## to its __main_argc_argv; one with a C main(int, char **) defines no `main`
## of its own. Elsewhere `main` is exported as defined.
# RUN: llc -filetype=obj -relocation-model=pic %t/voidmv.ll -o %t/voidmvpic.o
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/voidmvpic.o -o %t/sovoid.so
# RUN: obj2yaml %t/sovoid.so | FileCheck %s --check-prefix=SOMAIN
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/soargv.o -o %t/soargv2.so
# RUN: obj2yaml %t/soargv2.so | FileCheck %s --check-prefix=SOMAIN
# SOMAIN:      - Name: main{{$}}
# SOMAIN-NEXT:   Kind: FUNCTION
# SOMAIN-NEXT:   Index: [[#MIDX:]]
# SOMAIN:      FunctionNames:
# SOMAIN:      - Index: [[#MIDX]]
# SOMAIN-NEXT:   Name: 'main_adapter:main'
# RUN: wasm-ld --experimental-pic -shared %t/voidmvpic.o -o %t/sovoidup.so
# RUN: obj2yaml %t/sovoidup.so | FileCheck %s --check-prefix=SOUP
# SOUP-NOT: main_adapter
# RUN: obj2yaml %t/libsoargv.so | FileCheck %s --check-prefix=SOUPARGV
# SOUPARGV: Type: EXPORT
# SOUPARGV-NOT: - Name: main{{$}}
# SOUPARGV: Type: CODE

## A library's own references to `main` keep its definition: &main is not a
## GOT.func import the loader would fill from the exported `main`, an
## adapter of another type.
# RUN: llc -filetype=obj -relocation-model=pic %t/soptr.ll -o %t/soptr.o
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/soptr.o -o %t/soptr.so
# RUN: obj2yaml %t/soptr.so | FileCheck %s --check-prefix=SOPTR
# RUN: obj2yaml %t/soptr.so | FileCheck %s --check-prefix=SOMAIN
# SOPTR:     Type: IMPORT
# SOPTR-NOT: Field: main
# SOPTR:     Type: FUNCTION
## So do those of one whose main is a C main(int, char **), defining only
## __main_argc_argv, and which calls main through another prototype; its
## `main` is exported all the same.
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/soargv.o %t/refv.o -o %t/soargvref.so
# RUN: obj2yaml %t/soargvref.so | FileCheck %s --check-prefix=SOPTR
# RUN: obj2yaml %t/soargvref.so | FileCheck %s --check-prefix=SOMAIN

## A -r link resolves `main` as ELF -r does: of two weak mains the first
## prevails, and the output carries it alone.
# RUN: llc -filetype=obj %t/rwa.ll -o %t/rwa.o
# RUN: llc -filetype=obj %t/rwv.ll -o %t/rwv.o
# RUN: wasm-ld -r --firebox-linux %t/rwa.o %t/rwv.o -o %t/rwawv.o
# RUN: wasm-ld %t/start.o %t/rwawv.o -o %t/rwawv.wasm
# RUN: obj2yaml %t/rwawv.wasm | FileCheck %s --check-prefix=RWA
# RUN: wasm-ld -r --firebox-linux %t/rwv.o %t/rwa.o -o %t/rwvwa.o
# RUN: wasm-ld %t/start.o %t/rwvwa.o -o %t/rwvwa.wasm
# RUN: obj2yaml %t/rwvwa.wasm | FileCheck %s --check-prefix=RWV
## A -r output made without the Firebox Linux signal still holds both; the
## final link takes the one defined first, as the -r link would have.
# RUN: wasm-ld -r %t/rwa.o %t/rwv.o -o %t/rwawvplain.o
# RUN: wasm-ld %t/start.o %t/rwawvplain.o -o %t/rwawvplain.wasm
# RUN: obj2yaml %t/rwawvplain.wasm | FileCheck %s --check-prefix=RWA
# RUN: wasm-ld -r %t/rwv.o %t/rwa.o -o %t/rwvwaplain.o
# RUN: wasm-ld %t/start.o %t/rwvwaplain.o -o %t/rwvwaplain.wasm
# RUN: obj2yaml %t/rwvwaplain.wasm | FileCheck %s --check-prefix=RWV
# RUN: llvm-as %t/rwa.ll -o %t/rwa.bc
# RUN: llvm-as %t/rwv.ll -o %t/rwv.bc
# RUN: wasm-ld -r --firebox-linux %t/rwa.bc %t/rwv.bc -o %t/rwawvlto.o
# RUN: wasm-ld %t/start.o %t/rwawvlto.o -o %t/rwawvlto.wasm
# RUN: obj2yaml %t/rwawvlto.wasm | FileCheck %s --check-prefix=RWA
# RWA-NOT: Body: 41E2000B
# RWA:     Body: 41E1000B
# RWA-NOT: Body: 41E2000B
# RWV-NOT: Body: 41E1000B
# RWV:     Body: 41E2000B
# RWV-NOT: Body: 41E1000B

## A -r link that demotes the weak main of another signature than a
## reference to `main` keeps the reference only (as ELF -r): the demoted
## definition is no second reference of another signature. The same after a
## -r --wrap=main, whose __real_main is a reference to `main`.
# RUN: wasm-ld -r --firebox-linux %t/caller.o %t/rwv.o %t/argv.o -o %t/rdem.o
# RUN: wasm-ld %t/start.o %t/rdem.o --export=call_main -o %t/rdem.wasm
# RUN: obj2yaml %t/rdem.wasm | FileCheck %s --check-prefix=RDEM
# RUN: wasm-ld -r --firebox-linux %t/rwv.o %t/argv.o %t/caller.o -o %t/rdem2.o
# RUN: wasm-ld %t/start.o %t/rdem2.o --export=call_main -o %t/rdem2.wasm
# RUN: obj2yaml %t/rdem2.wasm | FileCheck %s --check-prefix=RDEM
# RUN: wasm-ld -r --firebox-linux --wrap=main %t/wrapmain.o -o %t/rrw1.o
# RUN: wasm-ld -r --firebox-linux %t/rrw1.o %t/rwv.o %t/argv.o -o %t/rrw2.o
# RUN: wasm-ld %t/start.o %t/rrw2.o -o %t/rrw2.wasm
# RUN: obj2yaml %t/rrw2.wasm | FileCheck %s --check-prefix=RDEM
# RDEM-NOT: Body: 41E2000B

## A reference to `main` extracts no archive member while __main_argc_argv
## is defined (a C main(int, char **), here a weak one, or a strong one, the
## archive before or after the reference), as on Linux the main it defines
## is found; the reference reaches it. So in a -r link.
# RUN: wasm-ld %t/start.o %t/weakargv.o %t/refv.o %t/libmain.a --export=use_main -o %t/arentry.wasm
# RUN: obj2yaml %t/arentry.wasm | FileCheck %s --check-prefixes=ARENTRY,BYNAME
# RUN: wasm-ld %t/start.o %t/argv.o %t/libmain.a %t/refv.o --export=use_main -o %t/arentry2.wasm
# RUN: obj2yaml %t/arentry2.wasm | FileCheck %s --check-prefixes=ARENTRY,BYNAME
# RUN: wasm-ld -r --firebox-linux %t/weakargv.o %t/refv.o %t/libmain.a -o %t/arentryr.o
# RUN: obj2yaml %t/arentryr.o | FileCheck %s --check-prefix=ARENTRY
# ARENTRY-NOT: Body: 412B0B

## A shared library's exported main, and its own references to main, call
## its own main where that is weak, so imported as well as exported: not the
## import, which the program's main would fill.
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/weakargv.o %t/refv.o -o %t/soweak.so
# RUN: obj2yaml %t/soweak.so | FileCheck %s --check-prefix=SOWEAK
# RUN: obj2yaml %t/soweak.so | FileCheck %s --check-prefix=SOWEAKREF
# SOWEAK:         - Name: __main_argc_argv
# SOWEAK-NEXT:      Kind: FUNCTION
# SOWEAK-NEXT:      Index: [[#SWDEF:]]
# SOWEAK:         Body: 2000200110[[#%.2X,SWDEF]]0B
# SOWEAKREF:      - Name: __main_argc_argv
# SOWEAKREF-NEXT:   Kind: FUNCTION
# SOWEAKREF-NEXT:   Index: [[#SWREF:]]
# SOWEAKREF:      Body: 4100410010[[#%.2X,SWREF]]0B

## A __wrap_main that takes envp gets environ, from libc's accessor, as the
## start file passes the program's main. A link with the family's start file
## has its libc, and one without the accessor is an error, not a NULL envp; a
## link with no start file and no libc passes zero.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wrape.s -o %t/wrape.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/getenv.s -o %t/getenv.o
# RUN: rm -f %t/libgetenv.a && llvm-ar rc %t/libgetenv.a %t/getenv.o
# RUN: wasm-ld %t/start.o %t/wrape.o %t/argv.o %t/libgetenv.a --wrap=main --export=__wrap_main --export=__wasilibc_get_environ -o %t/wrape.wasm
# RUN: obj2yaml %t/wrape.wasm | FileCheck %s --check-prefix=WRAPENVP
# WRAPENVP:      - Name: __wrap_main
# WRAPENVP-NEXT:   Kind: FUNCTION
# WRAPENVP-NEXT:   Index: [[#WEIDX:]]
# WRAPENVP:      - Name: __wasilibc_get_environ
# WRAPENVP-NEXT:   Kind: FUNCTION
# WRAPENVP-NEXT:   Index: [[#GEIDX:]]
# WRAPENVP:      Body: 2000200110[[#%.2X,GEIDX]]10[[#%.2X,WEIDX]]0B
# WRAPENVP:      Name: 'main_adapter:__main_argc_argv'
# RUN: not wasm-ld %t/start.o %t/wrape.o %t/argv.o --wrap=main --export=__wrap_main -o %t/wrapeerr.wasm 2>&1 | FileCheck %s --check-prefix=WRAPENVPERR
# WRAPENVPERR: error: __wasilibc_get_environ is not defined as a function returning environ
# RUN: wasm-ld --firebox-linux %t/plainstart.o %t/wrape.o %t/argv.o --wrap=main --export=__wrap_main -o %t/wrapez.wasm
# RUN: obj2yaml %t/wrapez.wasm | FileCheck %s --check-prefix=WRAPENVPZ
# WRAPENVPZ: Body: 20002001410010{{[0-9A-F]+}}0B
## An accessor in bitcode, an archive member's or an input file's, is kept
## through LTO for the adapter made after it.
# RUN: llvm-as %t/getenv.ll -o %t/getenv.bc
# RUN: rm -f %t/libgetenvbc.a && llvm-ar rc %t/libgetenvbc.a %t/getenv.bc
# RUN: wasm-ld %t/start.o %t/wrape.o %t/argv.o %t/libgetenvbc.a --wrap=main --export=__wrap_main -o %t/wrapebc.wasm
# RUN: obj2yaml %t/wrapebc.wasm | FileCheck %s --check-prefix=WRAPENVPBC
# RUN: wasm-ld %t/start.o %t/wrape.o %t/argv.o %t/getenv.bc --wrap=main --export=__wrap_main -o %t/wrapebc2.wasm
# RUN: obj2yaml %t/wrapebc2.wasm | FileCheck %s --check-prefix=WRAPENVPBC
# WRAPENVPBC:      - Name: __wrap_main
# WRAPENVPBC-NEXT:   Kind: FUNCTION
# WRAPENVPBC-NEXT:   Index: [[#WBIDX:]]
# WRAPENVPBC:      Body: 2000200110{{[0-9A-F][0-9A-F]}}10[[#%.2X,WBIDX]]0B

## --wrap=main in a shared library binds each reference by its signature: a
## call to main(void) reaches __wrap_main(int, char **) through an adapter.
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/voidmvpic.o %t/wrapmain.o %t/refv.o --wrap=main -o %t/sowrap.so
# RUN: obj2yaml %t/sowrap.so | FileCheck %s --check-prefix=SOWRAP
# SOWRAP:      - Name: __wrap_main
# SOWRAP-NEXT:   Kind: FUNCTION
# SOWRAP-NEXT:   Index: [[#SWIDX:]]
# SOWRAP:      Body: 4100410010[[#%.2X,SWIDX]]0B

## So does --wrap of any other name, whose __wrap_ and __real_ references
## would otherwise call a function of another type.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wrapfoo.s -o %t/wrapfoo.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/foo.s -o %t/foo.o
# RUN: wasm-ld %t/start.o %t/argv.o %t/wrapfoo.o %t/foo.o --wrap=foo --export=call_foo -o %t/wrapfoo.wasm
# RUN: obj2yaml %t/wrapfoo.wasm | FileCheck %s --check-prefix=WRAPFOO
# WRAPFOO-DAG: Name: 'signature_adapter:foo'
# WRAPFOO-DAG: Name: 'signature_adapter:__real_foo'

## A reference of another signature than foo's definition is a variant of
## foo's own, and reaches __wrap_foo all the same, as on Linux; references to
## __real_foo of different signatures reach foo. A reference that only takes
## foo's address takes __wrap_foo's, whatever it declared: &foo is one
## address.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/callfoo2.s -o %t/callfoo2.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/realfoo2.s -o %t/realfoo2.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/addrfoo.s -o %t/addrfoo.o
# RUN: wasm-ld %t/start.o %t/argv.o %t/wrapfoo.o %t/foo.o %t/callfoo2.o %t/realfoo2.o %t/addrfoo.o --wrap=foo --export=__wrap_foo --export=call_foo2 --export=call_real2 --export=addr_eq -o %t/wrapvar.wasm
# RUN: obj2yaml %t/wrapvar.wasm | FileCheck %s --check-prefix=WRAPVAR
# RUN: obj2yaml %t/wrapvar.wasm | FileCheck %s --check-prefix=WRAPADDR
# WRAPVAR:      - Name: __wrap_foo
# WRAPVAR-NEXT:   Kind: FUNCTION
# WRAPVAR-NEXT:   Index: [[#WFIDX:]]
# WRAPVAR:      Body: 200010[[#%X,WFIDX+128]]808080000B
# WRAPADDR:     Body: 41[[ADDR:[0-9A-F]{10}]]41[[ADDR]]460B

## __main_argc_argv is not wrapped: it names the program's main, which
## --wrap=main wraps.
# RUN: wasm-ld %t/start.o %t/argv.o --wrap=__main_argc_argv -o %t/wrapmac.wasm 2>&1 | FileCheck %s --check-prefix=WRAPMAC
# WRAPMAC: warning: --wrap=__main_argc_argv ignored

## A data `main` beside the program's main function is a duplicate main.
# RUN: not wasm-ld %t/start.o %t/datamain.o %t/argv.o -o %t/datamain.wasm 2>&1 | FileCheck %s --check-prefix=DATADUP
# DATADUP: error: duplicate symbol: main
# DATADUP-NEXT: >>> defined in {{.*}}datamain.o
# DATADUP-NEXT: >>> defined in {{.*}}argv.o

## A shared library's own calls to its own main, and its own &main, reach its
## own main, weak or strong, under the name a C main(int, char **) has: not
## an import, nor a GOT.func entry, which the program's __main_argc_argv
## would fill. The definition is still exported.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/callmac.s -o %t/callmac.o
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/weakargv.o %t/callmac.o -o %t/soownw.so
# RUN: obj2yaml %t/soownw.so | FileCheck %s --check-prefix=SOOWN
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/argv.o %t/callmac.o -o %t/soowns.so
# RUN: obj2yaml %t/soowns.so | FileCheck %s --check-prefix=SOOWN
# SOOWN-NOT:  Field: __main_argc_argv
# SOOWN:      - Name: __main_argc_argv
# SOOWN-NEXT:   Kind: FUNCTION
# SOOWN-NOT:  Field: __main_argc_argv

## -Bsymbolic binds a shared library's own calls to its weak definition to
## it, as ELF's does; upstream's imported it. Other targets keep upstream's.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wkfoo.s -o %t/wkfoo.o
# RUN: wasm-ld --firebox-linux --experimental-pic -shared -Bsymbolic %t/wkfoo.o -o %t/bsym.so
# RUN: obj2yaml %t/bsym.so | FileCheck %s --check-prefix=BSYM
# RUN: wasm-ld --experimental-pic -shared -Bsymbolic %t/wkfoo.o -o %t/bsymup.so
# RUN: obj2yaml %t/bsymup.so | FileCheck %s --check-prefix=BSYMUP
# BSYM-NOT:   Field: wkfoo
# BSYM:       - Name: wkfoo
# BSYM-NOT:   Field: wkfoo
# BSYMUP:     Field: wkfoo

## Under --wrap=foo with foo defined nowhere, weak references to __real_foo
## of two signatures: each is null, and a call through another signature than
## foo's reaches a stub of its own type, not foo's. A strong one is an error,
## never a module whose call has its callee's wrong type.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/uwfw.s -o %t/uwfw.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/uwv.s -o %t/uwv.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/usv.s -o %t/usv.o
# RUN: wasm-ld %t/start.o %t/argv.o %t/uwfw.o %t/uwv.o --wrap=foo --export=__wrap_foo --export=call_rv -o %t/uweak.wasm
# RUN: obj2yaml %t/uweak.wasm | FileCheck %s --check-prefix=UWEAK
# UWEAK: Name: undefined_stub
# RUN: not wasm-ld %t/start.o %t/argv.o %t/uwfw.o %t/usv.o --wrap=foo --export=__wrap_foo --export=call_sv -o %t/ustrong.wasm 2>&1 | FileCheck %s --check-prefix=USTRONG
# USTRONG: error: {{.*}}usv.o: undefined symbol: foo

## -r --wrap=main: __real_main is a reference to the program's main, which
## a -r link that defines it by __main_argc_argv, beside a weak `main` of
## another signature it demotes, names by that: not the demoted `main`, which
## the output does not carry, nor a `main` of another type. In bitcode too,
## where __wrap_main is defined nowhere and nothing refers to it.
# RUN: wasm-ld -r --firebox-linux --wrap=main %t/wrapmain.o %t/argv.o %t/rwv.o -o %t/rwm3.o
# RUN: wasm-ld %t/start.o %t/rwm3.o --export=__wrap_main --export=__main_argc_argv -o %t/rwm3.wasm
# RUN: obj2yaml %t/rwm3.wasm | FileCheck %s --check-prefix=RWM3
# RWM3:      - Name: __main_argc_argv
# RWM3-NEXT:   Kind: FUNCTION
# RWM3-NEXT:   Index: [[#RWMAIN:]]
# RWM3:      Body: 2000200110[[#%X,RWMAIN+128]]8080800041E4006A0B
# RUN: llvm-as %t/argvfull.ll -o %t/argvfull.bc
# RUN: llvm-as %t/rwv.ll -o %t/rwvfull.bc
# RUN: wasm-ld -r --firebox-linux --wrap=main %t/argvfull.bc %t/rwvfull.bc -o %t/rwlto.o
# RUN: wasm-ld %t/start.o %t/rwlto.o --export=__main_argc_argv -o %t/rwlto.wasm
# RUN: obj2yaml %t/rwlto.o | FileCheck %s --check-prefix=RWLTO
# RWLTO-NOT: Field: __wrap_main
## Beside a `main` of another signature and no __main_argc_argv, a
## __real_main(argc, argv) reference names an undefined __main_argc_argv,
## which the final link adapts to `main`.
# RUN: wasm-ld -r --firebox-linux --wrap=main %t/wrapmain.o %t/charmain.o -o %t/rwcm.o
# RUN: obj2yaml %t/rwcm.o | FileCheck %s --check-prefix=RWCM
# RUN: wasm-ld %t/start.o %t/rwcm.o --export=__wrap_main -o %t/rwcm.wasm
# RWCM:      Name: __main_argc_argv
# RWCM-NEXT: Flags: [ UNDEFINED ]

## &bar is bar's, whatever the link order: a call through another prototype
## linked first reaches bar through an adapter, and the adapter is the call's
## alone, not the table slot every &bar takes.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/cb.s -o %t/cb.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/pb.s -o %t/pb.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/qb.s -o %t/qb.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/bar.s -o %t/bar.o
# RUN: wasm-ld --no-gc-sections %t/start.o %t/argv.o %t/cb.o %t/pb.o %t/qb.o %t/bar.o -o %t/nb.wasm
# RUN: obj2yaml %t/nb.wasm | FileCheck %s --check-prefix=NBADDR
# RUN: wasm-ld --no-gc-sections %t/start.o %t/argv.o %t/bar.o %t/qb.o %t/pb.o %t/cb.o -o %t/nb2.wasm
# RUN: obj2yaml %t/nb2.wasm | FileCheck %s --check-prefix=NBADDR
# RUN: obj2yaml %t/nb2.wasm | FileCheck %s --check-prefix=NBADAPT
# RUN: obj2yaml %t/nb.wasm | FileCheck %s --check-prefix=NBADAPT
# NBADDR:      - Type: ELEM
# NBADDR:          Functions: [ [[#NBF:]] ]
# NBADDR:      FunctionNames:
# NBADDR:      - Index: [[#NBF]]
# NBADDR-NEXT:   Name: bar
# NBADAPT:     Name: 'signature_adapter:bar'

## A hidden declaration's address is relative to __table_base, which only a
## function the module defines has. Bound to a shared library's, whether
## directly or through a call of another prototype, it is refused, as ELF's
## linker refuses a hidden reference nothing in the link defines; never
## another function's slot.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/hb.s -o %t/hb.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/hbc.s -o %t/hbc.o
# RUN: wasm-ld --experimental-pic -shared %t/bar.o -o %t/libbar.so
# RUN: not wasm-ld --firebox-linux --experimental-pic -shared %t/hb.o %t/libbar.so -o %t/hb.so 2>&1 | FileCheck %s --check-prefix=HIDSO
# RUN: not wasm-ld --firebox-linux --experimental-pic -shared %t/hbc.o %t/libbar.so -o %t/hbc.so 2>&1 | FileCheck %s --check-prefix=HIDSO
# HIDSO: relocation R_WASM_TABLE_INDEX_REL_SLEB is not supported against a symbol a shared library defines `bar`
## Where the object defines the name itself (a weak hidden definition, which
## a shared library linked ahead of it wins, firebox#1F7), the error says so.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/hbown.s -o %t/hbown.o
# RUN: not wasm-ld --firebox-linux --experimental-pic -shared %t/libbar.so %t/hbown.o -o %t/hbown.so 2>&1 | FileCheck %s --check-prefix=HIDOWN
# HIDOWN:     hbown.o: relocation R_WASM_TABLE_INDEX_REL_SLEB is not supported against `bar`, which this object defines, but which the link bound to the definition of {{.*}}libbar.so, linked ahead of it
# HIDOWN-NOT: a symbol a shared library defines
## Under --wrap=bar the reference reaches __wrap_bar, which the object does
## not define, so the error does not say it does; nor that the library is
## linked ahead of the object when it is linked after it.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wbar.s -o %t/wbar.o
# RUN: wasm-ld --experimental-pic -shared %t/wbar.o -o %t/libwbar.so
# RUN: not wasm-ld --firebox-linux --experimental-pic -shared --wrap=bar %t/libwbar.so %t/hbown.o -o %t/hbwrap.so 2>&1 | FileCheck %s --check-prefix=HIDWRAP
# RUN: not wasm-ld --firebox-linux --experimental-pic -shared --wrap=bar %t/hbown.o %t/libwbar.so -o %t/hbwrap2.so 2>&1 | FileCheck %s --check-prefix=HIDWRAP
# HIDWRAP:     hbown.o: relocation R_WASM_TABLE_INDEX_REL_SLEB is not supported against a symbol a shared library defines `__wrap_bar`
# HIDWRAP-NOT: which this object defines
# HIDWRAP-NOT: ahead of it
## A TLS offset is this module's TLS block, which a shared library's
## variable is not in: refused, as for an undefined one.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/tvdef.s -o %t/tvdef.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/tvref.s -o %t/tvref.o
# RUN: wasm-ld --experimental-pic -shared %t/tvdef.o -o %t/libtv.so
# RUN: not wasm-ld --firebox-linux --experimental-pic -shared %t/tvref.o %t/libtv.so -o %t/tvref.so 2>&1 | FileCheck %s --check-prefix=TLSSO
# TLSSO: relocation R_WASM_MEMORY_ADDR_TLS_SLEB cannot be used against a symbol a shared library defines `tv`
## Debug info of the object's own weak function, which a shared library
## linked ahead of it wins, is dead, as for a discarded definition: the
## linker crashed, reading the shared library's symbol as a definition.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wbdbg.s -o %t/wbdbg.o
# RUN: wasm-ld --experimental-pic -shared %t/libbar.so %t/wbdbg.o -o %t/wbdbg.so
# RUN: obj2yaml %t/wbdbg.so | FileCheck %s --check-prefix=DBGSO
# DBGSO:      Name: .debug_info
# DBGSO-NEXT: Payload: FFFFFFFF
## Each module has its own __dso_handle, as ELF's linker defines one for
## every output beside a shared library's: a hidden reference to it links.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/dsoh.s -o %t/dsoh.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/getdso.s -o %t/getdso.o
# RUN: wasm-ld --experimental-pic -shared %t/dsoh.o -o %t/libdsoh.so
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/getdso.o %t/libdsoh.so -o %t/getdso.so
# RUN: wasm-ld --experimental-pic -shared %t/getdso.o %t/libdsoh.so -o %t/getdsoup.so

## -Bsymbolic-functions binds a Firebox Linux shared library's own calls to
## its weak function to it, and leaves its data interposable (GOT.mem), as
## ELF's does. Of it and -Bsymbolic the last wins, as in ELF. Other targets
## refuse it, as upstream does.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wkdat.s -o %t/wkdat.o
# RUN: wasm-ld --firebox-linux --experimental-pic -shared -Bsymbolic-functions %t/wkfoo.o %t/wkdat.o -o %t/bsymf.so
# RUN: obj2yaml %t/bsymf.so | FileCheck %s --check-prefix=BSYMF
# RUN: wasm-ld --firebox-linux --experimental-pic -shared -Bsymbolic -Bsymbolic-functions %t/wkfoo.o %t/wkdat.o -o %t/bsymsf.so
# RUN: obj2yaml %t/bsymsf.so | FileCheck %s --check-prefix=BSYMF
# RUN: wasm-ld --firebox-linux --experimental-pic -shared -Bsymbolic-functions -Bsymbolic %t/wkfoo.o %t/wkdat.o -o %t/bsymfs.so
# RUN: obj2yaml %t/bsymfs.so | FileCheck %s --check-prefix=BSYMLAST
# RUN: not wasm-ld --experimental-pic -shared -Bsymbolic-functions %t/wkfoo.o %t/wkdat.o -o %t/bsymfup.so 2>&1 | FileCheck %s --check-prefix=BSYMFUP
# BSYMF-NOT:   Field: wkfoo
# BSYMF:       Module: GOT.mem
# BSYMF-NEXT:  Field: gv
# BSYMF-NOT:   Field: wkfoo
# BSYMLAST-NOT: Field: wkfoo
# BSYMLAST-NOT: GOT.mem
# BSYMFUP:     error: unknown argument: -Bsymbolic-functions

## Weak references of two signatures to a function defined nowhere link,
## and each is null, as ELF's are; under --wrap too, where each reaches
## __wrap_wk.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wk1.s -o %t/wk1.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wk2.s -o %t/wk2.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wkw.s -o %t/wkw.o
# RUN: wasm-ld %t/start.o %t/argv.o %t/wk1.o %t/wk2.o --export=wk1 --export=wk2 -o %t/wkv.wasm
# RUN: obj2yaml %t/wkv.wasm | FileCheck %s --check-prefix=WKV
# WKV: Name: 'undefined_weak:wk'
# RUN: wasm-ld %t/start.o %t/argv.o %t/wk1.o %t/wk2.o %t/wkw.o --wrap=wk --export=wk1 --export=wk2 -o %t/wkvw.wasm
# RUN: obj2yaml %t/wkvw.wasm | FileCheck %s --check-prefix=WKVW
# WKVW: Name: 'signature_adapter:wk'
## Where the link is dynamic (-shared, -pie), the name's weak reference is
## imported and the loader may resolve it: the other signature's reference
## is an adapter onto that one import, with its address (GOT.func.wk), so
## the two resolve together or stay null together. Never a null stub beside
## an import that resolves.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wk1p.s -o %t/wk1p.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wk2p.s -o %t/wk2p.o
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/wk1p.o %t/wk2p.o -o %t/wkvso.so
# RUN: obj2yaml %t/wkvso.so | FileCheck %s --check-prefix=WKVDYN
# RUN: wasm-ld --firebox-linux --experimental-pic -pie --no-entry --export=wk1 --export=wk2 %t/wk1p.o %t/wk2p.o -o %t/wkvpie.wasm
# RUN: obj2yaml %t/wkvpie.wasm | FileCheck %s --check-prefix=WKVDYN
# WKVDYN:      Type: IMPORT
# WKVDYN:      Field: wk
# WKVDYN-NEXT: Kind: FUNCTION
# WKVDYN-NOT:  Field: wk
# WKVDYN:      Module: GOT.func
# WKVDYN-NEXT: Field: wk
# WKVDYN-NOT:  Field: wk
# WKVDYN-NOT:  undefined_weak
# WKVDYN:      Name: 'signature_adapter:wk'

## -r --wrap=foo where a call's prototype differs from __wrap_foo's: the
## relocatable output cannot carry the call, so the link says so by name,
## not as a linker bug.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/wfv.s -o %t/wfv.o
# RUN: not wasm-ld -r --firebox-linux --wrap=foo %t/callfoo2.o %t/wfv.o -o %t/rwfv.o 2>&1 | FileCheck %s --check-prefix=RWFV
# RWFV:     error: {{.*}}callfoo2.o: -r --wrap=foo: a call to foo (i32) -> i32 reaches __wrap_foo, which is () -> i32
# RWFV-NOT: internal linker error

#--- transform.sh
#!/bin/sh
exit 0
#--- start.s
.functype __main_argc_argv (i32, i32) -> (i32)
.globl _start
_start:
  .functype _start () -> ()
  i32.const 0
  i32.const 0
  call __main_argc_argv
  drop
  end_function
## The family start file's mark (wasix-libc crt1-command.c).
.globl __fbx_linux_crt1
.hidden __fbx_linux_crt1
.section .rodata.__fbx_linux_crt1,"",@
__fbx_linux_crt1:
  .int8 1
  .size __fbx_linux_crt1, 1
#--- plainstart.s
.functype __main_argc_argv (i32, i32) -> (i32)
.globl _start
_start:
  .functype _start () -> ()
  i32.const 0
  i32.const 0
  call __main_argc_argv
  drop
  end_function
#--- foreign.s
.globl main
main:
  .functype main (i32, i32) -> (i32)
  i32.const 42
  end_function
#--- archmain.s
.globl main
main:
  .functype main (i32, i32) -> (i32)
  i32.const 43
  end_function
#--- weakthunkobj.ll
;; clang's thunk calls its own TU's main through a TU-local alias.
target triple = "wasm32-unknown-unknown"
@__main_argc_argv.body = internal alias i32 (i32, ptr), ptr @main
define weak i32 @main(i32 %a, ptr %b) {
  ret i32 98
}
define weak i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body(i32 %0, ptr %1) #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- weakvoid.ll
target triple = "wasm32-unknown-unknown"
@__main_argc_argv.body = internal alias i32 (), ptr @main
define weak i32 @main() {
  ret i32 98
}
define weak i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- envpmain.s
.globl main
main:
  .functype main (i32, i32, i32) -> (i32)
  i32.const 45
  end_function
#--- weakforeign.s
.weak main
main:
  .functype main (i32, i32) -> (i32)
  i32.const 44
  end_function
#--- one.ll
target triple = "wasm32-unknown-unknown"
@__main_argc_argv.body = internal alias i32 (i32), ptr @main
define i32 @main(i32 %a) {
  ret i32 %a
}
define i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body(i32 %0) #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- argv.s
.globl __main_argc_argv
__main_argc_argv:
  .functype __main_argc_argv (i32, i32) -> (i32)
  local.get 0
  end_function
#--- charmain.s
.globl main
main:
  .functype main () -> (i32)
  i32.const 7
  end_function
#--- caller.s
.functype main (i32) -> (i32)
.globl call_main
call_main:
  .functype call_main () -> (i32)
  i32.const 7
  call main
  end_function
#--- weakthunk.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-unknown"
@__main_argc_argv.body = internal alias i32 (), ptr @main
define weak i32 @main() {
  ret i32 98
}
define weak i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- charmain.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-unknown"
define signext i8 @main() {
  ret i8 7
}
#--- thinweak.ll
target triple = "wasm32-unknown-linux-muslfirebox"
@__main_argc_argv.body = internal alias i32 (), ptr @main
@__main_void = weak hidden alias i32 (), ptr @main
define weak i32 @main() {
  ret i32 98
}
define weak i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- thinargv.ll
target triple = "wasm32-unknown-linux-muslfirebox"
define i32 @__main_argc_argv(i32 %0, ptr %1) {
  ret i32 7
}
#--- thinusev.ll
target triple = "wasm32-unknown-linux-muslfirebox"
declare i32 @main()
define i32 @use_main() {
  %r = call i32 @main()
  ret i32 %r
}
#--- rthunk.ll
target triple = "wasm32-unknown-linux-muslfirebox"
@__main_argc_argv.body = internal alias i32 (), ptr @main
define weak i32 @main() {
  ret i32 98
}
define weak i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- wrapmain.s
.functype __real_main (i32, i32) -> (i32)
.globl __wrap_main
__wrap_main:
  .functype __wrap_main (i32, i32) -> (i32)
  local.get 0
  local.get 1
  call __real_main
  i32.const 100
  i32.add
  end_function
#--- datamain.s
.globl main
.section .data.main,"",@
main:
  .int32 3
  .size main, 4
#--- startmv.s
## A start file as wasix-libc's: _start calls a weak __main_void bridge,
## which calls __main_argc_argv.
.functype __main_argc_argv (i32, i32) -> (i32)
.functype __main_void () -> (i32)
.globl _start
_start:
  .functype _start () -> ()
  call __main_void
  drop
  end_function
.weak __main_void
__main_void:
  .functype __main_void () -> (i32)
  i32.const 0
  i32.const 0
  call __main_argc_argv
  end_function
.globl __fbx_linux_crt1
.hidden __fbx_linux_crt1
.section .rodata.__fbx_linux_crt1,"",@
__fbx_linux_crt1:
  .int8 1
  .size __fbx_linux_crt1, 1
#--- voidmv.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
@__main_argc_argv.body = internal alias i32 (), ptr @main
@__main_void = hidden alias i32 (), ptr @main
define i32 @main() {
  ret i32 5
}
define i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- oldshape.ll
target triple = "wasm32-unknown-unknown"
@__main_argc_argv.body = internal alias i32 (), ptr @main
define i32 @main() {
  ret i32 5
}
define i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- refv.s
.functype main () -> (i32)
.globl use_main
use_main:
  .functype use_main () -> (i32)
  call main
  end_function
#--- wrapnr.s
.globl __wrap_main
__wrap_main:
  .functype __wrap_main (i32, i32) -> (i32)
  i32.const 101
  end_function
#--- ra1.ll
target triple = "wasm32-unknown-unknown"
@run = internal alias i32 (), ptr @shared_fn
define i32 @shared_fn() {
  ret i32 11
}
define weak i32 @__main_argc_argv(i32 %c, ptr %v) {
  %r = call i32 @run() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- ra1s.ll
target triple = "wasm32-unknown-unknown"
@run = internal alias i32 (), ptr @shared_fn
define i32 @shared_fn() {
  ret i32 11
}
define i32 @__main_argc_argv(i32 %c, ptr %v) {
  %r = call i32 @run() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- ra2.ll
target triple = "wasm32-unknown-unknown"
declare i32 @shared_fn()
define signext i8 @main() {
  %r = call i32 @shared_fn()
  %t = trunc i32 %r to i8
  ret i8 %t
}
#--- rb.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
define weak i32 @__main_argc_argv(i32 %c, ptr %v) {
  ret i32 99
}
define signext i8 @main() {
  ret i8 7
}
#--- rbs.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
define i32 @__main_argc_argv(i32 %c, ptr %v) {
  ret i32 99
}
define signext i8 @main() {
  ret i8 7
}
#--- soargv.ll
target triple = "wasm32-unknown-linux-muslfirebox"
define i32 @__main_argc_argv(i32 %c, ptr %v) {
  ret i32 55
}
#--- somain.ll
target triple = "wasm32-unknown-linux-muslfirebox"
define i32 @main() {
  ret i32 66
}
#--- weakargv.s
.weak __main_argc_argv
__main_argc_argv:
  .functype __main_argc_argv (i32, i32) -> (i32)
  i32.const 97
  end_function
#--- soptr.ll
target triple = "wasm32-unknown-linux-muslfirebox"
@__main_argc_argv.body = internal alias i32 (), ptr @main
define i32 @main() {
  ret i32 11
}
define i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
define ptr @so_main_addr() {
  ret ptr @main
}
attributes #0 = { noinline }
#--- rwa.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
define weak i32 @__main_argc_argv(i32 %c, ptr %v) {
  ret i32 97
}
#--- rwv.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
@__main_argc_argv.body = internal alias i32 (), ptr @main
define weak i32 @main() {
  ret i32 98
}
define weak i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @__main_argc_argv.body() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- wrape.s
.functype __real_main (i32, i32, i32) -> (i32)
.globl __wrap_main
__wrap_main:
  .functype __wrap_main (i32, i32, i32) -> (i32)
  local.get 0
  local.get 1
  local.get 2
  call __real_main
  end_function
#--- getenv.s
.globl __wasilibc_get_environ
__wasilibc_get_environ:
  .functype __wasilibc_get_environ () -> (i32)
  i32.const 77
  end_function
#--- wrapfoo.s
.functype foo () -> (i32)
.functype __real_foo (i32) -> (i32)
.globl __wrap_foo
__wrap_foo:
  .functype __wrap_foo (i32) -> (i32)
  local.get 0
  call __real_foo
  end_function
.globl call_foo
call_foo:
  .functype call_foo () -> (i32)
  call foo
  end_function
#--- foo.s
.globl foo
foo:
  .functype foo () -> (i32)
  i32.const 5
  end_function
#--- callfoo2.s
.functype foo (i32) -> (i32)
.globl call_foo2
call_foo2:
  .functype call_foo2 (i32) -> (i32)
  local.get 0
  call foo
  end_function
#--- realfoo2.s
.functype __real_foo () -> (i32)
.globl call_real2
call_real2:
  .functype call_real2 () -> (i32)
  call __real_foo
  end_function
#--- addrfoo.s
.functype foo () -> ()
.functype __wrap_foo (i32) -> (i32)
.globl addr_eq
addr_eq:
  .functype addr_eq () -> (i32)
  i32.const foo
  i32.const __wrap_foo
  i32.eq
  end_function
#--- callmac.s
.functype __main_argc_argv (i32, i32) -> (i32)
.globl lib_call_main
lib_call_main:
  .functype lib_call_main () -> (i32)
  i32.const 0
  i32.const 0
  call __main_argc_argv
  end_function
.globl lib_main_addr
lib_main_addr:
  .functype lib_main_addr () -> (i32)
  global.get __main_argc_argv@GOT
  end_function
#--- wkfoo.s
.weak wkfoo
wkfoo:
  .functype wkfoo () -> (i32)
  i32.const 3
  end_function
.globl call_wkfoo
call_wkfoo:
  .functype call_wkfoo () -> (i32)
  call wkfoo
  end_function
#--- uwfw.s
.functype __real_foo (i32) -> (i32)
.weak __real_foo
.functype foo (i32) -> (i32)
.weak foo
.globl call_wfoo
call_wfoo:
  .functype call_wfoo (i32) -> (i32)
  local.get 0
  call foo
  end_function
.globl __wrap_foo
__wrap_foo:
  .functype __wrap_foo (i32) -> (i32)
  local.get 0
  call __real_foo
  end_function
#--- uwv.s
.functype __real_foo () -> ()
.weak __real_foo
.globl call_rv
call_rv:
  .functype call_rv () -> (i32)
  call __real_foo
  i32.const __real_foo
  end_function
#--- usv.s
.functype __real_foo () -> ()
.globl call_sv
call_sv:
  .functype call_sv () -> ()
  call __real_foo
  end_function
#--- argvfull.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
define i32 @__main_argc_argv(i32 %0, ptr %1) {
  ret i32 7
}
#--- cb.s
.functype bar () -> ()
.globl call_bar
call_bar:
  .functype call_bar () -> ()
  call bar
  end_function
#--- pb.s
.functype bar () -> ()
.globl pb
.section .data.pb,"",@
pb:
  .int32 bar
  .size pb, 4
#--- qb.s
.functype bar (i32) -> (i32)
.globl addr_qb
addr_qb:
  .functype addr_qb () -> (i32)
  i32.const bar
  end_function
#--- bar.s
.globl bar
bar:
  .functype bar (i32) -> (i32)
  local.get 0
  end_function
#--- hb.s
.functype bar (i32) -> (i32)
.hidden bar
.globaltype __table_base, i32, immutable
.globl addr_hb
addr_hb:
  .functype addr_hb () -> (i32)
  global.get __table_base
  i32.const bar@TBREL
  i32.add
  end_function
#--- hbc.s
.functype bar () -> (i32)
.hidden bar
.globaltype __table_base, i32, immutable
.globl addr_hbc
addr_hbc:
  .functype addr_hbc () -> (i32)
  call bar
  drop
  global.get __table_base
  i32.const bar@TBREL
  i32.add
  end_function
#--- hbown.s
.hidden bar
.weak bar
.globaltype __table_base, i32, immutable
bar:
  .functype bar (i32) -> (i32)
  local.get 0
  end_function
.globl addr_hbown
addr_hbown:
  .functype addr_hbown () -> (i32)
  global.get __table_base
  i32.const bar@TBREL
  i32.add
  end_function
#--- wbdbg.s
.weak bar
bar:
  .functype bar (i32) -> (i32)
  local.get 0
  end_function
.globl user
user:
  .functype user () -> (i32)
  i32.const 1
  call bar
  end_function
.section .debug_info,"",@
  .int32 bar
  .int32 user
#--- wbar.s
.globl bar
bar:
  .functype bar (i32) -> (i32)
  local.get 0
  end_function
.globl __wrap_bar
__wrap_bar:
  .functype __wrap_bar (i32) -> (i32)
  local.get 0
  end_function
#--- tvdef.s
.section .data.tv,"",@
.globl tv
tv:
  .int32 42
  .size tv, 4
#--- tvref.s
.hidden tv
.globaltype __tls_base, i32
.globl get_tv
get_tv:
  .functype get_tv () -> (i32)
  global.get __tls_base
  i32.const tv@TLSREL
  i32.add
  end_function
#--- wk1p.s
.functype wk (i32) -> (i32)
.weak wk
.globl wk1
wk1:
  .functype wk1 () -> (i32)
  i32.const 3
  call wk
  global.get wk@GOT
  i32.add
  end_function
#--- wk2p.s
.functype wk () -> ()
.weak wk
.globl wk2
wk2:
  .functype wk2 () -> (i32)
  call wk
  global.get wk@GOT
  end_function
#--- dsoh.s
.section .data.__dso_handle,"",@
.globl __dso_handle
__dso_handle:
  .int32 0
  .size __dso_handle, 4
#--- getdso.s
.hidden __dso_handle
.globaltype __memory_base, i32, immutable
.globl get_dso
get_dso:
  .functype get_dso () -> (i32)
  global.get __memory_base
  i32.const __dso_handle@MBREL
  i32.add
  end_function
#--- wkdat.s
.globl lib_gv
lib_gv:
  .functype lib_gv () -> (i32)
  global.get gv@GOT
  end_function
.section .data.gv,"",@
.globl gv
gv:
  .int32 10
  .size gv, 4
#--- wk1.s
.functype wk (i32) -> (i32)
.weak wk
.globl wk1
wk1:
  .functype wk1 () -> (i32)
  i32.const 3
  call wk
  i32.const wk
  i32.add
  end_function
#--- wk2.s
.functype wk () -> ()
.weak wk
.globl wk2
wk2:
  .functype wk2 () -> (i32)
  call wk
  i32.const wk
  end_function
#--- wkw.s
.functype __real_wk (i32) -> (i32)
.weak __real_wk
.globl __wrap_wk
__wrap_wk:
  .functype __wrap_wk (i32) -> (i32)
  local.get 0
  call __real_wk
  end_function
#--- wfv.s
.functype __real_foo () -> (i32)
.globl __wrap_foo
__wrap_foo:
  .functype __wrap_foo () -> (i32)
  call __real_foo
  i32.const 1000
  i32.add
  end_function
#--- getenv.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
define ptr @__wasilibc_get_environ() {
  ret ptr inttoptr (i32 77 to ptr)
}
#--- mfjcall.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
define hidden i32 @main() {
  ret i32 97
}
define hidden i32 @__main_argc_argv(i32 %0, ptr %1) {
  %r = call i32 @main() #0
  ret i32 %r
}
attributes #0 = { noinline }
#--- mfjalias.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
@__main_argc_argv.body = internal alias void (), ptr @main
@llvm.compiler.used = appending global [1 x ptr] [ptr @__main_argc_argv.body], section "llvm.metadata"
define hidden void @main() {
  ret void
}
define hidden i32 @__main_argc_argv(i32 %0, ptr %1) {
  ret i32 0
}
#--- mfjnone.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
define i32 @main() {
  ret i32 42
}
define i32 @__main_argc_argv(i32 %0, ptr %1) {
  ret i32 %0
}
#--- mfjweak.ll
target datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20"
target triple = "wasm32-unknown-linux-muslfirebox"
@__main_argc_argv.body = internal alias i32 (), ptr @main
@llvm.compiler.used = appending global [1 x ptr] [ptr @__main_argc_argv.body], section "llvm.metadata"
define weak i32 @main() {
  ret i32 42
}
define weak i32 @__main_argc_argv(i32 %0, ptr %1) {
  ret i32 %0
}
