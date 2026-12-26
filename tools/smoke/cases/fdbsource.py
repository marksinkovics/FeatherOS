import re
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines, TypeWhen

PROMPT = "(fdb) "
SOURCE = Path(__file__).resolve().parents[3] / "src/user/fdbtarget.cpp"


def BreakLine():
    for number, text in enumerate(SOURCE.read_text().splitlines(), 1):
        if text.endswith("// fdb-break"):
            return number
    raise RuntimeError("fdbtarget.cpp lost its fdb-break marker")


class FdbSource(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "fdb breaks fdbtarget at a source line and shows its source, "
        "locals, arguments and expressions, steps over a call, finishes "
        "and runs it to its exit"
    )

    def Commands(self):
        return (
            b"directory /system\n",
            f"break fdbtarget.cpp:{BreakLine()}\n".encode(),
            b"run\n",
            b"info args\n",
            b"info locals\n",
            b"print point.y * 2\n",
            b"print samples[2]\n",
            b"print/x samples[1]\n",
            b"print &point\n",
            b"print nosuch\n",
            b"list\n",
            b"info line\n",
            b"next\n",
            b"info locals\n",
            b"where\n",
            b"finish\n",
            b"continue\n",
            b"quit\n",
        )

    def Script(self, session):
        script = [*Lines(b"fdb fdbtarget\n")]
        script += [
            TypeWhen(PROMPT, command, fresh=True)
            for command in self.Commands()
        ]
        script += Lines(b"echo fdb-done\n")
        return script

    def Markers(self):
        return (b"\nfdb-done", PANIC_MARKER.encode())

    def Check(self, result):
        output = result.output
        line = BreakLine()
        middle = r"<fdbtarget_middle\+\d+> at fdbtarget\.cpp"
        outer = r"<fdbtarget_outer\+\d+> at fdbtarget\.cpp"
        required = (
            rf"Breakpoint 1 at 0x[0-9a-f]+ {middle}:{line}",
            rf"Breakpoint 1, 0x[0-9a-f]+ {middle}:{line}",
            rf"^{line}\s+.*fdbtarget_inner\(value \+ 1\); // fdb-break",
            r"^value = 3\s*$",
            r"^point = \{x = 3, y = 4\}\s*$",
            r"^samples = \{3, 6, 9\}\s*$",
            r"^\$1 = 8\s*$",
            r"^\$2 = 9\s*$",
            r"^\$3 = 0x6\s*$",
            r"^\$4 = \(.*\*\) 0x[0-9a-f]+",
            r"No symbol \"nosuch\" in current context\.",
            rf"^{line - 5}\s+\[\[gnu::noinline\]\] int fdbtarget_middle",
            rf'^Line {line} of "fdbtarget\.cpp" starts at address 0x[0-9a-f]+',
            rf"^Stopped at 0x[0-9a-f]+ {middle}:\d+\s*$",
            r"^\d+\s+return result \+ 3;",
            r"^result = 9\s*$",
            rf"^#0  0x[0-9a-f]+ {middle}:\d+",
            rf"^#1  0x[0-9a-f]+ {outer}:\d+",
            r"^Run till exit from #0 0x[0-9a-f]+ <fdbtarget_middle",
            rf"^Stopped at 0x[0-9a-f]+ {outer}:\d+\s*$",
            r"fdbtarget: result 13",
            r"Program exited with status 13\.",
        )
        for pattern in required:
            if not re.search(pattern, output, re.MULTILINE):
                return f"fdb output lacks /{pattern}/{result.limit_note}"
        return None
