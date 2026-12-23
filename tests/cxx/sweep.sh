#!/usr/bin/env bash
# shellcheck disable=SC2046
# Compiles (and with LINK=1 links) every tests/cxx/*.cpp with the cross GCC against the source
# tree's headers, as the SDK toolchain file does. usage: sweep.sh <arch> <outdir> [names...]
# OVER, OVER_EH: archives linked ahead of the SDK's (rebuilt members).
# LIBS=<dir with libfeatheros_*.a and crt0.o and linker.ld> enables LINK=1.
set -u
ARCH="${1:?arch}"
OUT="${2:?outdir}"
shift 2
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd -- "$HERE/../.." && pwd)"
case "$ARCH" in
    x86_64)
        CXX=x86_64-elf-g++
        MACH="-mno-red-zone"
        ;;
    aarch64)
        CXX=aarch64-elf-g++
        MACH="-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small"
        ;;
esac
EH="${EH:--fexceptions -frtti}"
STD="${STD:--std=c++23}"
FLAGS="-DARCH_$ARCH -ffreestanding -fno-builtin -fno-stack-protector -fpie $MACH -nostdlib -nodefaultlibs -Wall -Wextra $STD $EH -O0"
INC="-isystem $ROOT/src/libcxx/include -isystem $ROOT/src/libc/include -I$ROOT/src -I$HERE"
mkdir -p "$OUT"
if [ $# -eq 0 ]; then
    set -- $(cd "$HERE" && ls *.cpp | sed 's/\.cpp$//')
fi
one() {
    name="$1"
    # shellcheck disable=SC2086
    if ! $CXX $FLAGS $INC -c "$HERE/$name.cpp" -o "$OUT/$name.o" >"$OUT/$name.compile.log" 2>&1; then
        echo "COMPILE-FAIL $name: $(grep -m1 -E 'error|fatal' "$OUT/$name.compile.log")"
        return
    fi
    if [ "${LINK:-0}" = 1 ]; then
        L="$LIBS"
        # shellcheck disable=SC2086
        if ! $CXX $FLAGS -pie -Wl,--no-dynamic-linker -Wl,-z,text -Wl,-T,$L/linker.ld -Wl,-e,_start \
            -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 $L/crt0.o "$OUT/$name.o" -o "$OUT/$name" \
            $([ "$EH" != "-fno-exceptions -fno-rtti" ] && echo "${OVER_EH:-} $L/libfeatheros_eh.a") \
            ${OVER:-} $L/libfeatheros_cxx.a $L/libfeatheros_eh.a $L/libfeatheros_c.a >"$OUT/$name.link.log" 2>&1; then
            echo "LINK-FAIL $name: $(grep -m3 -E 'undefined|error' "$OUT/$name.link.log" | tr '\n' ' ' | cut -c1-300)"
            return
        fi
    fi
    echo "OK $name"
}
export -f one
export CXX FLAGS INC OUT HERE LINK LIBS EH OVER OVER_EH
printf '%s\n' "$@" | xargs -P 4 -I{} bash -c 'one {}' | sort
