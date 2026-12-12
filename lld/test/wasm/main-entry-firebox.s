# FIREBOX PATCH (firebox#J38): the Linux family's program entry. The start
# file references __main_argc_argv (int, char **), which clang defines for
# the C mains it compiles; a program has one main, as on Linux, and it may
# define only `main` (Rust's #![no_main], assembly, a main clang gives no
# thunk). Where the two names' definitions come from different files, the one
# ELF would pick for `main` is the program's main (a strong one over a weak
# one, else the first linked), the other name becomes an adapter to it, and
# two strong ones are a duplicate main, as on Linux. This is decided before
# LTO, which then drops the losing bitcode definitions. Outside the family's
# dialect nothing changes.
#
# UNSUPPORTED: system-windows

# RUN: rm -rf %t && split-file %s %t
# RUN: mkdir -p %t/bin
# RUN: ln -sf wasm-ld %t/bin/wasm32-unknown-linux-muslfirebox-ld
# RUN: cp %t/transform.sh %t/bin/fbx-transform && chmod +x %t/bin/fbx-transform
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/start.s -o %t/start.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/foreign.s -o %t/foreign.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/weakthunk.s -o %t/weakthunk.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/weakforeign.s -o %t/weakforeign.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/one.s -o %t/one.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/argv.s -o %t/argv.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/charmain.s -o %t/charmain.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/caller.s -o %t/caller.o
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
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/foreign.o -o %t/foreign.wasm
# RUN: obj2yaml %t/foreign.wasm | FileCheck %s --check-prefix=FORWARD
# FORWARD: Body: 2000200110{{[0-9A-F][0-9A-F]}}0B
# FORWARD: Name: 'main_adapter:__main_argc_argv'

## A weak C main's thunk beside a strong `main` with none, in both orders: the
## strong main runs, through a synthesized __main_argc_argv.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.o %t/foreign.o -o %t/wf.wasm
# RUN: obj2yaml %t/wf.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/foreign.o %t/weakthunk.o -o %t/fw.wasm
# RUN: obj2yaml %t/fw.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK
## Neither weak body (i32.const 98, 99) is reached, so both are collected.
# NOWEAK-NOT: Body: 41E2000B
# NOWEAK-NOT: Body: 41E3000B

## `char main(void)` (no parameters) beside the weak thunk: the arguments are
## dropped.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.o %t/charmain.o -o %t/wc.wasm 2>&1 | FileCheck %s --check-prefix=MISMATCH
# RUN: obj2yaml %t/wc.wasm | FileCheck %s --check-prefixes=DROP,NOWEAK
# MISMATCH: warning: function signature mismatch: main
# DROP: Body: 10{{[0-9A-F][0-9A-F]}}0B
# DROP: Name: 'main_adapter:__main_argc_argv'

## A main that takes envp too (no clang C front end compiled it, so no thunk
## supplies environ) is refused: the adapter would pass it a NULL
## environment, where Linux passes the real one.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/envpmain.s -o %t/envpmain.o
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/envpmain.o -o %t/envp.wasm 2>&1 | FileCheck %s --check-prefix=ENVP
# ENVP: error: main in {{.*}}envpmain.o has signature (i32, i32, i32) -> i32: the start file passes it argc and argv only

## A weak `main` beside a strong __main_argc_argv (a C main(int, char **)): a
## call to `main` by name reaches the strong one.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.o %t/argv.o --export=main -o %t/wa.wasm
# RUN: obj2yaml %t/wa.wasm | FileCheck %s --check-prefix=BYNAME
# BYNAME: Name: 'main_adapter:main'

## Two strong mains of different shapes in different files are a duplicate.
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/one.o %t/foreign.o -o %t/dup1.wasm 2>&1 | FileCheck %s --check-prefix=DUP
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/argv.o %t/foreign.o -o %t/dup2.wasm 2>&1 | FileCheck %s --check-prefix=DUP
# DUP: error: duplicate symbol: main

## A strong main and a caller of `main` by name of its signature, beside a
## weak main of another signature: the caller reaches the strong main.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.o %t/one.o %t/caller.o --export=call_main -o %t/caller.wasm
# RUN: obj2yaml %t/caller.wasm | FileCheck %s --check-prefix=CALLER
## Neither weak body (i32.const 98, 99) is reached.
# CALLER-NOT: Body: 41E2000B
# CALLER-NOT: Body: 41E3000B
# CALLER: Name: call_main

