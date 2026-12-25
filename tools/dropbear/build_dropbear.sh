#!/usr/bin/env bash
# Builds the Dropbear client (dbclient) and dropbearkey for FeatherOS from deps/dropbear (patched by
# tools/dropbear/dropbear.patch) with its bundled libtomcrypt and libtommath, against the SDK.
# usage: build_dropbear.sh <arch> <build-dir>
# <build-dir> is build/<arch>; it must hold sdk/ (the sdk action). Writes dbclient, dropbearkey, ssh-dropbear and ssh-keygen-dropbear (the contract shims) there, stripped.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
OUT="$(cd -- "${2:?build directory}" && pwd)"
SRC="${DROPBEAR_SRC:-$REPO_ROOT/deps/dropbear}"
SDK="$OUT/sdk"
WORK="$OUT/dropbear-build"

[ -f "$SDK/lib/libfeatheros_c.a" ] || {
    echo "build_dropbear.sh: no SDK in $SDK (run build.sh sdk first)" >&2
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

stamp="$(cat "$SCRIPT_DIR"/dropbear.patch "$SCRIPT_DIR"/build_dropbear.sh "$SCRIPT_DIR"/config.h "$SCRIPT_DIR"/localoptions.h "$SDK/VERSION" | cksum)"
if [ "$(cat "$WORK/configured.stamp" 2>/dev/null || true)" != "$stamp" ]; then
    rm -rf "$WORK"
fi
mkdir -p "$WORK/inc" "$WORK/obj"
cp "$SCRIPT_DIR/config.h" "$SCRIPT_DIR/localoptions.h" "$WORK/inc/"

sh "$SRC/src/ifndef_wrapper.sh" <"$SRC/src/default_options.h" >"$WORK/inc/default_options_guard.h"

cc="$ARCH-elf-gcc"
flags=(-std=gnu11 -O2 -g0 -ffreestanding -fno-builtin -fno-stack-protector -fpie ${arch_flags:+"$arch_flags"}
    -w -DHAVE_CONFIG_H -DLOCALOPTIONS_H_EXISTS -DDROPBEAR_CLIENT=1
    -isystem "$SDK/include/c" -I "$SDK/include" -I "$WORK/inc" -I "$SRC/src"
    -I "$SRC/libtomcrypt/src/headers" -I "$SRC/libtommath")

# One object per source, named by path so equal base names in libtomcrypt do not clash.
objname() {
    printf '%s/obj/%s.o' "$WORK" "$(printf '%s' "${1#"$SRC"/}" | tr '/' '_')"
}

common=(dbutil buffer dbhelpers dss bignum signkey rsa dbrandom queue atomicio compat
    ltc_prng ecc ecdsa sk-ecdsa crypto_desc curve25519 ed25519 sk-ed25519 dbmalloc dbctype
    gensignkey gendss genrsa gened25519 common-session packet common-algo common-kex common-channel
    common-chansession termcodes loginrec tcp-accept listener process-packet dh_groups common-runopts
    circbuffer list netio chachapoly gcm kex-x25519 kex-dh kex-ecdh kex-pqhybrid)
client=(cli-main cli-auth cli-authpasswd cli-kex cli-session cli-runopts cli-chansession cli-authpubkey
    cli-tcpfwd cli-channel cli-authinteract cli-agentfwd cli-readconf)

files=()
for name in "${common[@]}" "${client[@]}" dropbearkey; do files+=("$SRC/src/$name.c"); done
while IFS= read -r f; do files+=("$f"); done < <(find "$SRC/libtomcrypt/src" "$SRC/libtommath" -maxdepth 4 -name '*.c' ! -name 'sober128*' | sort)

jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
running=0
for f in "${files[@]}"; do
    object="$(objname "$f")"
    if [ ! -f "$object" ] || [ "$f" -nt "$object" ]; then
        extra=()
        # LTC_SOURCE turns tomcrypt_math.h's macros on, which clash with tommath.h in Dropbear's own files.
        case "$f" in "$SRC"/libtomcrypt/*) extra=(-DLTC_SOURCE) ;; esac
        "$cc" "${flags[@]}" ${extra[@]+"${extra[@]}"} -c "$f" -o "$object" &
        running=$((running + 1))
        if [ "$running" -ge "$jobs" ]; then
            wait
            running=0
        fi
    fi
done
wait
for f in "${files[@]}"; do
    if [ ! -f "$(objname "$f")" ]; then
        echo "build_dropbear.sh: $f failed" >&2
        exit 1
    fi
done

lib_objects=()
for f in "${files[@]}"; do
    case "$f" in "$SRC"/lib*) lib_objects+=("$(objname "$f")") ;; esac
done
rm -f "$WORK/libtom.a"
"$ARCH-elf-ar" rcs "$WORK/libtom.a" "${lib_objects[@]}"

link() {
    local program="$1"
    shift
    local objects=()
    for name in "$@"; do objects+=("$(objname "$SRC/src/$name.c")"); done
    "$cc" -O2 -pie -nostdlib -nodefaultlibs -Wl,--no-dynamic-linker -Wl,-z,text \
        -Wl,-T,"$SDK/lib/linker.ld" -Wl,-e,_start -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 \
        "$SDK/lib/crt0.o" "${objects[@]}" "$WORK/libtom.a" -o "$WORK/$program.elf" \
        "$SDK/lib/libfeatheros_c.a"
    "$ARCH-elf-strip" --strip-all -o "$OUT/$program.new" "$WORK/$program.elf"
    mv "$OUT/$program.new" "$OUT/$program"
}
shim() {
    local program="$1"
    shift
    "$cc" "${flags[@]}" "$@" -c "$SCRIPT_DIR/ssh_shim.c" -o "$WORK/$program.o"
    "$cc" -O2 -pie -nostdlib -nodefaultlibs -Wl,--no-dynamic-linker -Wl,-z,text \
        -Wl,-T,"$SDK/lib/linker.ld" -Wl,-e,_start -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 \
        "$SDK/lib/crt0.o" "$WORK/$program.o" -o "$WORK/$program.elf" "$SDK/lib/libfeatheros_c.a"
    "$ARCH-elf-strip" --strip-all -o "$OUT/$program.new" "$WORK/$program.elf"
    mv "$OUT/$program.new" "$OUT/$program"
}
shim ssh-dropbear
shim ssh-keygen-dropbear -DSSH_KEYGEN
link dbclient "${common[@]}" "${client[@]}"
link dropbearkey dropbearkey "${common[@]}"
printf '%s\n' "$stamp" >"$WORK/configured.stamp"
