#!/usr/bin/env bash
# Builds a GPT disk image with a FAT32 EFI system partition holding Limine, the kernel and the
# initramfs from build/x86_64/, and after it a FAT16 partition "FeatherOS log" (LOG_MIB MiB,
# default 32, with a logs/ directory) to save dmesg to, for a USB stick in an x86-64 UEFI machine.
# TOOLS_MIB=N (default 0: none; 16 or more, 2048 for the toolchain) adds a third partition, an ext4
# volume labelled FEATHERTOOLS that init mounts at /opt (tools/create_toolchain_disk.py);
# LLVM_TOOLS_DIR=dir copies the LLVM tools from dir/x86_64/ into it (by default those
# in build/x86_64/ from the lld and llvm-tools actions, if built; LLVM_TOOLS_DIR=none copies none).
# The SDK (build/x86_64/sdk: headers in /opt/include, libraries and crt0.o in /opt/lib) and clang's
# freestanding headers (/opt/lib/clang/21/include) are copied in too when present.
#
# DEV_STICK=1 makes the stick a development stick (TOOLS_MIB defaults to 3072): the tools above
# plus make, ninja, cmake (with its share/), git, ssh and ssh-keygen (SSH_IMPL, default dropbear;
# the dropbear action builds them) and swift-frontend with the full-Swift runtime
# (swiftc), the `cc`/`c++`/`swiftc` names in /opt/dev (--dev-ux), the toolkit headers and
# libfeatheros_user.a, and the sample projects and the `validate` script of tools/usb_projects/ in /opt/work, owned by uid
# 1000 (the desktop user). CLANGD=1 adds clangd
# (about 50 MB, /opt/bin/clangd; ./build.sh --arch x86_64 clangd), which the code app starts for
# diagnostics when the file exists; without it the code app falls back to the check on save.
#
# Limine's menu has "FeatherOS" (the splash and the desktop), "FeatherOS (text console)" (consoles
# at 1024x768, the fallback) and the text console once for each timer setting to try when the boot
# hangs.
#
# usage: tools/make_usb_stick.sh [image]            (default build/x86_64/featheros-usb.img)
# Needs the artifacts of "./build.sh --arch x86_64 build", python3 and mtools (mformat, mcopy).
# LIMINE_TIMEOUT=N (default 5) sets Limine's menu delay; KERNEL_CMDLINE adds kernel arguments to
# every entry. SCREEN=WxH|auto (default 1920x1080) is the desktop entry's screen; auto leaves it to
# Limine. LIMINE_DEFAULT_ENTRY=1|2 (default 1) is the entry the menu starts with.
# SCALE=100|125|150|200 (default 100): a value above 100 adds /etc/session to the initramfs.
# DEV_STICK=1 first relinks swift-frontend, ld.lld and the llvm tools against the current libc (RELINK_TOOLS=0 skips).
# PROBE=<ip>:<port> needs a PROBE_BUILD=ON build (build/x86_64-probe, the default then) and adds
# /system/probe.conf with that address and a new secret, also written to build/probe/secret for
# tools/probe_server.py. The probe runs what that server sends as administrator: reformat the stick
# afterwards (docs/development/build.md, "Remote probe").
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"
if [ -n "${PROBE:-}" ]; then
    BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build/x86_64-probe}"
else
    BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build/x86_64}"
fi
IMAGE="${1:-$BUILD_DIR/featheros-usb.img}"
TIMEOUT="${LIMINE_TIMEOUT:-5}"
CMDLINE="${KERNEL_CMDLINE:-}"
LOG_MIB="${LOG_MIB:-32}"
DEV_STICK="${DEV_STICK:-0}"
if [ "$DEV_STICK" = 1 ]; then
    TOOLS_MIB="${TOOLS_MIB:-3072}"
else
    TOOLS_MIB="${TOOLS_MIB:-0}"
fi
SCREEN_SIZE="${SCREEN:-1920x1080}"
DEFAULT_ENTRY="${LIMINE_DEFAULT_ENTRY:-1}"
SCALE="${SCALE:-100}"
LIMINE_EFI="$ROOT_DIR/deps/limine/BOOTX64.EFI"
CONFIG="$ROOT_DIR/configs/x86_64/limine.conf"

die() {
    printf 'make_usb_stick: %s\n' "$*" >&2
    exit 1
}

