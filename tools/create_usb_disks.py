#!/usr/bin/env python3
"""Builds the USB drives of the USB_STORAGE test in a folder.

usb-fat16.img is an MBR with a FAT16 and an ext2 partition, usb-floppy.img has
FAT16 on the whole drive, and usb-dirty.img has FAT16 on the whole drive with
FAT[1]'s clean-shutdown bit cleared, as a drive pulled out while mounted.

BuildLarge makes usb-large.img, a sparse 3 TiB GPT drive whose FAT16 partition
starts at 2.5 TiB (past what READ(10) can address), and BuildFourK makes
usb-4k.img, a GPT drive in 4096-byte sectors. BuildFat32 makes an MBR drive
with one FAT32 partition (type 0x0C) for the read-only FAT32 driver, and
BuildExFat one with an exFAT partition (type 0x07) for the exFAT driver."""

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
from pathlib import Path

import create_test_disk as disks

SECTOR_SIZE = disks.SECTOR_SIZE
FAT16_START = 2048
FAT16_SECTORS = 65536
EXT2_START = FAT16_START + FAT16_SECTORS
EXT2_SECTORS = 32768
FAT16_IMAGE_SECTORS = 131072
FLOPPY_SECTORS = 65536
DIRTY_SECTORS = 32768
CLUSTER_SECTORS = 4
SMALL_FILE = "USBFILE.TXT"
SMALL_CONTENTS = b"fat16 on a stick\n"
BIG_FILE = "BIG.BIN"
BIG_BYTES = 1024 * 1024
FLOPPY_FILE = "FLOPPY.TXT"
FLOPPY_CONTENTS = b"superfloppy\n"
DIRTY_FILE = "DIRTY.TXT"
DIRTY_CONTENTS = b"left dirty\n"
CLEAN_SHUTDOWN_BIT = 0x80
LARGE_IMAGE = "usb-large.img"
FOURK_IMAGE = "usb-4k.img"
LARGE_BYTES = 3 << 40
LARGE_SECTORS = LARGE_BYTES // SECTOR_SIZE
LARGE_FAT16_START = (5 << 39) // SECTOR_SIZE
LARGE_FAT16_SECTORS = 65536
LARGE_FILE = "LARGE.TXT"
LARGE_CONTENTS = b"fat16 past 2 TiB\n"
# A sparse image of 3 TiB takes a few MiB; anything near the FAT16 volume's
# 32 MiB means the host filesystem wrote the holes out.
LARGE_MAXIMUM_ALLOCATED = 128 << 20
FOURK_SECTOR_SIZE = 4096
FOURK_BYTES = 64 << 20
FOURK_SECTORS = FOURK_BYTES // FOURK_SECTOR_SIZE
FOURK_EXT4_START = (1 << 20) // FOURK_SECTOR_SIZE
FOURK_EXT4_SECTORS = (40 << 20) // FOURK_SECTOR_SIZE
FOURK_FAT16_START = FOURK_EXT4_START + FOURK_EXT4_SECTORS + 256
FOURK_FAT16_SECTORS = (16 << 20) // FOURK_SECTOR_SIZE
FOURK_FAT16_VOLUME_SECTORS = (16 << 20) // SECTOR_SIZE
# The partitions are entries 5 and 6: a 4096-byte sector holds 32 entries, so a
# reader that assumed 512-byte sectors would miss them.
FOURK_EMPTY_ENTRIES = (None,) * 4
FOURK_FILE = "FOURK.TXT"
FOURK_CONTENTS = b"ext4 on 4096-byte sectors\n"
FOURK_EXT4_UUID = "5f3c2a10-7d9e-4b61-8a47-2c1d9e0b6f13"
LARGE_PARTITION_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D21")
FOURK_EXT4_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D22")
FOURK_FAT16_GUID = uuid.UUID("6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D23")
FAT16_IMAGE = "usb-fat16.img"
FLOPPY_IMAGE = "usb-floppy.img"
DIRTY_IMAGE = "usb-dirty.img"


