# FIREBOX PATCH (firebox#E2H, #4AK): GNU ld's spellings of the unresolved-symbol
# policy. --no-undefined and -z defs mean report-all, -z undefs means leaving
# undefined symbols to the loader (import-dynamic), and, as in ELF lld, they
# and --unresolved-symbols are one setting: the last on the command line wins.
# That is what lets a Linux build's `-Wl,-z,defs` override the Firebox Linux
# driver's -shared default of import-dynamic, which precedes user arguments.

# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -o %t.o %s

# RUN: wasm-ld -shared --experimental-pic --unresolved-symbols=import-dynamic %t.o -o %t.so
# RUN: obj2yaml %t.so | FileCheck %s --check-prefix=IMPORTED

# RUN: not wasm-ld -shared --experimental-pic --unresolved-symbols=import-dynamic -z defs %t.o -o %t.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=ERR
# RUN: not wasm-ld -shared --experimental-pic --unresolved-symbols=import-dynamic --no-undefined %t.o -o %t.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=ERR
# RUN: not wasm-ld -shared --experimental-pic --unresolved-symbols=import-dynamic -zdefs %t.o -o %t.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=ERR
# RUN: not wasm-ld -shared --experimental-pic -z undefs --unresolved-symbols=report-all %t.o -o %t.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=ERR
# ERR: error: {{.*}}.o: undefined symbol: host_api
# ERR: error: {{.*}}.o: undefined symbol: host_data

## The last one wins in the other direction too, and -z defs draws no warning.
# RUN: wasm-ld -shared --experimental-pic -z defs --unresolved-symbols=import-dynamic %t.o -o %t.so 2>&1 \
# RUN:   | count 0
# RUN: wasm-ld -shared --experimental-pic --no-undefined -z undefs %t.o -o %t.so 2>&1 | count 0
# RUN: obj2yaml %t.so | FileCheck %s --check-prefix=IMPORTED

## --warn-unresolved-symbols still turns report-all into a warning.
# RUN: wasm-ld -shared --experimental-pic --unresolved-symbols=import-dynamic -z defs \
# RUN:   --warn-unresolved-symbols %t.o -o %t.so 2>&1 | FileCheck %s --check-prefix=WARN
# WARN: warning: {{.*}}.o: undefined symbol: host_api

## A bad value is still reported, wherever it is.
# RUN: not wasm-ld -shared --experimental-pic --unresolved-symbols=bogus -z defs %t.o -o %t.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=BAD
# BAD: error: unknown --unresolved-symbols value: bogus

.functype host_api (i32) -> (i32)

.globl ext_entry
ext_entry:
  .functype ext_entry (i32) -> (i32)
  local.get 0
  call host_api
  global.get host_data@GOT
  i32.load 0
  i32.add
  end_function

# IMPORTED:        Field:           host_api
# IMPORTED-NEXT:   Kind:            FUNCTION
# IMPORTED:      - Module:          GOT.mem
# IMPORTED-NEXT:   Field:           host_data