case "$TIMEOUT" in
    "" | *[!0-9]*) die "LIMINE_TIMEOUT must be a number of seconds, not '$TIMEOUT'" ;;
esac
case "$DEFAULT_ENTRY" in
    1 | 2) ;;
    *) die "LIMINE_DEFAULT_ENTRY must be 1 or 2, not '$DEFAULT_ENTRY'" ;;
esac
# 2560x1600 is the largest screen the kernel's console takes.
if [ "$SCREEN_SIZE" != auto ]; then
    if ! [[ "$SCREEN_SIZE" =~ ^([1-9][0-9]{2,3})x([1-9][0-9]{2,3})$ ]] ||
        [ "${BASH_REMATCH[1]}" -gt 2560 ] || [ "${BASH_REMATCH[2]}" -gt 1600 ]; then
        die "SCREEN must be auto or WIDTHxHEIGHT up to 2560x1600, not '$SCREEN_SIZE'"
    fi
fi
case "$TOOLS_MIB" in
    "" | *[!0-9]*) die "TOOLS_MIB must be a number of MiB, not '$TOOLS_MIB'" ;;
esac
if [ "$TOOLS_MIB" -ne 0 ] && [ "$TOOLS_MIB" -lt 16 ]; then
    die "TOOLS_MIB must be 0 or at least 16"
fi
case "$LOG_MIB" in
    "" | *[!0-9]*) die "LOG_MIB must be a number of MiB, not '$LOG_MIB'" ;;
esac
case "$SCALE" in
    100 | 125 | 150 | 200) ;;
    *) die "SCALE must be 100, 125, 150 or 200, not '$SCALE'" ;;
esac
# FAT16 with 4 sectors per cluster needs 4085 to 65524 clusters: 16 MiB to 127 MiB.
if [ "$LOG_MIB" -lt 16 ] || [ "$LOG_MIB" -gt 127 ]; then
    die "LOG_MIB must be between 16 and 127 (FAT16 with 2 KiB clusters)"
fi
for tool in mformat mcopy mmd python3; do
    command -v "$tool" >/dev/null || die "$tool not found (mtools and python3 are needed)"
done
for file in "$BUILD_DIR/kernel.elf" "$BUILD_DIR/initramfs.tar" "$LIMINE_EFI" "$CONFIG"; do
    [ -f "$file" ] || die "$file not found (run './build.sh --arch x86_64 build' first)"
done

# Sectors of 512 bytes; the ESP starts at 1 MiB, the log partition follows it and 1 MiB at the
# end holds the backup GPT.
file_bytes=$(($(wc -c <"$BUILD_DIR/kernel.elf") + $(wc -c <"$BUILD_DIR/initramfs.tar") + 1048576))
partition_mib=$(((file_bytes * 11 / 10 + 1048575) / 1048576 + 8))
if [ "$partition_mib" -lt 64 ]; then
    partition_mib=64
fi
# A fixed ESP size keeps the layout the same across rebuilds, so write_usb_stick.sh --update works.
esp_min="${ESP_MIB:-0}"
if [ "$esp_min" -eq 0 ] && [ "$DEV_STICK" = 1 ]; then
    esp_min=256
fi
if [ "$partition_mib" -lt "$esp_min" ]; then
    partition_mib=$esp_min
fi
partition_sectors=$((partition_mib * 2048))
log_sectors=$((LOG_MIB * 2048))
log_first=$((2048 + partition_sectors))
tools_sectors=$((TOOLS_MIB * 2048))
tools_first=$((log_first + log_sectors))
total_mib=$((partition_mib + LOG_MIB + TOOLS_MIB + 2))
total_sectors=$((total_mib * 2048))

config_file="$(mktemp)"
marker_file="$(mktemp)"
scale_dir="$(mktemp -d)"
trap 'rm -rf "$config_file" "$marker_file" "$scale_dir"' EXIT
initramfs="$scale_dir/initramfs.tar"
cp "$BUILD_DIR/initramfs.tar" "$initramfs"
mkdir "$scale_dir/etc"
if [ "$SCALE" != 100 ]; then
    printf 'scale=%s\n' "$SCALE" >"$scale_dir/etc/session"
    COPYFILE_DISABLE=1 tar -rf "$initramfs" -C "$scale_dir" etc/session
