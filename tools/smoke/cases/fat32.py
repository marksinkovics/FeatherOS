import hashlib
import re
import shutil
from pathlib import Path

import create_usb_disks as usb_disks
from create_usb_disks import SECTOR_SIZE

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines, WaitFor

FAT32_KIBIBYTES = usb_disks.FAT32_SECTORS * SECTOR_SIZE // 1024
DEEP_PATH = "/".join(name.lower() for name in usb_disks.FAT32_DEEP_DIRECTORIES)
# The mount asks for read-write and gets read-only, since the FAT32 driver
# refuses writable mounts; the paths differ in case from the names on disk.
SHELL_INPUT = f"""sleep 1
mkdir /tmp/stick
cat /proc/partitions
mount -t fat32 sda1 /tmp/stick
ls /tmp/stick
cat "/tmp/stick/a long fat32 name.txt"
cat "/tmp/stick/{DEEP_PATH}/DEEP.TXT"
tail -n 1 /tmp/stick/BIG.TXT
grep "line 03000" /tmp/stick/big.txt
write /tmp/stick/new.txt refused
mkdir /tmp/stick/newdir
umount /tmp/stick
echo fat32 done
shutdown
""".encode()
SHELL_OUTPUT = (
    "long name on FAT32",
    "twelve levels down",
    "line 05999 of a file over many clusters",
    "line 03000 of a file over many clusters",
    "write: cannot open /tmp/stick/new.txt: Read-only file system",
    "fat32 done",
)


class Fat32(Case):
    """An MBR USB drive whose FAT32 partition (type 0x0C) mtools made, on the
    xHCI controller. The shell mounts it, reads a long name, a file twelve
    long-named folders down and one over hundreds of clusters, and is refused
    writes; the harness checks that the image did not change."""

    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    shuts_down = True
    passed = (
        "a FAT32 USB drive was mounted read-only and read through long "
        "names, deep folders and long chains, and stayed unchanged"
    )

    def __init__(self, args):
        super().__init__(args)
        self.directory = Path(args.disk).parent / "usb-fat32-disk"
        self.image = self.directory / usb_disks.FAT32_IMAGE
        self.digest = ""

    def Start(self):
        shutil.rmtree(self.directory, ignore_errors=True)
        self.directory.mkdir(parents=True)
        usb_disks.BuildFat32(self.image)
        self.digest = hashlib.sha256(self.image.read_bytes()).hexdigest()

    def QemuArguments(self):
        return [
            "-device",
            "qemu-xhci,id=xhci",
            "-drive",
            f"if=none,id=usb1,file={self.image},format=raw",
            "-device",
            "usb-storage,bus=xhci.0,port=1,drive=usb1,removable=on",
        ]

    def Script(self, session):
        return [WaitFor("Storage: sda1: fat32, "), *Lines(SHELL_INPUT)]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        if "KERN/W: Shutdown:" in output:
            return "the shutdown reported a problem"
        volume = re.compile(
            rf"KERN/I: Storage: sda1: fat32, {FAT32_KIBIBYTES} KiB\r?$",
            re.MULTILINE,
        )
        if volume.search(output) is None:
            return "the worker did not log sda1 as a FAT32 volume"
        label = usb_disks.FAT32_LABEL.replace(" ", "\\040")
        line = f"sda1 {FAT32_KIBIBYTES} {SECTOR_SIZE} fat32 {label}"
        partition = re.compile(rf"^{re.escape(line)}\r?$", re.MULTILINE)
        if partition.search(output) is None:
            return "/proc/partitions did not list sda1 with its escaped label"
        for line in SHELL_OUTPUT:
            if (
                re.search(rf"^{re.escape(line)}\r?$", output, re.MULTILINE)
                is None
            ):
                return (
                    f"the shell session never printed '{line}'"
                    f"{result.limit_note}"
                )
        if not result.exited_by_itself:
            return "QEMU kept running after shutdown"
        if hashlib.sha256(self.image.read_bytes()).hexdigest() != self.digest:
            return "the read-only FAT32 volume was written"
        return None

    def PassMessage(self, result):
        return self.passed
