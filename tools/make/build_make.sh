#!/usr/bin/env bash
# Builds GNU make for FeatherOS from deps/make (4.4.1, patched by tools/make/make.patch) against the SDK.
# usage: build_make.sh <arch> <build-dir>
# <build-dir> is build/<arch>; it must hold sdk/. Writes <build-dir>/make, stripped.
# GPL-3: make is a separate program and is linked into nothing (docs/development/build.md, "make").
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
OUT="$(cd -- "${2:?build directory}" && pwd)"
SRC="${MAKE_SRC:-$REPO_ROOT/deps/make}"
SDK="$OUT/sdk"
WORK="$OUT/make-build"

[ -f "$SDK/lib/libfeatheros_c.a" ] || {
    echo "build_make.sh: no SDK in $SDK (run build.sh sdk first)" >&2
    exit 1
}
case "$ARCH" in
    x86_64) arch_flags="-mno-red-zone" ;;
    aarch64) arch_flags="-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small" ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac

stamp="$(cat "$SCRIPT_DIR/make.patch" "$SCRIPT_DIR/build_make.sh" "$SDK/VERSION" | cksum)"
if [ "$(cat "$WORK/configured.stamp" 2>/dev/null || true)" != "$stamp" ]; then
    rm -rf "$WORK"
fi
mkdir -p "$WORK/obj" "$WORK/inc"

# What configure would find; the SDK has no confstr, getloadavg, sys/param.h or mkfifo.
cat >"$WORK/inc/config.h" <<'CONFIG'
#define PACKAGE "make"
#define PACKAGE_NAME "GNU Make"
#define PACKAGE_TARNAME "make"
#define PACKAGE_VERSION "4.4.1"
#define PACKAGE_STRING "GNU Make 4.4.1"
#define PACKAGE_BUGREPORT "bug-make@gnu.org"
#define PACKAGE_URL "https://www.gnu.org/software/make/"
#define VERSION "4.4.1"
#define STDC_HEADERS 1
#define HAVE_ALLOCA 1
#define alloca __builtin_alloca
#define HAVE_DIRENT_H 1
#define HAVE_FCNTL_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_LIMITS_H 1
#define HAVE_LOCALE_H 1
#define HAVE_SPAWN_H 1
#define HAVE_STDBOOL_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRINGS_H 1
#define HAVE_STRING_H 1
#define HAVE_SYS_RESOURCE_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_SYS_WAIT_H 1
#define HAVE_UNISTD_H 1
#define HAVE_ATEXIT 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_DUP2 1
#define HAVE_FDOPEN 1
#define HAVE_GETCWD 1
#define HAVE_GETTIMEOFDAY 1
#define HAVE_ISATTY 1
#define HAVE_LSTAT 1
#define HAVE_MKSTEMP 1
#define HAVE_PIPE 1
#define HAVE_POSIX_SPAWN 1
#define HAVE_READLINK 1
#define HAVE_SA_RESTART 1
#define HAVE_SETVBUF 1
#define HAVE_SIGACTION 1
#define HAVE_SIG_ATOMIC_T 1
#define HAVE_STRCASECMP 1
#define HAVE_STRCOLL 1
#define HAVE_STRDUP 1
#define HAVE_STRERROR 1
#define HAVE_STRNCASECMP 1
#define HAVE_STRNDUP 1
#define HAVE_STRSIGNAL 1
#define HAVE_STRTOLL 1
#define HAVE_STRUCT_DIRENT_D_TYPE 1
#define HAVE_UMASK 1
#define HAVE_WAITPID 1
#define HAVE_LONG_LONG_INT 1
#define HAVE_UNSIGNED_LONG_LONG_INT 1
#define HAVE_INTMAX_T 1
#define HAVE_UINTMAX_T 1
#define HAVE_DECL_DLOPEN 0
#define HAVE_DECL_DLSYM 0
#define HAVE_DECL_DLERROR 0
#define HAVE_DECL_GETLOADAVG 0
#define FILE_TIMESTAMP_HI_RES 1
#define ST_MTIM_NSEC st_mtim.tv_nsec
#define USE_POSIX_SPAWN 1
#define PATH_SEPARATOR_CHAR ':'
#define MAKE_HOST "FeatherOS"
#define SCCS_GET "get"
#define MK_CONFIGURE 1
#define POSIX 1
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
/* The libc has no putenv: its table copies strings, so setenv does the job. */
static inline int feather_putenv(char *entry)
{
    char *eq = strchr(entry, '=');
    char name[256];
    if (eq == NULL || (size_t)(eq - entry) >= sizeof name)
        return -1;
    memcpy(name, entry, (size_t)(eq - entry));
    name[eq - entry] = 0;
    return setenv(name, eq + 1, 1);
}
#define putenv feather_putenv
static inline int getloadavg(double *load, int count)
{
    (void)load;
    (void)count;
    return -1;
}
#define strcoll strcmp
#define eaccess access
#define _GL_ATTRIBUTE_MALLOC
#define _GL_ATTRIBUTE_DEALLOC_FREE
#define _GL_ATTRIBUTE_RETURNS_NONNULL
#include "mkcustom.h"
CONFIG
cat >"$WORK/inc/ar.h" <<'AR'
#define ARMAG "!<arch>\n"
#define SARMAG 8
#define ARFMAG "`\n"
struct ar_hdr
{
    char ar_name[16];
    char ar_date[12];
    char ar_uid[6];
    char ar_gid[6];
    char ar_mode[8];
    char ar_size[10];
    char ar_fmag[2];
};
AR
cp "$SRC/lib/glob.in.h" "$WORK/inc/glob.h"
cp "$SRC/lib/fnmatch.in.h" "$WORK/inc/fnmatch.h"

