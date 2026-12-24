#!/usr/bin/env bash
# Builds Ninja for FeatherOS from deps/ninja (patched by tools/ninja/ninja.patch) against the SDK.
# usage: build_ninja.sh <arch> <build-dir>
# <build-dir> is build/<arch>; it must hold sdk/ (the sdk action). Writes <build-dir>/ninja, stripped.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
OUT="$(cd -- "${2:?build directory}" && pwd)"
SRC="${NINJA_SRC:-$REPO_ROOT/deps/ninja}"
SDK="$OUT/sdk"
WORK="$OUT/ninja-build"

[ -f "$SDK/lib/libfeatheros_c.a" ] || {
    echo "build_ninja.sh: no SDK in $SDK (run build.sh sdk first)" >&2
    exit 1
}
case "$ARCH" in
    x86_64) arch_flags="-mno-red-zone" ;;
    aarch64) arch_flags="" ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

# The sources of configure.py's ninja library plus ninja.cc, on POSIX.
sources=(build build_log clean clparser debug_flags depfile_parser deps_log disk_interface dyndep
    dyndep_parser edit_distance eval_env graph graphviz json lexer line_printer manifest_parser
    metrics missing_deps parser state status string_piece_util util version subprocess-posix ninja)

stamp="$(cat "$SCRIPT_DIR/ninja.patch" "$SCRIPT_DIR/build_ninja.sh" "$SDK/VERSION" | cksum)"
if [ "$(cat "$WORK/configured.stamp" 2>/dev/null || true)" != "$stamp" ]; then
    rm -rf "$WORK"
fi
mkdir -p "$WORK"

cxx="$ARCH-elf-g++"
# The libc has its own getopt: keep ninja's Windows copy under other names.
rename=(-Dgetopt=ninja_getopt -Doptarg=ninja_optarg -Doptind=ninja_optind -Dopterr=ninja_opterr -Doptopt=ninja_optopt)
mkdir -p "$WORK/inc"
sed 's/int getopt (int argc, char \*\*argv, char \*optstring);/int getopt (int argc, char *const *argv, const char *optstring);/' \
    "$SRC/src/getopt.h" >"$WORK/inc/getopt.h"
flags=(-std=c++23 -O2 -g0 -DARCH_"$ARCH" -DNINJA_FEATHEROS -DUSE_PPOLL -ffreestanding -fno-builtin
    -fno-stack-protector -fpie ${arch_flags:+"$arch_flags"} -nostdlib -nodefaultlibs -fno-exceptions -fno-rtti
    -w -include stddef.h "${rename[@]}" -isystem "$SDK/include/c++" -isystem "$SDK/include/c" -I "$SDK/include"
    -I "$WORK/inc" -I "$SRC/src")

objects=()
for name in "${sources[@]}"; do
    object="$WORK/$name.o"
    objects+=("$object")
    if [ ! -f "$object" ] || [ "$SRC/src/$name.cc" -nt "$object" ]; then
        "$cxx" "${flags[@]}" -c "$SRC/src/$name.cc" -o "$object"
    fi
done

# ninja's own getopt (src/getopt.c, written for Windows): our libc has none.
cc="$ARCH-elf-gcc"
if [ ! -f "$WORK/getopt.o" ]; then
    "$cc" -O2 -g0 -ffreestanding -fno-builtin -fno-stack-protector -fpie ${arch_flags:+"$arch_flags"} -w "${rename[@]}" \
        -isystem "$SDK/include/c" -c "$SRC/src/getopt.c" -o "$WORK/getopt.o"
fi
objects+=("$WORK/getopt.o")

"$cxx" -O2 -pie -nostdlib -nodefaultlibs -Wl,--no-dynamic-linker -Wl,-z,text \
    -Wl,-T,"$SDK/lib/linker.ld" -Wl,-e,_start -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 \
    "$SDK/lib/crt0.o" "${objects[@]}" -o "$WORK/ninja.elf" \
    "$SDK/lib/libfeatheros_cxx.a" "$SDK/lib/libfeatheros_c.a"
"$ARCH-elf-strip" --strip-all -o "$OUT/ninja.new" "$WORK/ninja.elf"
mv "$OUT/ninja.new" "$OUT/ninja"
printf '%s\n' "$stamp" >"$WORK/configured.stamp"
