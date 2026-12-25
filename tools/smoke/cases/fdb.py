import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines, TypeWhen

PROMPT = "(fdb) "
COMMANDS = (
    b"break fdbtarget_inner\n",
    b"info breakpoints\n",
    b"run\n",
    b"bt\n",
    b"regs\n",
    b"x/2gx $sp\n",
    b"step\n",
    b"finish\n",
    b"info breakpoints\n",
    b"continue\n",
    b"quit\n",
)


class Fdb(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "fdb stops fdbtarget at a breakpoint, prints its backtrace, registers "
        "and memory, steps, finishes and runs it to its exit"
    )

    def Script(self, session):
        script = [*Lines(b"fdb fdbtarget\n")]
        script += [
            TypeWhen(PROMPT, command, fresh=True) for command in COMMANDS
        ]
        script += Lines(b"echo fdb-done\n")
        return script

    def Markers(self):
        return (b"\nfdb-done", PANIC_MARKER.encode())

    def Check(self, result):
        output = result.output
        required = (
            r"Breakpoint 1 at 0x[0-9a-f]+ <fdbtarget_inner>",
            r"Breakpoint 1, 0x[0-9a-f]+ <fdbtarget_inner>",
            r"#1  0x[0-9a-f]+ <fdbtarget_middle\+\d+>",
            r"#2  0x[0-9a-f]+ <fdbtarget_outer\+\d+>",
            r"#3  0x[0-9a-f]+ <main\+\d+>",
            r"(rip|pc) +0x[0-9a-f]+ <fdbtarget_inner>",
            r"^0x[0-9a-f]+( <[^>]*>)?: 0x[0-9a-f]{16} 0x[0-9a-f]{16}",
            r"Stopped at 0x[0-9a-f]+ <fdbtarget_inner\+\d+>",
            r"Run till exit from #0 0x[0-9a-f]+ <fdbtarget_inner\+\d+>",
            r"Stopped at 0x[0-9a-f]+ <fdbtarget_middle\+\d+>",
            r"\(hit 1 times\)",
            r"fdbtarget: result 13",
            r"Program exited with status 13\.",
        )
        for pattern in required:
            if not re.search(pattern, output, re.MULTILINE):
                return f"fdb output lacks /{pattern}/{result.limit_note}"
        return None