fi
# Commit subjects only: the stick must not carry authors or addresses.
changes="$scale_dir/etc/changes.txt"
if git -C "$ROOT_DIR" rev-parse --git-dir >/dev/null 2>&1; then
    {
        printf 'FeatherOS %s %s' "$(git -C "$ROOT_DIR" rev-parse --abbrev-ref HEAD)" \
            "$(git -C "$ROOT_DIR" rev-parse --short HEAD)"
        git -C "$ROOT_DIR" diff --quiet HEAD || printf ' with uncommitted changes'
        printf '\nstick made %s\n\n' "$(date '+%Y-%m-%d %H:%M')"
        git -C "$ROOT_DIR" log -n 100 --no-merges --date=short --format='%ad %h %s'
    } >"$changes"
else
    printf 'no git history where this stick was made\n' >"$changes"
fi
COPYFILE_DISABLE=1 tar -rf "$initramfs" -C "$scale_dir" etc/changes.txt
if [ -n "${PROBE:-}" ]; then
    [[ "$PROBE" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+:[0-9]+$ ]] || die "PROBE must be <ipv4>:<port>, not '$PROBE'"
    grep -q '^FEATHEROS_PROBE:BOOL=ON$' "$BUILD_DIR/CMakeCache.txt" ||
        die "PROBE needs a PROBE_BUILD=ON build; $BUILD_DIR has no remote probe"
    mkdir "$scale_dir/system"
    python3 "$SCRIPT_DIR/probe_config.py" secret "$ROOT_DIR/build/probe/secret"
    python3 "$SCRIPT_DIR/probe_config.py" conf "$scale_dir/system/probe.conf" "$PROBE" \
        "$ROOT_DIR/build/probe/secret"
    if tar --version 2>/dev/null | grep -q bsdtar; then
        owner=(--uid 0 --gid 0)
    else
        owner=(--owner=0 --group=0)
    fi
    COPYFILE_DISABLE=1 tar -rf "$initramfs" "${owner[@]}" -C "$scale_dir" system/probe.conf
fi

# One menu entry from configs/x86_64/limine.conf's: name, screen (auto: no line), kernel arguments.
entry() {
    printf '\n/%s\n' "$1"
    awk 'found && !/^[[:space:]]*(resolution|cmdline):/ && NF; /^\// { found = 1 }' "$CONFIG"
    if [ "$2" != auto ]; then
        printf '    resolution: %s\n' "$2"
    fi
    if [ -n "$3" ]; then
        printf '    cmdline: %s\n' "$3"
    fi
}

{
    awk '/^\// { exit } { print }' "$CONFIG" | sed "s/^timeout: .*/timeout: $TIMEOUT/"
    printf 'default_entry: %s\n' "$DEFAULT_ENTRY"
    entry "FeatherOS" "$SCREEN_SIZE" "session=desktop boot=splash${CMDLINE:+ $CMDLINE}"
    entry "FeatherOS (text console)" 1024x768 "$CMDLINE"
} >"$config_file"
printf 'The log partition of a FeatherOS stick; hwreport --save writes only where this file is.\n' \
    >"$marker_file"

mkdir -p "$(dirname "$IMAGE")"
rm -f "$IMAGE"
dd if=/dev/zero of="$IMAGE" bs=1048576 count=0 seek="$total_mib" 2>/dev/null

python3 - "$IMAGE" "$total_sectors" "$partition_sectors" "$log_sectors" "$tools_sectors" <<'PY'
import struct
import sys
import uuid
import zlib

path, total, partition, log, tools = sys.argv[1], *map(int, sys.argv[2:6])
first = 2048
last = first + partition - 1
log_first = last + 1
log_last = log_first + log - 1
tools_first = log_last + 1
entries_count, entry_size = 128, 128
entry_sectors = entries_count * entry_size // 512
disk_guid = uuid.uuid4()
esp_type = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b")
data_type = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7")
linux_type = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4")


def make_entry(kind, name, start, end):
    entry = bytearray(entry_size)
    entry[0:16] = kind.bytes_le
    entry[16:32] = uuid.uuid4().bytes_le
    struct.pack_into("<QQQ", entry, 32, start, end, 0)
    entry[56 : 56 + len(name) * 2] = name.encode("utf-16-le")
    return bytes(entry)


