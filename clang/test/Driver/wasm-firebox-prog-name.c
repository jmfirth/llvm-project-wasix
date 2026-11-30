// UNSUPPORTED: system-windows, system-cygwin
//
// Firebox Linux (firebox#25T, #B43): `cc -print-prog-name=ld` names the
// family's binutils-style linker, <arch>-unknown-linux-muslfirebox-ld, when it
// is installed beside the driver, as a Linux cross toolchain's does. Libtool's
// GNU ld probe, CPython ctypes.util.find_library and CMake's CMAKE_LINKER run
// that name directly; lld answers under it as the family's GNU-dialect linker.
// Each width finds its own name, and neither falls back to the other's.
// (-no-canonical-prefixes: the driver's directory is the symlink's, not the
// build tree's, as for an installed toolchain.)

// RUN: rm -rf %t.d && mkdir -p %t.d
// RUN: ln -s %clang %t.d/clang
// No family linker installed: the answer is the bare name, which a Firebox
// image without it cannot run (the shape #25T reported).
// RUN: env "PATH=" %t.d/clang -no-canonical-prefixes --target=wasm32-unknown-linux-muslfirebox \
// RUN:   -print-prog-name=ld | FileCheck --check-prefix=BARE %s
// BARE: {{^}}ld{{$}}

// RUN: touch %t.d/wasm32-unknown-linux-muslfirebox-ld && chmod +x %t.d/wasm32-unknown-linux-muslfirebox-ld
// RUN: env "PATH=" %t.d/clang -no-canonical-prefixes --target=wasm32-unknown-linux-muslfirebox \
// RUN:   -print-prog-name=ld | FileCheck --check-prefix=LD32 %s
// LD32: {{/}}wasm32-unknown-linux-muslfirebox-ld{{$}}
// Only the wasm32 name is installed: wasm64 does not borrow it.
// RUN: env "PATH=" %t.d/clang -no-canonical-prefixes --target=wasm64-unknown-linux-muslfirebox \
// RUN:   -print-prog-name=ld | FileCheck --check-prefix=BARE %s

// RUN: touch %t.d/wasm64-unknown-linux-muslfirebox-ld && chmod +x %t.d/wasm64-unknown-linux-muslfirebox-ld
// RUN: env "PATH=" %t.d/clang -no-canonical-prefixes --target=wasm64-unknown-linux-muslfirebox \
// RUN:   -print-prog-name=ld | FileCheck --check-prefix=LD64 %s
// LD64: {{/}}wasm64-unknown-linux-muslfirebox-ld{{$}}
