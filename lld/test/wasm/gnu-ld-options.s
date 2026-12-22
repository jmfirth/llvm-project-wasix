# FIREBOX PATCH (firebox#4AK, #GAZ): GNU ld options Linux build systems pass
# that ask for a property every wasm module already has, or for the layout of
# an ELF file. They are accepted silently, where GNU ld accepts them, and
# change no byte of the output; the ones that ask for something wasm-ld cannot
# do (an address, a symbol definition, --no-allow-shlib-undefined) are refused.

# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -o %t.o %s
# RUN: rm -f %t.empty.a && llvm-ar rc %t.empty.a
## (Both links write %t.so: the output name is in the name section.)
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so && mv %t.so %t.base.so
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so --enable-new-dtags \
# RUN:   --allow-shlib-undefined -z nodelete -znodelete -z now -z noexecstack 2>&1 | count 0
# RUN: cmp %t.base.so %t.so

# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so --hash-style=gnu \
# RUN:   -hash-style=both --hash-style sysv -rpath-link /x --rpath-link=/x \
# RUN:   --start-group %t.empty.a --end-group '-(' '-)' --warn-common \
# RUN:   --icf=all --eh-frame-hdr --push-state --as-needed --pop-state \
# RUN:   -z relro -z max-page-size=4096 -z separate-code 2>&1 | count 0
# RUN: cmp %t.base.so %t.so

## DT_RPATH's search order is not what the loader gives a runtime path: the
## path is kept and the link says so.
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so --disable-new-dtags 2>&1 \
# RUN:   | FileCheck %s --check-prefix=RPATH
# RUN: cmp %t.base.so %t.so
# RPATH: warning: --disable-new-dtags: runtime paths are recorded as DT_RUNPATH

## Options that would change what the program does stay refused.
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so --defsym=a=foo 2>&1 \
# RUN:   | FileCheck %s --check-prefix=DEFSYM
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so -Ttext=0x1000 2>&1 \
# RUN:   | FileCheck %s --check-prefix=TTEXT
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so --dynamic-list=/dev/null 2>&1 \
# RUN:   | FileCheck %s --check-prefix=DLIST
# DEFSYM: error: unknown argument: --defsym=a=foo
# TTEXT: error: unknown argument: -Ttext=0x1000
# DLIST: error: --dynamic-list is not supported with -shared

## wasm-ld has no check of a shared library's undefined symbols to enable.
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so --no-allow-shlib-undefined 2>&1 \
# RUN:   | FileCheck %s --check-prefix=SHLIB
# SHLIB: error: --no-allow-shlib-undefined is not supported

## -z keywords wasm cannot honor still warn.
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so -z lazy -z execstack 2>&1 \
# RUN:   | FileCheck %s --check-prefix=ZWARN
# ZWARN: warning: unknown -z value: lazy
# ZWARN: warning: unknown -z value: execstack

.globl foo
foo:
  .functype foo () -> (i32)
  i32.const 0
  end_function

## GNU ld's -f NAME / --auxiliary (firebox#H3V): no filters in wasm, so the
## entry is dropped with a warning and the output is otherwise unchanged; the
## joined -fNAME bfd accepts is accepted too. Longer options still win.
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so -fstack-protector-strong \
# RUN:   -f libfiltee.so --auxiliary=libb.so 2>&1 | FileCheck %s --check-prefix=AUX
# RUN: cmp %t.base.so %t.so
# AUX: warning: --auxiliary stack-protector-strong ignored: a wasm module has no auxiliary filters
# AUX: warning: --auxiliary libfiltee.so ignored
# AUX: warning: --auxiliary libb.so ignored
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so -fatal-warnings 2>&1 | count 0
