# In a Firebox Linux link the output's type is the last of -pie, -no-pie and
# -shared, as GNU ld takes it. The family's driver passes -pie for every
# program, so a -shared that reaches only the linker (`cc -Xlinker -shared`)
# comes after it and makes a shared library, as `gcc -Xlinker -shared` does on
# Linux. Other wasm links still refuse the pair, as ELF lld does.

# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %s -o %t.o
## A shared library exports what it defines; a PIE (without --export-dynamic)
## does not.
# RUN: wasm-ld --firebox-linux --experimental-pic -pie -shared %t.o -o %t.so
# RUN: obj2yaml %t.so | FileCheck %s --check-prefix=SHARED
# SHARED: Name: dylink.0
# SHARED: Exports:
# SHARED: Name: pnt_lib
# RUN: wasm-ld --firebox-linux --experimental-pic --no-entry -shared -pie %t.o -o %t.pie
# RUN: obj2yaml %t.pie | FileCheck %s --check-prefix=PIE
# PIE: Name: dylink.0
# PIE-NOT: Name: pnt_lib
# RUN: wasm-ld --firebox-linux --experimental-pic -pie -no-pie -shared %t.o -o %t2.so
# RUN: obj2yaml %t2.so | FileCheck %s --check-prefix=SHARED
# RUN: not wasm-ld --experimental-pic -pie -shared %t.o -o %t3.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=REFUSED
# REFUSED: -shared and -pie may not be used together

.globl pnt_lib
pnt_lib:
  .functype pnt_lib () -> (i32)
  i32.const 1
  end_function
