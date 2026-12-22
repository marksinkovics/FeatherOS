from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

# l1test is built against LLVM's libc++ (tools/llvm/), not src/libcxx.
EXPECTED = "l1test: 27 checks passed, 0 failed"


class LlvmLibcxx(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "l1test passed"

    def Script(self, session):
        return Lines(b"l1test\n")

    def Markers(self):
        return (EXPECTED.encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if EXPECTED in result.output:
            return None
        failures = [
            line.strip()
            for line in result.output.splitlines()
            if line.startswith("l1test: ")
        ]
        return f"l1test did not pass: {failures}{result.limit_note}"
