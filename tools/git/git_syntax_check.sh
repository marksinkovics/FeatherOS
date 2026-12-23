#!/usr/bin/env bash
# Spike D4 step 2: -fsyntax-only compile of git's C sources against FeatherOS's libc headers, one log per file.
# usage: git_syntax_check.sh <arch> [work-dir]
# Needs deps/git (pinned tag, shallow) with its generated headers: make command-list.h config-list.h hook-list.h GIT-VERSION-FILE.
# OBJECTS=1 compiles at -O2 to <work>/obj/ instead and prints the summed section sizes.
# The summary counts the diagnostics by message (errors only), most frequent first.
set -uo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
ARCH="${1:?architecture}"
SRC="${GIT_SRC:-$REPO_ROOT/deps/git}"
WORK="${2:-$REPO_ROOT/build/git-spike/$ARCH}"
case "$ARCH" in
    x86_64) arch_flags="-mno-red-zone" ;;
    aarch64) arch_flags="" ;;
    *)
        echo "unsupported architecture $ARCH" >&2
        exit 1
        ;;
esac
rm -rf "$WORK/log" "$WORK/shim"
mkdir -p "$WORK/log" "$WORK/shim/sys" "$WORK/shim/netinet"
# Headers the libc lacks, shimmed empty so that the later errors show; each is a finding.
SHIMMED=(netinet/tcp.h syslog.h utime.h libgen.h paths.h sys/param.h sys/select.h)
for header in "${SHIMMED[@]}"; do : >"$WORK/shim/$header"; done

defines=(-DNO_GETTEXT -DNO_ICONV -DNO_OPENSSL -DNO_CURL -DNO_EXPAT -DNO_MMAP -DNO_PTHREADS
    -DNO_SYS_POLL_H -DSHA1DC_NO_STANDARD_INCLUDES -DSHA1DC_INIT_SAFE_HASH_DEFAULT=0
    -DSHA1_DC -DSHA1DC_CUSTOM_INCLUDE_SHA1_C="\"git-compat-util.h\""
    -DSHA1DC_CUSTOM_INCLUDE_UBC_CHECK_C="\"git-compat-util.h\""
    '-DGIT_EXEC_PATH="/opt/libexec/git-core"' '-DGIT_INFO_PATH="/opt/share/info"'
    '-DGIT_HTML_PATH="/opt/share/doc/git-doc"' '-DGIT_MAN_PATH="/opt/share/man"'
    '-DDEFAULT_GIT_TEMPLATE_DIR="/opt/share/git-core/templates"' '-DETC_GITCONFIG="/etc/gitconfig"'
    '-DETC_GITATTRIBUTES="/etc/gitattributes"' '-DGIT_LOCALE_PATH="/opt/share/locale"'
    '-DPAGER_ENV="LESS=FRX LV=-c"' '-DFALLBACK_RUNTIME_PREFIX="/opt"' '-DBINDIR="/opt/bin"'
    '-DGIT_VERSION="2.56.1"' '-DGIT_BUILT_FROM_COMMIT="0"' '-DSHELL_PATH="/system/shell"'
    '-DDEFAULT_EDITOR="vi"' '-DGIT_HOST_CPU="'"$ARCH"'"' -DGIT_USER_AGENT='"git/2.56.1"'
    '-DDEFAULT_PAGER="more"' -DUSE_NSEC -DREG_STARTEND=4 -DHAVE_STRINGS_H -DNO_STRCASESTR -DNO_MEMMEM -DNO_STRLCPY)
flags=(-std=gnu99 -I "$WORK/shim" -fsyntax-only -ffreestanding -fno-builtin -DARCH_"$ARCH" $arch_flags
    -isystem "$REPO_ROOT/src/libc/include" -I "$SRC" -I "$SRC/compat" -I "$SRC/reftable/../"
    -I "$REPO_ROOT/deps/zlib" "${defines[@]}")

# Network, test helpers and the Windows/Mac shims are left out.
skip='^(http|http-.*|remote-curl|imap-send|daemon|credential-.*|test-.*|scalar|shell|sh-i18n--envsubst|fuzz-.*|headless-.*)\.c$'
files=()
while IFS= read -r file; do
    files+=("$file")
done < <(cd "$SRC" && ls ./*.c builtin/*.c refs/*.c xdiff/*.c ewah/*.c reftable/*.c trace2/*.c \
    compat/terminal.c compat/obstack.c sha1dc/*.c sha1dc_git.c 2>/dev/null |
    sed 's#^\./##' | grep -Ev "$skip")

total=${#files[@]}
failed=0
for file in "${files[@]}"; do
    log="$WORK/log/${file//\//_}.log"
    if [ "${OBJECTS:-0}" = 1 ]; then
        object="$WORK/obj/${file//\//_}.o"
        mkdir -p "$WORK/obj"
        "$ARCH-elf-gcc" "${flags[@]/-fsyntax-only/-O2}" -c "$SRC/$file" -o "$object" 2>"$log" || failed=$((failed + 1))
        continue
    fi
    if ! "$ARCH-elf-gcc" "${flags[@]}" -c "$SRC/$file" -o /dev/null 2>"$log"; then
        failed=$((failed + 1))
    fi
done
echo "$total files, $failed with errors"
if [ "${OBJECTS:-0}" = 1 ]; then
    "$ARCH-elf-size" -t "$WORK"/obj/*.o | tail -1
    exit 0
fi
errors="$WORK/errors.txt"
cat "$WORK"/log/*.log | grep -E 'error:' | sed -E 's#^[^ ]*: ##' >"$errors"
echo "--- by message kind"
sed -E "s#'[^']*'#'X'#g; s#‘[^’]*’#'X'#g" "$errors" | sort | uniq -c | sort -rn | head -20
echo "--- implicit declarations and undeclared names, by number of files"
grep -hE "implicit declaration of function|undeclared" "$WORK"/log/*.log | grep -E 'error:' |
    sed -E "s#.*(implicit declaration of function|error:) [^'‘]*['‘]([^'’]*)['’].*#\\2#" | sort | uniq -c | sort -rn | head -80
