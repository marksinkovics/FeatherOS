from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

# sectest headroom runs as uid 0: a user other than 0 may not map more than
# half of the frames, and the case needs about 1 GiB of the 2 GiB QEMU has.
EXPECTED = (
    "sectest: headroom ok, 4 MiB of recursion on the main stack, 512 MiB of "
    "heap under a page limit that needs Identity, a heap just under the 1 GiB "
    "ceiling given back, an 8 KiB environment and a 16 KiB command line of "
    "128 words arrived whole"
)


class Headroom(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "sectest headroom passed"

    def Script(self, session):
        return Lines(b"sectest headroom\n")

    def Markers(self):
        return (EXPECTED.encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if EXPECTED in result.output:
            return None
        failures = [
            line.strip()
            for line in result.output.splitlines()
            if line.startswith("sectest: ")
        ]
        return f"sectest headroom did not pass: {failures}{result.limit_note}"
