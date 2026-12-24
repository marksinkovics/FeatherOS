#!/usr/bin/env bash
# Builds git for FeatherOS from deps/git (v2.56.1, patched by tools/git/git.patch) against the SDK.
# usage: build_git.sh <arch> <build-dir>
# <build-dir> is build/<arch>; it must hold sdk/ and libz.a (the zlib action). Writes <build-dir>/git, stripped.
# The sources are globbed, not read from the Makefile, which cannot run for this target.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
OUT="$(cd -- "${2:?build directory}" && pwd)"
SRC="${GIT_SRC:-$REPO_ROOT/deps/git}"
SDK="$OUT/sdk"
WORK="$OUT/git-build"

ZLIB="$SDK/lib/libz.a"
[ -f "$ZLIB" ] || ZLIB="$OUT/zlib/libz.a"
[ -f "$ZLIB" ] || {
    echo "build_git.sh: no libz.a (run build.sh zlib first)" >&2
    exit 1
}
ZLIB_INC="$(dirname "$ZLIB")"
[ -f "$SDK/include/zlib.h" ] && ZLIB_INC="$SDK/include"
case "$ARCH" in
    x86_64) arch_flags="-mno-red-zone" ;;
    aarch64) arch_flags="-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small" ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

stamp="$(cat "$SCRIPT_DIR/git.patch" "$SCRIPT_DIR/build_git.sh" "$SDK/VERSION" | cksum)"
if [ "$(cat "$WORK/configured.stamp" 2>/dev/null || true)" != "$stamp" ]; then
    rm -rf "$WORK"
fi
mkdir -p "$WORK/obj" "$WORK/shim/netinet"
# <netinet/tcp.h> is only included, never used, by the local operations.
: >"$WORK/shim/netinet/tcp.h"

# Generated headers, from the host make.
if [ ! -f "$SRC/version-def.h" ] || [ ! -f "$SRC/command-list.h" ]; then
    make -C "$SRC" command-list.h config-list.h hook-list.h version-def.h GIT-VERSION-FILE >/dev/null
fi
# The generated version-def.h says "dirty" for the patched tree; GIT_VERSION_H replaces it.
printf '#define GIT_VERSION "2.56.1"\n#define GIT_BUILT_FROM_COMMIT "0"\n#define GIT_USER_AGENT "git/2.56.1"\n' >"$WORK/version-def.h"

defines=(-DNO_GETTEXT -DNO_ICONV -DNO_OPENSSL -DNO_CURL -DNO_EXPAT -DNO_MMAP -DNO_SYS_POLL_H
    -DSHA256_BLK -DSHA1DC_NO_STANDARD_INCLUDES -DSHA1DC_INIT_SAFE_HASH_DEFAULT=0 -DSHA1_DC
    -DSHA1DC_CUSTOM_INCLUDE_SHA1_C="\"git-compat-util.h\""
    -DSHA1DC_CUSTOM_INCLUDE_UBC_CHECK_C="\"git-compat-util.h\""
    '-DGIT_EXEC_PATH="/opt/libexec/git-core"' '-DGIT_INFO_PATH="/opt/share/info"'
    '-DGIT_HTML_PATH="/opt/share/doc/git-doc"' '-DGIT_MAN_PATH="/opt/share/man"'
    '-DDEFAULT_GIT_TEMPLATE_DIR="/opt/share/git-core/templates"' '-DETC_GITCONFIG="/etc/gitconfig"'
    '-DETC_GITATTRIBUTES="/etc/gitattributes"' '-DGIT_LOCALE_PATH="/opt/share/locale"'
    '-DPAGER_ENV="LESS=FRX LV=-c"' '-DFALLBACK_RUNTIME_PREFIX="/opt"' '-DBINDIR="/opt/bin"'
    '-DGIT_VERSION="2.56.1"' '-DGIT_BUILT_FROM_COMMIT="0"' '-DSHELL_PATH="/system/shell"'
    '-DDEFAULT_EDITOR="vi"' '-DGIT_HOST_CPU="'"$ARCH"'"' -DGIT_USER_AGENT='"git/2.56.1"'
    '-DDEFAULT_PAGER="cat"' -DUSE_NSEC -DHAVE_STRINGS_H -DNO_STRCASESTR -DNO_MEMMEM -DNO_STRLCPY -DHAVE_ARC4RANDOM -DNO_POSIX_GOODIES
    -DFEATHEROS "-DGIT_VERSION_H=\"$WORK/version-def.h\"")
# shellcheck disable=SC2206
flags=(-std=gnu99 -O2 -g0 -ffreestanding -fno-builtin -fno-stack-protector -fpie -DARCH_"$ARCH" $arch_flags -w
    -isystem "$SDK/include/c" -I "$WORK/shim" -I "$SRC" -I "$SRC/compat" -I "$ZLIB_INC" "${defines[@]}")

# Network, test helpers, daemons and the other platforms' shims are left out.
skip='^(http|http-.*|remote-curl|imap-send|daemon|credential-.*|test-.*|scalar|shell|sh-i18n--envsubst|fuzz-.*|headless-.*)\.c$'
files=()
# shellcheck disable=SC2012
while IFS= read -r file; do
    files+=("$file")
done < <(cd "$SRC" && ls ./*.c builtin/*.c refs/*.c xdiff/*.c ewah/*.c reftable/*.c trace2/*.c negotiator/*.c \
    odb/*.c sha256/block/sha256.c sha1dc/*.c compiler-tricks/not-constant.c compat/terminal.c compat/obstack.c \
    compat/memmem.c compat/strlcpy.c compat/strcasestr.c compat/mmap.c compat/nonblock.c compat/open.c compat/qsort_s.c compat/stub/procinfo.c 2>/dev/null \
    | sed 's#^\./##' | grep -Ev "$skip" | grep -Ev '^(sha1dc/(test|main).*|sha1dc_git\.c)$|^git\.c$' || true)
files+=(git.c sha1dc_git.c)

export CC="$ARCH-elf-gcc" SRC WORK
# Exported arrays do not exist in bash: pass the flags through a file.
printf '%s\n' "${flags[@]}" >"$WORK/flags.txt"
compile_one() {
    local file="$1" object="$WORK/obj/${1//\//_}.o" f=()
    while IFS= read -r line; do f+=("$line"); done <"$WORK/flags.txt"
    if [ ! -f "$object" ] || [ "$SRC/$file" -nt "$object" ]; then
        "$CC" "${f[@]}" -c "$SRC/$file" -o "$object" || {
            echo "build_git.sh: failed: $file" >&2
            return 1
        }
    fi
}
export -f compile_one
jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
printf '%s\n' "${files[@]}" | xargs -P "$jobs" -I{} bash -c 'compile_one {}'

objects=()
for file in "${files[@]}"; do objects+=("$WORK/obj/${file//\//_}.o"); done
"$ARCH-elf-gcc" -O2 -pie -nostdlib -nodefaultlibs -Wl,--no-dynamic-linker -Wl,-z,text \
    -Wl,-T,"$SDK/lib/linker.ld" -Wl,-e,_start -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 \
    "$SDK/lib/crt0.o" "${objects[@]}" -o "$WORK/git.elf" \
    "$ZLIB" "$SDK/lib/libfeatheros_c.a"
"$ARCH-elf-strip" --strip-all -o "$OUT/git.new" "$WORK/git.elf"
mv "$OUT/git.new" "$OUT/git"
printf '%s\n' "$stamp" >"$WORK/configured.stamp"
