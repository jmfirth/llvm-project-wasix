# FIREBOX PATCH (firebox#25T): a direct `ld` link of the Linux family's
# objects links what the muslfirebox driver links, minus the inputs a Linux
# `ld` does not add either (start files, -lc), so `ld Scrt1.o a.o b.o -lc`
# gives the program `cc a.o b.o` gives, as on Linux:
#  - the width comes from the linker's name, or from the first input object
#    for a name without one (in-guest `ld`; -m still wins);
#  - an executable is a PIE importing the process's shared memory, with the
#    provider's maximum, exporting __main_argc_argv and the loader's TLS
#    entry points;
#  - -lc is the family's libc provider, recorded in NEEDED;
#  - the loader stub from the default directories makes the loader's tags
#    imports;
#  - the fork transform runs after every link that writes a module.
#
# UNSUPPORTED: system-windows

# RUN: rm -rf %t && split-file %s %t
# RUN: mkdir -p %t/bin %t/nobin %t/badbin %t/root/usr/lib/wasm32-linux-muslfirebox %t/root/usr/lib/wasm64-linux-muslfirebox
# RUN: ln -sf wasm-ld %t/bin/wasm32-unknown-linux-muslfirebox-ld
# RUN: ln -sf wasm-ld %t/bin/wasm64-unknown-linux-muslfirebox-ld
## A dialect name with no width in it stands in for the in-guest bare `ld`,
## which shares the inference (the wasm-host dispatch has no host coverage).
# RUN: ln -sf wasm-ld %t/bin/wasm-linux-muslfirebox-ld
# RUN: ln -sf wasm-ld %t/nobin/wasm32-unknown-linux-muslfirebox-ld
# RUN: ln -sf wasm-ld %t/badbin/wasm32-unknown-linux-muslfirebox-ld
## A stand-in fork transform that records its command line.
# RUN: cp %t/transform.sh %t/bin/fbx-transform && chmod +x %t/bin/fbx-transform
# RUN: cp %t/fail.sh %t/badbin/fbx-transform && chmod +x %t/badbin/fbx-transform
# RUN: cp %t/stub %t/root/usr/lib/wasm32-linux-muslfirebox/firebox-loader.stub
# RUN: cp %t/stub %t/root/usr/lib/wasm64-linux-muslfirebox/firebox-loader.stub

# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -mattr=+exception-handling %t/main.s -o %t/main.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/helper.s -o %t/helper.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/scrt1.s -o %t/scrt1.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/libc.s -o %t/libc.o
# RUN: wasm-ld -shared --experimental-pic --shared-memory %t/libc.o \
# RUN:   -o %t/root/usr/lib/wasm32-linux-muslfirebox/libc.musl-wasm32.so.1

## The executable: no warning, a PIE sharing an imported memory with the
## provider's maximum, NEEDED on the provider, the stub's tag imported, the
## entry and TLS points exported, then the fork transform.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root \
# RUN:   %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/prog.wasm 2>&1 | count 0
# RUN: obj2yaml %t/prog.wasm | FileCheck %s --check-prefix=EXE
# EXE:      Name:            dylink.0
# EXE:      Needed:
# EXE-NEXT:   - libc.musl-wasm32.so.1
# EXE:        Module:          env
# EXE-NEXT:   Field:           memory
# EXE-NEXT:   Kind:            MEMORY
# EXE-NEXT:   Memory:
# EXE-NEXT:     Flags:           [ HAS_MAX, IS_SHARED ]
# EXE-NEXT:     Minimum:
# EXE-NEXT:     Maximum:         0x10000
# EXE:        Field:           __c_longjmp
# EXE-NEXT:   Kind:            TAG
# EXE:      - Type:            EXPORT
# EXE:          - Name:            __tls_base
# EXE:          - Name:            __wasm_init_tls
# EXE:          - Name:            __main_argc_argv
# EXE:          - Name:            helper
# RUN: FileCheck %s --check-prefix=T32 < %t/bin/transform.log
# T32: {{.*}}prog.wasm --asyncify --no-inline=* -O2 -g -o {{.*}}prog.wasm

