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
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -O2 -fvisibility=hidden -DVOID %s | FileCheck %s --check-prefixes=USED,OPTHID
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -emit-llvm -o - -O2 -fvisibility=hidden -std=gnu17 -Wno-main-return-type -DVOIDRET %s | FileCheck %s --check-prefixes=USED,OPTGONE
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DVOID %s | FileCheck %s --check-prefix=USED
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -ffreestanding -DARGV %s | FileCheck %s --check-prefix=FREE
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -emit-llvm -o - -ffreestanding -DARGV %s | FileCheck %s --check-prefix=FREE
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DARGV %s | FileCheck %s --check-prefix=HOSTED
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -target-cpu generic -target-feature +bulk-memory -DEXPORT %s | FileCheck %s --check-prefix=ATTRS
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -DCHARRET %s | FileCheck %s --check-prefix=NONE
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -emit-llvm -o - -Wno-main-return-type -DLONGRET %s | FileCheck %s --check-prefix=NONE
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -Wno-main -DVARIADIC %s | FileCheck %s --check-prefix=VARIADIC
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -emit-llvm -o - -Wno-main -DVARIADIC %s | FileCheck %s --check-prefix=VARIADIC
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -emit-llvm -o - -Wno-main -DVARIADIC2 %s | FileCheck %s --check-prefix=VARIADIC2
// RUN: %clang_cc1 -triple wasm32-unknown-wasi -emit-llvm -o - -Wno-main -DVARIADIC2 %s | FileCheck %s --check-prefix=VARIADIC2-WASI

// firebox#J38: on Firebox Linux a main of up to three parameters (int argc,
// char **argv, char **envp) returning int or void defines __main_argc_argv,
// the one name the family's start file references, as Linux's crt1
// references `main`. The hosted two-parameter form is mangled to it
// (wasm-main_argc_argv.c), the three-parameter form passes environ
// (wasm-main-envp-firebox.c, #68Y), and the rest get the thunk tested here;
// a variadic main gets the rest of argc, argv and envp as its variable
// arguments. So an archive member defining main is extracted exactly when the program
// has none. Other main shapes get no thunk; the family's linker gives them a
// __main_argc_argv (lld/test/wasm/main-entry-firebox.s). Other wasm targets
// are unchanged.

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
#elif defined(ARGV)
int main(int argc, char **argv) { return argv[argc - 1] != 0; }
#elif defined(EXPORT)
__attribute__((export_name("entry"))) int main(void) { return 7; }
#elif defined(CHARRET)
char main(void) { return 7; }
#elif defined(LONGRET)
long main(void) { return 7; }
#elif defined(VARIADIC2)
int main(int argc, char **argv, ...) { return argc; }
#elif defined(VARIADIC)
int main(int argc, ...) { return argc; }
#elif defined(DECL)
int main(void);
int call(void) { return main(); }
#endif

// The zero-parameter form keeps __main_void, which the start file calls
// directly, so argv is not marshalled for a main that takes none.
// VOID: @__main_void = hidden alias i32 (), ptr @main
// The thunk calls this TU's main through a TU-local alias, never by the name
// `main`, which could bind to another object's main of another shape.
// THUNK0: @__main_argc_argv.body = internal alias i32 (), ptr @main
// THUNK0: define {{.*}}i32 @main()
// THUNK0: define i32 @__main_argc_argv(i32 %0, ptr %1)
// THUNK0-NEXT: entry:
// THUNK0-NEXT: %2 = call i32 @__main_argc_argv.body() #[[NOINLINE:[0-9]+]]
// THUNK0-NEXT: ret i32 %2
// THUNK0: attributes #[[NOINLINE]] = { noinline }

// ONE: define i32 @main(i32 noundef %argc)
// ONE: define i32 @__main_argc_argv(i32 %0, ptr %1)
// ONE-NEXT: entry:
// ONE-NEXT: %2 = call i32 @__main_argc_argv.body(i32 %0)
// ONE-NEXT: ret i32 %2

// VOIDRET: define void @main()
// VOIDRET: define i32 @__main_argc_argv(i32 %0, ptr %1)
// VOIDRET-NEXT: entry:
// VOIDRET-NEXT: call void @__main_argc_argv.body()
// VOIDRET-NEXT: ret i32 0