used = make_entry(esp_type, "FeatherOS", first, last) + make_entry(
    data_type, "FeatherOS log", log_first, log_last
)
if tools:
    used += make_entry(
        linux_type, "FeatherOS tools", tools_first, tools_first + tools - 1
    )
entries = used + bytes(entries_count * entry_size - len(used))
entries_crc = zlib.crc32(entries)


def header(current, backup, entries_at):
    raw = bytearray(92)
    raw[0:8] = b"EFI PART"
    struct.pack_into("<IIII", raw, 8, 0x00010000, 92, 0, 0)
    struct.pack_into("<QQQQ", raw, 24, current, backup, 34, total - 34)
    raw[56:72] = disk_guid.bytes_le
    struct.pack_into("<QIII", raw, 72, entries_at, entries_count, entry_size, entries_crc)
    struct.pack_into("<I", raw, 16, zlib.crc32(bytes(raw)))
    return bytes(raw) + bytes(512 - 92)


protective = struct.pack("<BBBBBBBBII", 0, 0, 2, 0, 0xEE, 0xFF, 0xFF, 0xFF, 1, total - 1)
mbr = bytearray(512)
mbr[446:462] = protective
mbr[510:512] = b"\x55\xaa"
with open(path, "r+b") as disk:
    disk.write(mbr)
    disk.write(header(1, total - 1, 2))
    disk.write(entries)
    disk.seek((total - 1 - entry_sectors) * 512)
    disk.write(entries)
    disk.write(header(total - 1, 1, total - 1 - entry_sectors))
PY

