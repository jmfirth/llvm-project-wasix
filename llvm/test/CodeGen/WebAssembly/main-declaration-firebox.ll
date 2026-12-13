; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-linux-muslfirebox | FileCheck %s

; FIREBOX PATCH (firebox#J38): a call through an `int main(void)` declaration
; calls `main` on Firebox Linux, where wasm-ld resolves it as Linux does
; (main-no-args-firebox.ll). Elsewhere it calls __original_main
; (main-declaration.ll).

declare i32 @main()

define i32 @foo() {
  %t = call i32 @main()
  ret i32 %t
}

; CHECK-LABEL: foo:
; CHECK-NEXT:    .functype foo () -> (i32)
; CHECK-NEXT:    call main
; CHECK-NEXT:    end_function
; CHECK-NOT: __original_main
