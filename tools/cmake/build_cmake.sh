#!/usr/bin/env bash
# Cross-builds CMake for FeatherOS from deps/cmake-src (patched by tools/cmake/cmake.patch) against the SDK.
# usage: build_cmake.sh <arch> <build-dir>
# <build-dir> is build/<arch>; it must hold sdk/. Needs a host cmake and ninja. Writes
# <build-dir>/cmake (stripped) and <build-dir>/cmake-share/cmake-<major.minor>/ (Modules, Templates,
# the FeatherOS platform files and the default toolchain file).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
OUT="$(cd -- "${2:?build directory}" && pwd)"
SRC="${CMAKE_SRC:-$REPO_ROOT/deps/cmake-src}"
SDK="$OUT/sdk"
WORK="$OUT/cmake-build"
COMPAT="$OUT/cmake-compat"
SHORT_VERSION="${CMAKE_SHORT_VERSION:-3.31}"

[ -f "$SDK/lib/libfeatheros_c.a" ] || {
    echo "build_cmake.sh: no SDK in $SDK (run build.sh sdk first)" >&2
    exit 1
}
case "$ARCH" in
    x86_64) arch_flags="-mno-red-zone" ;;
    aarch64) arch_flags="-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small" ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

stamp="$(cat "$SCRIPT_DIR/cmake.patch" "$SCRIPT_DIR/build_cmake.sh" "$SCRIPT_DIR/cross-toolchain.cmake" "$SCRIPT_DIR"/compat/compat.c "$SCRIPT_DIR"/compat/inc/*.h "$SDK/VERSION" | cksum)"
if [ "$(cat "$WORK/configured.stamp" 2>/dev/null || true)" != "$stamp" ]; then
    rm -rf "$WORK"
fi

mkdir -p "$COMPAT"
"$ARCH-elf-gcc" -O2 -w -DARCH_"$ARCH" $arch_flags -ffreestanding -fno-builtin -fno-stack-protector -fpie \
    -isystem "$SCRIPT_DIR/compat/inc" -isystem "$SDK/include/c" -I"$SDK/include" \
    -include featheros_cmake_compat.h -c "$SCRIPT_DIR/compat/compat.c" -o "$COMPAT/compat.o"
rm -f "$COMPAT/libcmake_compat.a"
"$ARCH-elf-ar" rcs "$COMPAT/libcmake_compat.a" "$COMPAT/compat.o"

if [ ! -f "$WORK/build.ninja" ]; then
    mkdir -p "$WORK"
    cmake -G Ninja -S "$SRC" -B "$WORK" \
        -DCMAKE_TOOLCHAIN_FILE="$SCRIPT_DIR/cross-toolchain.cmake" -DFEATHEROS_ARCH="$ARCH" \
        -DFEATHEROS_SDK="$SDK" -DFEATHEROS_COMPAT_LIB="$COMPAT/libcmake_compat.a" \
        -DCMAKE_CXX_STANDARD=23 -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_CursesDialog=OFF \
        -DBUILD_QtDialog=OFF -DCMAKE_USE_OPENSSL=OFF -DCMake_ENABLE_DEBUGGER=OFF -DHAVE_FCHDIR=1 >"$WORK/configure.log" 2>&1 ||
        {
            tail -30 "$WORK/configure.log" >&2
            exit 1
        }
fi
ninja -C "$WORK" cmake
"$ARCH-elf-strip" --strip-all -o "$OUT/cmake.new" "$WORK/bin/cmake"
mv "$OUT/cmake.new" "$OUT/cmake"

SHARE="$OUT/cmake-share/cmake-$SHORT_VERSION"
rm -rf "$OUT/cmake-share"
mkdir -p "$SHARE"
cp -R "$SRC/Modules" "$SRC/Templates" "$SHARE/"
cp "$SCRIPT_DIR"/Platform/*.cmake "$SHARE/Modules/Platform/"
cp "$SCRIPT_DIR/featheros-device.cmake" "$SHARE/"
printf '%s\n' "$stamp" >"$WORK/configured.stamp"
