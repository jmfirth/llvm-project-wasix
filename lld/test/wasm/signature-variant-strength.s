# FIREBOX PATCH (firebox#J38): definitions of one function name with
# different signatures resolve as definitions of one signature do, and as
# ELF symbols do: a strong definition prevails over a weak one, in either
# order, and two strong ones are a duplicate. Every caller then reaches the
# prevailing definition (through #8ZY's adapter where its declared signature
# differs). Upstream took the first definition, weak or not.

# RUN: split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/weak.s -o %t/weak.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/strong.s -o %t/strong.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/strong2.s -o %t/strong2.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/call.s -o %t/call.o

# RUN: wasm-ld -o %t/ws.wasm %t/call.o %t/weak.o %t/strong.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/ws.wasm | FileCheck %s --check-prefix=STRONG
# RUN: wasm-ld -o %t/sw.wasm %t/call.o %t/strong.o %t/weak.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/sw.wasm | FileCheck %s --check-prefix=STRONG
# WARN: warning: function signature mismatch: f

## The strong body (i32.const 22) is called, the weak one (i32.const 11) is
## not, and is collected.
# STRONG-NOT: Body: 410B0B
# STRONG: Body: 41160B
# STRONG-NOT: Body: 410B0B

# RUN: not wasm-ld -o %t/ss.wasm %t/call.o %t/strong.o %t/strong2.o 2>&1 | FileCheck %s --check-prefix=DUP
# DUP: error: duplicate symbol: f
# DUP-NEXT: >>> defined in {{.*}}strong.o
# DUP-NEXT: >>> defined in {{.*}}strong2.o

## --allow-multiple-definition keeps the first strong definition.
# RUN: wasm-ld --allow-multiple-definition -o %t/ss.wasm %t/call.o %t/strong.o %t/strong2.o 2>&1 | FileCheck %s --check-prefix=WARN

#--- weak.s
.weak f
f:
  .functype f (i32) -> (i32)
  i32.const 11
  end_function
#--- strong.s
.globl f
f:
  .functype f () -> (i32)
  i32.const 22
  end_function
#--- strong2.s
.globl f
f:
  .functype f (i64) -> (i32)
  i32.const 33
  end_function
#--- call.s
.functype f () -> (i32)
.globl _start
_start:
  .functype _start () -> ()
  call f
  drop
  end_function
