import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.script import Lines

VERSION = "ninja-disk-v1"
DONE = "ninja-done"
PAYLOAD = "ninja-input-payload"
MANIFEST = """\
rule copy
  command = cp $in $out
  description = COPY $out

rule join
  command = cat $in > $out
  description = JOIN $out

build out/a.txt: copy in.txt
build out/b.txt: join out/a.txt
default out/b.txt
"""
SCRIPT = (
    "sleep 2\n"
    "ninja --version\n"
    "cd /opt/work\n"
    "ninja\n"
    "cat out/b.txt\n"
    "ninja\n"
    "ninja -t clean\n"
    "ls out\n"
    f"echo {DONE}\n"
)


class Ninja(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "ninja built an exported manifest and then had nothing to do"

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "ninja.img"

    def Start(self):
        ninja = Path(self.args.build_dir) / "ninja"
        if not ninja.is_file():
            raise SkipCase(
                f"{ninja} is missing: run ./build.sh --arch <arch> ninja"
            )
        with tempfile.TemporaryDirectory() as staging:
            work = Path(staging) / "work"
            work.mkdir()
            (work / "in.txt").write_text(PAYLOAD + "\n")
            (work / "build.ninja").write_text(MANIFEST)
            toolchain_disk.BuildDisk(
                self.image, VERSION, programs=[ninja], staging=staging
            )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        return Lines(SCRIPT.encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        checks = {
            "version 1.12": r"^1\.12\.\d+\r?$",
            "first run [2/2] COPY and JOIN": r"^\[2/2\] JOIN out/b\.txt\r?$",
            "the joined file": rf"^{PAYLOAD}\r?$",
            "second run does nothing": r"^ninja: no work to do\.\r?$",
            "clean removed 2 files": r"^Cleaning\.\.\. 2 files\.\r?$",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
