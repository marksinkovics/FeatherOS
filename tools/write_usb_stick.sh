#!/usr/bin/env bash
# Writes the USB stick image to a disk and reads it back (macOS only).
#   tools/write_usb_stick.sh [options] [disk]     disk: diskN or /dev/diskN; asks if left out
#   --image PATH   default build/x86_64-release/featheros-usb.img
#   --list         show the disks that can be written, then exit
#   --dry-run      run every check and print the commands without running them
#   --no-verify    skip the read-back
#   --update       copy only the changed files to the stick's ESP (partition 1); partitions 2 and 3 stay
#   --tools        with --update: also overwrite the differing 1 MiB chunks of partition 3 (/opt/work edits are lost)
# Only external, physical, whole disks are accepted, and the disk's name must be typed again.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
image="$SCRIPT_DIR/../build/x86_64-release/featheros-usb.img"
disk=""
list_only=0
dry_run=0
verify=1
update=0
tools=0

die() {
    echo "write_usb_stick: $*" >&2
    exit 1
}

while [ $# -gt 0 ]; do
    case "$1" in
        --image)
            [ $# -ge 2 ] || die "--image needs a path"
            image="$2"
            shift
            ;;
        --list) list_only=1 ;;
        --dry-run) dry_run=1 ;;
        --no-verify) verify=0 ;;
        --update) update=1 ;;
        --tools) tools=1 ;;
        -h | --help)
            sed -n '2,10s/^# \{0,1\}//p' "${BASH_SOURCE[0]}"
            exit 0
            ;;
        -*) die "unknown option '$1'" ;;
        *)
            [ -z "$disk" ] || die "only one disk at a time"
            disk="$1"
            ;;
    esac
    shift
done

[ "$tools" = 0 ] || [ "$update" = 1 ] || die "--tools only works with --update"
[ "$(uname -s)" = Darwin ] || die "macOS only; on other systems see docs/hardware-test.md"

info() {
    diskutil info -plist "$1" | plutil -extract "$2" raw -o - - 2>/dev/null || true
}

# The whole disks behind /, so that a Mac booted from an external drive cannot overwrite itself.
system_disks() {
    local index=0 store
    info / ParentWholeDisk
    while store="$(diskutil info -plist / \
        | plutil -extract "APFSPhysicalStores.$index.APFSPhysicalStore" raw -o - - 2>/dev/null)"; do
        echo "${store%s[0-9]*}"
        index=$((index + 1))
    done
}
protected="$(system_disks)"

# Test only: a disk image that hdiutil attached may stand in for the stick. A real disk never reports this bus.
test_disk() {
    [ "${FEATHEROS_TEST_DISKIMAGE:-}" = 1 ] && [ "$update" = 1 ] \
        && [ "$(info "$1" BusProtocol)" = "Disk Image" ]
}

# Prints why a disk may not be written; prints nothing when it may.
refusal() {
    local name="$1"
    [[ "$name" =~ ^disk[0-9]+$ ]] || {
        echo "not a whole disk name such as disk4"
        return
    }
    diskutil info "$name" >/dev/null 2>&1 || {
        echo "no such disk"
        return
    }
    if grep -qx "$name" <<<"$protected"; then
        echo "it holds the running system"
    elif [ "$(info "$name" Internal)" != false ]; then
        echo "it is an internal disk"
    elif [ "$(info "$name" WholeDisk)" != true ]; then
        echo "it is not a whole disk"
    elif [ "$(info "$name" VirtualOrPhysical)" = Virtual ] && ! test_disk "$name"; then
        echo "it is a virtual disk"
    elif [ "$(info "$name" WritableMedia)" != true ]; then
        echo "it is write-protected"
    fi
}

candidates() {
    local name
    for name in $(diskutil list external physical | awk '/^\/dev\/disk/ { sub("/dev/", "", $1); print $1 }'); do
        [ -n "$(refusal "$name")" ] || echo "$name"
    done
}

describe() {
    local bytes
    bytes="$(info "$1" TotalSize)"
    printf '%s  %s GB  %s (%s)\n' "$1" \
        "$(awk -v b="$bytes" 'BEGIN { printf "%.1f", b / 1e9 }')" \
        "$(info "$1" MediaName)" "$(info "$1" BusProtocol)"
}

if [ "$list_only" = 1 ]; then
    found="$(candidates)"
    [ -n "$found" ] || die "no external disk found"
    for name in $found; do
        describe "$name"
    done
    exit 0
fi

[ -f "$image" ] || die "no image at $image (build it first: docs/hardware-test.md section 1)"
case "$image" in
    *.iso) die "$image is an ISO; the stick needs featheros-usb.img" ;;
