#!/usr/bin/env bash
# Builds zlib (deps/zlib, pinned release tag) as libz.a for FeatherOS, and the ztest program against the SDK.
# usage: build_zlib.sh <arch> <build-dir> lib|test
# lib: needs only the C library headers in src/libc/include; writes <build-dir>/zlib/{libz.a,zlib.h,zconf.h}.
# test: needs the SDK in <build-dir>/sdk (with libz.a); writes <build-dir>/ztest, stripped.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
OUT="$(cd -- "${2:?build directory}" && pwd)"
MODE="${3:?lib or test}"
SRC="${ZLIB_SRC:-$REPO_ROOT/deps/zlib}"
SDK="$OUT/sdk"
WORK="$OUT/zlib"

case "$ARCH" in
    x86_64) arch_flags="-mno-red-zone" ;;
    aarch64) arch_flags="-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small" ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

cc="$ARCH-elf-gcc"
mkdir -p "$WORK/obj"

case "$MODE" in
    lib)
        sources=(adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast inflate
            inftrees trees uncompr zutil)
        stamp="$(cat "$SCRIPT_DIR/build_zlib.sh" "$SRC/zlib.h" | cksum)"
        if [ "$(cat "$WORK/lib.stamp" 2>/dev/null || true)" != "$stamp" ]; then
            rm -rf "$WORK/obj" "$WORK/libz.a"
            mkdir -p "$WORK/obj"
        fi
        objects=()
        for name in "${sources[@]}"; do
            object="$WORK/obj/$name.o"
            objects+=("$object")
            if [ ! -f "$object" ]; then
                "$cc" -std=gnu11 -O2 -g0 -DZ_HAVE_UNISTD_H -ffreestanding -fno-builtin \
                    -fno-stack-protector -fpie $arch_flags -w \
                    -isystem "$REPO_ROOT/src/libc/include" -c "$SRC/$name.c" -o "$object"
            fi
        done
        rm -f "$WORK/libz.a"
        "$ARCH-elf-ar" rcs "$WORK/libz.a" "${objects[@]}"
        cp "$SRC/zlib.h" "$SRC/zconf.h" "$WORK/"
        printf '%s\n' "$stamp" >"$WORK/lib.stamp"
        ;;
    test)
        [ -f "$SDK/lib/libz.a" ] || {
            echo "build_zlib.sh: no libz.a in $SDK (run build.sh zlib)" >&2
            exit 1
        }
        "$ARCH-elf-g++" -std=c++23 -O2 -g0 -DARCH_"$ARCH" -ffreestanding -fno-builtin \
            -fno-stack-protector -fpie $arch_flags -nostdlib -nodefaultlibs -fno-exceptions -fno-rtti \
            -w -include stddef.h -isystem "$SDK/include/c++" -isystem "$SDK/include/c" \
            -c "$REPO_ROOT/src/user/ztest.cpp" -o "$WORK/ztest.o"
        "$ARCH-elf-g++" -O2 -pie -nostdlib -nodefaultlibs -Wl,--no-dynamic-linker -Wl,-z,text \
            -Wl,-T,"$SDK/lib/linker.ld" -Wl,-e,_start -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 \
            "$SDK/lib/crt0.o" "$WORK/ztest.o" -o "$WORK/ztest.elf" \
            "$SDK/lib/libz.a" "$SDK/lib/libfeatheros_cxx.a" "$SDK/lib/libfeatheros_c.a"
        "$ARCH-elf-strip" --strip-all -o "$OUT/ztest.new" "$WORK/ztest.elf"
        mv "$OUT/ztest.new" "$OUT/ztest"
        ;;
    *)
        echo "usage: build_zlib.sh <arch> <build-dir> lib|test" >&2
        exit 1
        ;;
esac
