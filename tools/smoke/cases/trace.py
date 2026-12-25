import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines


class Trace(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "a traced child stops, its registers and memory are read and written, "
        "and untraceable processes are refused"
    )

    def Script(self, session):
        return Lines(b"tracetest\necho trace-done\n")

    def Markers(self):
        return (b"\ntrace-done", PANIC_MARKER.encode())

    def Check(self, result):
        output = result.output
        failed = re.findall(r"^tracetest: FAIL .*$", output, re.MULTILINE)
        if failed:
            return f"tracetest: {failed}"
        if "tracetest: ok" not in output:
            return f"tracetest did not finish{result.limit_note}"
        return None
