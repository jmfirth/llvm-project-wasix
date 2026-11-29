# FIREBOX PATCH (firebox#B16 R4a): wasm-ld records every link of a recipe
# build, a failed one included, and how each name it looked up resolved
# (the grammar is above beginLinkRecord in lld/wasm/Driver.cpp).
# RUN: split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/main.s -o %t/main.o
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/foo.s -o %t/foo.o
# RUN: rm -f %t/lib.a && llvm-ar rcs %t/lib.a %t/foo.o
# RUN: rm -rf %t/b && mkdir -p %t/b/b1/links %t/b/b2/links %t/b/b3/links %t/b/b4/links %t/b/b5/links
## R4b's bracket writes <build>/begin and points FIREBOX_LINK_RECORD_DIR at
## <build>/links; a record is written only when ../begin names the build.
# RUN: printf 'firebox-build-begin 1\nbuild b1\n' > %t/b/b1/begin
# RUN: printf 'firebox-build-begin 1\nbuild b2\n' > %t/b/b2/begin
# RUN: printf 'firebox-build-begin 1\nbuild b3\n' > %t/b/b3/begin
# RUN: printf 'firebox-build-begin 1\nbuild b4\n' > %t/b/b4/begin
# RUN: printf 'firebox-build-begin 1\nbuild another\n' > %t/b/b5/begin

## Without a build id, or with a ../begin that names another build (a guest
## that does not see the host's directory), nothing is recorded.
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b1/links FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   wasm-ld %t/main.o %t/lib.a -o %t/none.wasm
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b5/links FIREBOX_LINK_BUILD_ID=b5 FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   wasm-ld %t/main.o %t/lib.a -o %t/none.wasm
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b6/links FIREBOX_LINK_BUILD_ID=b6 FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   wasm-ld %t/main.o %t/lib.a -o %t/none.wasm
# RUN: find %t/b -path '*/links/*' -type f | count 0

## A failed link (a configure probe for foo, say) is recorded: status failed,
## no output, and foo looked up and never resolved.
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b1/links FIREBOX_LINK_BUILD_ID=b1 FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   not wasm-ld %t/main.o -o %t/fail.wasm 2>&1 | FileCheck --check-prefix=ERR %s
# ERR: undefined symbol: foo
# RUN: cat %t/b/b1/links/b1/*.rec | FileCheck --check-prefix=FAILED %s
# FAILED:      firebox-link-record 3
# FAILED-NEXT: build b1
# FAILED-NEXT: link {{[0-9a-f]+$}}
# FAILED-NEXT: package p
# FAILED-NEXT: writer {{[0-9a-f]+}} {{.*}}
# FAILED-NEXT: version LLD {{.*}}
# FAILED-NEXT: status failed
# FAILED-NEXT: output none
# FAILED-NEXT: input {{[0-9a-f]+}} {{.*}}main.o
# FAILED-NEXT: name undefined __wasm_call_dtors
# FAILED-NEXT: name obj=0 _start
# FAILED-NEXT: name weak bar
# FAILED-NEXT: name undefined foo
# FAILED-NEXT: end 5 {{[0-9a-f]+$}}
# RUN: not ls %t/b/b1/links/b1/*.link

## A successful link: the archive on the line, the member it extracted, foo
## resolved to that member, bar still weak, and each input's defined names in
## a sidecar named by its bytes.
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b2/links FIREBOX_LINK_BUILD_ID=b2 FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   wasm-ld %t/main.o %t/lib.a -o %t/ok.wasm
# RUN: cat %t/b/b2/links/b2/*.rec | FileCheck --check-prefix=OK %s
# OK:      status ok
# OK-NEXT: output {{[0-9a-f]+$}}
# OK-NEXT: input {{[0-9a-f]+}} {{.*}}main.o
# OK-NEXT: input {{[0-9a-f]+}} {{.*}}lib.a(foo.o)
# OK-NEXT: archive {{[0-9a-f]+}} {{.*}}lib.a
# OK-NEXT: name undefined __wasm_call_dtors
# OK-NEXT: name obj=0 _start
# OK-NEXT: name weak bar
# OK-NEXT: name member=0:1 foo
# OK-NEXT: end 7 {{[0-9a-f]+$}}
# RUN: cat %t/b/b2/links/defines/* | FileCheck --check-prefix=DEFS %s
# DEFS-DAG: {{^}}_start{{$}}
# DEFS-DAG: {{^}}foo{{$}}
# DEFS-DAG: {{^}}end 1 {{[0-9a-f]+$}}
# DEFS-NOT: bar

## A library the search does not find (an AC_CHECK_LIB probe).
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b3/links FIREBOX_LINK_BUILD_ID=b3 FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   not wasm-ld %t/main.o -lnosuch -L%t -o %t/lib.wasm 2>&1 | FileCheck --check-prefix=ERRL %s
# ERRL: unable to find library -lnosuch
# RUN: cat %t/b/b3/links/b3/*.rec | FileCheck --check-prefix=MISSING %s
# MISSING: status failed
# MISSING: missing -lnosuch

## An info-only invocation is no link: same exit status, nothing recorded.
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b4/links FIREBOX_LINK_BUILD_ID=b4 FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   wasm-ld --help %t/main.o | FileCheck --check-prefix=HELP %s
# HELP: OVERVIEW: LLVM Linker
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b4/links FIREBOX_LINK_BUILD_ID=b4 FIREBOX_LINK_RECORD_PACKAGE=p \
# RUN:   wasm-ld --version %t/main.o | FileCheck --check-prefix=VERSION %s
# VERSION: LLD
# RUN: not ls %t/b/b4/links/b4

## A recipe build that names no package is refused.
# RUN: env FIREBOX_LINK_RECORD_DIR=%t/b/b4/links FIREBOX_LINK_BUILD_ID=b4 \
# RUN:   not wasm-ld %t/main.o %t/lib.a -o %t/nopkg.wasm 2>&1 | FileCheck --check-prefix=NOPKG %s
# NOPKG: FIREBOX_LINK_RECORD_PACKAGE must name the recipe's package

#--- main.s
.functype foo () -> ()
.functype bar () -> ()
.weak bar

.globl _start
_start:
    .functype _start () -> ()
    call foo
    call bar
    end_function

#--- foo.s
.globl foo
foo:
    .functype foo () -> ()
    end_function
