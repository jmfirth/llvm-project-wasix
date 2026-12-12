// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DVOID %s | FileCheck %s --check-prefixes=VOID,THUNK0
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -emit-llvm -o - -DVOID %s | FileCheck %s --check-prefixes=VOID,THUNK0
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -std=c17 -DKR %s | FileCheck %s --check-prefixes=VOID,THUNK0
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -x c++ -DVOID %s | FileCheck %s --check-prefix=THUNK0
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -Wno-main -DONE %s | FileCheck %s --check-prefix=ONE
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -emit-llvm -o - -Wno-main -DONE %s | FileCheck %s --check-prefix=ONE
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -std=gnu17 -Wno-main-return-type -DVOIDRET %s | FileCheck %s --check-prefix=VOIDRET
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DWEAK %s | FileCheck %s --check-prefix=WEAK
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -fvisibility=hidden -DVOID %s | FileCheck %s --check-prefix=HIDDEN
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DDECL %s | FileCheck %s --check-prefix=NONE
// RUN: %clang_cc1 -triple wasm32-unknown-wasi -emit-llvm -o - -DVOID %s | FileCheck %s --check-prefix=NONE
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -O2 -DBODY %s | FileCheck %s --check-prefix=OPT

// firebox#J38: on Firebox Linux every main shape C accepts defines
// __main_argc_argv, the one name the family's start file references, as
// Linux's crt1 references `main`. The two-parameter form is mangled to it
// (wasm-main_argc_argv.c), the three-parameter form gets an envp thunk
// (wasm-main-envp-firebox.c, #68Y), and the rest get the thunk tested here.
// So an archive member defining any main is extracted exactly when the
// program has none. Other wasm targets are unchanged.

#if defined(VOID)
int main(void) { return 7; }
#elif defined(KR)
int main() { return 7; }
#elif defined(ONE)
int main(int argc) { return argc; }
#elif defined(VOIDRET)
void main(void) {}
#elif defined(WEAK)
__attribute__((weak)) int main(void) { return 7; }
#elif defined(BODY)
int f(void);
int main(void) { return f() + f(); }
#elif defined(DECL)
int main(void);
int call(void) { return main(); }
#endif

// The zero-parameter form keeps __main_void, which the start file calls
// directly, so argv is not marshalled for a main that takes none.
// VOID: @__main_void = hidden alias i32 (), ptr @main
// THUNK0: define {{.*}}i32 @main()
// THUNK0: define i32 @__main_argc_argv(i32 %0, ptr %1)
// THUNK0-NEXT: entry:
// THUNK0-NEXT: %2 = call i32 @main() #[[NOINLINE:[0-9]+]]
// THUNK0-NEXT: ret i32 %2
// THUNK0: attributes #[[NOINLINE]] = { noinline }

// ONE: define i32 @main(i32 noundef %argc)
// ONE: define i32 @__main_argc_argv(i32 %0, ptr %1)
// ONE-NEXT: entry:
// ONE-NEXT: %2 = call i32 @main(i32 %0)
// ONE-NEXT: ret i32 %2

// VOIDRET: define void @main()
// VOIDRET: define i32 @__main_argc_argv(i32 %0, ptr %1)
// VOIDRET-NEXT: entry:
// VOIDRET-NEXT: call void @main()
// VOIDRET-NEXT: ret i32 0

// A weak main gives a weak __main_argc_argv, which a strong main elsewhere
// replaces, as it replaces the weak main.
// WEAK: define weak i32 @main()
// WEAK: define weak i32 @__main_argc_argv(i32 %0, ptr %1)

// HIDDEN: define hidden i32 @main()
// HIDDEN: define hidden i32 @__main_argc_argv(i32 %0, ptr %1)

// NONE-NOT: define {{.*}}@__main_argc_argv

// The call is never inlined: main stays the program's one copy of its body.
// OPT: define {{.*}}i32 @__main_argc_argv(
// OPT-NEXT: entry:
// OPT-NEXT: %{{.*}} = tail call {{.*}}i32 @main()
// OPT-NOT: call {{.*}}@f()
// OPT: }
