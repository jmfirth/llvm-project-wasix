; RUN: opt < %s -wasm-lower-em-ehsjlj -wasm-enable-sjlj -S | FileCheck %s
; RUN: opt < %s -wasm-lower-em-ehsjlj -enable-emscripten-sjlj -S | FileCheck %s --check-prefix=EM

; Autoconf asks whether longjmp exists by compiling `char longjmp ();
; int main (void) { return longjmp (); }`. The call has no arguments, and its
; result is used. Lowering it as a real longjmp read an argument that is not
; there.

target triple = "wasm32-unknown-unknown"

; CHECK-LABEL: define i32 @probe
; CHECK: %call = call i8 @__wasm_longjmp()
; CHECK-NEXT: %conv = sext i8 %call to i32
; EM-LABEL: define i32 @probe
; EM: %call = call i8 @emscripten_longjmp()
define i32 @probe() {
entry:
  %call = call i8 @longjmp()
  %conv = sext i8 %call to i32
  ret i32 %conv
}

; The other spelling is folded into longjmp first.
; CHECK-LABEL: define i32 @probe_underscore
; CHECK: call i8 @__wasm_longjmp()
define i32 @probe_underscore() {
entry:
  %call = call i8 @_longjmp()
  %conv = sext i8 %call to i32
  ret i32 %conv
}

declare i8 @longjmp()
declare i8 @_longjmp()
