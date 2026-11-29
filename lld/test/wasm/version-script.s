# FIREBOX PATCH (firebox#4AK): --version-script. On wasm a script decides what
# the output exports: a symbol it makes local is hidden (not exported, bound
# locally), one it makes global keeps its export. Version node names have no
# wasm equivalent (dylink.0 has no version tables; the loader binds by name),
# so they are parsed and dropped; a symbol defined AT a version of the script
# (`name@VER`) cannot be honored and is an error. Grammar and precedence are
# ELF lld's: exact names first, then wildcards (the last node wins), then `*`.

# RUN: rm -rf %t && split-file %s %t
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %t/lib.s -o %t/lib.o

## No script: every default-visibility definition is exported.
# RUN: wasm-ld -shared --experimental-pic %t/lib.o -o %t/plain.so
# RUN: obj2yaml %t/plain.so | FileCheck %s --check-prefix=PLAIN
# PLAIN:      Exports:
# PLAIN-DAG:    Name: pub1
# PLAIN-DAG:    Name: pub2
# PLAIN-DAG:    Name: priv
# PLAIN-DAG:    Name: _ZN2ns3fooEv
# PLAIN-DAG:    Name: data

## OpenSSL's and zlib's shape: named nodes, a parent, `local: *`, comments.
# RUN: wasm-ld -shared --experimental-pic %t/lib.o -o %t/named.so --version-script=%t/named.map
# RUN: obj2yaml %t/named.so | FileCheck %s --check-prefix=NAMED
# NAMED:      Exports:
# NAMED-NOT:    Name: priv
# NAMED-NOT:    Name: _ZN2ns3fooEv
# NAMED-DAG:    Name: pub1
# NAMED-DAG:    Name: pub2
# NAMED-DAG:    Name: data
# NAMED-DAG:    Name: __wasm_call_ctors
# NAMED:      - Type:

## Libtool's spelling (single dash, separate argument), an anonymous node.
# RUN: wasm-ld -shared --experimental-pic %t/lib.o -o %t/anon.so -version-script %t/anon.map
# RUN: obj2yaml %t/anon.so | FileCheck %s --check-prefix=ANON
# ANON:      Exports:
# ANON-NOT:    Name: pub2
# ANON-NOT:    Name: data
# ANON-NOT:    Name: priv
# ANON-DAG:    Name: pub1
# ANON-DAG:    Name: _ZN2ns3fooEv
# ANON:      - Type:

## A hidden symbol's references bind locally: priv is not imported through
## the GOT, and pub2's call to it is direct.
# RUN: obj2yaml %t/named.so | FileCheck %s --check-prefix=NOGOT
# NOGOT-NOT: GOT.func

## An exact global outranks a wildcard local, and a later node's wildcard an
## earlier one's.
# RUN: wasm-ld -shared --experimental-pic %t/lib.o -o %t/prec.so --version-script=%t/prec.map
# RUN: obj2yaml %t/prec.so | FileCheck %s --check-prefix=PREC
# PREC:      Exports:
# PREC-NOT:    Name: pub2
# PREC-DAG:    Name: pub1
# PREC-DAG:    Name: priv
# PREC:      - Type:

## Explicit --export still exports (it is the module's shape, not a symbol's
## visibility).
# RUN: wasm-ld -shared --experimental-pic %t/lib.o -o %t/exp.so --version-script=%t/named.map --export=priv
# RUN: obj2yaml %t/exp.so | FileCheck %s --check-prefix=EXP
# EXP: Name: priv

## GNU ld accepts a name nothing defines; --no-undefined-version refuses it.
# RUN: wasm-ld -shared --experimental-pic %t/lib.o -o %t/u.so --version-script=%t/undef.map 2>&1 | count 0
# RUN: not wasm-ld -shared --experimental-pic %t/lib.o -o %t/u.so --version-script=%t/undef.map \
# RUN:   --no-undefined-version 2>&1 | FileCheck %s --check-prefix=UNDEFVER
# UNDEFVER: error: version script assignment of 'version 'V1'' to symbol 'nothere' failed: symbol not defined

## Reassigning an exact name warns, as in ELF lld.
# RUN: wasm-ld -shared --experimental-pic %t/lib.o -o %t/r.so --version-script=%t/reassign.map 2>&1 \
# RUN:   | FileCheck %s --check-prefix=REASSIGN
# REASSIGN: warning: attempt to reassign symbol 'pub1' of version 'V1' to local

## Symbol versioning proper has no wasm form.
# RUN: llc -filetype=obj %t/symver.ll -o %t/symver.o
# RUN: not wasm-ld -shared --experimental-pic %t/symver.o -o %t/sv.so --version-script=%t/named.map 2>&1 \
# RUN:   | FileCheck %s --check-prefix=SYMVER
# SYMVER: error: {{.*}}symver.o: old@VERS_1.0 defines a symbol at version VERS_1.0, but wasm has no symbol versioning
## Without a script naming that version the name is an ordinary one.
# RUN: wasm-ld -shared --experimental-pic %t/symver.o -o %t/sv.so --version-script=%t/anon.map

## Malformed scripts, and -r.
# RUN: not wasm-ld -shared --experimental-pic %t/lib.o -o %t/x.so --version-script=%t/bad1.map 2>&1 \
# RUN:   | FileCheck %s --check-prefix=BAD1
# BAD1: error: {{.*}}bad1.map:2: ; expected, but got }
# RUN: not wasm-ld -shared --experimental-pic %t/lib.o -o %t/x.so --version-script=%t/bad2.map 2>&1 \
# RUN:   | FileCheck %s --check-prefix=BAD2
# BAD2: error: {{.*}}bad2.map:{{[0-9]+}}: unexpected EOF in version node
# RUN: not wasm-ld -shared --experimental-pic %t/lib.o -o %t/x.so --version-script=%t/bad3.map 2>&1 \
# RUN:   | FileCheck %s --check-prefix=BAD3
# BAD3: error: {{.*}}bad3.map:1: unknown language in extern: "Rust"
# RUN: not wasm-ld -r %t/lib.o -o %t/x.o --version-script=%t/named.map 2>&1 \
# RUN:   | FileCheck %s --check-prefix=RELOC
# RELOC: error: -r and --version-script may not be used together

#--- lib.s
.functype priv () -> (i32)

.globl pub1
pub1:
  .functype pub1 () -> (i32)
  i32.const 1
  end_function

.globl pub2
pub2:
  .functype pub2 () -> (i32)
  call priv
  end_function

.globl priv
priv:
  .functype priv () -> (i32)
  i32.const 3
  end_function

.globl _ZN2ns3fooEv
_ZN2ns3fooEv:
  .functype _ZN2ns3fooEv () -> ()
  end_function

.section .data.data,"",@
.globl data
data:
  .int32 7
  .size data, 4

#--- named.map
/* OpenSSL-style */
VERS_1.0 {
  global:
    pub1;
    data;   # trailing comment
  local: *;
};
VERS_1.1 {
  global: pub2;
} VERS_1.0;

#--- anon.map
{ global: pub1; extern "C++" { ns::*; }; local: *; };

#--- prec.map
V1 { global: pub1; priv; local: pub*; };
V2 { local: p*; global: pr*; };

#--- undef.map
V1 { global: pub1; nothere; };

#--- reassign.map
V1 { global: pub1; };
V2 { local: pub1; };

#--- symver.ll
target triple = "wasm32-unknown-unknown"
define void @"old@VERS_1.0"() {
  ret void
}

#--- bad1.map
V1 { global: pub1
};

#--- bad2.map
V1 { global: pub1;

#--- bad3.map
V1 { extern "Rust" { foo; }; };
