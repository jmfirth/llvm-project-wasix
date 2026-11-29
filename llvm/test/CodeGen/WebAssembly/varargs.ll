; RUN: llc < %s -mtriple wasm32-unknown-emscripten -asm-verbose=false -disable-wasm-fallthrough-return-opt -wasm-disable-explicit-locals -wasm-keep-registers -verify-machineinstrs | FileCheck %s -DPTR=32 --check-prefix=CHECK --check-prefix=EMSCRIPTEN
; RUN: llc < %s -mtriple wasm32-unknown-unknown -asm-verbose=false -disable-wasm-fallthrough-return-opt -wasm-disable-explicit-locals -wasm-keep-registers -verify-machineinstrs | FileCheck %s -DPTR=32 --check-prefix=CHECK --check-prefix=UNKNOWN

; RUN: llc < %s -mtriple wasm64-unknown-emscripten -asm-verbose=false -disable-wasm-fallthrough-return-opt -wasm-disable-explicit-locals -wasm-keep-registers -verify-machineinstrs | FileCheck %s -DPTR=64 --check-prefix=CHECK --check-prefix=EMSCRIPTEN
; RUN: llc < %s -mtriple wasm64-unknown-unknown -asm-verbose=false -disable-wasm-fallthrough-return-opt -wasm-disable-explicit-locals -wasm-keep-registers -verify-machineinstrs | FileCheck %s -DPTR=64 --check-prefix=CHECK --check-prefix=UNKNOWN

; firebox#W2A: wasm64 Firebox Linux passes every variadic argument in a
; pointer-width slot. The other two RUN lines pin the tool-conventions layout
; the change must leave alone: legacy wasm64 and wasm32 Firebox Linux.
; RUN: llc < %s -mtriple wasm64-unknown-linux-muslfirebox -asm-verbose=false -disable-wasm-fallthrough-return-opt -wasm-disable-explicit-locals -wasm-keep-registers -verify-machineinstrs | FileCheck %s --check-prefix=FBX64
; RUN: llc < %s -mtriple wasm64-wasmer-wasip1 -asm-verbose=false -disable-wasm-fallthrough-return-opt -wasm-disable-explicit-locals -wasm-keep-registers -verify-machineinstrs | FileCheck %s --check-prefix=LEG64
; RUN: llc < %s -mtriple wasm32-unknown-linux-muslfirebox -asm-verbose=false -disable-wasm-fallthrough-return-opt -wasm-disable-explicit-locals -wasm-keep-registers -verify-machineinstrs | FileCheck %s --check-prefix=FBX32

; Test varargs constructs.

target triple = "wasm32-unknown-emscripten"

; Test va_start.

; TODO: Test va_start.
; CHECK-LABEL: start:
; CHECK-NEXT: .functype start (i[[PTR]], i[[PTR]]) -> ()
; CHECK-NOT: __stack_pointer
define void @start(ptr %ap, ...) {
entry:
; Store the second argument (the hidden vararg buffer pointer) into ap
; CHECK: i[[PTR]].store 0($0), $1
  call void @llvm.va_start(ptr %ap)
  ret void
}

; Test va_end.

; CHECK-LABEL: end:
; CHECK-NEXT: .functype end (i[[PTR]]) -> (){{$}}
; CHECK-NEXT: return{{$}}
define void @end(ptr %ap) {
entry:
  call void @llvm.va_end(ptr %ap)
  ret void
}

; Test va_copy.

; CHECK-LABEL: copy:
; CHECK-NEXT: .functype copy (i[[PTR]], i[[PTR]]) -> (){{$}}
; CHECK-NEXT: i[[PTR]].load  $push0=, 0($1){{$}}
; CHECK-NEXT: i[[PTR]].store 0($0), $pop0{{$}}
; CHECK-NEXT: return{{$}}
define void @copy(ptr %ap, ptr %bp) {
entry:
  call void @llvm.va_copy(ptr %ap, ptr %bp)
  ret void
}

; Test va_arg with an i8 argument.

; CHECK-LABEL: arg_i8:
; CHECK-NEXT: .functype arg_i8 (i[[PTR]]) -> (i32){{$}}
; CHECK-NEXT: i[[PTR]].load   $push[[NUM0:[0-9]+]]=, 0($0){{$}}
; CHECK-NEXT: local.tee       $push[[NUM1:[0-9]+]]=, $1=, $pop[[NUM0]]{{$}}
; CHECK-NEXT: i[[PTR]].const  $push[[NUM2:[0-9]+]]=, 4{{$}}
; CHECK-NEXT: i[[PTR]].add    $push[[NUM3:[0-9]+]]=, $pop[[NUM1]], $pop[[NUM2]]{{$}}
; CHECK-NEXT: i[[PTR]].store  0($0), $pop[[NUM3]]{{$}}
; CHECK-NEXT: i32.load        $push[[NUM4:[0-9]+]]=, 0($1){{$}}
; CHECK-NEXT: return          $pop[[NUM4]]{{$}}
define i8 @arg_i8(ptr %ap) {
entry:
  %t = va_arg ptr %ap, i8
  ret i8 %t
}

