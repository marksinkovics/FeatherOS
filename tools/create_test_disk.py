#!/usr/bin/env python3

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib
from pathlib import Path

import disk_accounts
import jpeg_encode

DISK_SIZE = 230 * 1024 * 1024
SECTOR_SIZE = 512
DISK_SECTORS = DISK_SIZE // SECTOR_SIZE
# Each volume ends where the next starts: the root's ext4 (191 MiB, which
# holds every program of a Debug build, about 75 MB, with room to grow), FAT16
# (16 MiB) from 192 MiB and ext3 (4 MiB) from 208 MiB. An MBR holds four
# entries, so the fourth is an extended container (14 MiB from 212 MiB) of two
# logical partitions, as Linux's fdisk lays them out: each logical starts 1
# MiB (2048 sectors) after its EBR, the data ext4 (4 MiB) and ext2 (8 MiB).
# GPT holds the same volumes at the same sectors and numbers, with entry 4
# empty. The last 4 MiB stay free in both layouts, clear of GPT's backup
# table.
ROOT_START = 2048
FAT16_START = 393216
EXT3_START = 425984
EXT3_END = 434176
CONTAINER_START = 434176
CONTAINER_END = 462848
LOGICAL_GAP = 2048
EBR1_SECTOR = CONTAINER_START
DATA_START = EBR1_SECTOR + LOGICAL_GAP
DATA_END = 444416
EBR2_SECTOR = DATA_END
EXT2_START = EBR2_SECTOR + LOGICAL_GAP
EXT2_END = CONTAINER_END
FAT16_CLUSTER_SECTORS = 4
FAT16_PARTITION_TYPE = 0x06
LINUX_PARTITION_TYPE = 0x83
PROTECTIVE_PARTITION_TYPE = 0xEE
GPT_ENTRY_COUNT = 128
GPT_ENTRY_SIZE = 128
# Partition entries take 32 sectors; with the header, each copy of the table
# needs 33.
GPT_TABLE_SECTORS = 1 + GPT_ENTRY_COUNT * GPT_ENTRY_SIZE // SECTOR_SIZE
BASIC_DATA_TYPE = uuid.UUID("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7")
LINUX_FILESYSTEM_TYPE = uuid.UUID("0FC63DAF-8483-4772-8E79-3D69D8477DE4")
# Fixed GUIDs and times keep the image reproducible.
DISK_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D01")
FAT16_PARTITION_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D02")
ROOT_PARTITION_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D03")
EXT2_VOLUME_UUID = "6f2d7e52-3c8e-4d4b-9a51-7a0e5b1c2d04"
EXT3_VOLUME_UUID = "6f2d7e52-3c8e-4d4b-9a51-7a0e5b1c2d05"
EXT4_VOLUME_UUID = "6f2d7e52-3c8e-4d4b-9a51-7a0e5b1c2d06"
EXT3_PARTITION_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D07")
EXT2_PARTITION_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D08")
EXT4_DATA_VOLUME_UUID = "6f2d7e52-3c8e-4d4b-9a51-7a0e5b1c2d09"
DATA_PARTITION_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D0A")
EXTENDED_PARTITION_TYPE = 0x05
EXT2_TIME = 1767225600
# mtools writes this file with a VFAT long name, which the kernel must read.
LONG_NAME_FILE = "Read Me First.txt"
LONG_NAME_CONTENTS = b"Long names from mtools work.\n"
# The root's directories besides lost+found: the shell starts in /home, and
# the build's programs go to /bin and /sbin.
ROOT_DIRECTORIES = ("home", "bin", "sbin", "etc")
ACCOUNT_HOME = "home/feather"
PROGRAM_MODE = 0o755
REPOSITORY = Path(__file__).resolve().parent.parent
INITRAMFS = REPOSITORY / "initramfs"
SESSION_APPS_DIRECTORY = "/etc/desktop/apps"
# The ext4 root's /samples, which the STORAGE kernel test and the shell part
# ext4.py read; everything on the root belongs to user and group 0. extents.bin
# is 2 MiB of 1 KiB blocks in which every fourth block is zeros, which mke2fs
# leaves out as a hole, so its 512 extents need an extent tree of depth 2.
SAMPLES = "samples"
EXT4_BLOCK_SIZE = 1024
EXT4_EXTENT_BLOCKS = 2048
EXT4_HOLE_EVERY = 4


