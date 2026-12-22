#!/usr/bin/env bash
# Shared by the LLVM build scripts: the CMake toolchain file for one architecture.

# usage: write_toolchain_file <arch> <toolchain-bin> <file> [libc++-include-dir]
# The libc++ headers must come before our libc's: libc++ include_next's <uchar.h>.
write_toolchain_file() {
    local arch="$1" bin="$2" file="$3" cxxinc="${4:-}" triple extra="" cxxflags=""
    local repo
    repo="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
    case "$arch" in
        x86_64)
            triple=x86_64-unknown-none-elf
            extra="-mno-red-zone"
            ;;
        aarch64) triple=aarch64-unknown-none-elf ;;
        *)
            echo "unsupported architecture $arch" >&2
            return 1
            ;;
    esac
    [ -z "$cxxinc" ] || cxxflags="-nostdinc++ -isystem $cxxinc"
    cat >"$file.new" <<CMAKE
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR $arch)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER $bin/clang)
set(CMAKE_CXX_COMPILER $bin/clang++)
set(CMAKE_AR $bin/llvm-ar)
set(CMAKE_RANLIB $bin/llvm-ranlib)
set(CMAKE_C_COMPILER_TARGET $triple)
set(CMAKE_CXX_COMPILER_TARGET $triple)
set(CMAKE_ASM_COMPILER_TARGET $triple)
set(FOS_FLAGS "-ffreestanding -fno-stack-protector $extra -fpie -nostdlibinc -isystem $repo/src/libc/include -O2 -g0 -DARCH_$arch")
set(CMAKE_C_FLAGS_INIT "\${FOS_FLAGS} -std=gnu2x")
set(CMAKE_CXX_FLAGS_INIT "$cxxflags \${FOS_FLAGS}")
CMAKE
    if cmp -s "$file.new" "$file" 2>/dev/null; then
        rm -f "$file.new"
    else
        mv "$file.new" "$file"
    fi
}
