import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "lsp-probe-disk-v1"
PROJECT = "/opt/work/proj"
DONE = "lsp-probe-finished"
SOURCE = """#include <vector>

int Twice(int value) { return value * 2; }

int main()
{
    std::vector<int> numbers;
    int broken = Undeclared(3);
    return Twice(static_cast<int>(numbers.size()));
}
"""
# Line 9, column 12 is the `Twice` in the return statement.
HOVER_AT = "9 12"


class LspProbe(Case):
    timeout = 1500
    serial_input = True
    passed = (
        "lsp_probe started clangd from /opt/bin, read the error of a C++ "
        "file and got hover text and the definition of a function"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "lsp-probe.img"

    def Start(self):
        build_dir = Path(self.args.build_dir)
        clangd = build_dir / "clangd"
        if not clangd.exists():
            raise SystemExit(
                f"{clangd} is missing: run ./build.sh --arch <arch> clangd "
                "and sdk first"
            )
        with tempfile.TemporaryDirectory() as staging:
            project = Path(staging) / "work" / "proj"
            project.mkdir(parents=True)
            (project / "main.cpp").write_text(SOURCE)
            toolchain_disk.BuildDisk(
                self.image,
                VERSION,
                programs=[clangd],
                staging=staging,
                size_mib=512,
                sdk_dir=build_dir / "sdk",
                clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
                dev_ux=self.args.arch,
            )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = [
            "sleep 2",
            f"lsp_probe {PROJECT} {PROJECT}/main.cpp {HOVER_AT}",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        checks = {
            "the error of line 8": (
                rf"lsp_probe: diagnostic {PROJECT}/main\.cpp:8:\d+ "
                r"severity 1: .*Undeclared"
            ),
            "the hover text": r"lsp_probe: hover .*Twice",
            "the definition": (
                rf"lsp_probe: definition {PROJECT}/main\.cpp:3:5"
            ),
            "the peak": r"lsp_probe: peak pages [1-9]\d*",
            "the end": (
                r"lsp_probe: done errors [1-9]\d* hover 1 definition 1"
            ),
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
