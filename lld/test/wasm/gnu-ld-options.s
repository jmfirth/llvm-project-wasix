# FIREBOX PATCH (firebox#4AK): GNU ld options Linux build systems pass on
# shared links that ask for a property every wasm module already has. They
# are accepted silently, where GNU ld accepts them, and change no byte of the
# output; the ones that ask for something wasm-ld cannot do (--hash-style,
# --disable-new-dtags, --no-allow-shlib-undefined) are refused.

# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -o %t.o %s
## (Both links write %t.so: the output name is in the name section.)
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so && mv %t.so %t.base.so
# RUN: wasm-ld -shared --experimental-pic %t.o -o %t.so --enable-new-dtags \
# RUN:   --allow-shlib-undefined -z nodelete -znodelete -z now -z noexecstack 2>&1 | count 0
# RUN: cmp %t.base.so %t.so

## --hash-style asks for an ELF hash table a wasm module cannot carry, and GNU
## ld offers it for ELF output only: refused under every spelling and value.
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so --hash-style=gnu 2>&1 \
# RUN:   | FileCheck %s --check-prefix=HASH
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so -hash-style=both 2>&1 \
# RUN:   | FileCheck %s --check-prefix=HASHB
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so --hash-style sysv 2>&1 \
# RUN:   | FileCheck %s --check-prefix=HASHS
# HASH: error: --hash-style=gnu is not supported: a wasm module has no ELF symbol hash table
# HASHB: error: --hash-style=both is not supported
# HASHS: error: --hash-style=sysv is not supported

## DT_RPATH's search order is not what the loader gives a runtime path.
# RUN: not wasm-ld -shared --experimental-pic %t.o -o %t.so --disable-new-dtags 2>&1 \
# RUN:   | FileCheck %s --check-prefix=RPATH
# RPATH: error: unknown argument: --disable-new-dtags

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
