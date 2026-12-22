#!/usr/bin/env bash
# Builds a C-only clang for FeatherOS from deps/llvm against our libc and the LLVM runtime.
# usage: build_clang.sh <arch> <toolchain-bin> <out-dir>
# <out-dir> is build/<arch>/llvm-runtime's parent: it holds llvm-runtime/ and gets clang-work/ and clang.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
# shellcheck source=tools/llvm/common.sh
source "$SCRIPT_DIR/common.sh"

ARCH="${1:?architecture}"
BIN="${2:?toolchain bin directory}"
OUT="${3:?build directory}"
LLVM_SRC="${LLVM_SRC:-$REPO_ROOT/deps/llvm}"
OUT="$(cd -- "$OUT" && pwd)"
RT="$OUT/llvm-runtime"
HOST="$REPO_ROOT/build/clang-host"
CLG="$OUT/clang-work"

[ -f "$RT/libc++.a" ] || {
    echo "build_clang.sh: no LLVM runtime in $RT (run build.sh llvm-runtime first)" >&2
    exit 1
}
[ -f "$OUT/src/libc/libfeatheros_c.a" ] || {
    echo "build_clang.sh: no libc in $OUT/src/libc (build first)" >&2
    exit 1
}

if [ ! -x "$HOST/bin/llvm-tblgen" ] || [ ! -x "$HOST/bin/clang-tblgen" ]; then
    cmake -G Ninja -S "$LLVM_SRC/llvm" -B "$HOST" -DCMAKE_BUILD_TYPE=Release \
        -DLLVM_ENABLE_PROJECTS=clang -DLLVM_TARGETS_TO_BUILD=X86 -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
        -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_DOCS=OFF -DLLVM_ENABLE_ZLIB=OFF \
        -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_TERMINFO=OFF
    ninja -C "$HOST" llvm-tblgen clang-tblgen
fi

mkdir -p "$CLG"
case "$ARCH" in
    x86_64) triple=x86_64-unknown-none-elf ;;
    aarch64) triple=aarch64-unknown-none-elf ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

# LLVM names these libraries; our libc has everything in one archive.
mkdir -p "$CLG/stublibs"
for name in pthread pthreads m dl rt atomic c; do
    [ -f "$CLG/stublibs/lib$name.a" ] || "$BIN/llvm-ar" rc "$CLG/stublibs/lib$name.a"
done

stamp="$(
    {
        cat "$SCRIPT_DIR/llvm.patch" "$SCRIPT_DIR/cfg-clang.sh" "$SCRIPT_DIR/common.sh" \
            "$SCRIPT_DIR/build_clang.sh"
        "$BIN/clang" --version
    } | cksum
)"
if [ "$(cat "$CLG/configured.stamp" 2>/dev/null || true)" != "$stamp" ] \
    || [ ! -f "$CLG/build/build.ninja" ]; then
    rm -f "$CLG/configured.stamp"
    SWIFT_TOOLCHAIN_BIN="$BIN" "$SCRIPT_DIR/cfg-clang.sh" "$ARCH" "$BIN" "$OUT" "$HOST/bin"
    printf '%s\n' "$stamp" >"$CLG/configured.stamp"
fi

config="$CLG/build/include/llvm/Config/config.h"
if ! cmp -s "$SCRIPT_DIR/config/$ARCH/config.h" "$config"; then
    cp "$SCRIPT_DIR/config/$ARCH/config.h" "$config"
fi

SWIFT_TOOLCHAIN_BIN="$BIN" ninja -C "$CLG/build" clang
"$BIN/llvm-objcopy" --strip-all "$CLG/build/bin/clang" "$OUT/clang.new"
mv "$OUT/clang.new" "$OUT/clang"
