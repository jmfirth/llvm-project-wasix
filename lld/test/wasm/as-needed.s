# FIREBOX PATCH (firebox#4AK): --as-needed. A shared library that follows it
# is recorded in dylink.0 NEEDED only if a live, non-weak reference from a
# regular object (or a -u) binds to one of its symbols, as in ELF lld. It is
# positional, and --no-as-needed ends it. Without it NEEDED is unchanged.

# RUN: rm -rf %t && split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/main.s -o %t/main.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/a.s -o %t/a.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/b.s -o %t/b.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/w.s -o %t/w.o
# RUN: wasm-ld -shared --experimental-pic %t/a.o -o %t/liba.so -soname liba.so
# RUN: wasm-ld -shared --experimental-pic %t/b.o -o %t/libb.so -soname libb.so
# RUN: wasm-ld -shared --experimental-pic %t/w.o -o %t/libw.so -soname libw.so

# RUN: wasm-ld -shared --experimental-pic %t/main.o %t/libb.so %t/liba.so %t/libw.so -o %t/all.so
# RUN: obj2yaml %t/all.so | FileCheck %s --check-prefix=ALL
# ALL:      Needed:
# ALL-NEXT:   - libb.so
# ALL-NEXT:   - liba.so
# ALL-NEXT:   - libw.so

## libb is unreferenced and libw only weakly: neither is needed.
# RUN: wasm-ld -shared --experimental-pic --as-needed %t/main.o %t/libb.so %t/liba.so %t/libw.so -o %t/an.so
# RUN: obj2yaml %t/an.so | FileCheck %s --check-prefix=ONLYA
# RUN: wasm-ld -shared --experimental-pic --as-needed --no-gc-sections %t/main.o %t/libb.so %t/liba.so %t/libw.so -o %t/an.so
# RUN: obj2yaml %t/an.so | FileCheck %s --check-prefix=ONLYA
# ONLYA:      Needed:
# ONLYA-NEXT:   - liba.so
# ONLYA-NOT:    - lib{{[bw]}}.so

## Positional: libraries after --no-as-needed are recorded regardless.
# RUN: wasm-ld -shared --experimental-pic --as-needed %t/main.o %t/libb.so --no-as-needed %t/liba.so %t/libw.so -o %t/pos.so
# RUN: obj2yaml %t/pos.so | FileCheck %s --check-prefix=POS
# POS:      Needed:
# POS-NEXT:   - liba.so
# POS-NEXT:   - libw.so

## A -u makes the defining library needed, as on ELF.
# RUN: wasm-ld -shared --experimental-pic --as-needed -u fb %t/main.o %t/libb.so %t/liba.so %t/libw.so -o %t/u.so
# RUN: obj2yaml %t/u.so | FileCheck %s --check-prefix=U
# U:      Needed:
# U-NEXT:   - libb.so
# U-NEXT:   - liba.so
# U-NOT:    - libw.so

## A reference from code --gc-sections discards does not; with the code kept,
## it does.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/dead.s -o %t/dead.o
# RUN: wasm-ld -shared --experimental-pic --as-needed %t/main.o %t/dead.o %t/libb.so %t/liba.so -o %t/dead.so
# RUN: obj2yaml %t/dead.so | FileCheck %s --check-prefix=ONLYA
# RUN: wasm-ld -shared --experimental-pic --as-needed --no-gc-sections %t/main.o %t/dead.o %t/libb.so %t/liba.so -o %t/kept.so
# RUN: obj2yaml %t/kept.so | FileCheck %s --check-prefix=U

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

#--- w.s
.globl fw
fw:
  .functype fw () -> (i32)
  i32.const 3
  end_function

#--- dead.s
.functype fb () -> (i32)
.globl dead
.hidden dead
dead:
  .functype dead () -> (i32)
  call fb
  end_function

#--- main.s
.functype fa () -> (i32)
.functype fw () -> (i32)
.weak fw

.globl entry
entry:
  .functype entry () -> (i32)
  call fa
  call fw
  i32.add
  end_function
