# FIREBOX PATCH (firebox#H3V): invoked as the family's GNU-compatible linker,
# a bare `ld -shared` (no compiler driver) links what `cc -shared` links: the
# loader resolves undefined symbols (-z defs refuses them), the module imports
# the process's shared memory, dynamic linking warns of nothing, and the
# loader's TLS and relocation entry points are exported. It records NEEDED on
# the family's libc provider, which is what makes it a linux-family module to
# the loader (the driver links the provider itself; a bare `ld` is given none).

# RUN: rm -rf %t && mkdir -p %t
# RUN: ln -sf wasm-ld %t/wasm32-unknown-linux-muslfirebox-ld
## A no-op stand-in for the fork transform every GNU-dialect link runs
## (gnu-dialect-link.s tests the transform itself).
# RUN: printf '#!/bin/sh\nexit 0\n' > %t/fbx-transform && chmod +x %t/fbx-transform
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %s -o %t/a.o
# RUN: %t/wasm32-unknown-linux-muslfirebox-ld -shared %t/a.o -o %t/a.so 2>&1 | count 0
# RUN: obj2yaml %t/a.so | FileCheck %s

# CHECK:      Name:            dylink.0
# CHECK:      Needed:
# CHECK-NEXT:   - libc.musl-wasm32.so.1
# CHECK:        Field:           memory
# CHECK-NEXT:   Kind:            MEMORY
# CHECK-NEXT:   Memory:
# CHECK-NEXT:     Flags:           [ HAS_MAX, IS_SHARED ]
# CHECK:        Field:           host_api
# CHECK-NEXT:   Kind:            FUNCTION
# CHECK:      - Type:            EXPORT
# CHECK:          - Name:            __tls_base
# CHECK:          - Name:            __tls_size
# CHECK:          - Name:            __wasm_init_tls
# CHECK:          - Name:            xs_entry

## The user's -z defs still wins.
# RUN: not %t/wasm32-unknown-linux-muslfirebox-ld -shared %t/a.o -o %t/b.so -z defs 2>&1 \
# RUN:   | FileCheck %s --check-prefix=DEFS
# DEFS: error: {{.*}}a.o: undefined symbol: host_api

## An object that cannot share the process's memory is refused, loudly.
# RUN: echo '.globl f; f: .functype f () -> (); end_function' \
# RUN:   | llvm-mc -filetype=obj -triple=wasm32-unknown-unknown - -o %t/noatomics.o
# RUN: not %t/wasm32-unknown-linux-muslfirebox-ld -shared %t/noatomics.o -o %t/d.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=NOATOMICS
# NOATOMICS: error: 'atomics' feature must be used in order to use shared memory

## Plain wasm-ld is unchanged: -shared still reports the undefined symbol,
## and records no NEEDED it was not given.
# RUN: not wasm-ld -shared --experimental-pic %t/a.o -o %t/c.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=DEFS
# RUN: wasm-ld -shared --experimental-pic --shared-memory --unresolved-symbols=import-dynamic %t/a.o -o %t/e.so
# RUN: obj2yaml %t/e.so | FileCheck %s --check-prefix=PLAIN
# PLAIN:     Name:            dylink.0
# PLAIN:     Needed: []
# PLAIN:   - Type:            TYPE

.functype host_api (i32) -> (i32)

.globl xs_entry
xs_entry:
  .functype xs_entry (i32) -> (i32)
  local.get 0
  call host_api
  end_function

.section .data.d,"",@
d:
  .int32 xs_entry
  .size d, 4

.section .custom_section.target_features,"",@
.int8 2
.int8 43
.int8 7
.ascii "atomics"
.int8 43
.int8 11
.ascii "bulk-memory"

## As the family's system linker, -l searches GNU ld's default directories (the
## family's multiarch dirs of the linked width, under --sysroot) after every -L.
# RUN: mkdir -p %t/root/usr/lib/wasm32-linux-muslfirebox %t/root/usr/lib/wasm64-linux-muslfirebox %t/root/usr/lib %t/L
# RUN: echo '.globl lm_fn; lm_fn: .functype lm_fn () -> (); end_function' \
# RUN:   | llvm-mc -filetype=obj -triple=wasm32-unknown-unknown - -o %t/lm.o
# RUN: llvm-ar rcs %t/root/usr/lib/wasm32-linux-muslfirebox/libm.a %t/lm.o
# RUN: %t/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root -shared %t/a.o -lm -o %t/f.so --verbose 2>&1 \
# RUN:   | FileCheck %s --check-prefix=DEFDIR
# DEFDIR: Loading: {{.*}}root/usr/lib/wasm32-linux-muslfirebox/libm.a
## A -L directory wins over the defaults.
# RUN: cp %t/root/usr/lib/wasm32-linux-muslfirebox/libm.a %t/L/libm.a
# RUN: %t/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root -shared %t/a.o -L%t/L -lm -o %t/f.so --verbose 2>&1 \
# RUN:   | FileCheck %s --check-prefix=LFIRST
# LFIRST: Loading: {{.*}}L/libm.a
## Only the family's multiarch dirs: a library only in <root>/usr/lib (the
## legacy family's) is not found, nor is one of the other width.
# RUN: mv %t/root/usr/lib/wasm32-linux-muslfirebox/libm.a %t/root/usr/lib/libm.a
# RUN: not %t/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root -shared %t/a.o -lm -o %t/f.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=NOLM
# RUN: cp %t/root/usr/lib/libm.a %t/root/usr/lib/wasm64-linux-muslfirebox/libm.a
# RUN: not %t/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root -shared %t/a.o -lm -o %t/f.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=NOLM
# NOLM: unable to find library -lm
## Plain wasm-ld has no default directories.
# RUN: mv %t/root/usr/lib/libm.a %t/root/usr/lib/wasm32-linux-muslfirebox/libm.a
# RUN: not wasm-ld --sysroot=%t/root -shared --experimental-pic --shared-memory --unresolved-symbols=import-dynamic %t/a.o -lm -o %t/f.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=NOLM

## wasm64: the provider NEEDED and the default directories follow the width.
# RUN: printf '.globl f64\nf64:\n.functype f64 () -> ()\nend_function\n.section .custom_section.target_features,"",@\n.int8 2\n.int8 43\n.int8 7\n.ascii "atomics"\n.int8 43\n.int8 11\n.ascii "bulk-memory"\n' \
# RUN:   | llvm-mc -filetype=obj -triple=wasm64-unknown-unknown - -o %t/a64.o
# RUN: echo '.globl lm_fn; lm_fn: .functype lm_fn () -> (); end_function' \
# RUN:   | llvm-mc -filetype=obj -triple=wasm64-unknown-unknown - -o %t/lm64.o
# RUN: rm -f %t/root/usr/lib/wasm64-linux-muslfirebox/libm.a
# RUN: llvm-ar rcs %t/root/usr/lib/wasm64-linux-muslfirebox/libm.a %t/lm64.o
# RUN: %t/wasm32-unknown-linux-muslfirebox-ld -mwasm64 --sysroot=%t/root -shared %t/a64.o -lm -o %t/g.so --verbose 2>&1 \
# RUN:   | FileCheck %s --check-prefix=DEF64
# DEF64: Loading: {{.*}}root/usr/lib/wasm64-linux-muslfirebox/libm.a
# RUN: obj2yaml %t/g.so | FileCheck %s --check-prefix=NEED64
# NEED64:      Needed:
# NEED64-NEXT:   - libc.musl-wasm64.so.1
