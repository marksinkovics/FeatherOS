#!/usr/bin/env bash
# Builds llvm-ar, llvm-mc and the binary utilities (nm, objdump, objcopy, size, readobj, symbolizer, cxxfilt) for FeatherOS from deps/llvm against our libc and the LLVM runtime.
# usage: build_tools.sh <arch> <toolchain-bin> <out-dir>
# <out-dir> is build/<arch>/llvm-runtime's parent: it holds llvm-runtime/ and gets llvm-tools/ and the tool binaries.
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
HOST="$REPO_ROOT/build/llvm-host"
LLD="$OUT/llvm-tools"

[ -f "$RT/libc++.a" ] || {
    echo "build_tools.sh: no LLVM runtime in $RT (run build.sh llvm-runtime first)" >&2
    exit 1
}
[ -f "$OUT/src/libc/libfeatheros_c.a" ] || {
    echo "build_tools.sh: no libc in $OUT/src/libc (build first)" >&2
    exit 1
}

if [ ! -x "$HOST/bin/llvm-tblgen" ]; then
    cmake -G Ninja -S "$LLVM_SRC/llvm" -B "$HOST" -DCMAKE_BUILD_TYPE=Release \
        -DLLVM_TARGETS_TO_BUILD=X86 -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
        -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_DOCS=OFF -DLLVM_ENABLE_ZLIB=OFF \
        -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_TERMINFO=OFF
    ninja -C "$HOST" llvm-tblgen
fi

mkdir -p "$LLD"
case "$ARCH" in
    x86_64) triple=x86_64-unknown-none-elf ;;
    aarch64) triple=aarch64-unknown-none-elf ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

# LLVM names these libraries; our libc has everything in one archive.
mkdir -p "$LLD/stublibs"
for name in pthread pthreads m dl rt atomic c; do
    [ -f "$LLD/stublibs/lib$name.a" ] || "$BIN/llvm-ar" rc "$LLD/stublibs/lib$name.a"
done

stamp="$(
    {
        cat "$SCRIPT_DIR/llvm.patch" "$SCRIPT_DIR/cfg-tools.sh" "$SCRIPT_DIR/common.sh" \
            "$SCRIPT_DIR/build_tools.sh"
        "$BIN/clang" --version
    } | cksum
)"
if [ "$(cat "$LLD/configured.stamp" 2>/dev/null || true)" != "$stamp" ] \
    || [ ! -f "$LLD/build/build.ninja" ]; then
    rm -f "$LLD/configured.stamp"
    SWIFT_TOOLCHAIN_BIN="$BIN" "$SCRIPT_DIR/cfg-tools.sh" "$ARCH" "$BIN" "$OUT" "$HOST/bin"
    printf '%s\n' "$stamp" >"$LLD/configured.stamp"
fi

config="$LLD/build/include/llvm/Config/config.h"
if ! cmp -s "$SCRIPT_DIR/config/$ARCH/config.h" "$config"; then
    cp "$SCRIPT_DIR/config/$ARCH/config.h" "$config"
fi

# llvm-ranlib, llvm-strip, llvm-readelf and llvm-addr2line are the same binaries under other names.
TOOLS="llvm-ar llvm-mc llvm-nm llvm-objdump llvm-objcopy llvm-size llvm-readobj llvm-symbolizer llvm-cxxfilt"
# shellcheck disable=SC2086
SWIFT_TOOLCHAIN_BIN="$BIN" ninja -C "$LLD/build" $TOOLS
for tool in $TOOLS; do
    "$BIN/llvm-objcopy" --strip-all "$LLD/build/bin/$tool" "$OUT/$tool.new"
    mv "$OUT/$tool.new" "$OUT/$tool"
done