def BigContents():
    """A pattern that differs between neighbouring clusters."""
    return bytes(
        (index * 7 + (index >> 11) * 13 + (index >> 16)) & 0xFF
        for index in range(BIG_BYTES)
    )


def Mformat(spec, start, sectors, label):
    subprocess.run(
        [
            "mformat",
            "-i",
            spec,
            "-H",
            str(start),
            "-T",
            str(sectors),
            # Left to choose, mformat may make FAT12 of a volume this small.
            "-c",
            str(CLUSTER_SECTORS),
            "-v",
            label,
            "::",
        ],
        check=True,
    )


def Mcopy(spec, contents, name, scratch):
    source = Path(scratch) / name
    source.write_bytes(contents)
    subprocess.run(["mcopy", "-i", spec, str(source), f"::{name}"], check=True)


def BuildPartitioned(path):
    with open(path, "wb") as image:
        image.truncate(FAT16_IMAGE_SECTORS * SECTOR_SIZE)
        disks.write_mbr(
            image,
            disks.mbr_entry(
                disks.FAT16_PARTITION_TYPE, FAT16_START, FAT16_SECTORS
            ),
            disks.mbr_entry(
                disks.LINUX_PARTITION_TYPE, EXT2_START, EXT2_SECTORS
            ),
        )
    spec = f"{path}@@{FAT16_START * SECTOR_SIZE}"
    Mformat(spec, FAT16_START, FAT16_SECTORS, "USBFAT")
    with tempfile.TemporaryDirectory() as scratch:
        Mcopy(spec, SMALL_CONTENTS, SMALL_FILE, scratch)
        Mcopy(spec, BigContents(), BIG_FILE, scratch)
        volume = Path(scratch) / "ext2.img"
        disks.make_ext2_volume(volume, EXT2_SECTORS)
        disks.copy_volume(volume, Path(path), EXT2_START)


def BuildWhole(path, sectors, label, name, contents):
    with open(path, "wb") as image:
        image.truncate(sectors * SECTOR_SIZE)
    Mformat(str(path), 0, sectors, label)
    with tempfile.TemporaryDirectory() as scratch:
        Mcopy(str(path), contents, name, scratch)


def ClearCleanShutdownBit(path):
    """FAT[1] bit 15, in every FAT copy."""
    with open(path, "r+b") as image:
        boot = image.read(SECTOR_SIZE)
        reserved = struct.unpack_from("<H", boot, 14)[0]
        copies = boot[16]
        fat_sectors = struct.unpack_from("<H", boot, 22)[0]
        for copy in range(copies):
            offset = (reserved + copy * fat_sectors) * SECTOR_SIZE + 3
            image.seek(offset)
            high = image.read(1)[0]
            image.seek(offset)
            image.write(bytes([high & ~CLEAN_SHUTDOWN_BIT & 0xFF]))


def Build(directory):
    """Writes the three images into directory; returns their paths by name."""
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    paths = {
        name: directory / name
        for name in (FAT16_IMAGE, FLOPPY_IMAGE, DIRTY_IMAGE)
    }
    BuildPartitioned(paths[FAT16_IMAGE])
    BuildWhole(
        paths[FLOPPY_IMAGE],
        FLOPPY_SECTORS,
        "USBFLOPPY",
        FLOPPY_FILE,
        FLOPPY_CONTENTS,
    )
    BuildWhole(
        paths[DIRTY_IMAGE],
        DIRTY_SECTORS,
        "USBDIRTY",
        DIRTY_FILE,
        DIRTY_CONTENTS,
    )
    ClearCleanShutdownBit(paths[DIRTY_IMAGE])
    return paths


class ImageUnavailable(Exception):
    pass


def AllocatedBytes(path):
    return os.stat(path).st_blocks * 512


