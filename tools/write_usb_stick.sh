#!/usr/bin/env bash
# Writes the USB stick image to a disk and reads it back (macOS only).
#   tools/write_usb_stick.sh [options] [disk]     disk: diskN or /dev/diskN; asks if left out
#   --image PATH   default build/x86_64-release/featheros-usb.img
#   --list         show the disks that can be written, then exit
#   --dry-run      run every check and print the commands without running them
#   --no-verify    skip the read-back
# Only external, physical, whole disks are accepted, and the disk's name must be typed again.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
image="$SCRIPT_DIR/../build/x86_64-release/featheros-usb.img"
disk=""
list_only=0
dry_run=0
verify=1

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
        -h | --help)
            sed -n '2,8s/^# \{0,1\}//p' "${BASH_SOURCE[0]}"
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
    elif [ "$(info "$name" VirtualOrPhysical)" = Virtual ]; then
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
        expected="$(shasum -a 256 "$image" | cut -d' ' -f1)"
        [ "$written" = "$expected" ] \
            || die "verification failed: the stick differs from the image; write it again"
        echo "Verified."
    fi
fi

run diskutil eject "/dev/$disk"
[ "$dry_run" = 1 ] || echo "Done. Remove the stick."
