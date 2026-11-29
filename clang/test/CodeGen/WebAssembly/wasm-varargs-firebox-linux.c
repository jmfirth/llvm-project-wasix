// firebox#W2A: C va_arg reads pointer-width slots on wasm64 Firebox Linux, the
// layout WebAssemblyTargetLowering::LowerCall writes. Legacy wasm64 and wasm32
// Firebox Linux keep 4-byte slots.
// RUN: %clang_cc1 -triple wasm64-unknown-linux-muslfirebox -o - -emit-llvm %s | FileCheck %s --check-prefix=FBX64
// RUN: %clang_cc1 -triple wasm64-wasmer-wasip1 -o - -emit-llvm %s | FileCheck %s --check-prefix=LEG64
// RUN: %clang_cc1 -triple wasm32-unknown-linux-muslfirebox -o - -emit-llvm %s | FileCheck %s --check-prefix=FBX32

#include <stdarg.h>

struct S { int a, b; };

// An int takes a whole slot.
// FBX64-LABEL: define{{.*}} i32 @test_int(
// FBX64:       %argp.next = getelementptr inbounds i8, ptr %argp.cur, i64 8
// FBX64:       load i32, ptr %argp.cur, align 8
// LEG64-LABEL: define{{.*}} i32 @test_int(
// LEG64:       %argp.next = getelementptr inbounds i8, ptr %argp.cur, i64 4
// FBX32-LABEL: define{{.*}} i32 @test_int(
// FBX32:       %argp.next = getelementptr inbounds i8, ptr %argp.cur, i32 4
int test_int(va_list ap) { return va_arg(ap, int); }

// long long fits its slot exactly: no realignment on FBX64; legacy realigns.
// FBX64-LABEL: define{{.*}} i64 @test_ll(
// FBX64-NOT:   llvm.ptrmask
// FBX64:       %argp.next = getelementptr inbounds i8, ptr %argp.cur, i64 8
// LEG64-LABEL: define{{.*}} i64 @test_ll(
// LEG64:       call ptr @llvm.ptrmask.p0.i64(ptr %{{.*}}, i64 -8)
long long test_ll(va_list ap) { return va_arg(ap, long long); }

// An aggregate travels by pointer: one slot.
// FBX64-LABEL: define{{.*}} void @test_struct(
// FBX64-NOT:   llvm.ptrmask
// FBX64:       %argp.next = getelementptr inbounds i8, ptr %argp.cur, i64 8
// FBX64:       load ptr, ptr %argp.cur, align 8
// FBX32-LABEL: define{{.*}} void @test_struct(
// FBX32:       %argp.next = getelementptr inbounds i8, ptr %argp.cur, i32 4
struct S test_struct(va_list ap) { return va_arg(ap, struct S); }

// long double (16 bytes, 16-aligned) realigns and spans 16 at every width.
// FBX64-LABEL: define{{.*}} fp128 @test_ld(
// FBX64:       call ptr @llvm.ptrmask.p0.i64(ptr %{{.*}}, i64 -16)
// FBX64:       getelementptr inbounds i8, ptr %argp.cur.aligned, i64 16
// LEG64-LABEL: define{{.*}} fp128 @test_ld(
// LEG64:       call ptr @llvm.ptrmask.p0.i64(ptr %{{.*}}, i64 -16)
// LEG64:       getelementptr inbounds i8, ptr %argp.cur.aligned, i64 16
long double test_ld(va_list ap) { return va_arg(ap, long double); }
