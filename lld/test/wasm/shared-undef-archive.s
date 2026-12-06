# An undefined symbol of an input shared library is satisfied as ELF lld
# satisfies one (an undefined .dynsym entry is an Undefined symbol there, with
# exportDynamic), firebox#7JX:
#  - a non-weak reference extracts the archive member that defines it,
#    whichever of the library and the archive comes first;
#  - a weak reference extracts nothing;
#  - a definition in the link that the library references, weakly or not, is
#    exported for it to bind to, unless it is hidden.

# RUN: split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-emscripten %t/a.s -o %t/a.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-emscripten %t/aw.s -o %t/aw.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-emscripten %t/b.s -o %t/b.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-emscripten %t/main.s -o %t/main.o
# RUN: rm -f %t/liba.a
# RUN: llvm-ar rcs %t/liba.a %t/a.o %t/aw.o
# RUN: wasm-ld --experimental-pic -shared --unresolved-symbols=import-dynamic %t/b.o -o %t/libb.so
# RUN: llvm-nm -D %t/libb.so | FileCheck %s --check-prefix=LIB

# LIB:      U a2
# LIB-NEXT: U a_data
# LIB-NEXT: w a_weak
# LIB:      T b2
# LIB:      U main_hidden
# LIB-NEXT: w main_weak
# LIB-NEXT: U main_xref

# RUN: wasm-ld --experimental-pic -pie --no-export-dynamic %t/main.o %t/libb.so %t/liba.a -o %t/m1.wasm
# RUN: llvm-nm %t/m1.wasm | FileCheck %s
# RUN: wasm-ld --experimental-pic -pie --no-export-dynamic %t/liba.a %t/main.o %t/libb.so -o %t/m2.wasm
# RUN: llvm-nm %t/m2.wasm | FileCheck %s
# RUN: wasm-ld --experimental-pic -pie --no-export-dynamic %t/main.o %t/libb.so %t/liba.a -o %t/m3.wasm --why-extract=- | FileCheck %s --check-prefix=WHY

# CHECK-NOT:  a_weak
# CHECK-NOT:  main_hidden
# CHECK:      T a2
# CHECK-NEXT: D a_data
# CHECK-NOT:  a_weak
# CHECK-NOT:  main_hidden
# CHECK:      U b2
# CHECK-NOT:  a_weak
# CHECK-NOT:  main_hidden
# CHECK:      T main_weak
# CHECK-NEXT: T main_xref
# CHECK-NOT:  a_weak
# CHECK-NOT:  main_hidden

# WHY:      reference	extracted	symbol
# WHY-NEXT: {{.*}}libb.so	{{.*}}liba.a(a.o)	a2
# WHY-NOT:  aw.o

#--- a.s
.globl a2
a2:
  .functype a2 (i32) -> (i32)
  local.get 0
  i32.const 1
  i32.add
  end_function

.section .data.a_data,"",@
.globl a_data
.p2align 2
a_data:
  .int32 7
  .size a_data, 4

#--- aw.s
.globl a_weak
a_weak:
  .functype a_weak () -> ()
  end_function

#--- b.s
.functype a2 (i32) -> (i32)
.functype a_weak () -> ()
.functype main_xref () -> ()
.functype main_hidden () -> ()
.functype main_weak () -> ()
.weak a_weak
.weak main_weak

.globl b2
b2:
  .functype b2 (i32) -> (i32)
  local.get 0
  call a2
  global.get a_data@GOT
  i32.load 0
  i32.add
  call a_weak
  call main_xref
  call main_hidden
  call main_weak
  end_function

#--- main.s
.functype b2 (i32) -> (i32)

.globl _start
_start:
  .functype _start () -> ()
  i32.const 1
  call b2
  drop
  end_function

.globl main_xref
main_xref:
  .functype main_xref () -> ()
  end_function

.globl main_weak
main_weak:
  .functype main_weak () -> ()
  end_function

.hidden main_hidden
.globl main_hidden
main_hidden:
  .functype main_hidden () -> ()
  end_function
