import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

VERSION = "clang-disk-v5"
PAGES = 262144
DONE = "clang-done"
CLANG = f"withpages {PAGES} /opt/bin/clang"
SOURCE = "int add(int a, int b)\n{\n    return a + b;\n}\n"
RESPONSE_FILE = (
    "-c -O0 -ffreestanding -nostdinc -target {triple}\n"
    "/opt/work/t.c -o /opt/work/t.o\n"
)
COMPILE = f"{CLANG} @/opt/work/c.rsp"
TRIPLES = {
    "x86_64": "x86_64-unknown-none-elf",
    "aarch64": "aarch64-unknown-none-elf",
}


class Clang(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "clang ran from /opt/bin under a 1 GiB page limit and compiled a C "
        "file to an object"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "clang.img"

    def Start(self):
        clang = Path(self.args.build_dir) / "clang"
        if not clang.exists():
            raise SystemExit(
                f"{clang} is missing: run ./build.sh --arch <arch> clang first"
            )
        with tempfile.TemporaryDirectory() as staging:
            work = Path(staging) / "work"
            work.mkdir()
            (work / "t.c").write_text(SOURCE)
            triple = TRIPLES[self.args.arch]
            (work / "c.rsp").write_text(RESPONSE_FILE.format(triple=triple))
            toolchain_disk.BuildDisk(
                self.image,
                VERSION,
                programs=[clang],
                staging=staging,
                size_mib=256,
            )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = [
            "sleep 2",
            f"{CLANG} --version",
            COMPILE,
            "wc /opt/work/t.o",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        if re.search(r"clang version \d+", result.output) is None:
            return (
                f"the session lacks the clang version line{result.limit_note}"
            )
        return None
