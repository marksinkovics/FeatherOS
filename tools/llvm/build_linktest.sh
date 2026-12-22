#!/usr/bin/env bash
# Compiles the two objects the lld smoke case links on the device, with the pinned clang.
# usage: build_linktest.sh <arch> <toolchain-bin> <out-dir>   (objects go to <out-dir>/linktest)
set -euo pipefail

REPO_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
ARCH="${1:?architecture}"
BIN="${2:?toolchain bin directory}"
OUT="${3:?build directory}/linktest"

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

mkdir -p "$OUT"
for name in main helper; do
    "$BIN/clang" --target="$triple" -O1 -ffreestanding -fno-builtin -fno-stack-protector -fpie \
        "${arch_flags[@]}" -Wall -Wextra -Werror -nostdlibinc \
        -isystem "$REPO_ROOT/src/libc/include" -c "$REPO_ROOT/tools/llvm/linktest/$name.c" \
        -o "$OUT/$name.o"
done
