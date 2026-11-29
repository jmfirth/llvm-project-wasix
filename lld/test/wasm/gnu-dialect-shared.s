# FIREBOX PATCH (firebox#H3V): invoked as the family's GNU-compatible linker,
# a bare `ld -shared` (no compiler driver) links what `cc -shared` links: the
# loader resolves undefined symbols (-z defs refuses them), the module imports
# the process's shared memory, dynamic linking warns of nothing, and the
# loader's TLS and relocation entry points are exported.

# RUN: rm -rf %t && mkdir -p %t
# RUN: ln -sf wasm-ld %t/wasm32-unknown-linux-muslfirebox-ld
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %s -o %t/a.o
# RUN: %t/wasm32-unknown-linux-muslfirebox-ld -shared %t/a.o -o %t/a.so 2>&1 | count 0
# RUN: obj2yaml %t/a.so | FileCheck %s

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

## Plain wasm-ld is unchanged: -shared still reports the undefined symbol.
# RUN: not wasm-ld -shared --experimental-pic %t/a.o -o %t/c.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=DEFS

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
