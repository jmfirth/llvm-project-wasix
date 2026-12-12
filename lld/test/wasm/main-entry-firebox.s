# FIREBOX PATCH (firebox#J38): the Linux family's program entry. The start
# file references __main_argc_argv (int, char **), which clang defines for
# every C main it compiles; a program has one main, as on Linux, and it may
# define only `main` (Rust's #![no_main], assembly, a main clang gives no
# thunk). The strongest definition of the two names is the program's main,
# the other name is made an adapter to it, and two strong ones in different
# files are a duplicate main, as on Linux. Outside the family's dialect
# nothing changes.
#
# UNSUPPORTED: system-windows

# RUN: rm -rf %t && split-file %s %t
# RUN: mkdir -p %t/bin
# RUN: ln -sf wasm-ld %t/bin/wasm32-unknown-linux-muslfirebox-ld
# RUN: cp %t/transform.sh %t/bin/fbx-transform && chmod +x %t/bin/fbx-transform
# RUN: for f in start foreign weakthunk one argv charmain caller archmain; do \
# RUN:   llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/$f.s -o %t/$f.o || exit 1; done
# RUN: rm -f %t/libmain.a && llvm-ar rc %t/libmain.a %t/archmain.o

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
## The weak thunk's body (i32.const 99) is not reached, so it is collected.
# NOWEAK-NOT: Body: 41E3000B

## `char main(void)` (no parameters) beside the weak thunk: the arguments are
## dropped.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/weakthunk.o %t/charmain.o -o %t/wc.wasm 2>&1 | FileCheck %s --check-prefix=MISMATCH
# RUN: obj2yaml %t/wc.wasm | FileCheck %s --check-prefixes=DROP,NOWEAK
# MISMATCH: warning: function signature mismatch: main
# DROP: Body: 10{{[0-9A-F][0-9A-F]}}0B
# DROP: Name: 'main_adapter:__main_argc_argv'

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

## An archive member that defines only `main` is extracted when the program
## defines no main, as crt1's reference to `main` extracts it on Linux.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie %t/start.o %t/libmain.a -o %t/ar.wasm
# RUN: obj2yaml %t/ar.wasm | FileCheck %s --check-prefix=FORWARD

## Outside the dialect, __main_argc_argv is not synthesized.
# RUN: not wasm-ld %t/start.o %t/foreign.o -o %t/plain.wasm 2>&1 | FileCheck %s --check-prefix=PLAIN
# PLAIN: undefined symbol: main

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
