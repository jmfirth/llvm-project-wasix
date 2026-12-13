# FIREBOX PATCH (firebox#RWZ): a shared library's host-only exports
# (wasm::isFireboxHostOnlyExport: Binaryen Asyncify's controls, the firebox
# fork's no-unwind count, the initializers wasm-ld synthesizes) are no
# symbol in a Firebox Linux link. The Firebox host calls each module's own
# export of them; no ELF libc.so has such symbols, so a program's reference
# to one is undefined, as it is on Linux. Before, an undefined
# asyncify_get_state bound to the library's and the loader drove the
# library's Asyncify state from the program. A library that is itself a
# Firebox Linux module (here, by the provider's soname) presents them as
# local symbols (WasmObjectFile), which are no dynamic symbol in any link.
# Other links keep upstream's resolution.
#
# RUN: rm -rf %t && split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/lib.s -o %t/lib.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/use.s -o %t/use.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/plain.s -o %t/plain.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/own.s -o %t/own.o
# RUN: wasm-ld --experimental-pic -shared %t/lib.o -o %t/libasync.so
# RUN: wasm-ld --experimental-pic -shared -soname libc.musl-wasm32.so.1 %t/lib.o -o %t/libc.musl-wasm32.so.1

## A Firebox Linux link: each host-only name is undefined, an ordinary symbol
## of the same library binds.
# RUN: not wasm-ld --firebox-linux --experimental-pic -shared %t/use.o %t/libasync.so -o %t/out.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=UNDEF --implicit-check-not=error:
# UNDEF-DAG: error: {{.*}}use.o: undefined symbol: asyncify_get_state
# UNDEF-DAG: error: {{.*}}use.o: undefined symbol: asyncify_start_unwind
# UNDEF-DAG: error: {{.*}}use.o: undefined symbol: __fbx_asyncify_nounwind
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/plain.o %t/libasync.so -o %t/plain.so
# RUN: obj2yaml %t/plain.so | FileCheck %s --check-prefix=PLAIN
# PLAIN:      Field:           plain_fn

## Asyncify's own import (module "asyncify") keeps its module: the library's
## export of the same name no longer takes it over as an env import.
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/own.o %t/libasync.so -o %t/own.so
# RUN: obj2yaml %t/own.so | FileCheck %s --check-prefix=OWN
# OWN:      - Module:          asyncify
# OWN-NEXT:   Field:           start_unwind
# RUN: wasm-ld --experimental-pic -shared %t/own.o %t/libasync.so -o %t/own-upstream.so
# RUN: obj2yaml %t/own-upstream.so | FileCheck %s --check-prefix=OWNUP
# OWNUP-NOT:  Module:          asyncify
# OWNUP:      Field:           asyncify_start_unwind

## Another link resolves them against the library as upstream does.
# RUN: wasm-ld --experimental-pic -shared %t/use.o %t/libasync.so -o %t/upstream.so
# RUN: obj2yaml %t/upstream.so | FileCheck %s --check-prefix=UPSTREAM
# UPSTREAM:      Field:           asyncify_start_unwind
# UPSTREAM:      Field:           __fbx_asyncify_nounwind
# UPSTREAM:      Field:           asyncify_get_state

## A Firebox Linux library's host-only exports are local symbols, so no link
## binds them, the flag or not.
# RUN: not wasm-ld --experimental-pic -shared %t/use.o %t/libc.musl-wasm32.so.1 -o %t/out2.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=UNDEF --implicit-check-not=error:

## firebox#RWZ r2: a module's own host-only definition cannot be preempted, so
## the address of a -shared module's __wasm_call_ctors (made default-visible as
## the entry, and exported) binds locally, from code and from data, with no
## GOT.func import the loader would find no symbol for. Another link imports
## it from GOT.func as upstream does.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/ctors.s -o %t/ctors.o
# RUN: wasm-ld --firebox-linux --experimental-pic -shared %t/ctors.o -o %t/ctors.so
# RUN: obj2yaml %t/ctors.so | FileCheck %s --check-prefix=CTORS
# CTORS-NOT:  GOT.func
# CTORS:      - Name:            __wasm_call_ctors
# CTORS-NEXT:   Kind:            FUNCTION
# RUN: wasm-ld --experimental-pic -shared %t/ctors.o -o %t/ctors-upstream.so
# RUN: obj2yaml %t/ctors-upstream.so | FileCheck %s --check-prefix=CTORSUP
# CTORSUP:      - Module:          GOT.func
# CTORSUP-NEXT:   Field:           __wasm_call_ctors

#--- lib.s
.globl asyncify_get_state
asyncify_get_state:
  .functype asyncify_get_state () -> (i32)
  i32.const 1
  end_function

.globl asyncify_start_unwind
asyncify_start_unwind:
  .functype asyncify_start_unwind (i32) -> ()
  end_function

.globl __fbx_asyncify_nounwind
__fbx_asyncify_nounwind:
  .functype __fbx_asyncify_nounwind () -> (i32)
  i32.const 0
  end_function

.globl plain_fn
plain_fn:
  .functype plain_fn () -> (i32)
  i32.const 2
  end_function

#--- use.s
.functype asyncify_get_state () -> (i32)
.functype asyncify_start_unwind (i32) -> ()
.functype __fbx_asyncify_nounwind () -> (i32)
.functype plain_fn () -> (i32)

.globl use
use:
  .functype use () -> (i32)
  i32.const 0
  call asyncify_start_unwind
  call __fbx_asyncify_nounwind
  drop
  call plain_fn
  drop
  call asyncify_get_state
  end_function

#--- plain.s
.functype plain_fn () -> (i32)

.globl use
use:
  .functype use () -> (i32)
  call plain_fn
  end_function

#--- ctors.s
.functype __wasm_call_ctors () -> ()

.globl get_ctors
get_ctors:
  .functype get_ctors () -> (i32)
  global.get __wasm_call_ctors@GOT
  end_function

.section .data.ctors_ptr,"",@
.globl ctors_ptr
ctors_ptr:
  .int32 __wasm_call_ctors
  .size ctors_ptr, 4

#--- own.s
.functype asyncify_start_unwind (i32) -> ()
.import_module asyncify_start_unwind, asyncify
.import_name asyncify_start_unwind, start_unwind

.globl use
use:
  .functype use () -> ()
  i32.const 0
  call asyncify_start_unwind
  end_function
