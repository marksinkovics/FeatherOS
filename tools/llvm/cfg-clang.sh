#!/usr/bin/env bash
# Configures a C-only clang for FeatherOS.
# usage: cfg-lld.sh <arch> <toolchain-bin> <build-dir> <host-tools-dir> [extra cmake args]
# <build-dir> must hold llvm-runtime/ from build_runtime.sh for the same architecture, and
# <host-tools-dir> a host llvm-tblgen.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
# shellcheck source=tools/llvm/common.sh
source "$SCRIPT_DIR/common.sh"

ARCH="$1" BIN="$2" OUT="$3" HOST_TOOLS="$4"
shift 4
RT="$OUT/llvm-runtime"
CLANG_WORK="${CLANG_WORK:-clang-work}"
LLVM_SRC="${LLVM_SRC:-$REPO_ROOT/deps/llvm}"
case "$ARCH" in
    x86_64) triple=x86_64-unknown-none-elf ;;
    aarch64) triple=aarch64-unknown-none-elf ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

mkdir -p "$OUT/$CLANG_WORK"
write_toolchain_file "$ARCH" "$BIN" "$OUT/$CLANG_WORK/base.cmake" "$RT/rt/include/c++/v1"
{
    cat "$OUT/$CLANG_WORK/base.cmake"
    cat <<CMAKE
set(CMAKE_C_FLAGS_INIT "-isystem $SCRIPT_DIR/stubs-inc -D__featheros__=1 \${CMAKE_C_FLAGS_INIT}")
set(CMAKE_CXX_FLAGS_INIT "-isystem $SCRIPT_DIR/stubs-inc -D__featheros__=1 -include $SCRIPT_DIR/stubs-inc/featheros_compat.h \${CMAKE_CXX_FLAGS_INIT}")
set(CMAKE_EXE_LINKER_FLAGS "-L$OUT/$CLANG_WORK/stublibs -pie --no-dynamic-linker -z text -T $REPO_ROOT/src/user/linker_$ARCH.ld -e _start --build-id=none -z max-page-size=0x1000 --no-dependent-libraries")
set(CMAKE_CXX_STANDARD_LIBRARIES "$OUT/src/libc/CMakeFiles/featheros_crt0.dir/start.cpp.obj $RT/libc++.a $RT/libc++abi.a $OUT/src/libc/libfeatheros_c.a $RT/libclang_rt.builtins.a")
set(UNIX 1)
set(FEATHEROS 1)
set(CMAKE_CXX_LINK_EXECUTABLE "$SCRIPT_DIR/ldwrap.py <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
CMAKE
} >"$OUT/$CLANG_WORK/toolchain.cmake"

cmake -G Ninja -S "$LLVM_SRC/llvm" -B "$OUT/$CLANG_WORK/build" \
    -DCMAKE_TOOLCHAIN_FILE="$OUT/$CLANG_WORK/toolchain.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
    -DLLVM_ENABLE_PROJECTS="clang" -DLLVM_TARGETS_TO_BUILD="X86;AArch64" \
    -DCLANG_TABLEGEN="$HOST_TOOLS/clang-tblgen" -DCLANG_ENABLE_ARCMT=OFF \
    -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_ENABLE_OBJC_REWRITER=OFF -DCLANG_INCLUDE_TESTS=OFF \
    -DCLANG_INCLUDE_DOCS=OFF -DCLANG_BUILD_EXAMPLES=OFF -DCLANG_PLUGIN_SUPPORT=OFF \
    -DCLANG_ENABLE_BOOTSTRAP=OFF -DCLANG_ENABLE_HLSL=OFF -DCLANG_LINK_CLANG_DYLIB=OFF \
    -DLLVM_NATIVE_TOOL_DIR="$HOST_TOOLS" -DLLVM_TABLEGEN="$HOST_TOOLS/llvm-tblgen" \
    -DLLVM_HOST_TRIPLE="$triple" -DLLVM_DEFAULT_TARGET_TRIPLE="$triple" \
    -DLLVM_ENABLE_THREADS=ON -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF \
    -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
    -DLLVM_ENABLE_LIBPFM=OFF -DLLVM_ENABLE_CURL=OFF -DLLVM_ENABLE_HTTPLIB=OFF \
    -DLLVM_ENABLE_PLUGINS=OFF -DLLVM_ENABLE_BACKTRACES=OFF -DLLVM_ENABLE_CRASH_OVERRIDES=OFF \
    -DLLVM_ENABLE_CRASH_DUMPS=OFF -DLLVM_ENABLE_RTTI=OFF -DLLVM_ENABLE_EH=OFF \
    -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_DOCS=OFF -DLLVM_INCLUDE_UTILS=OFF -DLLVM_INCLUDE_TOOLS=ON \
    -DLLVM_BUILD_TOOLS=OFF -DLLVM_ENABLE_Z3_SOLVER=OFF \
    -DLLVM_ENABLE_OCAMLDOC=OFF -DLLVM_ENABLE_BINDINGS=OFF -DCMAKE_CXX_COMPILER_WORKS=ON \
    -DCMAKE_C_COMPILER_WORKS=ON -DLLVM_ENABLE_WARNINGS=OFF -DLLVM_ENABLE_PEDANTIC=OFF \
    -DLLVM_TEMPORARILY_ALLOW_OLD_TOOLCHAIN=ON -DHAVE_SBRK=0 -DHAVE_REGISTER_FRAME=0 -DHAVE_DEREGISTER_FRAME=0 -DHAVE_UNW_ADD_DYNAMIC_FDE=0 \
    -DHAVE__UNWIND_BACKTRACE=0 "$@"
