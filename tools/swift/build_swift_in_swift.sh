#!/usr/bin/env bash
# L4 0b: compile SwiftCompilerSources (Basic, AST, SIL, Optimizer) for FeatherOS with the host swiftc.
# usage: build_swift_in_swift.sh <arch> <swiftc> <build-dir>
# <build-dir> (build/<arch>) holds llvm-runtime/, clang-work/build (generated LLVM and clang headers)
# and src/user/swift_runtime/ (the full-Swift standard library, built by ./build.sh --arch <arch> build).
# Output: <build-dir>/swift-compiler/{<Module>.o,<Module>.swiftmodule,libswiftCompilerModules.a}.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="$1" SWIFTC="$2" OUT="$(cd -- "$3" && pwd)"
# The host driver otherwise finds build/<arch>/swift-frontend (the on-device binary) for its dependency scanner.
export SWIFT_DRIVER_SWIFT_FRONTEND_EXEC="$(dirname -- "$SWIFTC")/swift-frontend"
SW="${SWIFT_SRC:-$REPO_ROOT/deps/swift-compiler}"
LLVM_SRC="${LLVM_SRC:-$REPO_ROOT/deps/llvm}"
CW="${CLANG_WORK:-$OUT/clang-work/build}"
RT="$OUT/llvm-runtime"
SR="$OUT/src/user/swift_runtime"
DEST="$OUT/swift-compiler"
GEN="$DEST/gen"
OPT="${SWIFT_OPT:--Onone}"
case "$ARCH" in
x86_64) triple=x86_64-unknown-none-elf ;;
aarch64) triple=aarch64-none-none-elf ;;
*)
    echo "unsupported architecture $ARCH" >&2
    exit 1
    ;;
esac
for d in "$RT/rt/include/c++/v1" "$CW/include" "$SR/module/Swift.swiftmodule" "$SR/resource"; do
    [ -e "$d" ] || {
        echo "missing $d" >&2
        exit 1
    }
done

mkdir -p "$GEN/swift" "$DEST/module-cache"
# libc++'s module.modulemap makes clang build a "std" module, which needs wide-character and
# locale declarations that our libc lacks; a header-only view without it keeps the headers textual.
LIBCXX="$DEST/libcxx-headers"
if [ ! -d "$LIBCXX" ]; then
    mkdir -p "$LIBCXX"
    for f in "$RT"/rt/include/c++/v1/*; do
        [ "$(basename "$f")" = module.modulemap ] || ln -s "$f" "$LIBCXX/"
    done
fi
if [ ! -f "$GEN/swift/Config.h" ]; then
    sed -e 's/^#cmakedefine01 \(.*\)$/#define \1 0/' \
        -e 's/^#cmakedefine .*$//' "$SW/include/swift/Config.h.in" >"$GEN/swift/Config.h"
fi

# Same set as add_swift_compiler_modules_library (hosttools mode), minus the Darwin SDK options.
# Not Embedded: the sources use the full standard library and C++ interop, so they are built against
# our full-Swift Swift.swiftmodule and link with swift_runtime.
FLAGS=(-target "$triple" -resource-dir "$SR/resource" -module-cache-path "$DEST/module-cache"
    -I "$SR/module" -runtime-compatibility-version none -Xfrontend -disable-stack-protector
    -Xcc -ffreestanding -Xcc -D__featheros__
    -parse-as-library -wmo "$OPT"
    -Xfrontend -validate-tbd-against-ir=none -cxx-interoperability-mode=default
    -Xfrontend -disable-target-os-checking
    -Xcc -std=c++17 -Xcc -DCOMPILED_WITH_SWIFT -Xcc -DSWIFT_TARGET -Xcc -DNDEBUG
    -Xcc -UIBOutlet -Xcc -UIBAction -Xcc -UIBInspectable
    -Xcc -DPURE_BRIDGING_MODE -Xcc -fno-exceptions -Xcc -fno-rtti
    -Xfrontend -disable-implicit-string-processing-module-import
    -Xfrontend -disable-implicit-concurrency-module-import
    -Xfrontend -disable-legacy-type-info
    -Xcc -nostdinc++ -Xcc -isystem"$LIBCXX"
    -Xcc -isystem"$SCRIPT_DIR/../llvm/stubs-inc" -Xcc -include -Xcc "$SCRIPT_DIR/../llvm/stubs-inc/featheros_compat.h"
    -Xcc -isystem"$REPO_ROOT/src/libc/include"
    -Xcc -I -Xcc "$LLVM_SRC/llvm/include" -Xcc -I -Xcc "$CW/include"
    -Xcc -I -Xcc "$LLVM_SRC/clang/include" -Xcc -I -Xcc "$CW/tools/clang/include"
    -Xcc -I -Xcc "$SW/include" -Xcc -I -Xcc "$GEN"
    -Xcc -I -Xcc "$SW/stdlib/public/SwiftShims" ${SWIFT_IN_SWIFT_EXTRA:+$SWIFT_IN_SWIFT_EXTRA})

[ "$OPT" = -Onone ] || FLAGS+=(-cross-module-optimization)

status=0
objects=()
for mod in Basic AST SIL Optimizer; do
    srcs=()
    while IFS= read -r f; do srcs+=("$SW/SwiftCompilerSources/Sources/$f"); done < <(cd "$SW/SwiftCompilerSources/Sources" && find "$mod" -name '*.swift' | sort)
    if (cd "$SW/SwiftCompilerSources/Sources" && "$SWIFTC" -c -o "$DEST/$mod.o" -module-name "$mod" \
        -emit-module -emit-module-path "$DEST/$mod.swiftmodule" "${FLAGS[@]}" -I "$DEST" "${srcs[@]}") \
        >"$DEST/$mod.log" 2>&1; then
        objects+=("$DEST/$mod.o")
        echo "$mod: ok, $(wc -c <"$DEST/$mod.o") bytes (${#srcs[@]} files)"
    else
        echo "$mod: FAIL, $(grep -c 'error:' "$DEST/$mod.log") errors, see $DEST/$mod.log"
        status=1
        break
    fi
done
if [ "$status" = 0 ]; then
    rm -f "$DEST/libswiftCompilerModules.a"
    "${LLVM_AR:-$(dirname "$SWIFTC")/llvm-ar}" rcs "$DEST/libswiftCompilerModules.a" "${objects[@]}"
    echo "libswiftCompilerModules.a: $(wc -c <"$DEST/libswiftCompilerModules.a") bytes"
fi
exit "$status"