## Two weak mains in different files: the first linked is the program's, in
## either order, as on Linux. Linked first, the thunk's file defines both
## names and nothing is adapted; linked second, its __main_argc_argv gives way
## to an adapter that calls the weak foreign main (i32.const 44).
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.o %t/weakforeign.o -o %t/ww.wasm
# RUN: obj2yaml %t/ww.wasm | FileCheck %s --check-prefix=WEAKFIRST
# WEAKFIRST: Body: 41E3000B
# WEAKFIRST-NOT: main_adapter
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakforeign.o %t/weakthunk.o -o %t/ww2.wasm
# RUN: obj2yaml %t/ww2.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK

## An archive's main(int, char **) (it defines only __main_argc_argv) is not
## extracted for a program that defines `main`, as crt1's reference to `main`
## does not extract it on Linux. Ahead of the program's main it is extracted,
## and the two are a duplicate, as on Linux.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/foreign.o %t/libargv.a -o %t/fa.wasm
# RUN: obj2yaml %t/fa.wasm | FileCheck %s --check-prefix=FORWARD
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/libargv.a %t/foreign.o -o %t/af.wasm 2>&1 | FileCheck %s --check-prefix=DUP

## Under LTO, the weak C main(void) and its thunk beside a strong `char main(void)`,
## all bitcode, so after LTO both could sit in one object. The thunk is
## dropped, and __main_argc_argv calls the strong main (i32.const 7).
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.bc %t/charmain.bc -o %t/lto.wasm
# RUN: obj2yaml %t/lto.wasm | FileCheck %s --check-prefixes=LTO
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/charmain.bc %t/weakthunk.bc -o %t/lto2.wasm
# RUN: obj2yaml %t/lto2.wasm | FileCheck %s --check-prefixes=LTO
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.thin.bc %t/charmain.thin.bc -o %t/thin.wasm
# RUN: obj2yaml %t/thin.wasm | FileCheck %s --check-prefixes=LTO
## And beside an object's strong main(argc, argv).
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.bc %t/foreign.o -o %t/ltof.wasm
# RUN: obj2yaml %t/ltof.wasm | FileCheck %s --check-prefixes=FORWARD,NOWEAK
# LTO-NOT: Body: 41E2000B
# LTO: Body: 41070B
# LTO-NOT: Body: 41E2000B
# LTO: Name: 'main_adapter:__main_argc_argv'

## An archive member that defines only `main` is extracted when the program
## defines no main, as crt1's reference to `main` extracts it on Linux.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/libmain.a -o %t/ar.wasm
# RUN: obj2yaml %t/ar.wasm | FileCheck %s --check-prefix=FORWARD

## The clang driver's links run `wasm-ld` and pass --firebox-linux-main,
## which the dialect implies. Without either, and in -shared and -r links,
## __main_argc_argv is not synthesized.
# RUN: wasm-ld --firebox-linux-main %t/start.o %t/foreign.o -o %t/flag.wasm
# RUN: obj2yaml %t/flag.wasm | FileCheck %s --check-prefix=FORWARD
# RUN: wasm-ld --firebox-linux-main %t/start.o %t/weakthunk.bc %t/charmain.bc -o %t/flaglto.wasm
# RUN: obj2yaml %t/flaglto.wasm | FileCheck %s --check-prefix=LTO
# RUN: not wasm-ld %t/start.o %t/foreign.o -o %t/plain.wasm 2>&1 | FileCheck %s --check-prefix=PLAIN
# RUN: wasm-ld --firebox-linux-main -r %t/start.o %t/foreign.o -o %t/r.o
# RUN: obj2yaml %t/r.o | FileCheck %s --check-prefix=NOSYNTH
# PLAIN: undefined symbol: main
# NOSYNTH-NOT: main_adapter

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
#--- weakthunk.s
.weak main
main:
  .functype main (i32, i32) -> (i32)
  i32.const 98
  end_function
.weak __main_argc_argv
__main_argc_argv:
  .functype __main_argc_argv (i32, i32) -> (i32)
  i32.const 99
  end_function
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
#--- one.s
.globl main
main:
  .functype main (i32) -> (i32)
  local.get 0
  end_function
.globl __main_argc_argv
__main_argc_argv:
  .functype __main_argc_argv (i32, i32) -> (i32)
  local.get 0
  call main
  end_function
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
