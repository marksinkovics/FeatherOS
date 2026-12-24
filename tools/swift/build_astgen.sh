#!/usr/bin/env bash
# L4 stage 3: compile the compiler's ASTGen half (swiftBasicSwift, swiftASTGen, swiftMacroEvaluation) for FeatherOS
# with the host swiftc; it links swift-frontend to expand macros through plugin executables.
# usage: build_astgen.sh <arch> <swiftc> <build-dir>
# Needs build_swift_in_swift.sh's generated Config.h and swift-syntax built at $SWIFT_SYNTAX_OPT (default O).
# Output: <build-dir>/swift-astgen/{<Module>.o,<Module>.swiftmodule,libswiftASTGen.a}.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="$1" SWIFTC="$2" OUT="$(cd -- "$3" && pwd)"
# The host driver otherwise finds build/<arch>/swift-frontend (the on-device binary) for its dependency scanner.
export SWIFT_DRIVER_SWIFT_FRONTEND_EXEC="$(dirname -- "$SWIFTC")/swift-frontend"
SW="${SWIFT_SRC:-$REPO_ROOT/deps/swift-compiler}"
LLVM_SRC="${LLVM_SRC:-$REPO_ROOT/deps/llvm}"
CW="${CLANG_WORK:-$OUT/clang-work/build}"
SR="$OUT/src/user/swift_runtime"
SYN="$OUT/swift-syntax/${SWIFT_SYNTAX_OPT:-O}"
SYNTAX_SRC="${SWIFT_SYNTAX_SRC:-$REPO_ROOT/deps/swift-syntax}/Sources"
DEST="$OUT/swift-astgen"
GEN="$OUT/swift-compiler/gen"
LIBCXX="$OUT/swift-compiler/libcxx-headers"
OPT="${SWIFT_ASTGEN_OPT:--O}"
case "$ARCH" in
x86_64) triple=x86_64-unknown-none-elf ;;
aarch64) triple=aarch64-none-none-elf ;;
*)
    echo "unsupported architecture $ARCH" >&2
    exit 1
    ;;
esac
for d in "$SYN/module/SwiftLexicalLookup.swiftmodule" "$LIBCXX" "$GEN/swift/Config.h"; do
    [ -e "$d" ] || {
        echo "missing $d (swift-syntax and swift-in-swift first)" >&2
        exit 1
    }
done
mkdir -p "$DEST/module-cache"

FLAGS=(-target "$triple" -resource-dir "$SR/resource" -module-cache-path "$DEST/module-cache"
    -I "$SR/module" -I "$SYN/module" -I "$DEST" -I "$REPO_ROOT/src/libc/swift"
    -Xcc -fmodule-map-file="$SYNTAX_SRC/_SwiftSyntaxCShims/include/module.modulemap" -Xcc -I"$SYNTAX_SRC/_SwiftSyntaxCShims/include" -runtime-compatibility-version none -Xfrontend -disable-stack-protector
    -Xcc -ffreestanding -Xcc -D__featheros__
    -parse-as-library -wmo "$OPT" -swift-version 5 -package-name swift-syntax
    -Xfrontend -validate-tbd-against-ir=none -cxx-interoperability-mode=default
    -Xfrontend -disable-target-os-checking
    -Xcc -std=c++17 -Xcc -DCOMPILED_WITH_SWIFT -Xcc -DSWIFT_TARGET -Xcc -DNDEBUG -Xcc -DSWIFT_BUILD_SWIFT_SYNTAX=1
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
    -Xcc -I -Xcc "$SW/stdlib/public/SwiftShims" ${SWIFT_ASTGEN_EXTRA:+$SWIFT_ASTGEN_EXTRA})

status=0
objects=()
REGEX_SRC="${SWIFT_STRING_PROCESSING_SRC:-$REPO_ROOT/deps/swift-experimental-string-processing}/Sources/_RegexParser"
start=$(date +%s)
find "$REGEX_SRC" -name '*.swift' | sort >"$DEST/_CompilerRegexParser.files"
if "$SWIFTC" -c -o "$DEST/_CompilerRegexParser.o" -module-name _CompilerRegexParser \
    -emit-module -emit-module-path "$DEST/_CompilerRegexParser.swiftmodule" "${FLAGS[@]}" @"$DEST/_CompilerRegexParser.files" \
    >"$DEST/_CompilerRegexParser.log" 2>&1; then
    objects+=("$DEST/_CompilerRegexParser.o")
    echo "_CompilerRegexParser: ok, $(($(date +%s) - start)) s"
else
    echo "_CompilerRegexParser: FAIL, see $DEST/_CompilerRegexParser.log"
    exit 1
fi
for spec in BasicSwift:swiftBasicSwift ASTGen:swiftASTGen MacroEvaluation:swiftMacroEvaluation; do
    dir="${spec%%:*}" mod="${spec##*:}"
    srcs=()
    while IFS= read -r f; do srcs+=("$SW/lib/ASTGen/Sources/$f"); done < <(cd "$SW/lib/ASTGen/Sources" && find "$dir" -name '*.swift' | sort)
    start=$(date +%s)
    if (cd "$SW/lib/ASTGen/Sources" && "$SWIFTC" -c -o "$DEST/$mod.o" -module-name "$mod" \
        -emit-module -emit-module-path "$DEST/$mod.swiftmodule" "${FLAGS[@]}" "${srcs[@]}") \
        >"$DEST/$mod.log" 2>&1; then
        objects+=("$DEST/$mod.o")
        echo "$mod: ok, $(($(date +%s) - start)) s, $(wc -c <"$DEST/$mod.o") bytes (${#srcs[@]} files)"
    else
        echo "$mod: FAIL, $(grep -c 'error:' "$DEST/$mod.log") errors, see $DEST/$mod.log"
        status=1
        break
    fi
done
if [ "$status" = 0 ]; then
    rm -f "$DEST/libswiftASTGen.a"
    "${LLVM_AR:-$(dirname "$SWIFTC")/llvm-ar}" rcs "$DEST/libswiftASTGen.a" "${objects[@]}"
fi
exit "$status"
