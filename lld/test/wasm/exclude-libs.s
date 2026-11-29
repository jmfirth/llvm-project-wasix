# FIREBOX PATCH (firebox#4AK): --exclude-libs, as in ELF lld: the symbols the
# members of the named archives define are not exported (hidden), unless a
# version script assigns them to a version node. "ALL" names every archive;
# names are separated by commas or colons.

# RUN: rm -rf %t && split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/main.s -o %t/main.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/a.s -o %t/a.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/b.s -o %t/b.o
# RUN: llvm-ar rcs %t/liba.a %t/a.o
# RUN: llvm-ar rcs %t/libb.a %t/b.o

# RUN: wasm-ld -shared --experimental-pic %t/main.o %t/liba.a %t/libb.a -o %t/all.so
# RUN: obj2yaml %t/all.so | FileCheck %s --check-prefixes=TOP,FA,FB
# RUN: wasm-ld -shared --experimental-pic %t/main.o %t/liba.a %t/libb.a -o %t/xa.so --exclude-libs=liba.a
# RUN: obj2yaml %t/xa.so | FileCheck %s --check-prefixes=TOP,NOFA,FB
# RUN: wasm-ld -shared --experimental-pic %t/main.o %t/liba.a %t/libb.a -o %t/xab.so --exclude-libs liba.a:libb.a
# RUN: obj2yaml %t/xab.so | FileCheck %s --check-prefixes=TOP,NOFA,NOFB
# RUN: wasm-ld -shared --experimental-pic %t/main.o %t/liba.a %t/libb.a -o %t/xall.so --exclude-libs=ALL
# RUN: obj2yaml %t/xall.so | FileCheck %s --check-prefixes=TOP,NOFA,NOFB
# RUN: wasm-ld -shared --experimental-pic %t/main.o %t/liba.a %t/libb.a -o %t/xv.so --exclude-libs=ALL \
# RUN:   --version-script=%t/v.map
# RUN: obj2yaml %t/xv.so | FileCheck %s --check-prefixes=TOP,FA,NOFB
# RUN: not wasm-ld -r %t/main.o %t/liba.a -o %t/x.o --exclude-libs=ALL 2>&1 | FileCheck %s --check-prefix=RELOC
# RELOC: error: -r and --exclude-libs may not be used together

# TOP:  Exports:
# FA-DAG:   Name: fa
# FB-DAG:   Name: fb
# TOP-DAG:  Name: top
# NOFA-NOT: Name: fa
# NOFB-NOT: Name: fb
# TOP:  - Type:

#--- a.s
.globl fa
fa:
  .functype fa () -> (i32)
  i32.const 1
  end_function

#--- b.s
.globl fb
fb:
  .functype fb () -> (i32)
  i32.const 2
  end_function

#--- main.s
.functype fa () -> (i32)
.functype fb () -> (i32)
.globl top
top:
  .functype top () -> (i32)
  call fa
  call fb
  i32.add
  end_function

#--- v.map
V1 { global: fa; };
