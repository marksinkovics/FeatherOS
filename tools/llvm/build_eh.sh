#!/usr/bin/env bash
# Builds libfeatheros_eh.a: LLVM's libunwind and the exception and RTTI members of libc++abi,
# compiled with exceptions and RTTI on, for programs built with -fexceptions -frtti.
# usage: build_eh.sh <arch> <toolchain-bin> <out-dir>
# Writes <out-dir>/libfeatheros_eh.a. Our libcxx provides std::exception, terminate, type_info,
# the stdexcept classes and the other std:: parts, so those libc++abi members are left out.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
# shellcheck source=tools/llvm/common.sh
source "$SCRIPT_DIR/common.sh"

ARCH="${1:?architecture}"
TOOLCHAIN_BIN="${2:?toolchain bin directory}"
OUT_DIR="${3:?output directory}"
LLVM_SRC="${LLVM_SRC:-$REPO_ROOT/deps/llvm}"

[ -d "$LLVM_SRC/libunwind" ] || {
    echo "build_eh.sh: no LLVM sources in $LLVM_SRC (run build.sh first)" >&2
    exit 1
}

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd -- "$OUT_DIR" && pwd)"
EH_DIR="$OUT_DIR/eh"
TOOLCHAIN_FILE="$OUT_DIR/toolchain-eh.cmake"
write_toolchain_file "$ARCH" "$TOOLCHAIN_BIN" "$TOOLCHAIN_FILE"

stamp="$(
    {
        cat "$SCRIPT_DIR/llvm.patch" "$SCRIPT_DIR/build_eh.sh" "$SCRIPT_DIR/common.sh"
        "$TOOLCHAIN_BIN/clang" --version
    } | cksum
)"
stamp_file="$OUT_DIR/eh-configured.stamp"
if [ "$(cat "$stamp_file" 2>/dev/null || true)" != "$stamp" ] || [ ! -f "$EH_DIR/build.ninja" ]; then
    rm -f "$stamp_file"
    cmake -G Ninja -S "$LLVM_SRC/runtimes" -B "$EH_DIR" \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN_FILE" -DCMAKE_BUILD_TYPE=Release \
        -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi;libunwind" \
        -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_DOCS=OFF \
        -DLIBUNWIND_SHARED_OUTPUT_NAME=unwind_shared -DLIBCXXABI_SHARED_OUTPUT_NAME=c++abi_shared -DLIBCXX_SHARED_OUTPUT_NAME=c++_shared \
        -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXX_ENABLE_STATIC=ON \
        -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_STATIC=ON \
        -DLIBUNWIND_ENABLE_SHARED=OFF -DLIBUNWIND_ENABLE_STATIC=ON \
        -DLIBCXX_ENABLE_LOCALIZATION=OFF -DLIBCXX_ENABLE_WIDE_CHARACTERS=OFF \
        -DLIBCXX_ENABLE_EXCEPTIONS=ON -DLIBCXX_ENABLE_RTTI=ON -DLIBCXXABI_ENABLE_EXCEPTIONS=ON -DLIBCXXABI_NON_DEMANGLING_TERMINATE=ON \
        -DLIBCXX_ENABLE_THREADS=ON -DLIBCXXABI_ENABLE_THREADS=ON \
        -DLIBUNWIND_ENABLE_THREADS=OFF -DLIBUNWIND_IS_BAREMETAL=ON \
        -DLIBUNWIND_ENABLE_CROSS_UNWINDING=OFF -DLIBUNWIND_USE_COMPILER_RT=ON \
        -DLIBCXX_ENABLE_FILESYSTEM=OFF -DLIBCXX_ENABLE_RANDOM_DEVICE=ON \
        -DLIBCXX_ENABLE_UNICODE=OFF -DLIBCXX_ENABLE_TIME_ZONE_DATABASE=OFF \
        -DLIBCXX_ENABLE_MONOTONIC_CLOCK=ON -DLIBCXX_HAS_PTHREAD_API=ON \
        -DLIBCXXABI_USE_LLVM_UNWINDER=ON -DLIBCXX_HAS_MUSL_LIBC=OFF \
        -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF \
        -DLIBUNWIND_INCLUDE_TESTS=OFF \
        -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_USE_COMPILER_RT=ON -DLIBCXXABI_USE_COMPILER_RT=ON \
        -DCMAKE_CXX_COMPILER_WORKS=ON -DCMAKE_C_COMPILER_WORKS=ON
    printf '%s\n' "$stamp" >"$stamp_file"
fi

ninja -C "$EH_DIR" cxxabi_static unwind_static

# The members our libc and libcxx already provide.
cp "$EH_DIR/lib/libc++abi.a" "$OUT_DIR/libfeatheros_eh.a.new"
"$TOOLCHAIN_BIN/llvm-ar" d "$OUT_DIR/libfeatheros_eh.a.new" cxa_guard.cpp.obj cxa_virtual.cpp.obj \
    stdlib_new_delete.cpp.obj stdlib_exception.cpp.obj stdlib_stdexcept.cpp.obj \
    stdlib_typeinfo.cpp.obj cxa_demangle.cpp.obj cxa_thread_atexit.cpp.obj cxa_handlers.cpp.obj \
    cxa_default_handlers.cpp.obj

# Our own part, built with the same clang: the std:: classes whose vtables need RTTI.
case "$ARCH" in
    x86_64)
        triple=x86_64-unknown-none-elf
        arch_flags=(-mno-red-zone)
        ;;
    aarch64)
        triple=aarch64-unknown-none-elf
        arch_flags=(-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small)
        ;;
esac
OBJ_DIR="$OUT_DIR/eh-own"
mkdir -p "$OBJ_DIR"
own_objects=()
for source in "$REPO_ROOT/src/libcxx/src/exception.cpp" "$REPO_ROOT"/src/libcxx/eh/*.cpp; do
    object="$OBJ_DIR/$(basename "$source" .cpp).o"
    "$TOOLCHAIN_BIN/clang++" --target="$triple" "${arch_flags[@]}" -std=c++20 -O2 -g0 \
        -ffreestanding -fno-builtin -fno-stack-protector -fpie -fexceptions -frtti \
        -DARCH_"$ARCH" -DFEATHEROS_EH=1 -Wall -Wextra -Werror \
        -nostdlibinc -nostdinc++ -isystem "$REPO_ROOT/src/libcxx/include" \
        -isystem "$REPO_ROOT/src/libc/include" -c "$source" -o "$object"
    own_objects+=("$object")
done
"$TOOLCHAIN_BIN/llvm-ar" q "$OUT_DIR/libfeatheros_eh.a.new" "${own_objects[@]}"
# libunwind's members join the same archive.
unwind_tmp="$(mktemp -d)"
trap 'rm -rf "$unwind_tmp"' EXIT
(cd "$unwind_tmp" && "$TOOLCHAIN_BIN/llvm-ar" x "$EH_DIR/lib/libunwind.a" \
    && "$TOOLCHAIN_BIN/llvm-ar" q "$OUT_DIR/libfeatheros_eh.a.new" ./*.obj)
"$TOOLCHAIN_BIN/llvm-ranlib" "$OUT_DIR/libfeatheros_eh.a.new"
if ! cmp -s "$OUT_DIR/libfeatheros_eh.a.new" "$OUT_DIR/libfeatheros_eh.a" 2>/dev/null; then
    mv "$OUT_DIR/libfeatheros_eh.a.new" "$OUT_DIR/libfeatheros_eh.a"
else
    rm -f "$OUT_DIR/libfeatheros_eh.a.new"
fi
