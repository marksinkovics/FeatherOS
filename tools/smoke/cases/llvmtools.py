import os
import re
from pathlib import Path

import create_toolchain_disk

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.script import Lines

VERSION = "llvmtools-disk-v1"
SCRIPT = (
    "sleep 2\n"
    "ld.lld --version\n"
    "llvm-ar --version\n"
    "llvm-mc --version\n"
    "cat /opt/VERSION\n"
)
EXPECTED = (
    re.compile(
        r"^LLD 21\.\d+\.\d+ .*compatible with GNU linkers", re.MULTILINE
    ),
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
        override = os.environ.get("LLVM_TOOLS_DIR")
        directory = (
            Path(override) / self.args.arch
            if override
            else Path(self.args.build_dir)
        )
        missing = [
            name
            for name in create_toolchain_disk.LLVM_TOOLS
            if not (directory / name).is_file()
        ]
        if missing:
            raise SkipCase(
                f"{directory} lacks {', '.join(missing)}: "
                "run ./build.sh --arch <arch> lld and llvm-tools"
            )
        toolchain_disk.BuildDisk(self.image, VERSION, tools_dir=directory)

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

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
        if (
            len(
                re.findall(
                    r"^  LLVM version 21\.\d+\.\d+\r?$", text, re.MULTILINE
                )
            )
            < 2
        ):
            missing.append("LLVM version (twice: llvm-ar and llvm-mc)")
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
