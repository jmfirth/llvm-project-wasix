# FIREBOX PATCH (firebox#CTX, #B16): `-soname` is the wasm analog of ELF
# DT_SONAME. A module linked against a shared object carrying one records it in
# its dylink.0 NEEDED, and the input's filename when it carries none (upstream
# behavior, unchanged). In a Linux link it is the module name of the standard
# name section; a legacy library has a `firebox.soname` custom section.

# RUN: rm -rf %t.dir && mkdir -p %t.dir/named %t.dir/plain %t.dir/stripped
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown -o %t.o %s
# RUN: llvm-mc -filetype=obj -triple=wasm32-unknown-unknown %p/Inputs/ret32.s -o %t.ret32.o

# The provider: linked under the development name, carrying its real name.
# RUN: wasm-ld -shared --experimental-pic -soname=libret32-g0123456789abcdef.so \
# RUN:   -o %t.dir/named/libret32.so %t.ret32.o
# RUN: obj2yaml %t.dir/named/libret32.so | FileCheck %s --check-prefix=PROVIDER
# --strip-all keeps it: it is linking semantics, not debug information.
# RUN: wasm-ld -shared --experimental-pic --strip-all -soname=libret32-g0123456789abcdef.so \
# RUN:   -o %t.dir/stripped/libret32.so %t.ret32.o
# RUN: obj2yaml %t.dir/stripped/libret32.so | FileCheck %s --check-prefix=PROVIDER
# The control: the same object with no soname.
# RUN: wasm-ld -shared --experimental-pic -o %t.dir/plain/libret32.so %t.ret32.o
# RUN: obj2yaml %t.dir/plain/libret32.so | FileCheck %s --check-prefix=PLAIN-PROVIDER

# `-l` through the search path binds the soname, not the file found.
# RUN: wasm-ld -shared --experimental-pic -o %t.named-l.so %t.o -L%t.dir/named -lret32
# RUN: obj2yaml %t.named-l.so | FileCheck %s --check-prefix=BINDS-SONAME
# So does naming the file by path, and so does the stripped provider.
# RUN: wasm-ld -shared --experimental-pic -o %t.named-path.so %t.o %t.dir/named/libret32.so
# RUN: obj2yaml %t.named-path.so | FileCheck %s --check-prefix=BINDS-SONAME
# RUN: wasm-ld -shared --experimental-pic -o %t.stripped-l.so %t.o -L%t.dir/stripped -lret32
# RUN: obj2yaml %t.stripped-l.so | FileCheck %s --check-prefix=BINDS-SONAME
# A PIE main binds it the same way.
# RUN: wasm-ld -pie --experimental-pic --no-entry -o %t.named.wasm %t.o -L%t.dir/named -lret32
# RUN: obj2yaml %t.named.wasm | FileCheck %s --check-prefix=BINDS-SONAME

# Without a soname, NEEDED is the input's filename: upstream behavior, unchanged.
# RUN: wasm-ld -shared --experimental-pic -o %t.plain-l.so %t.o -L%t.dir/plain -lret32
# RUN: obj2yaml %t.plain-l.so | FileCheck %s --check-prefix=BINDS-FILENAME

# A malformed section is an error, never a silent fallback to the filename.
# RUN: cp %t.dir/named/libret32.so %t.bad.so
# RUN: %python -c "import sys; p=sys.argv[1]; d=bytearray(open(p,'rb').read()); i=d.rindex(b'firebox.soname')+len(b'firebox.soname'); d[i]=0x7f; open(p,'wb').write(bytes(d))" %t.bad.so
# RUN: not wasm-ld -shared --experimental-pic -o %t.bad-consumer.so %t.o %t.bad.so 2>&1 \
# RUN:   | FileCheck %s --check-prefix=MALFORMED

## The Linux family. The SONAME is the module name, which --strip-all and
## llvm-strip keep while they drop the other names.
# RUN: rm -rf %t.linux && mkdir -p %t.linux/named %t.linux/stripped %t.linux/post %t.linux/plain
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -soname=libret32.so.1 -o %t.linux/named/libret32.so %t.ret32.o
# RUN: obj2yaml %t.linux/named/libret32.so | FileCheck %s --check-prefixes=MODNAME,FUNCNAMES
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -soname=libret32.so.1 --strip-all -o %t.linux/stripped/libret32.so %t.ret32.o
# RUN: llvm-strip %t.linux/named/libret32.so -o %t.linux/post/libret32.so
# RUN: llvm-objdump -s -j name %t.linux/stripped/libret32.so | FileCheck %s --check-prefix=ONLYNAME
# RUN: llvm-objdump -s -j name %t.linux/post/libret32.so | FileCheck %s --check-prefix=ONLYNAME
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -o %t.linux/plain/libret32.so %t.ret32.o
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -o %t.l1.so %t.o -L%t.linux/named -lret32
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -o %t.l2.so %t.o -L%t.linux/stripped -lret32
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -o %t.l3.so %t.o -L%t.linux/post -lret32
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -o %t.l4.so %t.o %t.dir/named/libret32.so
# RUN: obj2yaml %t.l1.so | FileCheck %s --check-prefix=BINDS-MODNAME
# RUN: obj2yaml %t.l2.so | FileCheck %s --check-prefix=BINDS-MODNAME
# RUN: obj2yaml %t.l3.so | FileCheck %s --check-prefix=BINDS-MODNAME
## The old section still answers.
# RUN: obj2yaml %t.l4.so | FileCheck %s --check-prefix=BINDS-SONAME
## Linked without -soname and renamed: the file name, as on Linux.
# RUN: mv %t.linux/plain/libret32.so %t.linux/plain/libother.so
# RUN: wasm-ld --firebox-linux -shared --experimental-pic -o %t.l5.so %t.o -L%t.linux/plain -lother
# RUN: obj2yaml %t.l5.so | FileCheck %s --check-prefix=BINDS-RENAMED

# MODNAME-NOT: firebox.soname
# MODNAME:     Name: name
# FUNCNAMES:   FunctionNames:
# ONLYNAME:      Contents of section name:
# ONLYNAME-NEXT: {{[0-9a-f]+}} 000e0d6c 69627265 7433322e 736f2e31
# ONLYNAME-NOT:  {{[0-9a-f]+}} {{[0-9a-f]+}}
# BINDS-MODNAME:      Needed:
# BINDS-MODNAME-NEXT:   - libret32.so.1
# BINDS-RENAMED:      Needed:
# BINDS-RENAMED-NEXT:   - libother.so

.globl foo

.functype ret32 (f32) -> (i32)

foo:
  .functype foo (f32) -> (i32)
  local.get 0
  call ret32
  end_function

# PROVIDER:      Name:            firebox.soname
# PROVIDER-NEXT: Payload:         1D6C696272657433322D67303132333435363738396162636465662E736F

# PLAIN-PROVIDER-NOT: firebox.soname

# BINDS-SONAME:      Name:            dylink.0
# BINDS-SONAME:      Needed:
# BINDS-SONAME-NEXT:   - libret32-g0123456789abcdef.so
# BINDS-SONAME-NEXT: - Type:
# BINDS-SONAME-NOT:  firebox.soname

# BINDS-FILENAME:      Name:            dylink.0
# BINDS-FILENAME:      Needed:
# BINDS-FILENAME-NEXT:   - libret32.so
# BINDS-FILENAME-NEXT: - Type:

# MALFORMED: malformed firebox.soname section
