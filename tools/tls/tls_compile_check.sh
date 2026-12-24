#!/usr/bin/env bash
# Spike D7: compiles BearSSL or mbedTLS (deps/) at -O2 against FeatherOS's libc headers, one log per file.
# usage: tls_compile_check.sh <arch> bearssl|mbedtls [work-dir]
# Prints failed files, the diagnostics by message, and the summed section sizes of the objects.
set -uo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
LIB="${2:?bearssl or mbedtls}"
WORK="${3:-$REPO_ROOT/build/tls-spike/$ARCH-$LIB}"
case "$ARCH" in
    x86_64) arch_flags="-mno-red-zone" ;;
    aarch64) arch_flags="-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small" ;;
    *) echo "unsupported architecture $ARCH" >&2; exit 1 ;;
esac
rm -rf "$WORK"
mkdir -p "$WORK/log" "$WORK/obj" "$WORK/shim"
cc="$ARCH-elf-gcc"
flags=(-std=gnu11 -O2 -g0 -ffunction-sections -fdata-sections -ffreestanding -fno-builtin -fno-stack-protector -fpie $arch_flags -w
    -DARCH_"$ARCH" -isystem "$REPO_ROOT/src/libc/include")
case "$LIB" in
    bearssl)
        SRC="$REPO_ROOT/deps/bearssl"
        flags+=(-I "$SRC/inc" -I "$SRC/src")
        files=(); while IFS= read -r f; do files+=("$f"); done < <(find "$SRC/src" -name '*.c' | sort)
        ;;
    mbedtls)
        SRC="$REPO_ROOT/deps/mbedtls"
        cp "$SCRIPT_DIR/mbedtls_featheros_config.h" "$WORK/shim/mbedtls_featheros_config.h"
        flags+=(-I "$SRC/include" -I "$SRC/library" -I "$SRC/tf-psa-crypto/include" -I "$WORK/shim"
            '-DMBEDTLS_CONFIG_FILE="mbedtls_featheros_config.h"')
        files=(); while IFS= read -r f; do files+=("$f"); done < <(find "$SRC/library" -name '*.c' | sort)
        ;;
esac
objects=()
for f in "${files[@]}"; do
    n="$(basename "$f" .c)"
    if "$cc" "${flags[@]}" -c "$f" -o "$WORK/obj/$n.o" 2>"$WORK/log/$n.log"; then objects+=("$WORK/obj/$n.o"); else echo "FAIL $f"; fi
done
echo "compiled ${#objects[@]} of ${#files[@]}"
cat "$WORK"/log/*.log | grep -E "error" | sed -E 's/^[^ ]+ //' | sort | uniq -c | sort -rn | head -20
"$ARCH-elf-size" -t "${objects[@]}" | tail -1
ar_out="$WORK/lib.a"; "$ARCH-elf-ar" rcs "$ar_out" "${objects[@]}"; echo "archive $(wc -c <"$ar_out") bytes"