// A weak main gives a weak __main_argc_argv, which a strong main elsewhere
// replaces, as it replaces the weak main.
// WEAK: @__main_argc_argv.body = internal alias i32 (), ptr @main
// WEAK: define weak i32 @main()
// WEAK: define weak i32 @__main_argc_argv(i32 %0, ptr %1)
// WEAK-NEXT: entry:
// WEAK-NEXT: call i32 @__main_argc_argv.body()

// HIDDEN: define hidden i32 @main()
// HIDDEN: define hidden i32 @__main_argc_argv(i32 %0, ptr %1)

// NONE-NOT: define {{.*}}@__main_argc_argv

// A variadic main's variable arguments are what the Linux ABIs leave in the
// registers va_arg reads next: argv, then envp.
// VARIADIC: define {{.*}}i32 @main(i32 noundef %argc, ...)
// VARIADIC: define i32 @__main_argc_argv(i32 %0, ptr %1)
// VARIADIC-NEXT: entry:
// VARIADIC-NEXT: %envp = load ptr, ptr @environ
// VARIADIC-NEXT: %2 = call i32 (i32, ...) @__main_argc_argv.body(i32 %0, ptr %1, ptr %envp)
// VARIADIC-NEXT: ret i32 %2

// main(int, char **, ...) keeps its name, so it gets the thunk, which passes
// envp as its variable argument; under __main_argc_argv the start file would
// call it with no variable arguments. Other targets still mangle it.
// VARIADIC2: define i32 @main(i32 noundef %argc, ptr noundef %argv, ...)
// VARIADIC2: define i32 @__main_argc_argv(i32 %0, ptr %1)
// VARIADIC2-NEXT: entry:
// VARIADIC2-NEXT: %envp = load ptr, ptr @environ
// VARIADIC2-NEXT: %2 = call i32 (i32, ptr, ...) @__main_argc_argv.body(i32 %0, ptr %1, ptr %envp)
// VARIADIC2-WASI: define {{.*}}i32 @__main_argc_argv(i32 noundef %argc, ptr noundef %argv, ...)

// -ffreestanding does not mangle main(int, char **), so it gets the thunk.
// FREE: define i32 @main(i32 noundef %argc, ptr noundef %argv)
// FREE: define i32 @__main_argc_argv(i32 %0, ptr %1)
// FREE-NEXT: entry:
// FREE-NEXT: %2 = call i32 @__main_argc_argv.body(i32 %0, ptr %1)
// FREE-NEXT: ret i32 %2
// HOSTED: define i32 @__main_argc_argv(i32 noundef %argc, ptr noundef %argv)
// HOSTED-NOT: __main_argc_argv.body

// Only the target attributes go onto the thunk: main's export name is main's.
// ATTRS: define i32 @main() #[[MAIN:[0-9]+]]
// ATTRS: define i32 @__main_argc_argv(i32 %0, ptr %1) #[[THUNK:[0-9]+]]
// ATTRS-DAG: attributes #[[MAIN]] = { {{.*}}"wasm-export-name"="entry" }
// ATTRS-DAG: attributes #[[THUNK]] = { "target-cpu"="generic" "target-features"="{{[^"]*}}" }

// The call is never inlined: main stays the program's one copy of its body.
// OPT: define {{.*}}i32 @__main_argc_argv(
// OPT-NEXT: entry:
// OPT-NEXT: %{{.*}} = tail call {{.*}}i32 @__main_argc_argv.body()
// OPT-NOT: call {{.*}}@f()
// OPT: }

// The alias is kept (llvm.compiler.used) whatever the optimiser makes of the
// call (firebox#MFJ): main hidden, it resolves the alias and calls `main`
// itself; main without effects, it deletes the call. The alias is what then
// tells the linker that the thunk is this TU's main's.
// USED: @llvm.compiler.used = appending global [1 x ptr] [ptr @__main_argc_argv.body], section "llvm.metadata"
// USED: @__main_argc_argv.body = internal alias
// OPTHID: define hidden {{.*}}i32 @__main_argc_argv(
// OPTHID: tail call {{.*}}i32 @main()
// OPTGONE: define hidden {{.*}}i32 @__main_argc_argv(
// OPTGONE-NEXT: entry:
// OPTGONE-NEXT: ret i32 0