def BuildLarge(directory):
    """Returns the path of usb-large.img, or raises ImageUnavailable when
    the host cannot hold it as a sparse file."""
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / LARGE_IMAGE
    path.unlink(missing_ok=True)
    try:
        with open(path, "wb") as image:
            image.truncate(LARGE_BYTES)
            disks.write_gpt(
                image,
                (
                    (
                        disks.BASIC_DATA_TYPE,
                        LARGE_PARTITION_GUID,
                        LARGE_FAT16_START,
                        LARGE_FAT16_START + LARGE_FAT16_SECTORS - 1,
                        "USBLARGE",
                    ),
                ),
                SECTOR_SIZE,
                LARGE_SECTORS,
            )
        with tempfile.TemporaryDirectory() as scratch:
            volume = Path(scratch) / "fat16.img"
            with open(volume, "wb") as image:
                image.truncate(LARGE_FAT16_SECTORS * SECTOR_SIZE)
            Mformat(str(volume), 0, LARGE_FAT16_SECTORS, "USBLARGE")
            Mcopy(str(volume), LARGE_CONTENTS, LARGE_FILE, scratch)
            Copy(volume, path, LARGE_FAT16_START * SECTOR_SIZE)
        allocated = AllocatedBytes(path)
    except OSError as error:
        path.unlink(missing_ok=True)
        raise ImageUnavailable(
            f"cannot create {LARGE_IMAGE}: {error}"
        ) from error
    if allocated > LARGE_MAXIMUM_ALLOCATED:
        path.unlink(missing_ok=True)
        raise ImageUnavailable(
            f"the host filesystem made {LARGE_IMAGE} {allocated >> 20} MiB "
            "on disk instead of a sparse file"
        )
    return path


def BuildFourK(directory):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / FOURK_IMAGE
    with open(path, "wb") as image:
        image.truncate(FOURK_BYTES)
        disks.write_gpt(
            image,
            (
                *FOURK_EMPTY_ENTRIES,
                (
                    disks.LINUX_FILESYSTEM_TYPE,
                    FOURK_EXT4_GUID,
                    FOURK_EXT4_START,
                    FOURK_EXT4_START + FOURK_EXT4_SECTORS - 1,
                    "USB4KEXT4",
                ),
                (
                    disks.BASIC_DATA_TYPE,
                    FOURK_FAT16_GUID,
                    FOURK_FAT16_START,
                    FOURK_FAT16_START + FOURK_FAT16_SECTORS - 1,
                    "USB4KFAT",
                ),
            ),
            FOURK_SECTOR_SIZE,
            FOURK_SECTORS,
        )
    with tempfile.TemporaryDirectory() as scratch:
        source = Path(scratch) / "tree"
        source.mkdir()
        (source / FOURK_FILE).write_bytes(FOURK_CONTENTS)
        volume = Path(scratch) / "ext4.img"
        disks.run_mke2fs(
            disks.find_mke2fs(),
            ("-t", "ext4", "-b", "4096", "-I", "256"),
            "USB4KEXT4",
            FOURK_EXT4_UUID,
            source,
            volume,
            FOURK_EXT4_SECTORS * FOURK_SECTOR_SIZE // SECTOR_SIZE,
            dict(os.environ),
            # A bare size counts blocks, not KiB, once -b is not 1024.
            "k",
        )
        Copy(volume, path, FOURK_EXT4_START * FOURK_SECTOR_SIZE)
        volume = Path(scratch) / "fat16.img"
        with open(volume, "wb") as image:
            image.truncate(FOURK_FAT16_VOLUME_SECTORS * SECTOR_SIZE)
        Mformat(str(volume), 0, FOURK_FAT16_VOLUME_SECTORS, "USB4KFAT")
        Copy(volume, path, FOURK_FAT16_START * FOURK_SECTOR_SIZE)
    return path


HOSTILE_LABEL = "../etc"
HOSTILE_SECTORS = 32768
HOSTILE_START = 2048
HOSTILE_UUID = "5e0c7a26-0000-4000-8000-000000000026"