esac
image_bytes="$(stat -f %z "$image")"
[ "$image_bytes" -gt 0 ] && [ $((image_bytes % 512)) -eq 0 ] \
    || die "$image is not a disk image (size $image_bytes bytes)"

if [ -z "$disk" ]; then
    [ -t 0 ] || die "no disk given and no terminal to ask on"
    found="$(candidates)"
    [ -n "$found" ] || die "no external disk found; plug the stick in"
    echo "External disks:"
    number=0
    for name in $found; do
        number=$((number + 1))
        echo "  $number) $(describe "$name")"
    done
    read -r -p "Write to which number (empty to cancel)? " choice
    [[ "$choice" =~ ^[0-9]+$ ]] || die "cancelled"
    disk="$(awk -v n="$choice" 'NR == n' <<<"$found")"
    [ -n "$disk" ] || die "there is no number $choice"
fi

disk="${disk#/dev/}"
disk="${disk/#rdisk/disk}"
reason="$(refusal "$disk")"
[ -z "$reason" ] || die "will not write $disk: $reason"
[ "$image_bytes" -le "$(info "$disk" TotalSize)" ] || die "the image is larger than $disk"

echo
echo "Image: $image ($((image_bytes / 1048576)) MiB)"
echo "Disk:  $(describe "$disk")"
diskutil list "/dev/$disk"
echo

run() {
    if [ "$dry_run" = 1 ]; then
        echo "would run: $*"
    else
        "$@"
    fi
}

priv() {
    if test_disk "$disk"; then "$@"; else sudo "$@"; fi
}

sha() { shasum -a 256 "$1" | cut -d' ' -f1; }

# One "type first last" line per partition, from the first 34 sectors of a disk or image.
gpt_table() {
    python3 -I - "$1" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read(512 * 34)
if d[512:520] != b"EFI PART":
    sys.exit("no GPT")
lba, n, size = struct.unpack("<QII", d[512 + 72:512 + 88])
if lba != 2 or size != 128 or n * size > 32 * 512:
    sys.exit("unexpected GPT layout")
for i in range(n):
    e = d[lba * 512 + i * size:lba * 512 + (i + 1) * size]
    if e[:16] != bytes(16):
        print(e[:16].hex(), *struct.unpack("<QQ", e[32:48]))
PY
}

# Chunk runs ("first count") where the image's partition differs from the disk's.
tools_runs() {
    priv python3 -I - "$image" "/dev/r$disk" "$1" "$2" "$3" <<'PY'
import hashlib, sys, time
img, dev, start, size = sys.argv[1], sys.argv[2], int(sys.argv[3]) * 512, int(sys.argv[4]) * 512
chunk = 1 << 20
total = size // chunk
began = time.monotonic()
runs = []
with open(img, "rb") as a, open(dev, "rb", buffering=0) as b:
    for i in range(total):
        a.seek(start + i * chunk)
        b.seek(start + i * chunk)
        if hashlib.sha256(a.read(chunk)).digest() != hashlib.sha256(b.read(chunk)).digest():
            if runs and runs[-1][0] + runs[-1][1] == i:
                runs[-1][1] += 1
            else:
                runs.append([i, 1])
        if sys.stderr.isatty() and (i % 16 == 15 or i == total - 1):
            left = (time.monotonic() - began) / (i + 1) * (total - i - 1)
            print(f"\r{sys.argv[5]}: {i + 1}/{total} MiB, {int(left) // 60}:{int(left) % 60:02} left ",
                  end="\n" if i == total - 1 else "", file=sys.stderr, flush=True)
for r in runs:
    print(*r)
PY
}

# One open for all runs: closing a written disk makes macOS remount its volumes, and the next open fails.
write_runs() {
    priv python3 -I - "$image" "/dev/r$disk" "$1" "$2" <<'PY'
import os, sys, time
img, dev, start, runs = sys.argv[1], sys.argv[2], int(sys.argv[3]) * 512, sys.argv[4]
chunk = 1 << 20
with open(img, "rb") as a:
    fd = os.open(dev, os.O_WRONLY)
    total = sum(int(line.split()[1]) for line in runs.splitlines())
    done, began = 0, time.monotonic()
    for line in runs.splitlines():
        first, count = map(int, line.split())
        for i in range(first, first + count):
            a.seek(start + i * chunk)
            try:
                if os.pwrite(fd, a.read(chunk), start + i * chunk) != chunk:
                    sys.exit(f"short write at chunk {i}")
            except OSError as e:
                sys.exit(f"chunk {i}: {e.strerror}")
            done += 1
            if sys.stderr.isatty():
                left = (time.monotonic() - began) / done * (total - done)
                print(f"\rWriting: {done}/{total} MiB, {int(left) // 60}:{int(left) % 60:02} left ",
                      end="\n" if done == total else "", file=sys.stderr, flush=True)
    os.close(fd)
PY
}