; Test va_arg with an i32 argument.

; CHECK-LABEL: arg_i32:
; CHECK-NEXT: .functype arg_i32 (i[[PTR]]) -> (i32){{$}}
; CHECK-NEXT: i[[PTR]].load   $push[[NUM0:[0-9]+]]=, 0($0){{$}}
; CHECK-NEXT: i[[PTR]].const  $push[[NUM1:[0-9]+]]=, 3{{$}}
; CHECK-NEXT: i[[PTR]].add    $push[[NUM2:[0-9]+]]=, $pop[[NUM0]], $pop[[NUM1]]{{$}}
; CHECK-NEXT: i[[PTR]].const  $push[[NUM3:[0-9]+]]=, -4{{$}}
; CHECK-NEXT: i[[PTR]].and    $push[[NUM4:[0-9]+]]=, $pop[[NUM2]], $pop[[NUM3]]{{$}}
; CHECK-NEXT: local.tee       $push[[NUM5:[0-9]+]]=, $1=, $pop[[NUM4]]{{$}}
; CHECK-NEXT: i[[PTR]].const  $push[[NUM6:[0-9]+]]=, 4{{$}}
; CHECK-NEXT: i[[PTR]].add    $push[[NUM7:[0-9]+]]=, $pop[[NUM5]], $pop[[NUM6]]{{$}}
; CHECK-NEXT: i[[PTR]].store  0($0), $pop[[NUM7]]{{$}}
; CHECK-NEXT: i32.load        $push[[NUM8:[0-9]+]]=, 0($1){{$}}
; CHECK-NEXT: return          $pop[[NUM8]]{{$}}
define i32 @arg_i32(ptr %ap) {
entry:
  %t = va_arg ptr %ap, i32
  ret i32 %t
}

; Test va_arg with an i128 argument.

; CHECK-LABEL: arg_i128:
; CHECK-NEXT: .functype arg_i128 (i[[PTR]], i[[PTR]]) -> (){{$}}
; CHECK: i[[PTR]].and
; CHECK: i64.load
; CHECK: i64.load
; CHECK: return{{$}}
define i128 @arg_i128(ptr %ap) {
entry:
  %t = va_arg ptr %ap, i128
  ret i128 %t
}

; Test a varargs call with no actual arguments.

declare void @callee(...)

; CHECK-LABEL: caller_none:
; CHECK:      i[[PTR]].const $push0=, 0
; CHECK-NEXT: call callee, $pop0
; CHECK-NEXT: return{{$}}
define void @caller_none() {
  call void (...) @callee()
  ret void
}

; Test a varargs call with some actual arguments.
; Note that the store of 2.0 is converted to an i64 store; this optimization
; is not needed on WebAssembly, but there isn't currently a convenient hook for
; disabling it.

; CHECK-LABEL: caller_some
; CHECK-DAG: i32.store
; CHECK-DAG: i64.store
define void @caller_some() {
  call void (...) @callee(i32 0, double 2.0)
  ret void
}

; Test a va_start call in a non-entry block
; CHECK-LABEL: startbb:
; CHECK: .functype startbb (i32, i[[PTR]], i[[PTR]]) -> ()
define void @startbb(i1 %cond, ptr %ap, ...) {
entry:
  br i1 %cond, label %bb0, label %bb1
bb0:
  ret void
bb1:
; Store the second argument (the hidden vararg buffer pointer) into ap
; CHECK: i[[PTR]].store 0($1), $2
  call void @llvm.va_start(ptr %ap)
  ret void
}

; Test a call to a varargs function with a non-legal fixed argument.

declare void @callee_with_nonlegal_fixed(fp128, ...) nounwind

; CHECK-LABEL: call_nonlegal_fixed:
; CHECK: i64.const       $push[[L0:[0-9]+]]=, 0
; CHECK: i64.const       $push[[L1:[0-9]+]]=, 0
; CHECK: i[[PTR]].const  $push[[L2:[0-9]+]]=, 0
; CHECK: call            callee_with_nonlegal_fixed, $pop[[L0]], $pop[[L1]], $pop[[L2]]{{$}}
define void @call_nonlegal_fixed() nounwind {
  call void (fp128, ...) @callee_with_nonlegal_fixed(fp128 0xL00000000000000000000000000000000)
  ret void
}

; Test a definition a varargs function with a non-legal fixed argument.

