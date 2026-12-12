// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - %s | FileCheck %s --check-prefixes=CHECK,W32
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -emit-llvm -o - %s | FileCheck %s --check-prefixes=CHECK,W64
// RUN: %clang_cc1 -triple wasm32-unknown-wasi -emit-llvm -o - %s | FileCheck %s --check-prefix=LEGACY
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DDECLARE_ENVIRON %s | FileCheck %s --check-prefixes=CHECK,W32
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DTWO_ARGS %s | FileCheck %s --check-prefix=TWO

// firebox#68Y: Linux's `int main(int, char **, char **envp)` keeps the name
// `main` (only the two-parameter form is mangled to __main_argc_argv), so on
// Firebox Linux the compiler gives it the __main_argc_argv its libc calls,
// passing environ as envp. Other wasm targets are unchanged.

#ifdef DECLARE_ENVIRON
extern char **environ;
char **use_environ(void) { return environ; }
#endif

#ifdef TWO_ARGS
int main(int argc, char **argv) { return argc; }
#else
int main(int argc, char **argv, char **envp) { return envp[0] != 0; }
#endif

// CHECK: @environ = external global ptr
// W32: define i32 @main(i32 noundef %argc, ptr noundef %argv, ptr noundef %envp)
// W64: define i32 @main(i32 noundef %argc, ptr noundef %argv, ptr noundef %envp)
// CHECK: define i32 @__main_argc_argv(i32 %0, ptr %1)
// CHECK-NEXT: entry:
// W32-NEXT: %envp = load ptr, ptr @environ, align 4
// W64-NEXT: %envp = load ptr, ptr @environ, align 8
// CHECK-NEXT: %2 = call i32 @__main_argc_argv.body(i32 %0, ptr %1, ptr %envp) #[[NOINLINE:[0-9]+]]
// CHECK-NEXT: ret i32 %2
// CHECK: attributes #[[NOINLINE]] = { noinline }

// LEGACY: define i32 @main(i32 noundef %argc, ptr noundef %argv, ptr noundef %envp)
// LEGACY-NOT: __main_argc_argv
// LEGACY-NOT: @environ

// TWO: define i32 @__main_argc_argv(i32 noundef %argc, ptr noundef %argv)
// TWO-NOT: @environ
// TWO-NOT: define {{.*}}@__main_argc_argv
