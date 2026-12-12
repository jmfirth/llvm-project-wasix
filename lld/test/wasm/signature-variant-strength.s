# FIREBOX PATCH (firebox#J38): definitions of one function name with
# different signatures resolve as definitions of one signature do, and as
# ELF symbols do: a strong definition prevails over a weak one, in either
# order, two weak ones resolve to the first linked, and two strong ones are a
# duplicate. Every caller then reaches the prevailing definition (through
# #8ZY's adapter where its declared signature differs). Upstream took the first
# definition in variant order, weak or not, and let a strong definition
# silently replace a strong one of its own signature when a weak one of
# another signature was linked between them.

# RUN: split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/weak.s -o %t/weak.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/strong.s -o %t/strong.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/strong2.s -o %t/strong2.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/call.s -o %t/call.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/weak2.s -o %t/weak2.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/strong3.s -o %t/strong3.o

# RUN: wasm-ld -o %t/ws.wasm %t/call.o %t/weak.o %t/strong.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/ws.wasm | FileCheck %s --check-prefix=STRONG
# RUN: wasm-ld -o %t/sw.wasm %t/call.o %t/strong.o %t/weak.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/sw.wasm | FileCheck %s --check-prefix=STRONG
## The weak definition linked first, ahead of the caller, so its variant is
## the first one (upstream picked it).
# RUN: wasm-ld -o %t/wsc.wasm %t/weak.o %t/strong.o %t/call.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/wsc.wasm | FileCheck %s --check-prefix=STRONG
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

## Two strong definitions of one signature with a weak one of another between
## them are a duplicate too.
# RUN: not wasm-ld -o %t/sws.wasm %t/call.o %t/strong.o %t/weak.o %t/strong3.o 2>&1 | FileCheck %s --check-prefix=DUP3
# DUP3: error: duplicate symbol: f
# DUP3-NEXT: >>> defined in {{.*}}strong.o
# DUP3-NEXT: >>> defined in {{.*}}strong3.o

## Two weak definitions: the first linked prevails, in either order.
# RUN: wasm-ld -o %t/w12.wasm %t/call.o %t/weak.o %t/weak2.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/w12.wasm | FileCheck %s --check-prefix=WEAK1
# RUN: wasm-ld -o %t/w21.wasm %t/call.o %t/weak2.o %t/weak.o 2>&1 | FileCheck %s --check-prefix=WARN
# RUN: obj2yaml %t/w21.wasm | FileCheck %s --check-prefix=WEAK2
# WEAK1-NOT: Body: 412C0B
# WEAK1: Body: 410B0B
# WEAK1-NOT: Body: 412C0B
# WEAK2-NOT: Body: 410B0B
# WEAK2: Body: 412C0B
# WEAK2-NOT: Body: 410B0B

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
#--- weak2.s
.weak f
f:
  .functype f (i64) -> (i32)
  i32.const 44
  end_function
#--- strong3.s
.globl f
f:
  .functype f () -> (i32)
  i32.const 55
  end_function