sources=(src/ar src/arscan src/commands src/default src/dir src/expand src/file src/function src/getopt
    src/getopt1 src/guile src/hash src/implicit src/job src/load src/loadapi src/main src/misc src/output
    src/posixos src/read src/remake src/remote-stub src/rule src/shuffle src/signame src/strcache
    src/variable src/version src/vpath lib/glob lib/fnmatch lib/concat-filename lib/findprog-in)

flags=(-std=gnu11 -O2 -g0 -DARCH_"$ARCH" -DHAVE_CONFIG_H -DFEATHEROS -ffreestanding -fno-builtin
    -fno-stack-protector -fpie $arch_flags -w -I "$WORK/inc" -I "$SRC/src" -I "$SRC/lib"
    '-DLIBDIR="/opt/lib"' '-DINCLUDEDIR="/opt/include"' '-DLOCALEDIR="/opt/share/locale"'
    -isystem "$SDK/include/c")

cc="$ARCH-elf-gcc"
objects=()
for name in "${sources[@]}"; do
    object="$WORK/obj/${name//\//_}.o"
    objects+=("$object")
    if [ ! -f "$object" ] || [ "$SRC/$name.c" -nt "$object" ]; then
        "$cc" "${flags[@]}" -c "$SRC/$name.c" -o "$object" || {
            echo "build_make.sh: failed: $name.c" >&2
            exit 1
        }
    fi
done

"$cc" -O2 -pie -nostdlib -nodefaultlibs -Wl,--no-dynamic-linker -Wl,-z,text \
    -Wl,-T,"$SDK/lib/linker.ld" -Wl,-e,_start -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 \
    "$SDK/lib/crt0.o" "${objects[@]}" -o "$WORK/make.elf" "$SDK/lib/libfeatheros_c.a"
"$ARCH-elf-strip" --strip-all -o "$OUT/make.new" "$WORK/make.elf"
mv "$OUT/make.new" "$OUT/make"
printf '%s\n' "$stamp" >"$WORK/configured.stamp"
