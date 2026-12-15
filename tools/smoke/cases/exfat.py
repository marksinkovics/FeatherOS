import hashlib
import re
import shutil
from pathlib import Path

import create_usb_disks as usb_disks
from create_usb_disks import SECTOR_SIZE

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines, WaitFor

EXFAT_KIBIBYTES = usb_disks.EXFAT_SECTORS * SECTOR_SIZE // 1024
DEEP_PATH = "/".join(name.upper() for name in usb_disks.EXFAT_DEEP_DIRECTORIES)
# The mount asks for read-write and gets read-only, since the exFAT driver
# refuses writable mounts; the paths differ in case from the names on disk.
SHELL_INPUT = f"""sleep 1
mkdir /tmp/stick
cat /proc/partitions
mount -t exfat sda1 /tmp/stick
ls /tmp/stick
cat "/tmp/stick/a long exfat name.txt"
cat "/tmp/stick/{DEEP_PATH}/DEEP.TXT"
tail -n 1 /tmp/stick/BIG.TXT
grep "line 02000" /tmp/stick/big.txt
tail -n 1 /tmp/stick/Contiguous.txt
write /tmp/stick/new.txt refused
mkdir /tmp/stick/newdir
umount /tmp/stick
echo exfat done
shutdown
""".encode()
SHELL_OUTPUT = (
    "long name on exFAT",
    "eight levels down",
    "line 03999 of an exFAT file",
    "line 02000 of an exFAT file",
    "no FAT chain",
    "write: cannot open /tmp/stick/new.txt: Read-only file system",
    "exfat done",
)


class ExFat(Case):
    """An MBR USB drive with an exFAT partition (type 0x07) that
    create_usb_disks.py wrote byte by byte, on the xHCI controller. The shell
    mounts it, reads a long name, a file eight folders down, a fragmented file
    over hundreds of clusters and one without a FAT chain, and is refused
    writes; the harness checks that the image did not change."""

    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    shuts_down = True
    passed = (
        "an exFAT USB drive was mounted read-only and read through long "
        "names, deep folders, long chains and a chainless file, and stayed "
        "unchanged"
    )

    def __init__(self, args):
        super().__init__(args)
        self.directory = Path(args.disk).parent / "usb-exfat-disk"
        self.image = self.directory / usb_disks.EXFAT_IMAGE
        self.digest = ""

    def Start(self):
        shutil.rmtree(self.directory, ignore_errors=True)
        self.directory.mkdir(parents=True)
        usb_disks.BuildExFat(self.image)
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
        return [WaitFor("Storage: sda1: exfat, "), *Lines(SHELL_INPUT)]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        if "KERN/W: Shutdown:" in output:
            return "the shutdown reported a problem"
        volume = re.compile(
            rf"KERN/I: Storage: sda1: exfat, {EXFAT_KIBIBYTES} KiB\r?$",
            re.MULTILINE,
        )
        if volume.search(output) is None:
            return "the worker did not log sda1 as an exFAT volume"
        label = usb_disks.EXFAT_LABEL.replace(" ", "\\040")
        line = f"sda1 {EXFAT_KIBIBYTES} {SECTOR_SIZE} exfat {label}"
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
            return "the read-only exFAT volume was written"
        return None

    def PassMessage(self, result):
        return self.passed
