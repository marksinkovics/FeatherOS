#!/usr/bin/env bash
# L4 0c: compile the Swift compiler's C++ libraries and the driver main to one archive per library.
# usage: build_swift_cxx.sh <arch> <toolchain-bin> <build-dir>
# SWIFT_SYNTAX_BUILT_IN=1 compiles the swift-syntax half (macros); the link then needs build_astgen.sh's archive.
# Output: <build-dir>/swift-compiler-cxx/lib<name>.a (objects in obj/). SWIFT_CXX_OPT sets the
# optimisation level (default -Os); SWIFT_CXX_DIR picks another output directory; needs the clang action's generated headers.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ARCH="${1:?architecture}" BIN="${2:?toolchain bin directory}" OUT="$(cd -- "${3:?build directory}" && pwd)"
# The host driver otherwise finds build/<arch>/swift-frontend (the on-device binary) for its dependency scanner.
export SWIFT_DRIVER_SWIFT_FRONTEND_EXEC="$BIN/swift-frontend"
SW="${SWIFT_SRC:-$SCRIPT_DIR/../../deps/swift-compiler}"
export WORK="$OUT/${SWIFT_CXX_DIR:-swift-compiler-cxx}"
export OBJECTS=1 OPT="${SWIFT_CXX_OPT:--Os}"
[ -z "${SWIFT_SYNTAX_BUILT_IN:-}" ] || SWIFT_EXTRA_FLAGS="-DSWIFT_BUILD_SWIFT_SYNTAX=1 -DSWIFT_BUILD_REGEX_PARSER_IN_COMPILER=1 ${SWIFT_EXTRA_FLAGS:-}"
export SWIFT_EXTRA_FLAGS="-DNDEBUG -DPURE_BRIDGING_MODE ${SWIFT_EXTRA_FLAGS:-}"

LIBS=()
for dir in "$SW"/lib/*/ "$SW/tools/driver"; do
    [ -n "$(find "$dir" -name '*.cpp' -print -quit)" ] || continue
    case "$(basename "$dir")" in StaticMirror) continue ;; esac
    case "$dir" in "$SW"/tools/*) LIBS+=("tools/$(basename "$dir")") ;; *) LIBS+=("$(basename "$dir")") ;; esac
done

LIBS+=("@$SCRIPT_DIR/stubs")
status=0
"$SCRIPT_DIR/../llvm/swift_syntax_check.sh" "$ARCH" "$BIN" "$OUT" "${LIBS[@]}" || status=$?
for lib in "${LIBS[@]}"; do
    name="${lib//\//_}"
    case "$lib" in @*) name=stubs ;; esac
    [ -d "$WORK/obj/$name" ] || continue
    if grep -q '^FAIL' "$WORK/log/$name/result.txt"; then
        echo "$lib: failed files, see $WORK/log/$name" >&2
        status=1
        continue
    fi
    archive="$WORK/lib$name.a"
    rm -f "$archive"
    find "$WORK/obj/$name" -name '*.o' | sort | xargs "$BIN/llvm-ar" rcs "$archive"
done

CMARK="${CMARK_SRC:-$SCRIPT_DIR/../../deps/swift-cmark}"
case "$ARCH" in
    x86_64) triple=x86_64-unknown-none-elf extra=(-mno-red-zone) ;;
    *) triple=aarch64-unknown-none-elf extra=() ;;
esac
mkdir -p "$WORK/cmark/obj"
cmark_objects=()
for f in "$CMARK"/src/*.c "$CMARK"/extensions/*.c; do
    o="$WORK/cmark/obj/$(basename "$f").o"
    cmark_objects+=("$o")
    [ "$o" -nt "$f" ] && continue
    "$BIN/clang" --target="$triple" -std=gnu11 -w -Os -DNDEBUG -DCMARK_GFM_STATIC_DEFINE -DCMARK_THREADING=0 -ffreestanding \
        -fno-stack-protector -fpie -nostdlibinc ${extra[@]+"${extra[@]}"} -isystem "$SCRIPT_DIR/../../src/libc/include" \
        -I"$CMARK/src" -I"$CMARK/src/include" -I"$CMARK/extensions" -I"$CMARK/extensions/include" \
        -c "$f" -o "$o" || status=1
done
rm -f "$WORK/libcmark-gfm.a"
"$BIN/llvm-ar" rcs "$WORK/libcmark-gfm.a" "${cmark_objects[@]}"
exit "$status"