cleanup() {
    set +e
    [ -z "$stick_mnt" ] || priv diskutil unmount "$stick_mnt" >/dev/null 2>&1
    [ -z "$img_disk" ] || hdiutil detach "/dev/$img_disk" >/dev/null 2>&1
    rm -rf "$stick_tmp"
}

update_stick() {
    local stick_gpt image_table stick_table
    [ "$(info "$disk" DeviceBlockSize)" = 512 ] || die "$disk does not have 512-byte sectors; run the full flash"
    command -v python3 >/dev/null || die "python3 is needed to read the partition tables"
    stick_tmp="$(mktemp -d)"
    stick_gpt="$stick_tmp/gpt"
    img_disk=""
    stick_mnt=""
    trap cleanup EXIT

    test_disk "$disk" || sudo -v
    priv dd if="/dev/r$disk" bs=512 count=34 of="$stick_gpt" 2>/dev/null || die "cannot read the partition table of $disk"
    image_table="$(gpt_table "$image")" || die "the image has no usable GPT"
    stick_table="$(gpt_table "$stick_gpt")" || die "$disk has no usable GPT; run the full flash (without --update)"
    if [ "$image_table" != "$stick_table" ]; then
        echo "Image partitions (type first last):" >&2
        echo "$image_table" >&2
        echo "$disk partitions:" >&2
        echo "$stick_table" >&2
        die "the layout of $disk differs from the image; run the full flash (without --update)"
    fi
    echo "Layout matches: $(wc -l <<<"$image_table" | tr -d ' ') partitions (type, first and last sector)."

    img_disk="$(attach_image)"
    [ -n "$img_disk" ] || die "cannot attach $image"
    if [ "$(info "${disk}s1" VolumeName)" != "$(info "${img_disk}s1" VolumeName)" ]; then
        die "the ESP labels differ ($(info "${disk}s1" VolumeName) on the stick); run the full flash"
    fi

    local img_mnt="$stick_tmp/image" mode=""
    mkdir "$img_mnt" "$stick_tmp/stick"
    diskutil mount readOnly -mountOptions noowners,nobrowse -mountPoint "$img_mnt" "/dev/${img_disk}s1" >/dev/null \
        || die "cannot mount the image's ESP"
    [ -n "$(esp_files "$img_mnt")" ] || die "the image's ESP looks empty; is another run using $image?"
    [ "$dry_run" = 0 ] || mode=readOnly
    diskutil unmountDisk "/dev/$disk" >/dev/null
    # macOS lets only root mount a physical disk's EFI partition.
    priv diskutil mount $mode -mountOptions noowners,nobrowse -mountPoint "$stick_tmp/stick" "/dev/${disk}s1" >/dev/null \
        || die "cannot mount ${disk}s1"
    stick_mnt="$stick_tmp/stick"

    local rel src dst updated=0 unchanged=0
    while IFS= read -r rel; do
        rel="${rel#./}"
        src="$img_mnt/$rel"
        dst="$stick_mnt/$rel"
        if [ -f "$dst" ] && [ "$(stat -f %z "$src")" = "$(stat -f %z "$dst")" ] && [ "$(sha "$src")" = "$(sha "$dst")" ]; then
            echo "unchanged  $rel"
            unchanged=$((unchanged + 1))
            continue
        fi
        if [ "$dry_run" = 1 ]; then
            echo "would update  $rel"
        else
            priv mkdir -p "$(dirname "$dst")"
            priv cp "$src" "$dst" || die "cannot write $dst"
            [ "$(sha "$src")" = "$(sha "$dst")" ] || die "$rel differs after the copy"
            echo "updated    $rel"
        fi
        updated=$((updated + 1))
    done < <(esp_files "$img_mnt")
    while IFS= read -r rel; do
        [ -e "$img_mnt/$rel" ] || echo "extra (kept)  ${rel#./}"
    done < <(esp_files "$stick_mnt")
    echo "$updated to update, $unchanged unchanged."

    run sync
    priv diskutil unmount "$stick_mnt" >/dev/null || die "cannot unmount the ESP of $disk"
    stick_mnt=""

    if [ "$tools" = 1 ]; then
        update_tools "$image_table"
    fi
    if [ "$dry_run" = 0 ]; then
        diskutil unmountDisk "/dev/$disk" >/dev/null || true
        if test_disk "$disk"; then
            echo "Done. Test disk, not ejected."
        else
            diskutil eject "/dev/$disk" && echo "Done. Remove the stick."
        fi
    fi
}

