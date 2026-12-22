#!/usr/bin/env bash
# Compiles and links one user program against LLVM's libc++ (build_runtime.sh's archives).
# usage: build_program.sh <arch> <toolchain-bin> <runtime-dir> <build-type> <source> <out.elf>
#                         <linker-script> <crt0.o> <libc.a>
set -euo pipefail

ARCH="$1" BIN="$2" RT="$3" TYPE="$4" SRC="$5" OUT="$6" LDS="$7" CRT0="$8" LIBC="$9"
REPO_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"

case "$ARCH" in
    x86_64)
        triple=x86_64-unknown-none-elf
        arch_flags=(-mno-red-zone)
        ;;
    aarch64)
        triple=aarch64-unknown-none-elf
        arch_flags=(-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small)
        ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac
if [ "$TYPE" = Release ]; then
    opt=(-O2)
else
    opt=(-O0 -g)
fi

object="$OUT.o"
"$BIN/clang++" --target="$triple" -DARCH_"$ARCH" -std=gnu++23 "${opt[@]}" -ffreestanding \
    -fno-builtin -fno-exceptions -fno-rtti -fno-stack-protector -fpie "${arch_flags[@]}" \
    -Wall -Wextra -Werror -nostdlibinc -nostdinc++ -I "$REPO_ROOT/src" \
    -isystem "$RT/rt/include/c++/v1" -isystem "$REPO_ROOT/src/libc/include" \
    -MD -MF "$OUT.d" -MT "$OUT" -c "$SRC" -o "$object"
"$BIN/ld.lld" -pie --no-dynamic-linker -z text -T "$LDS" -e _start --build-id=none \
    -z max-page-size=0x1000 --no-dependent-libraries -o "$OUT" "$CRT0" "$object" \
    "$RT/libc++.a" "$RT/libc++abi.a" "$LIBC" "$RT/libclang_rt.builtins.a"
