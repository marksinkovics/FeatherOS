import os
import re

from smoke.boot import PANIC_MARKER
from smoke.cases.swiftemb import DONE
from smoke.cases.swiftinterop import GUI_COMPILE_PAGES, SwiftGuiDevice
from smoke.script import Lines

MARK = "profile-mark"
SAMPLE = re.compile(r"^fprof: (\d+) samples", re.MULTILINE)


class SwiftProfile(SwiftGuiDevice):
    """A cold swift-frontend compile of the toolkit window program, then a warm
    one under `fprof record`; /proc/perf is printed around both
    (docs/plans/ondevice-perf.md, "swift-frontend profile")."""

    image_name = "swift-profile.img"
    timeout = int(os.environ.get("SWIFT_PROFILE_TIMEOUT", "3000"))
    passed = (
        "swift-frontend compiled the window program cold and warm, fprof "
        "sampled the warm compile and /proc/perf was printed around both"
    )

    def Script(self, session):
        pages = GUI_COMPILE_PAGES[self.args.arch]
        frontend = "/opt/bin/swift-frontend @/opt/work/s0.rsp"
        lines = [
            "sleep 2",
            f"echo {MARK} 0",
            "cat /proc/perf",
            f"withpages {pages} {frontend}",
            f"echo {MARK} 1",
            "cat /proc/perf",
            "ls /opt/work/mc0",
            f"fprof record --stacks -p {pages} {frontend}",
            f"echo {MARK} 2",
            "cat /proc/perf",
            "ls /opt/work/mc0",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Finished(self, clean_output):
        return DONE.encode() in clean_output.split(b"profile-mark 2")[-1]

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        found = SAMPLE.search(result.output)
        if found is None or int(found.group(1)) == 0:
            return f"fprof recorded no samples{result.limit_note}"
        if f"{MARK} 2" not in result.output:
            return (
                "the session lacks the last /proc/perf dump"
                f"{result.limit_note}"
            )
        return None
