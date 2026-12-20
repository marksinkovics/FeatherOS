import re
import subprocess
import sys
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "toolchain-disk-v1"
NOTE = "toolchain-note"
SCRIPT = (
    "cat /proc/partitions\n"
    "sleep 2\n"
    "cat /opt/VERSION\n"
    "/opt/bin/wc /opt/VERSION\n"
    "ls /opt/work/tmp\n"
    f"write /opt/work/note.txt {NOTE}\n"
    "umount /opt\n"
    "mount -t ext4 LABEL=FEATHERTOOLS /opt\n"
    "cat /opt/work/note.txt\n"
)
EXPECTED = (
    re.compile(rf"^{VERSION}\r?$", re.MULTILINE),
    re.compile(
        rf"^\s*1\s+1\s+{len(VERSION) + 1}\s+/opt/VERSION\r?$", re.MULTILINE
    ),
    re.compile(rf"^{NOTE}\r?$", re.MULTILINE),
)


class Toolchain(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "toolchain volume mounted, run from and written"

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "toolchain.img"

    def Start(self):
        program = Path(self.args.build_dir) / "disk-programs" / "bin" / "wc"
        subprocess.run(
            [
                sys.executable,
                str(TOOLS / "create_toolchain_disk.py"),
                str(self.image),
                "--size-mib",
                "64",
                "--program",
                str(program),
                "--version",
                VERSION,
            ],
            check=True,
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return [
            "-drive",
            f"if=none,id=toolchain_disk,file={self.image},format=raw",
            "-device",
            "nvme,serial=feather-tools,drive=toolchain_disk",
        ]

    def Script(self, session):
        return Lines(SCRIPT.encode())

    def Markers(self):
        return (f"\n{NOTE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        missing = [
            pattern.pattern
            for pattern in EXPECTED
            if pattern.search(result.output) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
