; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-linux-muslfirebox | FileCheck %s
; RUN: llc < %s -asm-verbose=false -mtriple=wasm64-unknown-linux-muslfirebox | FileCheck %s
; RUN: llc < %s -asm-verbose=false -mtriple=wasm32-unknown-unknown | FileCheck %s --check-prefix=OTHER

; FIREBOX PATCH (firebox#J38): on Firebox Linux a zero-argument main keeps
; its name, as a definition, as a declaration that is called, and as an
; address. clang gives every C main the __main_argc_argv the start file calls,
; and wasm-ld resolves `main` as Linux resolves it. Renaming it to
; __original_main made a call through `int main(void)` bind to a weak main
; that `main` had replaced, or to nothing. Other targets keep the rename
; (main-no-args.ll, main-declaration.ll).

define i32 @main() {
  ret i32 0
}

define i32 @call_main() {
  %t = call i32 @main()
  ret i32 %t
}

define ptr @main_address() {
  ret ptr @main
}

; CHECK-NOT: __original_main
; CHECK-LABEL: main:
; CHECK-NEXT: .functype main () -> (i32)
; CHECK-NEXT: i32.const 0
; CHECK-NEXT: end_function
; CHECK-LABEL: call_main:
; CHECK-NEXT: .functype call_main () -> (i32)
; CHECK-NEXT: call main
; CHECK-LABEL: main_address:
; CHECK: main
; CHECK-NOT: __original_main

; OTHER-LABEL: __original_main:
; OTHER-LABEL: call_main:
; OTHER: call __original_main