def BuildHostile(path, program):
    """Security T26: an MBR stick whose one ext4 partition is labelled
    ../etc and holds a 04755 uid 0 program, a character device node, a 0600
    uid 0 file and links to /etc/shadow and ../../etc/shadow."""
    with open(path, "wb") as image:
        image.truncate((HOSTILE_START + HOSTILE_SECTORS) * SECTOR_SIZE)
        disks.write_mbr(
            image,
            disks.mbr_entry(
                disks.LINUX_PARTITION_TYPE, HOSTILE_START, HOSTILE_SECTORS
            ),
        )
    mke2fs = disks.find_mke2fs()
    with tempfile.TemporaryDirectory() as scratch:
        source = Path(scratch) / "tree"
        source.mkdir()
        (source / "prog").write_bytes(program)
        (source / "secret").write_bytes(b"root only\n")
        volume = Path(scratch) / "ext4.img"
        disks.run_mke2fs(
            mke2fs,
            ("-t", "ext4", "-b", "1024", "-I", "256"),
            HOSTILE_LABEL,
            HOSTILE_UUID,
            source,
            volume,
            HOSTILE_SECTORS,
            dict(os.environ),
        )
        commands = Path(scratch) / "commands.txt"
        commands.write_text(
            "sif /prog uid 0\nsif /prog gid 0\nsif /prog mode 0104755\n"
            "sif /secret uid 0\nsif /secret gid 0\nsif /secret mode 0100600\n"
            "mknod node c 1 3\nsif /node mode 020666\n"
            "symlink /shadow /etc/shadow\n"
            "symlink /up ../../etc/shadow\n"
        )
        result = subprocess.run(
            [
                disks.find_debugfs(mke2fs),
                "-w",
                "-f",
                str(commands),
                str(volume),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode != 0:
            sys.exit(f"create_usb_disks.py: debugfs failed:\n{result.stderr}")
        Copy(volume, path, HOSTILE_START * SECTOR_SIZE)


FAT32_IMAGE = "usb-fat32.img"
FAT32_PARTITION_TYPE = 0x0C
FAT32_START = 2048
FAT32_SECTORS = 69632
FAT32_IMAGE_SECTORS = FAT32_START + FAT32_SECTORS
FAT32_LABEL = "FAT32 STICK"
FAT32_LONG_NAME = "A long FAT32 name.txt"
FAT32_LONG_CONTENTS = b"long name on FAT32\n"
# Twelve levels, each a long name.
FAT32_DEEP_DIRECTORIES = tuple(f"Level {level} folder" for level in range(12))
FAT32_DEEP_FILE = "deep.txt"
FAT32_DEEP_CONTENTS = b"twelve levels down\n"
FAT32_BIG_FILE = "big.txt"
FAT32_BIG_LINES = 6000


def Fat32BigContents():
    return b"".join(
        f"line {line:05d} of a file over many clusters\n".encode()
        for line in range(FAT32_BIG_LINES)
    )


def BuildFat32(path):
    """One-sector clusters, so the big file spans hundreds of them."""
    with open(path, "wb") as image:
        image.truncate(FAT32_IMAGE_SECTORS * SECTOR_SIZE)
        disks.write_mbr(
            image,
            disks.mbr_entry(FAT32_PARTITION_TYPE, FAT32_START, FAT32_SECTORS),
        )
    spec = f"{path}@@{FAT32_START * SECTOR_SIZE}"
    subprocess.run(
        [
            "mformat",
            "-F",
            "-i",
            spec,
            "-H",
            str(FAT32_START),
            "-T",
            str(FAT32_SECTORS),
            "-c",
            "1",
            "-v",
            FAT32_LABEL,
            "::",
        ],
        check=True,
    )
    with tempfile.TemporaryDirectory() as scratch:
        Mcopy(spec, FAT32_LONG_CONTENTS, FAT32_LONG_NAME, scratch)
        Mcopy(spec, Fat32BigContents(), FAT32_BIG_FILE, scratch)
        directory = ""
        for name in FAT32_DEEP_DIRECTORIES:
            directory += f"/{name}"
            subprocess.run(["mmd", "-i", spec, f"::{directory}"], check=True)
        source = Path(scratch) / FAT32_DEEP_FILE
        source.write_bytes(FAT32_DEEP_CONTENTS)
        subprocess.run(
            [
                "mcopy",
                "-i",
                spec,
                str(source),
                f"::{directory}/{FAT32_DEEP_FILE}",
            ],
            check=True,
        )


EXFAT_IMAGE = "usb-exfat.img"
EXFAT_PARTITION_TYPE = 0x07
EXFAT_START = 2048
EXFAT_SECTORS = 65536
EXFAT_IMAGE_SECTORS = EXFAT_START + EXFAT_SECTORS
EXFAT_LABEL = "EXFAT STICK"
EXFAT_LONG_NAME = "A long exFAT name.txt"
EXFAT_LONG_CONTENTS = b"long name on exFAT\n"
EXFAT_UNICODE_NAME = "Été à la plage.txt"
EXFAT_UNICODE_CONTENTS = b"summer on exFAT\n"
EXFAT_DEEP_DIRECTORIES = tuple(f"Level {level} folder" for level in range(8))
EXFAT_DEEP_FILE = "deep.txt"
EXFAT_DEEP_CONTENTS = b"eight levels down\n"
EXFAT_BIG_FILE = "big.txt"
EXFAT_BIG_LINES = 4000
EXFAT_CONTIGUOUS_FILE = "contiguous.txt"
EXFAT_CONTIGUOUS_CONTENTS = b"no FAT chain\n" * 200
EXFAT_FAT_OFFSET = 24
EXFAT_END_OF_CHAIN = 0xFFFFFFFF


def ExFatBigContents():
    return b"".join(
        f"line {line:05d} of an exFAT file\n".encode()
        for line in range(EXFAT_BIG_LINES)
    )


def ExFatUpcase(unit):
    if (
        ord("a") <= unit <= ord("z")
        or (0xE0 <= unit <= 0xFE and unit != 0xF7)
        or (0x3B1 <= unit <= 0x3C9 and unit != 0x3C2)
        or 0x430 <= unit <= 0x44F
    ):
        return unit - 0x20
    if unit == 0xFF:
        return 0x178
    if 0x450 <= unit <= 0x45F:
        return unit - 0x50
    return unit


def ExFatUpcaseTable():
    """Compressed: an identity run is 0xFFFF and its length."""
    units = []
    unit = 0
    while unit < 0x460:
        end = unit
        while end < 0x460 and ExFatUpcase(end) == end:
            end += 1
        if end - unit > 2:
            units += [0xFFFF, end - unit]
            unit = end
        else:
            units.append(ExFatUpcase(unit))
            unit += 1
    return struct.pack(f"<{len(units)}H", *units)


def RotateAdd(total, byte, bits):
    high = 1 << (bits - 1)
    return ((high if total & 1 else 0) + (total >> 1) + byte) & (
        (1 << bits) - 1
    )


class ExFatVolume:
    """One-sector clusters, so the big file spans hundreds of them; built
    byte by byte, since no exFAT formatter is needed on the host."""

    def __init__(self, sectors):
        self.sectors = sectors
        count = sectors - EXFAT_FAT_OFFSET
        self.fat_length = -(-(count + 2) * 4 // SECTOR_SIZE)
        self.heap = EXFAT_FAT_OFFSET + self.fat_length
        self.cluster_count = sectors - self.heap
        self.data = bytearray(sectors * SECTOR_SIZE)
        self.fat = {0: 0xFFFFFFF8, 1: EXFAT_END_OF_CHAIN}
        self.next_free = 2

    def Allocate(self, size, chained=True, fragmented=False):
        clusters = []
        for _ in range(max(1, -(-size // SECTOR_SIZE))):
            clusters.append(self.next_free)
            self.next_free += 2 if fragmented else 1
        if self.next_free > self.cluster_count + 2:
            sys.exit("create_usb_disks.py: the exFAT volume is full")
        if chained:
            for index, cluster in enumerate(clusters):
                following = clusters[index + 1 : index + 2]
                self.fat[cluster] = (
                    following[0] if following else EXFAT_END_OF_CHAIN
                )
        return clusters

    def Write(self, clusters, contents):
        for index, cluster in enumerate(clusters):
            chunk = contents[index * SECTOR_SIZE : (index + 1) * SECTOR_SIZE]
            at = (self.heap + cluster - 2) * SECTOR_SIZE
            self.data[at : at + len(chunk)] = chunk

    def Store(self, contents, chained=True, fragmented=False):
        clusters = self.Allocate(len(contents), chained, fragmented)
        self.Write(clusters, contents)
        return clusters

    @staticmethod
    def EntrySet(name, attributes, first, length, contiguous):
        units = name.encode("utf-16-le")
        count = len(units) // 2
        names = -(-count // 15)
        file = bytearray(32)
        file[0] = 0x85
        file[1] = names + 1
        struct.pack_into("<H", file, 4, attributes)
        stamp = (2024 - 1980) << 25 | 3 << 21 | 5 << 16 | 6 << 11 | 7 << 5 | 4
        struct.pack_into("<III", file, 8, stamp, stamp, stamp)
        file[22:25] = b"\x84\x84\x84"
        name_hash = 0
        for unit in struct.unpack(f"<{count}H", units):
            upper = ExFatUpcase(unit)
            name_hash = RotateAdd(name_hash, upper & 0xFF, 16)
            name_hash = RotateAdd(name_hash, upper >> 8, 16)
        stream = bytearray(32)
        stream[0] = 0xC0
        stream[1] = 0x03 if contiguous else 0x01
        stream[3] = count
        struct.pack_into("<H", stream, 4, name_hash)
        struct.pack_into("<Q", stream, 8, length)
        struct.pack_into("<IQ", stream, 20, first, length)
        entries = [file, stream]
        for index in range(names):
            entry = bytearray(32)
            entry[0] = 0xC1
            chunk = units[index * 30 : (index + 1) * 30]
            entry[2 : 2 + len(chunk)] = chunk
            entries.append(entry)
        checksum = 0
        for number, entry in enumerate(entries):
            for index, byte in enumerate(entry):
                if number != 0 or index not in (2, 3):
                    checksum = RotateAdd(checksum, byte, 16)
        struct.pack_into("<H", file, 2, checksum)
        return b"".join(entries)

    def File(self, name, contents, contiguous=False, fragmented=False):
        if not contents:
            return self.EntrySet(name, 0x20, 0, 0, False)
        clusters = self.Store(contents, not contiguous, fragmented)
        return self.EntrySet(
            name, 0x20, clusters[0], len(contents), contiguous
        )

    def Directory(self, name, entries):
        clusters = self.Store(entries)
        length = len(clusters) * SECTOR_SIZE
        return self.EntrySet(name, 0x10, clusters[0], length, False)

    def Finish(self, label, root_entries):
        bitmap_bytes = -(-self.cluster_count // 8)
        bitmap = self.Allocate(bitmap_bytes)
        upcase = ExFatUpcaseTable()
        upcase_sum = 0
        for byte in upcase:
            upcase_sum = RotateAdd(upcase_sum, byte, 32)
        upcase_clusters = self.Store(upcase)
        units = label.encode("utf-16-le")
        special = bytearray(96)
        special[0] = 0x83
        special[1] = len(units) // 2
        special[2 : 2 + len(units)] = units
        special[32] = 0x81
        struct.pack_into("<IQ", special, 52, bitmap[0], bitmap_bytes)
        special[64] = 0x82
        struct.pack_into("<I", special, 68, upcase_sum)
        struct.pack_into("<IQ", special, 84, upcase_clusters[0], len(upcase))
        root = self.Store(bytes(special) + root_entries + bytes(32))

        used = bytearray(bitmap_bytes)
        for cluster in range(2, self.next_free):
            used[(cluster - 2) // 8] |= 1 << ((cluster - 2) % 8)
        self.Write(bitmap, used)
        fat = EXFAT_FAT_OFFSET * SECTOR_SIZE
        for cluster, value in self.fat.items():
            struct.pack_into("<I", self.data, fat + cluster * 4, value)
        self.WriteBoot(root[0])
        return self.data

    def WriteBoot(self, root_cluster):
        boot = bytearray(12 * SECTOR_SIZE)
        boot[0:11] = b"\xeb\x76\x90EXFAT   "
        struct.pack_into(
            "<QQIIIIIIHHBBBB",
            boot,
            64,
            0,
            self.sectors,
            EXFAT_FAT_OFFSET,
            self.fat_length,
            self.heap,
            self.cluster_count,
            root_cluster,
            0x45584641,
            0x0100,
            0,
            9,
            0,
            1,
            0x80,
        )
        boot[510:512] = b"\x55\xaa"
        for sector in range(1, 9):
            struct.pack_into(
                "<I", boot, (sector + 1) * SECTOR_SIZE - 4, 0xAA550000
            )
        checksum = 0
        for index in range(11 * SECTOR_SIZE):
            if index not in (106, 107, 112):
                checksum = RotateAdd(checksum, boot[index], 32)
        boot[11 * SECTOR_SIZE :] = struct.pack("<I", checksum) * (
            SECTOR_SIZE // 4
        )
        self.data[0 : len(boot)] = boot
        self.data[len(boot) : 2 * len(boot)] = boot


def BuildExFat(path):
    """An MBR drive with one exFAT partition (type 0x07): a long and a
    Unicode name, a fragmented file over hundreds of clusters, one without a
    FAT chain and a file eight folders down."""
    volume = ExFatVolume(EXFAT_SECTORS)
    entries = volume.File(EXFAT_DEEP_FILE, EXFAT_DEEP_CONTENTS) + bytes(32)
    for name in reversed(EXFAT_DEEP_DIRECTORIES):
        entries = volume.Directory(name, entries + bytes(32))
    root = (
        volume.File(EXFAT_LONG_NAME, EXFAT_LONG_CONTENTS)
        + volume.File(EXFAT_UNICODE_NAME, EXFAT_UNICODE_CONTENTS)
        + volume.File(EXFAT_BIG_FILE, ExFatBigContents(), fragmented=True)
        + volume.File(
            EXFAT_CONTIGUOUS_FILE, EXFAT_CONTIGUOUS_CONTENTS, contiguous=True
        )
        + entries
    )
    data = volume.Finish(EXFAT_LABEL, root)
    with open(path, "wb") as image:
        image.truncate(EXFAT_IMAGE_SECTORS * SECTOR_SIZE)
        disks.write_mbr(
            image,
            disks.mbr_entry(EXFAT_PARTITION_TYPE, EXFAT_START, EXFAT_SECTORS),
        )
        image.seek(EXFAT_START * SECTOR_SIZE)
        image.write(data)


def Copy(volume, disk_path, offset):
    with open(volume, "rb") as source, open(disk_path, "r+b") as disk:
        disk.seek(offset)
        shutil.copyfileobj(source, disk)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", help="where the images go")
    parser.add_argument(
        "--large",
        action="store_true",
        help="also make usb-large.img and usb-4k.img",
    )
    args = parser.parse_args()
    for path in Build(args.directory).values():
        print(path)
    if args.large:
        print(BuildFourK(args.directory))
        try:
            print(BuildLarge(args.directory))
        except ImageUnavailable as error:
            print(f"create_usb_disks.py: {error}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