## -lc is the provider in any link that searches the multiarch directory,
## spelled as the muslfirebox driver spells its own link (firebox#4PH).
# RUN: wasm-ld --sysroot=%t/root -L%t/root/usr/lib/wasm32-linux-muslfirebox -pie \
# RUN:   --experimental-pic --shared-memory --import-memory %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/plain.wasm
# RUN: obj2yaml %t/plain.wasm | FileCheck %s --check-prefix=PLAINLC
# PLAINLC:      Needed:
# PLAINLC-NEXT:   - libc.musl-wasm32.so.1
## A link that does not search it has no libc.so to find.
# RUN: not wasm-ld -pie --experimental-pic --shared-memory --import-memory \
# RUN:   %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/nolc.wasm 2>&1 | FileCheck %s --check-prefix=NOLC
# NOLC: unable to find library -lc

## Without the stub in the default directories, the loader's tag is undefined.
# RUN: mv %t/root/usr/lib/wasm32-linux-muslfirebox/firebox-loader.stub %t/stub.away
# RUN: not %t/bin/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root \
# RUN:   %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/nostub.wasm 2>&1 | FileCheck %s --check-prefix=NOSTUB
# NOSTUB: undefined symbol: __c_longjmp
# RUN: mv %t/stub.away %t/root/usr/lib/wasm32-linux-muslfirebox/firebox-loader.stub

## -no-pie links the program -pie does (firebox#KGC): the loader supplies its
## memory and places it at an address the program itself fixes.
# RUN: cp %t/prog.wasm %t/pie.wasm
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -no-pie --sysroot=%t/root \
# RUN:   %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/prog.wasm
# RUN: cmp %t/pie.wasm %t/prog.wasm

## -static keeps wasm-ld's non-PIC executable (no memory import); a -r link
## makes no module and is not transformed; nor is an output that is not a
## regular file; -s strips the features section after the transform.
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -static %t/helper.o -o %t/nopie.wasm --no-entry --export=helper
# RUN: obj2yaml %t/nopie.wasm | FileCheck %s --check-prefix=NOPIE
# NOPIE-NOT: Field:           memory
# NOPIE:     - Type:            MEMORY
# RUN: rm -f %t/bin/transform.log
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -r %t/main.o %t/helper.o -o %t/r.o
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root %t/scrt1.o %t/main.o %t/helper.o -lc -o /dev/null
# RUN: not ls %t/bin/transform.log
# RUN: %t/bin/wasm32-unknown-linux-muslfirebox-ld -s --sysroot=%t/root %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/s.wasm
# RUN: FileCheck %s --check-prefix=STRIP < %t/bin/transform.log
# STRIP: {{.*}}s.wasm --asyncify --no-inline=* -O2 --strip-target-features -o {{.*}}s.wasm

## No transform: the link fails and leaves no module, as the driver's does.
# RUN: not env PATH=%t/nonexistent %t/nobin/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root \
# RUN:   %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/none.wasm 2>&1 | FileCheck %s --check-prefix=NOTOOL
# NOTOOL: error: fbx-transform not found: every Firebox Linux module is linked with the fork transform
# RUN: not ls %t/none.wasm
# RUN: not %t/badbin/wasm32-unknown-linux-muslfirebox-ld --sysroot=%t/root \
# RUN:   %t/scrt1.o %t/main.o %t/helper.o -lc -o %t/bad.wasm 2>&1 | FileCheck %s --check-prefix=BADTOOL
# BADTOOL: error: fork transform failed ({{.*}}fbx-transform exited 3): '{{.*}}bad.wasm' is not a program
# RUN: not ls %t/bad.wasm

