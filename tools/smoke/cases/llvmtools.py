import os
import re
import subprocess
import sys
from pathlib import Path

import create_toolchain_disk

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "llvmtools-disk-v1"
SCRIPT = (
    "sleep 2\n"
    "/opt/bin/ld.lld --version\n"
    "/opt/bin/llvm-ar --version\n"
    "/opt/bin/llvm-mc --version\n"
    "cat /opt/VERSION\n"
)
EXPECTED = (
    re.compile(r"\bLLD \d+"),
    re.compile(rf"^{VERSION}\r?$", re.MULTILINE),
)


class LlvmTools(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "ld.lld, llvm-ar and llvm-mc ran from the toolchain disk"

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "llvmtools.img"

    def Start(self):
        root = os.environ.get("LLVM_TOOLS_DIR")
        if not root:
            raise SkipCase("LLVM_TOOLS_DIR is not set")
        directory = Path(root) / self.args.arch
        missing = [
            name
            for name in create_toolchain_disk.LLVM_TOOLS
            if not (directory / name).is_file()
        ]
        if missing:
            raise SkipCase(f"{directory} lacks {', '.join(missing)}")
        subprocess.run(
            [
                sys.executable,
                str(TOOLS / "create_toolchain_disk.py"),
                str(self.image),
                "--tools-dir",
                str(directory),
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
        return (f"\n{VERSION}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        missing = [
            pattern.pattern
            for pattern in EXPECTED
            if pattern.search(text) is None
        ]
        if len(re.findall(r"LLVM version \d+", text)) < 2:
            missing.append("LLVM version (twice: llvm-ar and llvm-mc)")
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
