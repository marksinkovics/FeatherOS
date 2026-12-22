#!/usr/bin/env bash
# Builds LLVM's libc++, libc++abi and compiler-rt builtins for FeatherOS user space.
# usage: build_runtime.sh <arch> <toolchain-bin> <out-dir>
# Writes <out-dir>/{libc++.a,libc++abi.a,libclang_rt.builtins.a}. The sources are deps/llvm
# (build.sh fetches and patches them). A stamp of the patch, this script and the toolchain
# decides whether CMake runs again; the inner ninja is always incremental.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
# shellcheck source=tools/llvm/common.sh
source "$SCRIPT_DIR/common.sh"

ARCH="${1:?architecture}"
TOOLCHAIN_BIN="${2:?toolchain bin directory}"
OUT_DIR="${3:?output directory}"
LLVM_SRC="${LLVM_SRC:-$REPO_ROOT/deps/llvm}"

[ -d "$LLVM_SRC/runtimes" ] || {
    echo "build_runtime.sh: no LLVM sources in $LLVM_SRC (run build.sh first)" >&2
    exit 1
}

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd -- "$OUT_DIR" && pwd)"
RT_DIR="$OUT_DIR/rt"
CRT_DIR="$OUT_DIR/crt"
TOOLCHAIN_FILE="$OUT_DIR/toolchain.cmake"

write_toolchain_file "$ARCH" "$TOOLCHAIN_BIN" "$TOOLCHAIN_FILE"

stamp="$(
    {
        cat "$SCRIPT_DIR/llvm.patch" "$SCRIPT_DIR/build_runtime.sh" "$SCRIPT_DIR/common.sh"
        "$TOOLCHAIN_BIN/clang" --version
    } | cksum
)"
stamp_file="$OUT_DIR/configured.stamp"
if [ "$(cat "$stamp_file" 2>/dev/null || true)" != "$stamp" ] || [ ! -f "$RT_DIR/build.ninja" ] \
    || [ ! -f "$CRT_DIR/build.ninja" ]; then
    rm -f "$stamp_file"
    cmake -G Ninja -S "$LLVM_SRC/runtimes" -B "$RT_DIR" \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN_FILE" -DCMAKE_BUILD_TYPE=Release \
        -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi" \
        -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_DOCS=OFF \
        -DLIBCXXABI_SHARED_OUTPUT_NAME=c++abi_shared -DLIBCXX_SHARED_OUTPUT_NAME=c++_shared \
        -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXX_ENABLE_STATIC=ON \
        -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_STATIC=ON \
        -DLIBCXX_ENABLE_LOCALIZATION=OFF -DLIBCXX_ENABLE_WIDE_CHARACTERS=OFF \
        -DLIBCXX_ENABLE_EXCEPTIONS=OFF -DLIBCXX_ENABLE_RTTI=OFF -DLIBCXXABI_ENABLE_EXCEPTIONS=OFF \
        -DLIBCXX_ENABLE_THREADS=ON -DLIBCXXABI_ENABLE_THREADS=ON \
        -DLIBCXX_ENABLE_FILESYSTEM=OFF -DLIBCXX_ENABLE_RANDOM_DEVICE=ON \
        -DLIBCXX_ENABLE_UNICODE=OFF -DLIBCXX_ENABLE_TIME_ZONE_DATABASE=OFF \
        -DLIBCXX_ENABLE_MONOTONIC_CLOCK=ON -DLIBCXX_HAS_PTHREAD_API=ON \
        -DLIBCXXABI_USE_LLVM_UNWINDER=OFF -DLIBCXX_HAS_MUSL_LIBC=OFF \
        -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF \
        -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_USE_COMPILER_RT=ON -DLIBCXXABI_USE_COMPILER_RT=ON \
        -DCMAKE_CXX_COMPILER_WORKS=ON -DCMAKE_C_COMPILER_WORKS=ON
    cmake -G Ninja -S "$LLVM_SRC/compiler-rt/lib/builtins" -B "$CRT_DIR" \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN_FILE" -DCMAKE_BUILD_TYPE=Release \
        -DLLVM_DIR="$LLVM_SRC/llvm/cmake/modules" -DCOMPILER_RT_BAREMETAL_BUILD=ON -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON \
        -DCOMPILER_RT_EXCLUDE_ATOMIC_BUILTIN=ON -DCOMPILER_RT_BUILTINS_ENABLE_PIC=ON \
        -DCOMPILER_RT_INCLUDE_TESTS=OFF -DCOMPILER_RT_ENABLE_WERROR=OFF \
        -DCMAKE_CXX_COMPILER_WORKS=ON -DCMAKE_C_COMPILER_WORKS=ON
    printf '%s\n' "$stamp" >"$stamp_file"
fi

ninja -C "$RT_DIR" cxx_static cxxabi_static
ninja -C "$CRT_DIR"

cp "$RT_DIR/lib/libc++.a" "$OUT_DIR/libc++.a.new"
cp "$RT_DIR/lib/libc++abi.a" "$OUT_DIR/libc++abi.a.new"
# Our libc owns these three.
"$TOOLCHAIN_BIN/llvm-ar" d "$OUT_DIR/libc++abi.a.new" cxa_guard.cpp.obj cxa_virtual.cpp.obj \
    stdlib_new_delete.cpp.obj
cp "$CRT_DIR/lib/generic/libclang_rt.builtins-$ARCH.a" "$OUT_DIR/libclang_rt.builtins.a.new"
for name in libc++.a libc++abi.a libclang_rt.builtins.a; do
    if ! cmp -s "$OUT_DIR/$name.new" "$OUT_DIR/$name" 2>/dev/null; then
        mv "$OUT_DIR/$name.new" "$OUT_DIR/$name"
    else
        rm -f "$OUT_DIR/$name.new"
    fi
done