## wasm64: the triple's linker needs no -m, and libtool's `$LD -r` of wasm64
## objects links; the provider, its maximum and the transform follow the width.
# RUN: llvm-mc -filetype=obj -triple=wasm64-unknown-unknown -mattr=+exception-handling %t/main.s -o %t/main64.o
# RUN: llvm-mc -filetype=obj -triple=wasm64-unknown-unknown %t/helper.s -o %t/helper64.o
# RUN: llvm-mc -filetype=obj -triple=wasm64-unknown-unknown %t/scrt1.s -o %t/scrt164.o
# RUN: llvm-mc -filetype=obj -triple=wasm64-unknown-unknown %t/libc.s -o %t/libc64.o
# RUN: wasm-ld -mwasm64 -shared --experimental-pic --shared-memory %t/libc64.o \
# RUN:   -o %t/root/usr/lib/wasm64-linux-muslfirebox/libc.musl-wasm64.so.1
# RUN: %t/bin/wasm64-unknown-linux-muslfirebox-ld -r %t/main64.o %t/helper64.o -o %t/r64.o
# RUN: rm -f %t/bin/transform.log
# RUN: %t/bin/wasm64-unknown-linux-muslfirebox-ld --sysroot=%t/root \
# RUN:   %t/scrt164.o %t/main64.o %t/helper64.o -lc -o %t/prog64.wasm 2>&1 | count 0
# RUN: obj2yaml %t/prog64.wasm | FileCheck %s --check-prefix=EXE64
# EXE64:      Needed:
# EXE64-NEXT:   - libc.musl-wasm64.so.1
# EXE64:        Field:           memory
# EXE64-NEXT:   Kind:            MEMORY
# EXE64-NEXT:   Memory:
# EXE64-NEXT:     Flags:           [ HAS_MAX, IS_SHARED, IS_64 ]
# EXE64-NEXT:     Minimum:
# EXE64-NEXT:     Maximum:         0x20000
# RUN: FileCheck %s --check-prefix=T64 < %t/bin/transform.log
# T64: {{.*}}prog64.wasm --asyncify --no-inline=* -O2 --enable-memory64 -g -o {{.*}}prog64.wasm

## A name without a width takes the first input's, an archive member's
## included; -m still wins.
# RUN: %t/bin/wasm-linux-muslfirebox-ld -r %t/main64.o %t/helper64.o -o %t/any64.o
# RUN: %t/bin/wasm-linux-muslfirebox-ld -r %t/main.o %t/helper.o -o %t/any32.o
# RUN: rm -f %t/libh64.a && llvm-ar rcs %t/libh64.a %t/helper64.o
# RUN: %t/bin/wasm-linux-muslfirebox-ld -r %t/libh64.a %t/main64.o -o %t/anyar64.o
# RUN: not %t/bin/wasm-linux-muslfirebox-ld -mwasm32 -r %t/main64.o -o %t/m.o 2>&1 \
# RUN:   | FileCheck %s --check-prefix=MWINS
# MWINS: main64.o: wasm32 object file can't be linked in wasm64 mode
## Plain wasm-ld is unchanged: no width inference.
# RUN: not wasm-ld -r %t/main64.o -o %t/plain64.o 2>&1 | FileCheck %s --check-prefix=PLAIN64
# PLAIN64: must specify -mwasm64 to process wasm64 object files

#--- transform.sh
#!/bin/sh
echo "$@" >> "$(dirname "$0")/transform.log"
#--- fail.sh
#!/bin/sh
exit 3
#--- stub
#STUB
__c_longjmp
__cpp_exception
#--- main.s
.tagtype __c_longjmp i32
.functype puts (i32) -> (i32)
.functype helper (i32) -> (i32)

.globl __main_argc_argv
__main_argc_argv:
  .functype __main_argc_argv (i32, i32) -> (i32)
  local.get 0
  call helper
  call puts
  end_function

.globl jump
jump:
  .functype jump (i32) -> ()
  local.get 0
  throw __c_longjmp
  end_function

.section .custom_section.target_features,"",@
.int8 3
.int8 43
.int8 7
.ascii "atomics"
.int8 43
.int8 11
.ascii "bulk-memory"
.int8 43
.int8 18
.ascii "exception-handling"
#--- scrt1.s
## The start file's part here: the entry point, calling main's bridge.
.functype __main_argc_argv (i32, i32) -> (i32)
.globl _start
_start:
  .functype _start () -> ()
  i32.const 0
  i32.const 0
  call __main_argc_argv
  drop
  end_function

.section .custom_section.target_features,"",@
.int8 2
.int8 43
.int8 7
.ascii "atomics"
.int8 43
.int8 11
.ascii "bulk-memory"
#--- helper.s
.globl helper
helper:
  .functype helper (i32) -> (i32)
  local.get 0
  end_function

.section .custom_section.target_features,"",@
.int8 2
.int8 43
.int8 7
.ascii "atomics"
.int8 43
.int8 11
.ascii "bulk-memory"
#--- libc.s
.globl puts
puts:
  .functype puts (i32) -> (i32)
  local.get 0
  end_function

.section .custom_section.target_features,"",@
.int8 2
.int8 43
.int8 7
.ascii "atomics"
.int8 43
.int8 11
.ascii "bulk-memory"
