import os
import re

from smoke.boot import PANIC_MARKER
from smoke.cases.dev_perf import UsbStickDevPerf
from smoke.cases.usb_stick import DEV_DONE
from smoke.cases.validate_quick import WriteWorkScript
from smoke.script import Lines, WaitFor

SAMPLES = re.compile(r"^fprof: (\d+) samples", re.MULTILINE)


class UsbStickProfile(UsbStickDevPerf):
    """`sudo /opt/work/profile` on the dev stick (PERF_STICK_IMAGE: a dev
    stick): a cold and a warm swift-frontend compile of hello-ui-swift under
    fprof; both runs leave their report, raw and stacks files."""

    passed = "profile recorded a cold and a warm compile and wrote its files"

    def Start(self):
        super().Start()
        if os.environ.get("PERF_STICK_IMAGE"):
            WriteWorkScript(self.image, "profile")
            WriteWorkScript(self.image, "hello-ui-swift")
            WriteWorkScript(self.image, "cachecheck")

    def Script(self, session):
        lines = [
            "sleep 2",
            os.environ.get("PROFILE_COMMAND", "sudo /opt/work/profile"),
            "/opt/work/cachecheck",
            "ls -l /opt/work",
            "cat /opt/work/profile-report-2.txt",
            f"echo {DEV_DONE}",
            "",
        ]
        return [
            WaitFor("Storage: sda3: ext4"),
            *Lines("\n".join(lines).encode()),
        ]

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        if f"\n{DEV_DONE}" not in output:
            return f"the session did not finish{result.limit_note}"
        found = [int(count) for count in SAMPLES.findall(output)]
        if len(found) < 2 or min(found) == 0:
            return f"fprof recorded no samples in a run: {found}"
        for name in (
            "profile-report-1.txt",
            "profile-report-2.txt",
            "profile-1.raw",
            "profile-2.raw",
            "profile-stacks-1.txt",
            "profile-stacks-2.txt",
        ):
            if name not in output:
                return f"/opt/work lacks {name}{result.limit_note}"
        if "=== counters after" not in output or "/proc/perf" not in output:
            return f"the report lacks the counters{result.limit_note}"
        if "copied to the log partition" not in output:
            return "the files were not copied to the log partition"
        if "cachecheck: ok" not in output:
            return "the profile left a root-owned module cache or build output"
        return None