; CHECK-LABEL: nonlegal_fixed:
; CHECK-NEXT: .functype nonlegal_fixed (i64, i64, i[[PTR]]) -> (){{$}}
define void @nonlegal_fixed(fp128 %x, ...) nounwind {
  ret void
}

; Test that an fp128 argument is properly aligned and allocated
; within a vararg buffer.

; EMSCRIPTEN-LABEL: call_fp128_alignment:
; EMSCRIPTEN:      global.get      $push5=, __stack_pointer
; EMSCRIPTEN-NEXT: i[[PTR]].const  $push6=, 32
; EMSCRIPTEN-NEXT: i[[PTR]].sub    $push10=, $pop5, $pop6
; EMSCRIPTEN-NEXT: local.tee       $push9=, $1=, $pop10
; EMSCRIPTEN-NEXT: global.set      __stack_pointer, $pop9
; EMSCRIPTEN-NEXT: i[[PTR]].const  $push0=, 16
; EMSCRIPTEN-NEXT: i[[PTR]].add    $push1=, $1, $pop0
; EMSCRIPTEN-NEXT: i64.const       $push2=, -9223372036854775808
; EMSCRIPTEN-NEXT: i64.store       0($pop1), $pop2
; EMSCRIPTEN-NEXT: i64.const       $push3=, 1
; EMSCRIPTEN-NEXT: i64.store       8($1), $pop3
; EMSCRIPTEN-NEXT: i32.const       $push4=, 7
; EMSCRIPTEN-NEXT: i32.store       0($1), $pop4
; EMSCRIPTEN-NEXT: call            callee, $1

; Alignment of fp128 is a current disagreement between emscripten and others.
; UNKNOWN-LABEL: call_fp128_alignment:
; UNKNOWN:      global.get      $push7=, __stack_pointer
; UNKNOWN-NEXT: i[[PTR]].const  $push8=, 32
; UNKNOWN-NEXT: i[[PTR]].sub    $push12=, $pop7, $pop8
; UNKNOWN-NEXT: local.tee       $push11=, $1=, $pop12
; UNKNOWN-NEXT: global.set      __stack_pointer, $pop11
; UNKNOWN-NEXT: i[[PTR]].const  $push0=, 24
; UNKNOWN-NEXT: i[[PTR]].add    $push1=, $1, $pop0
; UNKNOWN-NEXT: i64.const       $push2=, -9223372036854775808
; UNKNOWN-NEXT: i64.store       0($pop1), $pop2
; UNKNOWN-NEXT: i[[PTR]].const  $push3=, 16
; UNKNOWN-NEXT: i[[PTR]].add    $push4=, $1, $pop3
; UNKNOWN-NEXT: i64.const       $push5=, 1
; UNKNOWN-NEXT: i64.store       0($pop4), $pop5
; UNKNOWN-NEXT: i32.const       $push6=, 7
; UNKNOWN-NEXT: i32.store       0($1), $pop6
; UNKNOWN-NEXT: call            callee, $1
define void @call_fp128_alignment(ptr %p) {
entry:
  call void (...) @callee(i8 7, fp128 0xL00000000000000018000000000000000)
  ret void
}

declare void @llvm.va_start(ptr)
declare void @llvm.va_end(ptr)
declare void @llvm.va_copy(ptr, ptr)

; ---- firebox#W2A slot layout (FBX64 / LEG64 / FBX32 RUN lines above) ----

declare void @fbx_callee(i32, ...)