attach_image() {
    local out
    out="$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount -readonly "$image")" || die "cannot attach $image"
    awk '/^\/dev\/disk[0-9]+[ \t]/ { sub("/dev/", "", $1); print $1; exit }' <<<"$out"
}

esp_files() {
    (cd "$1" && find . -type f ! -name '._*' ! -name .DS_Store \
        ! -path './.fseventsd/*' ! -path './.Spotlight-V100/*' ! -path './.Trashes/*' | sort)
}

update_tools() {
    local line start size runs count=0 first n answer
    line="$(awk 'NR == 3' <<<"$1")"
    [ -n "$line" ] || {
        echo "--tools: the image has no partition 3; nothing to do."
        return
    }
    read -r _ start size <<<"$line"
    size=$((size - start + 1))
    [ $((start % 2048)) -eq 0 ] && [ $((size % 2048)) -eq 0 ] || die "partition 3 is not aligned to 1 MiB; run the full flash"
    echo "Comparing partition 3 ($((size / 2048)) MiB) in 1 MiB chunks..."
    runs="$(tools_runs "$start" "$size" Comparing)"
    while read -r first n; do
        [ -n "$first" ] && count=$((count + n))
    done <<<"$runs"
    echo "$count MiB of partition 3 differ."
    [ "$count" -gt 0 ] || return 0
    if [ "$dry_run" = 1 ]; then
        echo "would write $count MiB to partition 3 of $disk"
        return
    fi
    echo "WARNING: this overwrites $count MiB of FEATHERTOOLS, including edits and files in /opt/work."
    if [ -t 0 ] || test_disk "$disk"; then
        read -r -p "Type 'overwrite tools' to continue: " answer
    else
        die "no terminal to confirm on"
    fi
    [ "$answer" = "overwrite tools" ] || die "cancelled"
    diskutil unmountDisk "/dev/$disk" >/dev/null || die "cannot unmount $disk"
    write_runs "$start" "$runs" || die "write failed; partition 3 is incomplete, run the same command again"
    sync
    [ -z "$(tools_runs "$start" "$size" Verifying)" ] || die "partition 3 still differs after the write"
    echo "Partition 3 updated and verified."
}

if [ "$update" = 1 ]; then
    if [ "$dry_run" = 0 ]; then
        if [ -t 0 ] || test_disk "$disk"; then
            echo "The ESP files of $disk that differ from the image will be replaced."
            [ "$tools" = 1 ] || echo "Partition 2 (logs) and partition 3 (tools, /opt/work) are not touched."
            read -r -p "Type $disk to continue: " answer
            [ "$answer" = "$disk" ] || die "cancelled"
        else
            die "no terminal to confirm on"
        fi
    fi
    update_stick
    exit 0
fi

if [ "$dry_run" = 0 ]; then
    [ -t 0 ] || die "no terminal to confirm on"
    echo "EVERYTHING on $disk will be erased. There is no undo."
    read -r -p "Type $disk to continue: " answer
    [ "$answer" = "$disk" ] || die "cancelled"
    sudo -v
    # The disk numbers can change while the question waits.
    reason="$(refusal "$disk")"
    [ -z "$reason" ] || die "will not write $disk: $reason"
fi

expected_file=""
if [ "$verify" = 1 ] && [ "$dry_run" = 0 ]; then
    expected_file="$(mktemp)"
    trap 'rm -f "$expected_file"' EXIT
    shasum -a 256 "$image" | cut -d' ' -f1 >"$expected_file" &
    hash_job=$!
fi

run diskutil unmountDisk "/dev/$disk"
run sudo dd if="$image" of="/dev/r$disk" bs=4m status=progress
run sync

if [ "$verify" = 1 ]; then
    # macOS mounts the new volumes by itself and may write to them.
    run diskutil unmountDisk "/dev/$disk"
    if [ "$dry_run" = 1 ]; then
        echo "would read $image_bytes bytes back from /dev/r$disk and compare SHA-256"
    else
        echo "Verifying..."
        blocks=$(((image_bytes + 4194303) / 4194304))
        written="$(sudo dd if="/dev/r$disk" bs=4m count="$blocks" 2>/dev/null \
            | head -c "$image_bytes" | shasum -a 256 | cut -d' ' -f1)"
        wait "$hash_job"
        expected="$(cat "$expected_file")"
        [ "$written" = "$expected" ] \
            || die "verification failed: the stick differs from the image; write it again"
        echo "Verified."
    fi
fi

run diskutil eject "/dev/$disk"
[ "$dry_run" = 1 ] || echo "Done. Remove the stick."
