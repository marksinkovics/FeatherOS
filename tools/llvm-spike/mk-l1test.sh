#!/bin/bash
# usage: mk-l1test.sh <arch> [src] [name]
A=$1; SRC=${2:-src/user/l1test.cpp}; NAME=${3:-l1test}
W=/Users/marksinkovics/workspace/workspace_os/FeatherOS/.claude/worktrees/agent-a0fcef99ace0d1af9
S=/private/tmp/claude-501/s/497483322110/scratchpad/spike-l1
TC=$HOME/Library/Developer/Toolchains/swift-6.4.2-RELEASE.xctoolchain/usr/bin
if [ $A = x86_64 ]; then T=x86_64-unknown-none-elf; X="-mno-red-zone"; else T=aarch64-unknown-none-elf; X=""; fi
cd $W
mkdir -p $S/out-$A
$TC/clang++ --target=$T -DARCH_$A -std=gnu++23 -O0 -g -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-stack-protector -fpie $X -nostdlibinc -nostdinc++ \
  -I src -isystem $S/build-rt-$A/include/c++/v1 -isystem src/libc/include -c $SRC -o $S/out-$A/$NAME.o || exit 1
LIBC=build/$A/src/libc/libfeatheros_c.a
CRT0=build/$A/src/libc/CMakeFiles/featheros_crt0.dir/start.cpp.obj
$TC/ld.lld -pie --no-dynamic-linker -z text -T src/user/linker_$A.ld -e _start --build-id=none -z max-page-size=0x1000 \
  --no-dependent-libraries -o $S/out-$A/$NAME-$A.elf $CRT0 $S/out-$A/$NAME.o $S/build-rt-$A/lib/libc++.a $S/build-rt-$A/lib/libc++abi-fos.a $LIBC $S/build-crt-$A/libclang_rt.builtins-$A.a ${EXTRA_LIBS}
