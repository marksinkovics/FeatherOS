#!/usr/bin/env bash
# L4 0c: link swift-frontend for FeatherOS.
# usage: link_swift_frontend.sh <arch> <toolchain-bin> <build-dir>
# Needs: build_swift_cxx.sh (archives), build_swift_in_swift.sh (SwiftCompilerSources), the clang
# action's libraries, llvm-runtime, the libc and the full-Swift runtime (./build.sh --arch <arch> build).
# SWIFT_SYNTAX_BUILT_IN=1 also links build_astgen.sh's archive and swift-syntax (SWIFT_SYNTAX_OPT, default O).
# Output: <build-dir>/swift-frontend (stripped), swift-frontend.unstripped, swift-frontend-work/link.log.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}" BIN="${2:?toolchain bin directory}" OUT="$(cd -- "${3:?build directory}" && pwd)"
WORK="$OUT/swift-frontend-work"
CXX="$OUT/${SWIFT_CXX_DIR:-swift-compiler-cxx}"
CW="$OUT/clang-work/build"
RT="$OUT/llvm-runtime"
SR="$OUT/src/user/swift_runtime"
case "$ARCH" in
    x86_64 | aarch64) ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac
for f in "$OUT/swift-compiler/libswiftCompilerModules.a" "$CXX/libSIL.a" "$CXX/libcmark-gfm.a" \
    "$CW/lib/libLLVMSupport.a" "$RT/libc++.a" "$OUT/src/libc/libfeatheros_c.a" "$SR/Swift.o"; do
    [ -f "$f" ] || {
        echo "link_swift_frontend.sh: missing $f" >&2
        exit 1
    }
done
mkdir -p "$WORK"

cxx_archives=()
while IFS= read -r f; do cxx_archives+=("$f"); done < <(find "$CXX" -maxdepth 1 -name 'lib*.a' ! -name libImmediate.a | sort)
llvm_archives=()
while IFS= read -r f; do llvm_archives+=("$f"); done < <(find "$CW/lib" -maxdepth 1 \( -name 'libLLVM*.a' -o -name 'libclang*.a' \) | sort)

syntax_archives=()
if [ -n "${SWIFT_SYNTAX_BUILT_IN:-}" ]; then
    [ -f "$OUT/swift-astgen/libswiftASTGen.a" ] || {
        echo "link_swift_frontend.sh: missing $OUT/swift-astgen/libswiftASTGen.a (build_astgen.sh)" >&2
        exit 1
    }
    syntax_archives+=("$OUT/swift-astgen/libswiftASTGen.a")
    while IFS= read -r f; do syntax_archives+=("$f"); done < <(find "$OUT/swift-syntax/${SWIFT_SYNTAX_OPT:-O}/lib" -name '*.a' ! -name libSwiftCompilerPlugin.a | sort)
fi

start=$(date +%s)
"$BIN/ld.lld" -pie --no-dynamic-linker -z text -T "$REPO_ROOT/src/user/linker_$ARCH.ld" -e _start \
    --build-id=none -z max-page-size=0x1000 --gc-sections --no-dependent-libraries \
    ${LINK_EXTRA:+$LINK_EXTRA} \
    "$OUT/src/libc/CMakeFiles/featheros_crt0.dir/./start.cpp.obj" \
    "$SR/objects/runtime/stdlib_public_runtime_SwiftRT-ELF-WASM.o" "$SR/Swift.o" "$SR/SwiftOnoneSupport.o" \
    --start-group "$OUT/swift-compiler/libswiftCompilerModules.a" "${cxx_archives[@]}" ${syntax_archives[@]+"${syntax_archives[@]}"} \
    "${llvm_archives[@]}" "$SR/libfeatheros_swift_runtime.a" \
    "$RT/libc++.a" "$RT/libc++abi.a" "$OUT/src/libc/libfeatheros_c.a" "$RT/libclang_rt.builtins.a" "$OUT/src/libcxx/src/libfeatheros_cxx.a" \
    --end-group --error-limit=0 -o "$WORK/swift-frontend.unstripped" >"$WORK/link.log" 2>&1 || {
    echo "link failed: $(grep -c "undefined symbol" "$WORK/link.log") undefined symbol lines, see $WORK/link.log" >&2
    exit 1
}
echo "link: $(($(date +%s) - start)) s"
cp "$WORK/swift-frontend.unstripped" "$OUT/swift-frontend.unstripped"
"$BIN/llvm-objcopy" --strip-all "$WORK/swift-frontend.unstripped" "$OUT/swift-frontend.new"
mv "$OUT/swift-frontend.new" "$OUT/swift-frontend"