target="$IMAGE@@1M"
log_target="$IMAGE@@$((log_first * 512))"
mformat -i "$target" -F -T "$partition_sectors" -v FEATHEROS ::
mformat -i "$log_target" -H "$log_first" -T "$log_sectors" -c 4 -v FEATHERLOG ::
if [ "$TOOLS_MIB" -ne 0 ]; then
    tools_volume="$scale_dir/tools.img"
    tools_args=()
    if [ -n "${LLVM_TOOLS_DIR:-}" ] && [ -d "$LLVM_TOOLS_DIR/x86_64" ]; then
        tools_args=(--tools-dir "$LLVM_TOOLS_DIR/x86_64")
    elif [ -z "${LLVM_TOOLS_DIR:-}" ] && [ -f "$BUILD_DIR/ld.lld" ]; then
        tools_args=(--tools-dir "$BUILD_DIR")
    fi
    [ -d "$BUILD_DIR/sdk/include/c" ] && tools_args+=(--sdk-dir "$BUILD_DIR/sdk")
    [ -d "$SCRIPT_DIR/../deps/llvm/clang/lib/Headers" ] && tools_args+=(--clang-headers "$SCRIPT_DIR/../deps/llvm/clang/lib/Headers")
    if [ "$DEV_STICK" = 1 ]; then
        dev_staging="$scale_dir/dev-staging"
        mkdir -p "$dev_staging/work"
        cp -R "$SCRIPT_DIR"/usb_projects/. "$dev_staging/work/"
        chmod 755 "$dev_staging/work/validate" "$dev_staging/work/profile" "$dev_staging/work/cachecheck"
        [ -d "$BUILD_DIR/cmake-share" ] && cp -R "$BUILD_DIR/cmake-share" "$dev_staging/share"
        mkdir -p "$dev_staging/share/samples"
        for sample in "$SCRIPT_DIR"/usb_projects/hello-*; do
            cp -R "$sample" "$dev_staging/share/samples/"
        done
        # These link our libc statically, so a libc change reaches the stick only through a relink.
        if [ "${RELINK_TOOLS:-1}" = 1 ] && [ -z "${PROBE:-}" ]; then
            for action in swift-frontend lld llvm-tools; do
                env -u SCREEN -u SCALE "$ROOT_DIR/build.sh" --arch x86_64 "$action" >/dev/null || die "relinking $action failed (RELINK_TOOLS=0 skips it)"
            done
        fi
        for program in make ninja cmake git swift-frontend; do
            [ -f "$BUILD_DIR/$program" ] || die "DEV_STICK needs $BUILD_DIR/$program (./build.sh --arch x86_64 $program)"
            tools_args+=(--program "$BUILD_DIR/$program")
        done
        if [ "${CLANGD:-0}" = 1 ]; then
            [ -f "$BUILD_DIR/clangd" ] || die "CLANGD=1 needs $BUILD_DIR/clangd (./build.sh --arch x86_64 clangd)"
            tools_args+=(--program "$BUILD_DIR/clangd")
        fi
        # git runs a remote helper only from a file with the executable bit, so it goes on the disk.
        mkdir -p "$dev_staging/bin"
        if [ -f "$BUILD_DIR/programs/git-remote-https-x86_64.elf" ]; then
            x86_64-elf-strip -o "$dev_staging/bin/git-remote-https" "$BUILD_DIR/programs/git-remote-https-x86_64.elf"
        fi
        # fdb reads function names from the target's symbol table, so fdbtarget keeps it.
        if [ -f "$BUILD_DIR/programs/fdb-x86_64.elf" ]; then
            x86_64-elf-strip -o "$dev_staging/bin/fdb" "$BUILD_DIR/programs/fdb-x86_64.elf"
            cp "$BUILD_DIR/programs/fdbtarget-x86_64.elf" "$dev_staging/bin/fdbtarget"
        fi
        # SSH_IMPL (default dropbear) picks the implementation behind /opt/bin/ssh (docs/plans/d7-ssh.md).
        if [ -f "$BUILD_DIR/dbclient" ]; then
            tools_args+=(--ssh-dir "$BUILD_DIR" --ssh-impl "${SSH_IMPL:-dropbear}")
        fi
        swiftc_path="${SWIFTC:-$(sed -n 's/^FEATHEROS_SWIFTC:FILEPATH=//p' "$BUILD_DIR/CMakeCache.txt")}"
        [ -n "$swiftc_path" ] || die "DEV_STICK needs FEATHEROS_SWIFTC in $BUILD_DIR/CMakeCache.txt or SWIFTC"
        swift_usr="$(cd "$(dirname "$swiftc_path")/.." && pwd -P)"
        tools_args+=(--staging "$dev_staging" --dev-ux x86_64 --toolrun-path /system/toolrun --work-owner 1000
            --swift-triple x86_64-unknown-none-elf
            --swift-embedded-module "$BUILD_DIR/src/user/swift_stdlib/module"
            --swift-full-dir "$BUILD_DIR/src/user/swift_runtime"
            --swift-toolchain "$swift_usr" --swift-cxx)
        # The toolkit (headers and libfeatheros_user.a, debug info stripped) for hello-ui-cpp and hello-ui-swift.
        if [ -f "$BUILD_DIR/sdk/lib/libfeatheros_user.a" ]; then
            tools_args+=(--sdk-toolkit)
            command -v x86_64-elf-strip >/dev/null && tools_args+=(--strip-tool "$(command -v x86_64-elf-strip)")
        fi
    fi
    python3 "$SCRIPT_DIR/create_toolchain_disk.py" "$tools_volume" --size-mib "$TOOLS_MIB" \
        ${tools_args[@]+"${tools_args[@]}"} --volume-only --version "${TOOLS_VERSION:-toolchain-disk-v1}"
    dd if="$tools_volume" of="$IMAGE" bs=512 seek="$tools_first" conv=notrunc 2>/dev/null
fi
mmd -i "$log_target" ::/logs
mcopy -i "$log_target" "$marker_file" ::/featheros-log
mcopy -i "$log_target" "$changes" ::/changes.txt
mmd -i "$target" ::/EFI ::/EFI/BOOT
mcopy -i "$target" "$LIMINE_EFI" ::/EFI/BOOT/BOOTX64.EFI
mcopy -i "$target" "$config_file" ::/limine.conf
mcopy -i "$target" "$BUILD_DIR/kernel.elf" ::/kernel.elf
mcopy -i "$target" "$initramfs" ::/initramfs.tar

mdir -i "$target" :: >/dev/null || die "the ESP is not readable"
mdir -i "$target" ::/EFI/BOOT >/dev/null || die "the ESP lacks EFI/BOOT"
mdir -i "$log_target" ::/logs >/dev/null || die "the log partition lacks logs/"

printf 'Wrote %s (%d MiB, Limine timeout %s s).\n' "$IMAGE" "$total_mib" "$TIMEOUT"
printf 'To write it to a stick see docs/hardware-test.md: dd to the wrong disk destroys it.\n'
