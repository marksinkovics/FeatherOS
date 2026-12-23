import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.script import Lines

VERSION = "zlib-disk-v1"
DONE = "ztest-done"
CHECKS = (
    "crc32 check value",
    "crc32 empty",
    "adler32 check value",
    "adler32 Wikipedia",
    "crc32 incremental",
    "compress2",
    "uncompress",
    "corrupt input rejected",
    "gzip magic",
    "gzip inflate",
    "gzwrite",
    "gzread",
    "deflate 1 MiB",
    "inflate 1 MiB",
)


class Zlib(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "ztest passed every zlib check"

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "zlib.img"

    def Start(self):
        ztest = Path(self.args.build_dir) / "ztest"
        if not ztest.is_file():
            raise SkipCase(
                f"{ztest} is missing: run ./build.sh --arch <arch> zlib"
            )
        with tempfile.TemporaryDirectory() as staging:
            toolchain_disk.BuildDisk(
                self.image, VERSION, programs=[ztest], staging=staging
            )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        return Lines(b"sleep 2\nztest\n")

    def Markers(self):
        return (f"\n{DONE}".encode(), b"\nztest-failed", PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        missing = [
            name
            for name in CHECKS
            if re.search(
                rf"^ztest: {re.escape(name)} ok\r?$", text, re.MULTILINE
            )
            is None
        ]
        if re.search(r"^ztest: zlib 1\.3\.1\r?$", text, re.MULTILINE) is None:
            missing.append("version 1.3.1")
        if re.search(rf"^{DONE}", text, re.MULTILINE) is None:
            missing.append(DONE)
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
