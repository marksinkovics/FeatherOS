import os
import re
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

VERSION = "swift-frontend-disk-v1"
PAGES = int(os.environ.get("SWIFT_FRONTEND_PAGES", "131072"))
DONE = "swift-frontend-done"
FRONTEND = f"withpages {PAGES} /opt/bin/swift-frontend"


class SwiftFrontend(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "swift-frontend ran from /opt/bin under a page limit and "
        "printed its version"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "swift-frontend.img"

    def Start(self):
        frontend = Path(self.args.build_dir) / "swift-frontend"
        if not frontend.exists():
            raise SystemExit(
                f"{frontend} is missing: run ./build.sh --arch <arch> "
                "swift-frontend first"
            )
        toolchain_disk.BuildDisk(
            self.image, VERSION, programs=[frontend], size_mib=512
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = ["sleep 2", f"{FRONTEND} -version", f"echo {DONE}"]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        if re.search(r"Swift version \d+", result.output) is None:
            return (
                f"the session lacks the Swift version line{result.limit_note}"
            )
        return None