; Caller: an i32 is zero-extended into its own 8-byte slot (sign-extended
; when it carries signext); the pointer and the double follow at 16 and 24.
; Legacy wasm64 and wasm32 store each argument at its own size: 0, 4, 8, 16.
; FBX64-LABEL: fbx_caller:
; FBX64:      i64.const $push[[O3:[0-9]+]]=, 24
; FBX64-NEXT: i64.add $push[[A3:[0-9]+]]=, $4, $pop[[O3]]
; FBX64-NEXT: f64.store 0($pop[[A3]]), $3
; FBX64-NEXT: i64.const $push[[O2:[0-9]+]]=, 16
; FBX64-NEXT: i64.add $push[[A2:[0-9]+]]=, $4, $pop[[O2]]
; FBX64-NEXT: i64.store 0($pop[[A2]]), $2
; FBX64-NEXT: i64.extend_i32_s $push[[S:[0-9]+]]=, $1
; FBX64-NEXT: i64.store 8($4), $pop[[S]]
; FBX64-NEXT: i64.extend_i32_u $push[[U:[0-9]+]]=, $0
; FBX64-NEXT: i64.store 0($4), $pop[[U]]
; FBX64-NEXT: i32.const $push{{[0-9]+}}=, 0
; FBX64-NEXT: call fbx_callee, $pop{{[0-9]+}}, $4
; LEG64-LABEL: fbx_caller:
; LEG64:      i64.const $push[[O:[0-9]+]]=, 16
; LEG64-NEXT: i64.add $push[[A:[0-9]+]]=, $4, $pop[[O]]
; LEG64-NEXT: f64.store 0($pop[[A]]), $3
; LEG64-NEXT: i64.store 8($4), $2
; LEG64-NEXT: i32.store 4($4), $1
; LEG64-NEXT: i32.store 0($4), $0
; LEG64-NEXT: i32.const $push{{[0-9]+}}=, 0
; LEG64-NEXT: call fbx_callee, $pop{{[0-9]+}}, $4
; FBX32-LABEL: fbx_caller:
; FBX32:      i32.const $push[[O:[0-9]+]]=, 16
; FBX32-NEXT: i32.add $push[[A:[0-9]+]]=, $4, $pop[[O]]
; FBX32-NEXT: f64.store 0($pop[[A]]), $3
; FBX32-NEXT: i32.store 8($4), $2
; FBX32-NEXT: i32.store 4($4), $1
; FBX32-NEXT: i32.store 0($4), $0
define void @fbx_caller(i32 %x, i32 %y, ptr %p, double %d) {
  call void (i32, ...) @fbx_callee(i32 0, i32 %x, i32 signext %y, ptr %p, double %d)
  ret void
}

; A constant int -1 is zero-extended: the slot holds 0x00000000ffffffff, what
; a 32-bit register write leaves on x86-64 and aarch64.
; FBX64-LABEL: fbx_caller_const:
; FBX64:      i64.const $push[[C:[0-9]+]]=, 4294967295
; FBX64-NEXT: i64.store 0(${{[0-9]+}}), $pop[[C]]
; LEG64-LABEL: fbx_caller_const:
; LEG64:      i32.const $push[[C:[0-9]+]]=, -1
; LEG64-NEXT: i32.store 0(${{[0-9]+}}), $pop[[C]]
define void @fbx_caller_const() {
  call void (i32, ...) @fbx_callee(i32 0, i32 -1)
  ret void
}

; IR va_arg (custom lowering): an i32 advances a whole slot and is read from
; its low bytes, with no realignment; legacy aligns to 4 and advances 4.
; FBX64-LABEL: fbx_arg_i32:
; FBX64:      i64.load $push[[L:[0-9]+]]=, 0($0)
; FBX64-NEXT: local.tee $push[[T:[0-9]+]]=, $1=, $pop[[L]]
; FBX64-NEXT: i64.const $push[[K:[0-9]+]]=, 8
; FBX64-NEXT: i64.add $push[[N:[0-9]+]]=, $pop[[T]], $pop[[K]]
; FBX64-NEXT: i64.store 0($0), $pop[[N]]
; FBX64-NEXT: i32.load $push{{[0-9]+}}=, 0($1)
; LEG64-LABEL: fbx_arg_i32:
; LEG64:      i64.const $push{{[0-9]+}}=, -4
; LEG64:      i64.const $push{{[0-9]+}}=, 4
; LEG64:      i32.load $push{{[0-9]+}}=, 0($1)
; FBX32-LABEL: fbx_arg_i32:
; FBX32:      i32.const $push{{[0-9]+}}=, -4
; FBX32:      i32.const $push{{[0-9]+}}=, 4
; FBX32:      i32.load $push{{[0-9]+}}=, 0($1)
define i32 @fbx_arg_i32(ptr %ap) {
  %v = va_arg ptr %ap, i32
  ret i32 %v
}

; An i64 needs no realignment either: every slot starts 8-aligned.
; FBX64-LABEL: fbx_arg_i64:
; FBX64-NOT:  i64.and
; FBX64:      i64.const $push{{[0-9]+}}=, 8
; FBX64:      i64.load $push{{[0-9]+}}=, 0($1)
; LEG64-LABEL: fbx_arg_i64:
; LEG64:      i64.const $push{{[0-9]+}}=, -8
; LEG64-NEXT: i64.and
define i64 @fbx_arg_i64(ptr %ap) {
  %v = va_arg ptr %ap, i64
  ret i64 %v
}

; A type aligned beyond the slot still realigns, and spans its own size.
; FBX64-LABEL: fbx_arg_fp128:
; FBX64:      i64.const $push{{[0-9]+}}=, 15
; FBX64:      i64.const $push{{[0-9]+}}=, -16
; FBX64:      i64.const $push{{[0-9]+}}=, 16
define fp128 @fbx_arg_fp128(ptr %ap) {
  %v = va_arg ptr %ap, fp128
  ret fp128 %v
}
