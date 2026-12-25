import os
import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.script import Lines

PEAK = re.compile(
    r"memfill: \d+ of \d+ children filled 896 MiB, 0 failed, peak (\d+) MiB"
)
OK = "all frames returned"


def MemoryMiB():
    text = os.environ.get("QEMU_MEMORY") or "2G"
    number = int(text[:-1])
    return number * 1024 if text[-1] in "gG" else number


class Memfill(Case):
    timeout = 1500
    serial_input = True
    passed = "memfill passed"

    def Script(self, session):
        return Lines(b"memfill\n")

    def Markers(self):
        return (OK.encode(), b"memfill: FAILED", PANIC_MARKER.encode())

    def Check(self, result):
        peaks = PEAK.findall(result.output)
        if not peaks or OK not in result.output:
            lines = [
                line.strip()
                for line in result.output.splitlines()
                if line.startswith("memfill: ")
            ]
            return f"memfill did not pass: {lines}{result.limit_note}"
        # Three quarters of the machine; memfill keeps 384 MiB back.
        needed = MemoryMiB() * 3 // 4
        if int(peaks[-1]) < needed:
            return f"peak {peaks[-1]} MiB in use, wanted {needed} MiB"
        return None
