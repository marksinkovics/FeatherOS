#!/usr/bin/env bash
# Spike L4 0a: -fsyntax-only compile of the Swift compiler's C++ libraries for FeatherOS.
# usage: swift_syntax_check.sh <arch> <toolchain-bin> <build-dir> <lib>...
# <lib> is a directory under lib/ (Basic), or a path under the source root (tools/swift-ide-test).
# OBJECTS=1 compiles to objects (-O0) in <work>/obj/<lib>/ instead of -fsyntax-only.
# <build-dir> holds llvm-runtime/ and clang-work/build (generated LLVM and clang headers).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="$1" BIN="$2" OUT="$(cd -- "$3" && pwd)"
shift 3
SW="${SWIFT_SRC:-$REPO_ROOT/deps/swift-compiler}"
LLVM_SRC="${LLVM_SRC:-$REPO_ROOT/deps/llvm}"
CW="$OUT/clang-work/build"
RT="$OUT/llvm-runtime"
WORK="${WORK:-$REPO_ROOT/build/swift-0a/$ARCH}"
GEN="$WORK/gen"
case "$ARCH" in
x86_64) triple=x86_64-unknown-none-elf extra=(-mno-red-zone) ;;
aarch64) triple=aarch64-unknown-none-elf extra=() ;;
*)
    echo "unsupported architecture $ARCH" >&2
    exit 1
    ;;
esac

mkdir -p "$GEN/swift" "$GEN/swift/Option" "$WORK/log"
if [ ! -f "$GEN/swift/Config.h" ]; then
    sed -e 's/^#cmakedefine01 \(.*\)$/#define \1 0/' \
        -e 's/^#cmakedefine .*$//' "$SW/include/swift/Config.h.in" >"$GEN/swift/Config.h"
fi
mkdir -p "$GEN/swift/Runtime"
printf '#define SWIFT_VERSION_MAJOR "6"\n#define SWIFT_VERSION_MINOR "4"\n' >"$GEN/swift/Runtime/CMakeConfig.h"
: >"$GEN/LLVMRevision.inc"
: >"$GEN/SwiftRevision.inc"
HOSTTOOLS="${HOST_TOOLS:-$REPO_ROOT/build/clang-host/bin}"
if [ ! -f "$GEN/swift/Option/Options.inc" ]; then
    "$HOSTTOOLS/llvm-tblgen" -gen-opt-parser-defs -I "$LLVM_SRC/llvm/include" -I "$SW/include/swift/Option" \
        "$SW/include/swift/Option/Options.td" -o "$GEN/swift/Option/Options.inc"
fi

if [ ! -f "$GEN/SortedCFDatabase.def" ]; then
    python3 "$SW/utils/gyb.py" -DCFDatabaseFile="$SW/lib/ClangImporter/CFDatabase.def" --line-directive '' "$SW/lib/ClangImporter/SortedCFDatabase.def.gyb" \
        -o "$GEN/SortedCFDatabase.def"
    "$HOSTTOOLS/llvm-tblgen" -gen-opt-parser-defs -I "$LLVM_SRC/llvm/include" \
        "$SW/lib/DriverTool/SwiftCacheToolOptions.td" -o "$GEN/SwiftCacheToolOptions.inc"
fi
CMARK="$REPO_ROOT/deps/swift-cmark"

FLAGS=(--target="$triple" -std=c++17 -w -fno-exceptions -fno-rtti
    -I"$GEN" -I"$SW/include" -I"$SW/stdlib/public/SwiftShims"
    -I"$SW/stdlib/public/SwiftShims/swift/shims"
    -I"$SW/lib/ClangImporter" -I"$SW/lib/Sema"
    -I"$CW/tools/clang/include" -I"$CW/include" -I"$LLVM_SRC/clang/include" -I"$LLVM_SRC/llvm/include"
    -DSWIFT_VERSION_MAJOR=6 -DSWIFT_VERSION_MINOR=4 -DSWIFT_VERSION_PATCHLEVEL=2 -DSWIFT_BUILD_REGEX_PARSER_IN_COMPILER=0 -DSWIFT_ENABLE_ASSERTIONS=0
    -D__STDC_CONSTANT_MACROS -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS
    -isystem "$SCRIPT_DIR/stubs-inc" -isystem "$SCRIPT_DIR/../swift/stubs-inc" -include "$SCRIPT_DIR/../swift/stubs-inc/swift_libc_gaps.h" -D__featheros__=1 -include "$SCRIPT_DIR/stubs-inc/featheros_compat.h"
    -nostdinc++ -isystem "$RT/rt/include/c++/v1"
    -ffreestanding -fno-stack-protector ${extra[@]+"${extra[@]}"} -fpie -nostdlibinc -isystem "$REPO_ROOT/src/libc/include"
    -DSWIFT_ENABLE_SWIFT_IN_SWIFT=1 -I"$CMARK/src/include" -I"$CMARK/extensions/include" -I"$CMARK/src" -I"$CMARK/extensions"
    -DARCH_"$ARCH" ${SWIFT_EXTRA_FLAGS:+$SWIFT_EXTRA_FLAGS})

# Not part of the compiler build here: ClosureSpecializer exists only for the C++ build without
# Swift-in-Swift; StaticMirror is the reflection tool and needs ostream formatting (no localization).
EXCLUDE='/SILOptimizer/IPO/ClosureSpecializer\.cpp$|/lib/StaticMirror/'
if [ -n "${OBJECTS:-}" ]; then MODE=(-O0 -c); else MODE=(-fsyntax-only); fi
FLAGS+=("${MODE[@]}")
for lib in "$@"; do
    case "$lib" in
    */*) dir="$SW/$lib" ;;
    *) dir="$SW/lib/$lib" ;;
    esac
    name="${lib//\//_}"
    log="$WORK/log/$name"
    LIBFLAGS=(-I"$dir")
    mkdir -p "$log"
    find "$dir" -name '*.cpp' | grep -Ev "$EXCLUDE" | sort >"$log/files.txt" || true
    export OBJDIR="$WORK/obj/$name" SW
    # shellcheck disable=SC2016
    xargs -P "${JOBS:-6}" -I{} bash -c '
        f="$1"; log="$2"; shift 2
        n=$(echo "${f#"$SW"/}" | tr / _)
        out=()
        [ -n "${OBJECTS:-}" ] && { mkdir -p "$OBJDIR"; out=(-o "$OBJDIR/$n.o"); }
        if "$@" -c "$f" "${out[@]}" >"$log/$n.txt" 2>&1; then echo "OK $f"; else echo "FAIL $f"; fi' _ {} "$log" "$BIN/clang++" "${FLAGS[@]}" "${LIBFLAGS[@]}" \
        <"$log/files.txt" | sort >"$log/result.txt"
    echo "$lib: $(grep -c ^OK "$log/result.txt") ok, $(grep -c ^FAIL "$log/result.txt") fail"
done
