# A direct call whose declared signature differs from the definition's runs
# the definition through an adapter of the call site's signature, as every ELF
# calling convention runs such a call (firebox#8ZY). The mismatch is still
# reported. Values are passed position by position: an integer to an integer
# and a float to a float are converted (i32 to i64 zero-extends, as a 32-bit
# register write does on x86-64 and AArch64); a value of the other register
# class, or none, is zero, a value ELF leaves unspecified; an extra one is
# dropped. A signature with a non-number type has no ELF counterpart and keeps
# the trapping stub, as does a -r link.

# RUN: split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -mattr=+reference-types %t/def.s -o %t/def.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -mattr=+reference-types %t/main.s -o %t/main.o
# RUN: wasm-ld --no-entry --export=main -o %t/out.wasm %t/main.o %t/def.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/out.wasm | FileCheck %s

# WARN-DAG: warning: function signature mismatch: ret_i32
# WARN-DAG: warning: function signature mismatch: take_i64
# WARN-DAG: warning: function signature mismatch: take_f32
# WARN-DAG: warning: function signature mismatch: take_ref

# The adapters' bodies (in symbol-table order, which is not fixed):
# ret_i32 (i32) -> i32 called as () -> (): i32.const 0, call, drop
# CHECK-DAG: Body: 410010{{[0-9A-F][0-9A-F]}}1A0B
# take_i64 (i64) -> i32 called as (i32) -> i64: local.get 0, i64.extend_i32_u,
# call, i64.extend_i32_u
# CHECK-DAG: Body: 2000AD10{{[0-9A-F][0-9A-F]}}AD0B
# take_f32 (f32, f32) -> f32 called as (f64, i32) -> (): local.get 0,
# f32.demote_f64, f32.const 0, call, drop
# CHECK-DAG: Body: 2000B6430000000010{{[0-9A-F][0-9A-F]}}1A0B
# take_ref (externref) -> () called as (i32) -> (): the trap
# CHECK-DAG: Body: 000B
# CHECK-DAG: Name: 'signature_adapter:ret_i32'
# CHECK-DAG: Name: 'signature_adapter:take_i64'
# CHECK-DAG: Name: 'signature_adapter:take_f32'
# CHECK-DAG: Name: 'signature_mismatch:take_ref'

# RUN: wasm-ld -r -o %t/reloc.o %t/main.o %t/def.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/reloc.o | FileCheck %s --check-prefix=RELOC --implicit-check-not=signature_adapter
# RELOC: Name: 'signature_mismatch:ret_i32'

#--- def.s
.globl ret_i32
ret_i32:
  .functype ret_i32 (i32) -> (i32)
  local.get 0
  end_function

.globl take_i64
take_i64:
  .functype take_i64 (i64) -> (i32)
  local.get 0
  i32.wrap_i64
  end_function

.globl take_f32
take_f32:
  .functype take_f32 (f32, f32) -> (f32)
  local.get 0
  end_function

.globl take_ref
take_ref:
  .functype take_ref (externref) -> ()
  end_function

#--- main.s
.functype ret_i32 () -> ()
.functype take_i64 (i32) -> (i64)
.functype take_f32 (f64, i32) -> ()
.functype take_ref (i32) -> ()

.globl main
main:
  .functype main () -> ()
  call ret_i32
  i32.const 1
  call take_i64
  drop
  f64.const 1.5
  i32.const 2
  call take_f32
  i32.const 3
  call take_ref
  end_function