def ext4_block(block):
    if block % EXT4_HOLE_EVERY == EXT4_HOLE_EVERY - 1:
        return bytes(EXT4_BLOCK_SIZE)
    return b"".join(
        b"ext4 block %04d line %02d extents\n" % (block, line)
        for line in range(EXT4_BLOCK_SIZE // 32)
    )


EXT4_FILES = {
    "hello.txt": b"Hello from the ext4 partition.\n",
    "extents.bin": b"".join(
        ext4_block(block) for block in range(EXT4_EXTENT_BLOCKS)
    ),
    "docs/nested/deep.txt": b"nested ext4 file\n",
}
EXT4_LINKS = {"link": "docs/nested/deep.txt"}
# The ext2 partition, which the STORAGE kernel test and the shell part ext2.py
# read and write. big.txt is past 64 KiB, so it needs an indirect block.
# Version 2, so that a boot with root= on one of these volumes does not offer
# to tighten it and write into the shared image.
VOLUME_VERSION = {
    "etc/security-version": f"{disk_accounts.SECURITY_VERSION}\n".encode()
}
EXT2_FILES = {
    "hello.txt": b"Hello from the ext2 partition.\n",
    "big.txt": b"".join(b"ext2 line %05d\n" % line for line in range(5000)),
    "docs/notes/deep.txt": b"nested ext2 file\n",
    "a-file-name-longer-than-sixty-three-characters-that-fat16-cannot-hold"
    ".txt": b"long ext2 name\n",
}
# Under 60 bytes a link's target lives in its inode; a longer one takes a
# block of its own.
EXT2_LINKS = {
    "fast-link": "hello.txt",
    "slow-link": "docs/notes/" + "../notes/" * 5 + "deep.txt",
}
# Owners and modes, which `ls -l` in the shell test shows: whatever builds
# the image, everything on the ext2 partition belongs to user and group 1000
# except lost+found, files are 0644, directories 0755 and links 0777, and
# hello.txt is 0640, owned by group 100.
EXT2_OWNER = 1000
EXT2_SPECIAL_MODES = {"hello.txt": 0o640}
EXT2_SPECIAL_GROUPS = {"hello.txt": 100}
# The ext3 partition, which FeatherOS mounts read-write: the STORAGE kernel
# test and the shell part ext4.py read it, and everything on it belongs to user
# and group 0. big.txt needs an indirect block.
EXT3_FILES = {
    "hello.txt": b"Hello from the ext3 partition.\n",
    "big.txt": b"".join(b"ext3 line %05d\n" % line for line in range(3000)),
    "docs/readme.txt": b"ext3 subdirectory file\n",
}
EXT3_LINKS = {"link": "docs/readme.txt"}
# The second ext4 volume (vda5), which FeatherOS mounts beside the root: the
# STORAGE kernel test (CheckSecondExt4) and the shell part ext4.py read it.
# /samples/hello.txt has the root's path with other contents.
DATA_FILES = {
    "hello.txt": b"Hello from the second ext4 partition.\n",
    f"{SAMPLES}/hello.txt": b"data volume\n",
}
E2FSPROGS_DIRECTORIES = (
    "/opt/homebrew/opt/e2fsprogs/sbin",
    "/usr/local/opt/e2fsprogs/sbin",
)


def mbr_entry(partition_type, first_sector, sector_count):
    entry = bytearray(16)
    entry[1:4] = bytes((0, 2, 0))
    entry[4] = partition_type
    entry[5:8] = bytes((0xFE, 0xFF, 0xFF))
    struct.pack_into("<II", entry, 8, first_sector, sector_count)
    return entry


def write_mbr(disk_file, *entries):
    mbr = bytearray(SECTOR_SIZE)
    for index, entry in enumerate(entries):
        mbr[446 + 16 * index : 462 + 16 * index] = entry
    mbr[510:512] = b"\x55\xaa"
    disk_file.seek(0)
    disk_file.write(mbr)


def write_ebr(disk_file, sector, logical, link=None):
    """logical is (type, start relative to this EBR, count); link is (type,
    start relative to the container, count)."""
    ebr = bytearray(SECTOR_SIZE)
    ebr[446:462] = mbr_entry(*logical)
    if link is not None:
        ebr[462:478] = mbr_entry(*link)
    ebr[510:512] = b"\x55\xaa"
    disk_file.seek(sector * SECTOR_SIZE)
    disk_file.write(ebr)


def gpt_header(
    current,
    backup,
    entries_sector,
    entries_crc,
    sector_size=SECTOR_SIZE,
    disk_sectors=DISK_SECTORS,
):
    table_sectors = 1 + GPT_ENTRY_COUNT * GPT_ENTRY_SIZE // sector_size
    header = bytearray(sector_size)
    struct.pack_into(
        "<8sIIIIQQQQ16sQIII",
        header,
        0,
        b"EFI PART",
        0x00010000,
        92,
        0,
        0,
        current,
        backup,
        table_sectors + 1,
        disk_sectors - table_sectors - 1,
        DISK_GUID.bytes_le,
        entries_sector,
        GPT_ENTRY_COUNT,
        GPT_ENTRY_SIZE,
        entries_crc,
    )
    # The header CRC covers the header with its own CRC field zeroed.
    struct.pack_into("<I", header, 16, zlib.crc32(header[:92]))
    return header


def write_gpt(
    disk_file, partitions, sector_size=SECTOR_SIZE, disk_sectors=DISK_SECTORS
):
    table_sectors = 1 + GPT_ENTRY_COUNT * GPT_ENTRY_SIZE // sector_size
    entries = bytearray(GPT_ENTRY_COUNT * GPT_ENTRY_SIZE)
    for index, partition in enumerate(partitions):
        if partition is None:
            continue
        type_guid, guid, first, last, name = partition
        struct.pack_into(
            "<16s16sQQQ72s",
            entries,
            index * GPT_ENTRY_SIZE,
            type_guid.bytes_le,
            guid.bytes_le,
            first,
            last,
            0,
            name.encode("utf-16-le"),
        )
    entries_crc = zlib.crc32(entries)
    backup_header = disk_sectors - 1
    backup_entries = disk_sectors - table_sectors
    write_mbr(
        disk_file,
        mbr_entry(
            PROTECTIVE_PARTITION_TYPE, 1, min(disk_sectors - 1, 0xFFFFFFFF)
        ),
    )
    for header_sector, entries_sector, other in (
        (1, 2, backup_header),
        (backup_header, backup_entries, 1),
    ):
        disk_file.seek(entries_sector * sector_size)
        disk_file.write(entries)
        disk_file.seek(header_sector * sector_size)
        disk_file.write(
            gpt_header(
                header_sector,
                other,
                entries_sector,
                entries_crc,
                sector_size,
                disk_sectors,
            )
        )


def find_mke2fs():
    """Homebrew's keg-only e2fsprogs first, as src/fs/core's CMake looks."""
    for directory in E2FSPROGS_DIRECTORIES:
        candidate = Path(directory) / "mke2fs"
        if os.access(candidate, os.X_OK):
            return str(candidate)
    found = shutil.which("mke2fs") or shutil.which(
        "mke2fs", path="/usr/sbin:/sbin"
    )
    if found is None:
        sys.exit(
            "create_test_disk.py: mke2fs not found; install e2fsprogs "
            "(brew install e2fsprogs, or apt install e2fsprogs)"
        )
    return found


def find_debugfs(mke2fs):
    beside = Path(mke2fs).parent / "debugfs"
    if os.access(beside, os.X_OK):
        return str(beside)
    found = shutil.which("debugfs") or shutil.which(
        "debugfs", path="/usr/sbin:/sbin"
    )
    if found is None:
        sys.exit("create_test_disk.py: debugfs not found beside mke2fs")
    return found


def ext2_owner_of(name):
    return EXT2_OWNER, EXT2_SPECIAL_GROUPS.get(name, EXT2_OWNER)


def root_owner_of(name):
    if name == ACCOUNT_HOME:
        return disk_accounts.HOME_USER, disk_accounts.HOME_USER
    return 0, 0


def root_modes():
    """Full i_mode values (type and permission bits) for the root's account
    files and the home."""
    modes = {
        f"etc/{name}": 0o100000 | mode
        for name, (_, mode) in disk_accounts.ETC_FILES.items()
    }
    modes[ACCOUNT_HOME] = 0o040000 | disk_accounts.HOME_MODE
    return modes


def set_owners(
    debugfs, volume_path, names, links, owner_of, environment, modes=None
):
    """-d copies the host's owners, and the host's modes for links."""
    commands = []
    for name in names:
        user, group = owner_of(name)
        commands.append(f"sif /{name} uid {user}")
        commands.append(f"sif /{name} gid {group}")
        if name in links:
            commands.append(f"sif /{name} mode 0120777")
        if name in (modes or {}):
            commands.append(f"sif /{name} mode 0{modes[name]:o}")
    with tempfile.NamedTemporaryFile("w", suffix=".txt") as command_file:
        command_file.write("\n".join(commands) + "\n")
        command_file.flush()
        result = subprocess.run(
            [debugfs, "-w", "-f", command_file.name, str(volume_path)],
            capture_output=True,
            text=True,
            env=environment,
            check=False,
        )
    # debugfs echoes each command after "debugfs:" and exits 0 even when one
    # fails, so any other line is an error.
    errors = [
        line
        for line in (result.stdout + result.stderr).splitlines()
        if line and not line.startswith("debugfs")
    ]
    if result.returncode != 0 or errors:
        sys.exit("create_test_disk.py: debugfs failed:\n" + "\n".join(errors))


APPS_PICTURE = f"{ACCOUNT_HOME}/picture.png"
APPS_PICTURE_SIZE = (64, 48)
APPS_JPEG = f"{ACCOUNT_HOME}/picture.jpg"
APPS_JPEG_SIZE = (64, 64)
APPS_PICTURE_COLORS = ((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255))


def apps_jpeg():
    """The same quadrants as a 4:2:0 baseline JPEG, on whole 16 pixel units
    and with quantizers of 1, so that the Viewer's colours are exact."""
    width, height = APPS_JPEG_SIZE
    colors = [jpeg_encode.ycbcr_of(*c) for c in APPS_PICTURE_COLORS]

    def plane(c):
        return lambda x, y: colors[2 * (y >= height // 2) + (x >= width // 2)][
            c
        ]

    data, _ = jpeg_encode.encode(
        width,
        height,
        [plane(c) for c in range(3)],
        [(2, 2), (1, 1), (1, 1)],
        [[1] * 64],
    )
    return data


def apps_picture():
    """The Viewer's smoke picture: a PNG of four quadrants, red and green
    above, blue and white below."""
    width, height = APPS_PICTURE_SIZE
    rows = b""
    for y in range(height):
        row = b"\0"
        for x in range(width):
            row += bytes(
                APPS_PICTURE_COLORS[2 * (y >= height // 2) + (x >= width // 2)]
            )
        rows += row

    def chunk(kind, body):
        crc = zlib.crc32(kind + body)
        return (
            struct.pack(">I", len(body)) + kind + body + struct.pack(">I", crc)
        )

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(rows))
        + chunk(b"IEND", b"")
    )


def write_files(directory, files, links, special_modes=None):
    for name, contents in files.items():
        path = directory / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(contents)
        path.chmod((special_modes or {}).get(name, 0o644))
    for name, target in links.items():
        (directory / name).symlink_to(target)


def finish_tree(source):
    """Reproducible directory modes and times; the names, sorted."""
    source.chmod(0o755)
    for path in source.rglob("*"):
        if path.is_dir() and not path.is_symlink():
            path.chmod(0o755)
    for path in sorted(source.rglob("*"), reverse=True):
        os.utime(path, (EXT2_TIME, EXT2_TIME), follow_symlinks=False)
    return sorted(str(path.relative_to(source)) for path in source.rglob("*"))


def install_programs(source, programs):
    for directory in ("bin", "sbin"):
        for program in sorted((programs / directory).iterdir()):
            target = source / directory / program.name
            target.write_bytes(program.read_bytes())
            target.chmod(PROGRAM_MODE)


def shipped_service_files():
    """What the RAM root ships and a fresh disk copies: httpd and ntp are
    listed in /etc/init.disabled, and /srv/www holds a page (design A3b)."""
    return {
        name: (INITRAMFS / name).read_bytes()
        for name in ("etc/init.disabled", "srv/www/index.html")
    }


def mac_desktop_files():
    """tty1's service of init.desktop.conf with Control and Alt counting as
    Super, for a Mac host, which keeps Command for itself."""
    shipped = REPOSITORY / "initramfs" / "init.desktop.conf"
    for line in shipped.read_text().splitlines():
        if line.startswith("console /dev/tty1 "):
            service = f'{line} --compositor "--ctrl-alt-super"\n'
            return {"etc/init.d/desktop": service.encode()}
    raise SystemExit(f"{shipped}: no console service for tty1")


LOGIN_SERVICE = b"login /dev/tty1 restart=keep /system/login\n"

SESSION_APP = (
    "name=Key\nshort=Key\ndescription=A window that turns red at its first "
    "key or press\nicon=note\ncolor=#3c7ea8\ncategory=Accessories\n"
    'command=/system/wintest --title "Key" --size 400x260 --key-color\n'
    "keywords=session test\nflags=single\nrole=\nrights=all\nview=\n"
)


SESSION_HANG_APP = (
    "name=Hang\nshort=Hang\ndescription=A window of a program that hangs\n"
    "icon=note\ncolor=#a83c3c\ncategory=Accessories\n"
    "command=/system/wintest --hang\n"
    "keywords=session test\nflags=single\nrole=\nrights=all\nview=/etc:r\n"
)


def session_test_files(compositor_arguments, part):
    """The /etc files of the session test (M43 B7): tty1's desktop with logs
    and one window that shows its first key or press, and sessiontest."""
    extra = ""
    window = "calculator" if part == "restart" else "keycolor"
    if part in ("session", "refuse", "idle", "autologin", "power"):
        extra = (
            f'--shell "/system/deskshell --dock '
            f'--apps {SESSION_APPS_DIRECTORY} --pin keycolor" '
        )
        if part == "session":
            extra += "--start hang "
    service = (
        "# build.sh SESSION_TEST: the desktop of session=desktop with logs\n"
        "console /dev/tty1 restart=keep desktop --log "
        f"--apps {SESSION_APPS_DIRECTORY} "
        f'--compositor "{compositor_arguments} --log" '
        f"{extra}--start {window}\n"
    )
    files = {
        "etc/init.d/desktop": service.encode(),
        "etc/init.d/sessiontest": b"respawn /system/sessiontest\n",
        f"{SESSION_APPS_DIRECTORY[1:]}/keycolor.app": SESSION_APP.encode(),
    }
    if part == "restart":
        files[f"{SESSION_APPS_DIRECTORY[1:]}/calculator.app"] = (
            REPOSITORY / "initramfs" / "apps" / "calculator.app"
        ).read_bytes()
    if part == "session":
        files[f"{SESSION_APPS_DIRECTORY[1:]}/hang.app"] = (
            SESSION_HANG_APP.encode()
        )
    if part in ("session", "refuse"):
        # S8-3: the shipped entry, so the session runs a confined Notes.
        files[f"{SESSION_APPS_DIRECTORY[1:]}/notes.app"] = (
            REPOSITORY / "initramfs" / "apps" / "notes.app"
        ).read_bytes()
    if part == "zone":
        files["etc/timezone"] = b"Asia/Kathmandu\n"
    if part == "idle":
        files[f"{ACCOUNT_HOME}/.config/desktop.conf"] = b"lock.idle=1\n"
    if part == "autologin":
        files["etc/session"] = b"autologin=feather\n"
    return files


def make_root_tree(source, block_file, programs, extra=None, etc_files=None):
    """The root's staging directory."""
    (source / "BLOCK.TXT").write_bytes(Path(block_file).read_bytes())
    (source / "BLOCK.TXT").chmod(0o644)
    for directory in ROOT_DIRECTORIES:
        (source / directory).mkdir()
    if programs is not None:
        install_programs(source, programs)
    write_files(source / SAMPLES, EXT4_FILES, EXT4_LINKS)
    (source / ACCOUNT_HOME).mkdir()
    for name, (text, mode) in (etc_files or disk_accounts.ETC_FILES).items():
        (source / "etc" / name).write_text(text)
        (source / "etc" / name).chmod(mode)
    if extra is not None:
        write_files(source, extra, {})
    return finish_tree(source)


def run_mke2fs(
    mke2fs,
    options,
    label,
    volume_uuid,
    source,
    volume_path,
    sector_count,
    environment,
    size_suffix="",
):
    # mke2fs warns about 128-byte inodes even with -q, so its output is shown
    # only when it fails.
    result = subprocess.run(
        [
            mke2fs,
            "-q",
            "-F",
            *options,
            "-L",
            label,
            "-U",
            volume_uuid,
            "-E",
            f"hash_seed={volume_uuid},root_owner=0:0",
            "-d",
            str(source),
            str(volume_path),
            f"{sector_count * SECTOR_SIZE // 1024}{size_suffix}",
        ],
        capture_output=True,
        text=True,
        env=environment,
        check=False,
    )
    if result.returncode != 0:
        sys.exit(
            f"create_test_disk.py: mke2fs failed:\n{result.stdout}"
            f"{result.stderr}"
        )


def make_root_volume(
    volume_path, sector_count, block_file, programs, extra=None, etc_files=None
):
    """ext4 with mke2fs's default features (extents, 64bit, flex_bg,
    metadata_csum, ...); 1 KiB blocks and 256-byte inodes whatever the host's
    mke2fs.conf says for small volumes."""
    environment = dict(os.environ, E2FSPROGS_FAKE_TIME=str(EXT2_TIME))
    mke2fs = find_mke2fs()
    with tempfile.TemporaryDirectory() as source_name:
        source = Path(source_name)
        names = make_root_tree(source, block_file, programs, extra, etc_files)
        run_mke2fs(
            mke2fs,
            ("-t", "ext4", "-b", "1024", "-I", "256", "-J", "size=1"),
            "FEATHEROS",
            EXT4_VOLUME_UUID,
            source,
            volume_path,
            sector_count,
            environment,
        )
    links = {f"{SAMPLES}/{name}" for name in EXT4_LINKS}
    set_owners(
        find_debugfs(mke2fs),
        volume_path,
        names,
        links,
        root_owner_of,
        environment,
        root_modes(),
    )


def make_ext2_volume(volume_path, sector_count):
    environment = dict(os.environ, E2FSPROGS_FAKE_TIME=str(EXT2_TIME))
    mke2fs = find_mke2fs()
    with tempfile.TemporaryDirectory() as source_name:
        source = Path(source_name)
        write_files(
            source, EXT2_FILES | VOLUME_VERSION, EXT2_LINKS, EXT2_SPECIAL_MODES
        )
        names = finish_tree(source)
        run_mke2fs(
            mke2fs,
            ("-t", "ext2", "-b", "1024", "-I", "128"),
            "FEATHEREXT2",
            EXT2_VOLUME_UUID,
            source,
            volume_path,
            sector_count,
            environment,
        )
    set_owners(
        find_debugfs(mke2fs),
        volume_path,
        names,
        set(EXT2_LINKS),
        ext2_owner_of,
        environment,
    )


def make_ext3_volume(volume_path, sector_count):
    environment = dict(os.environ, E2FSPROGS_FAKE_TIME=str(EXT2_TIME))
    mke2fs = find_mke2fs()
    with tempfile.TemporaryDirectory() as source_name:
        source = Path(source_name)
        write_files(source, EXT3_FILES | VOLUME_VERSION, EXT3_LINKS)
        names = finish_tree(source)
        run_mke2fs(
            mke2fs,
            ("-t", "ext3", "-b", "1024", "-I", "256"),
            "FEATHEREXT3",
            EXT3_VOLUME_UUID,
            source,
            volume_path,
            sector_count,
            environment,
        )
    set_owners(
        find_debugfs(mke2fs),
        volume_path,
        names,
        set(EXT3_LINKS),
        lambda name: (0, 0),
        environment,
    )


def make_data_volume(volume_path, sector_count):
    environment = dict(os.environ, E2FSPROGS_FAKE_TIME=str(EXT2_TIME))
    mke2fs = find_mke2fs()
    with tempfile.TemporaryDirectory() as source_name:
        source = Path(source_name)
        write_files(source, DATA_FILES, {})
        names = finish_tree(source)
        run_mke2fs(
            mke2fs,
            ("-t", "ext4", "-b", "1024", "-I", "256", "-J", "size=1"),
            "FEATHERDATA",
            EXT4_DATA_VOLUME_UUID,
            source,
            volume_path,
            sector_count,
            environment,
        )
    set_owners(
        find_debugfs(mke2fs),
        volume_path,
        names,
        set(),
        lambda name: (0, 0),
        environment,
    )


def make_fat16_volume(image, fat16_sectors):
    image_spec = f"{image}@@{FAT16_START * SECTOR_SIZE}"
    subprocess.run(
        [
            "mformat",
            "-i",
            image_spec,
            "-H",
            str(FAT16_START),
            "-T",
            str(fat16_sectors),
            # Left to choose, mformat may make FAT12 of a partition this small.
            "-c",
            str(FAT16_CLUSTER_SECTORS),
            "-v",
            "FEATHERFAT",
            "::",
        ],
        check=True,
    )
    # The STORAGE test's shell session works in /home there.
    subprocess.run(["mmd", "-i", image_spec, "::home"], check=True)
    with tempfile.NamedTemporaryFile() as long_name_source:
        long_name_source.write(LONG_NAME_CONTENTS)
        long_name_source.flush()
        subprocess.run(
            [
                "mcopy",
                "-i",
                image_spec,
                long_name_source.name,
                f"::{LONG_NAME_FILE}",
            ],
            check=True,
        )


def check_with_sfdisk(image, expected):
    """util-linux's sfdisk, where installed, must list the same numbers,
    starts and sizes as the table written here."""
    sfdisk = shutil.which("sfdisk")
    if sfdisk is None:
        return
    result = subprocess.run(
        [sfdisk, "-J", str(image)], capture_output=True, text=True, check=False
    )
    if result.returncode != 0:
        sys.exit(f"create_test_disk.py: sfdisk failed:\n{result.stderr}")
    listed = {
        int(re.search(r"(\d+)$", entry["node"]).group(1)): (
            entry["start"],
            entry["size"],
        )
        for entry in json.loads(result.stdout)["partitiontable"]["partitions"]
        if entry.get("type") not in ("5", "f", "85")
    }
    if listed != expected:
        sys.exit(f"create_test_disk.py: sfdisk lists {listed}, not {expected}")


def copy_volume(volume, disk_path, start):
    with volume.open("rb") as volume_file, disk_path.open("r+b") as disk_file:
        disk_file.seek(start * SECTOR_SIZE)
        shutil.copyfileobj(volume_file, disk_file)


def main():
    parser = argparse.ArgumentParser(
        description="Create a small MBR or GPT disk with the root's ext4 "
        "partition, then FAT16, ext3, a second ext4 and ext2 partitions."
    )
    parser.add_argument("image", help="Output raw disk image")
    parser.add_argument(
        "file", help="File to copy into the root directory as BLOCK.TXT"
    )
    parser.add_argument(
        "--programs",
        type=Path,
        help="Directory whose bin/ and sbin/ files go to the root's /bin "
        "and /sbin",
    )
    parser.add_argument(
        "--layout",
        choices=("mbr", "gpt"),
        default="mbr",
        help="Partition table type",
    )
    parser.add_argument(
        "--mac-super-key",
        action="store_true",
        help="Start the desktop on tty1 with Control and Alt as Super",
    )
    parser.add_argument(
        "--login-service",
        action="store_true",
        help="Replace tty1's shell with login (init.d/login)",
    )
    parser.add_argument(
        "--second-root",
        action="store_true",
        help="Add a second uid 0 account, toor, with no password",
    )
    parser.add_argument(
        "--desktop-compositor",
        default="--dev",
        help="The compositor's options in the session test",
    )
    parser.add_argument(
        "--session-test",
        action="store_true",
        help="Run the desktop of session=desktop with logs, one test window "
        "and the sessiontest service (build.sh SESSION_TEST)",
    )
    parser.add_argument(
        "--session-part",
        choices=(
            "lock",
            "session",
            "refuse",
            "idle",
            "power",
            "zone",
            "autologin",
            "restart",
            "mount",
        ),
        default="lock",
        help="lock: the account has a password; session: it has none and "
        "the desktop shell runs; refuse: as session; idle: as session, "
        "with lock.idle=1; "
        "zone: as lock, with a time zone; autologin: the account has a "
        "password, the shell runs and etc/session says autologin=feather; "
        "restart: as lock, with the Calculator instead of the test window; "
        "mount: as session without the shell, for mounttest",
    )
    parser.add_argument(
        "--apps-picture",
        action="store_true",
        help=f"Put /{APPS_PICTURE} and a JPEG beside it (APPS_PART=viewer*)",
    )
    parser.add_argument(
        "--interface-scale",
        choices=("100", "125", "150", "200"),
        default="100",
        help="above 100: the desktop's scale in /etc/session",
    )
    args = parser.parse_args()

    assert CONTAINER_END <= DISK_SECTORS - GPT_TABLE_SECTORS - 1
    root_sectors = FAT16_START - ROOT_START
    fat16_sectors = EXT3_START - FAT16_START
    ext3_sectors = EXT3_END - EXT3_START
    data_sectors = DATA_END - DATA_START
    ext2_sectors = EXT2_END - EXT2_START
    container_sectors = CONTAINER_END - CONTAINER_START

    image = Path(args.image).resolve()
    image.parent.mkdir(parents=True, exist_ok=True)
    with image.open("wb") as disk_file:
        disk_file.truncate(DISK_SIZE)

    with tempfile.TemporaryDirectory() as work:
        volume = Path(work) / "root.img"
        extra = shipped_service_files()
        if args.mac_super_key:
            extra = {**extra, **mac_desktop_files()}
        if args.login_service:
            extra = {**(extra or {}), "etc/init.d/login": LOGIN_SERVICE}
        if args.session_test:
            extra = {
                **(extra or {}),
                **session_test_files(
                    args.desktop_compositor, args.session_part
                ),
            }
        if args.apps_picture:
            extra = {
                **(extra or {}),
                APPS_PICTURE: apps_picture(),
                APPS_JPEG: apps_jpeg(),
            }
        if args.interface_scale != "100":
            text = f"scale={args.interface_scale}\n".encode()
            text += (extra or {}).get("etc/session", b"")
            extra = {**(extra or {}), "etc/session": text}
        accounts = None
        if args.second_root:
            accounts = disk_accounts.etc_files_with_second_root()
        if args.session_test and args.session_part in (
            "session",
            "refuse",
            "idle",
            "power",
            "mount",
        ):
            accounts = disk_accounts.etc_files_without_password()
        make_root_volume(
            volume, root_sectors, args.file, args.programs, extra, accounts
        )
        copy_volume(volume, image, ROOT_START)
        volume = Path(work) / "ext3.img"
        make_ext3_volume(volume, ext3_sectors)
        copy_volume(volume, image, EXT3_START)
        volume = Path(work) / "data.img"
        make_data_volume(volume, data_sectors)
        copy_volume(volume, image, DATA_START)
        volume = Path(work) / "ext2.img"
        make_ext2_volume(volume, ext2_sectors)
        copy_volume(volume, image, EXT2_START)
    make_fat16_volume(image, fat16_sectors)

    with image.open("r+b") as disk_file:
        if args.layout == "gpt":
            write_gpt(
                disk_file,
                (
                    (
                        LINUX_FILESYSTEM_TYPE,
                        ROOT_PARTITION_GUID,
                        ROOT_START,
                        FAT16_START - 1,
                        "FEATHEROS",
                    ),
                    (
                        BASIC_DATA_TYPE,
                        FAT16_PARTITION_GUID,
                        FAT16_START,
                        EXT3_START - 1,
                        "FEATHERFAT",
                    ),
                    (
                        LINUX_FILESYSTEM_TYPE,
                        EXT3_PARTITION_GUID,
                        EXT3_START,
                        EXT3_END - 1,
                        "FEATHEREXT3",
                    ),
                    None,
                    (
                        LINUX_FILESYSTEM_TYPE,
                        DATA_PARTITION_GUID,
                        DATA_START,
                        DATA_END - 1,
                        "FEATHERDATA",
                    ),
                    (
                        LINUX_FILESYSTEM_TYPE,
                        EXT2_PARTITION_GUID,
                        EXT2_START,
                        EXT2_END - 1,
                        "FEATHEREXT2",
                    ),
                ),
            )
        else:
            write_mbr(
                disk_file,
                mbr_entry(LINUX_PARTITION_TYPE, ROOT_START, root_sectors),
                mbr_entry(FAT16_PARTITION_TYPE, FAT16_START, fat16_sectors),
                mbr_entry(LINUX_PARTITION_TYPE, EXT3_START, ext3_sectors),
                mbr_entry(
                    EXTENDED_PARTITION_TYPE, CONTAINER_START, container_sectors
                ),
            )
            write_ebr(
                disk_file,
                EBR1_SECTOR,
                (LINUX_PARTITION_TYPE, LOGICAL_GAP, data_sectors),
                (
                    EXTENDED_PARTITION_TYPE,
                    EBR2_SECTOR - CONTAINER_START,
                    CONTAINER_END - EBR2_SECTOR,
                ),
            )
            write_ebr(
                disk_file,
                EBR2_SECTOR,
                (LINUX_PARTITION_TYPE, LOGICAL_GAP, ext2_sectors),
            )
    check_with_sfdisk(
        image,
        {
            1: (ROOT_START, root_sectors),
            2: (FAT16_START, fat16_sectors),
            3: (EXT3_START, ext3_sectors),
            5: (DATA_START, data_sectors),
            6: (EXT2_START, ext2_sectors),
        },
    )


if __name__ == "__main__":
    main()
