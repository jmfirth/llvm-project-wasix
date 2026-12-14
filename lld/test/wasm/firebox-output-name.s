# The Firebox Linux driver links a module the fork transform rewrites to a
# temporary file and names the real output with --firebox-output-name. The
# name section's module name is that output's file name, as a direct link
# to it writes; -soname still wins.

# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %s -o %t.o
# RUN: rm -rf %t.dir && mkdir -p %t.dir
# RUN: wasm-ld --no-entry --export=pnt_f %t.o -o %t.dir/ctl.wasm
# RUN: llvm-objdump -s -j name %t.dir/ctl.wasm | FileCheck %s --check-prefix=DIRECT
# DIRECT: {{^}} {{[0-9a-f]+}} {{.*}}ctl.wasm
# RUN: wasm-ld --no-entry --export=pnt_f %t.o -o %t.dir/link-x.wasm \
# RUN:   --firebox-output-name=%t.dir/sub/fbxout
# RUN: llvm-objdump -s -j name %t.dir/link-x.wasm | FileCheck %s --check-prefix=NAMED
# NAMED: {{^}} {{[0-9a-f]+}} {{.*}}fbxout
# NAMED-NOT: link-x
# RUN: wasm-ld --no-entry --export=pnt_f %t.o -o %t.dir/link-y.wasm \
# RUN:   --firebox-output-name=-
# RUN: llvm-objdump -s -j name %t.dir/link-y.wasm | FileCheck %s --check-prefix=STDOUT
# STDOUT: {{^}} {{[0-9a-f]+}} 0002012d
# RUN: wasm-ld --no-entry --export=pnt_f --experimental-pic -shared -soname libq.so \
# RUN:   %t.o -o %t.dir/link-z.wasm --firebox-output-name=fbxout
# RUN: llvm-objdump -s -j name %t.dir/link-z.wasm | FileCheck %s --check-prefix=SONAME
# SONAME: {{^}} {{[0-9a-f]+}} {{.*}}libq.so
# SONAME-NOT: fbxout

.globl pnt_f
pnt_f:
  .functype pnt_f () -> (i32)
  i32.const 1
  end_function
