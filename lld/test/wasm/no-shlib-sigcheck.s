# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-emscripten -o %t.o %s
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-emscripten %p/Inputs/ret32.s -o %t.ret32.o
# RUN: wasm-ld --experimental-pic -shared %t.ret32.o -o %t.lib.so

## By default a direct call that disagrees with the shared definition is
## handled as against an object's (firebox#B16 L10): a warning, and a local
## function of the call site's signature, an adapter that calls the imported
## definition (firebox#8ZY); nothing is imported with a type the definition
## does not have. A correctly typed caller in another object imports the same
## definition, with its own type.
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-emscripten %p/Inputs/call-ret32-direct.s -o %t.good.o
# RUN: wasm-ld --experimental-pic -pie -o %t.stub.wasm %t.o %t.lib.so 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: obj2yaml %t.stub.wasm | FileCheck --check-prefix=STUB %s
## Same again with shared library first.
# RUN: wasm-ld --experimental-pic -pie -o %t.stub.wasm %t.lib.so %t.o 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: obj2yaml %t.stub.wasm | FileCheck --check-prefix=STUB %s
## Mismatched and correct callers together, in either order.
# RUN: wasm-ld --experimental-pic -pie --export=call_ret32 -o %t.mix.wasm %t.o %t.good.o %t.lib.so 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: obj2yaml %t.mix.wasm | FileCheck --check-prefix=MIX %s
# RUN: wasm-ld --experimental-pic -pie --export=call_ret32 -o %t.mix.wasm %t.good.o %t.o %t.lib.so 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: obj2yaml %t.mix.wasm | FileCheck --check-prefix=MIX %s
# RUN: wasm-ld --experimental-pic -pie --export=call_ret32 -o %t.mix.wasm %t.lib.so %t.o %t.good.o 2>&1 | FileCheck --check-prefix=WARN %s
# RUN: obj2yaml %t.mix.wasm | FileCheck --check-prefix=MIX %s
## --fatal-warnings restores the hard failure.
# RUN: not wasm-ld --experimental-pic -pie --fatal-warnings -o %t.wasm %t.o %t.lib.so 2>&1 | FileCheck --check-prefix=ERROR %s

## Succeeds with --no-shlib-sigcheck added
# RUN: wasm-ld --experimental-pic -pie -o %t.wasm %t.o %t.lib.so --no-shlib-sigcheck
# RUN: obj2yaml %t.wasm | FileCheck %s
## Same again with shared library first.
# RUN: wasm-ld --experimental-pic -pie -o %t.wasm %t.lib.so %t.o --no-shlib-sigcheck
# RUN: obj2yaml %t.wasm | FileCheck %s

.functype ret32 (f32) -> (i64)

.globl _start
_start:
  .functype _start () -> ()
  f32.const 0.0
  call ret32
  drop
  end_function

# WARN: wasm-ld: warning: function signature mismatch: ret32
# WARN: >>> defined as (f32) -> i64 in {{.*}}.o

# STUB:        Field:           ret32
# STUB-NEXT:   Kind:            FUNCTION
# STUB-NOT:    Field:           ret32
# STUB:        Name:            'signature_adapter:ret32'

# MIX:         Field:           ret32
# MIX-NEXT:    Kind:            FUNCTION
# MIX-NEXT:    SigIndex:        [[SIG:[0-9]+]]
# MIX-NOT:     Field:           ret32
# MIX:         Name:            'signature_adapter:ret32'

# ERROR: wasm-ld: error: function signature mismatch: ret32
# ERROR: >>> defined as (f32) -> i64 in {{.*}}.o

# CHECK:       - Type:            TYPE
# CHECK-NEXT:    Signatures:
# CHECK-NEXT:      - Index:           0
# CHECK-NEXT:        ParamTypes:
# CHECK-NEXT:          - F32
# CHECK-NEXT:        ReturnTypes:
# CHECK-NEXT:          - I64
# CHECK-NEXT:      - Index:           1
# CHECK-NEXT:        ParamTypes:      []
# CHECK-NEXT:        ReturnTypes:     []
