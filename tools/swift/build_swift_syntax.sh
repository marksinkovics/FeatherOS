#!/usr/bin/env bash
# swift-syntax's macro-plugin stack for FeatherOS: one .swiftmodule and one static archive per module.
# usage: build_swift_syntax.sh <arch> <swiftc> <build-dir> [Onone|O]
# <build-dir> is build/<arch>/ after `./build.sh --arch <arch> build` (it holds the Swift runtime
# modules and the resource directory). Output: <build-dir>/swift-syntax/<opt>/{module,lib,obj}.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="$1" SWIFTC="$2" BUILD="$(cd -- "$3" && pwd)" OPT="${4:-Onone}"
SRC="${SWIFT_SYNTAX_SRC:-$REPO_ROOT/deps/swift-syntax}/Sources"
BIN="$(dirname -- "$SWIFTC")"
# The driver otherwise finds build/<arch>/swift-frontend (the on-device binary) for its dependency scanner.
export SWIFT_DRIVER_SWIFT_FRONTEND_EXEC="$BIN/swift-frontend"
RT="$BUILD/src/user/swift_runtime"
OUT="$BUILD/swift-syntax/$OPT"
case "$ARCH" in
x86_64) target=x86_64-unknown-none-elf extra_c=-mno-red-zone ;;
aarch64) target=aarch64-none-none-elf extra_c=-fno-stack-protector ;;
*)
    echo "unsupported architecture $ARCH" >&2
    exit 1
    ;;
esac
case "$OPT" in
Onone) optflag=-Onone ;;
O) optflag=-O ;;
*)
    echo "optimization must be Onone or O" >&2
    exit 1
    ;;
esac
[ -d "$RT/module" ] || {
    echo "missing $RT/module: run ./build.sh --arch $ARCH build first" >&2
    exit 1
}
mkdir -p "$OUT/module" "$OUT/lib" "$OUT/obj" "$OUT/cache" "$OUT/shims"

# The C shim modules need the textual headers of their directory and a module map each.
SHIMS=(-Xcc -fmodule-map-file="$SRC/_SwiftSyntaxCShims/include/module.modulemap"
    -Xcc -I"$SRC/_SwiftSyntaxCShims/include")

# The platform mutex is the only C in the stack (pthread mutexes; the plugin uses one thread).
"$BIN/clang" --target="$target" -ffreestanding -fno-stack-protector -fpie $extra_c -O2 \
    -nostdlibinc -isystem "$REPO_ROOT/src/libc/include" -I"$SRC/_SwiftSyntaxCShims/include" \
    -c "$SRC/_SwiftSyntaxCShims/PlatformMutex.c" -o "$OUT/obj/_SwiftSyntaxCShims.o"
"$BIN/llvm-ar" rcs "$OUT/lib/lib_SwiftSyntaxCShims.a" "$OUT/obj/_SwiftSyntaxCShims.o"

FLAGS=(-target "$target" -resource-dir "$RT/resource" -wmo -runtime-compatibility-version none
    -Xfrontend -disable-stack-protector -I "$REPO_ROOT/src/libc/swift"
    -Xcc -I"$REPO_ROOT/src/libc/include" -Xcc -ffreestanding -Xcc -D__featheros__
    -module-cache-path "$OUT/cache" -I "$RT/module" -I "$OUT/module" "$optflag"
    -swift-version 5 -parse-as-library -package-name swift-syntax
    -Xfrontend -disable-objc-interop
    -Xfrontend -import-module -Xfrontend FeatherLibC "${SHIMS[@]}")

# module:dependency-free order
MODULES=(SwiftSyntax SwiftDiagnostics SwiftParser SwiftBasicFormat SwiftParserDiagnostics
    SwiftSyntaxBuilder SwiftOperators SwiftIfConfig SwiftWarningControl SwiftLexicalLookup SwiftSyntaxMacros SwiftSyntaxMacroExpansion
    SwiftCompilerPluginMessageHandling SwiftCompilerPlugin)

INTERNAL_IMPORTS="${INTERNAL_IMPORTS:-}"
for m in "${MODULES[@]}"; do
    obj="$OUT/obj/$m.o"
    mod="$OUT/module/$m.swiftmodule"
    if [ -f "$OUT/lib/lib$m.a" ] && [ -z "$(find "$SRC/$m" -newer "$OUT/lib/lib$m.a" -name '*.swift' -print -quit)" ]; then
        continue
    fi
    start=$(date +%s)
    case " $INTERNAL_IMPORTS " in *" $m "*) feature=(-enable-upcoming-feature InternalImportsByDefault) ;; *) feature=(-swift-version 5) ;; esac
    find "$SRC/$m" -name '*.swift' -not -path '*.docc/*' | sort >"$OUT/$m.files"
    "$SWIFTC" "${FLAGS[@]}" "${feature[@]}" -module-name "$m" -emit-module -emit-module-path "$mod" \
        -c @"$OUT/$m.files" -o "$obj" 2>"$OUT/$m.log" || {
        echo "FAIL $m (see $OUT/$m.log)" >&2
        exit 1
    }
    rm -f "$OUT/lib/lib$m.a"
    "$BIN/llvm-ar" rcs "$OUT/lib/lib$m.a" "$obj"
    echo "$m: $(($(date +%s) - start)) s, $(stat -f %z "$obj" 2>/dev/null || stat -c %s "$obj") B"
done
touch "$OUT/stamp"
