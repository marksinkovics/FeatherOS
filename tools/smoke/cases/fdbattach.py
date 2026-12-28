import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines, TypeWhen

PROMPT = "(fdb) "
COMMANDS = (
    b"break fdbtarget_inner\n",
    b"info threads\n",
    b"continue\n",
    b"bt\n",
    b"info threads\n",
    b"thread 1\n",
    b"stepi\n",
    b"thread 2\n",
    b"regs\n",
    b"detach\n",
    b"quit\n",
)


def Attach(output):
    if isinstance(output, bytes):
        output = output.decode(errors="replace")
    pid = re.findall(r"fdbtarget: pid (\d+)", output)
    return f"fdb -p {pid[-1]} fdbtarget\n".encode()


class FdbAttach(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "fdb attaches to a running two-thread process that is not its child, "
        "stops it at a breakpoint, lists and selects its threads, steps one, "
        "and detaches"
    )

    def Script(self, session):
        script = [*Lines(b"fdbtarget hold &\n")]
        script.append(TypeWhen("fdbtarget: holding", Attach, fresh=True))
        script += [
            TypeWhen(PROMPT, command, fresh=True) for command in COMMANDS
        ]
        script += Lines(b"kill %1\necho fdb-done\n")
        return script

    def Markers(self):
        return (b"\nfdb-done", PANIC_MARKER.encode())

    def Check(self, result):
        output = result.output
        required = (
            r"Attached to process \d+",
            r"Breakpoint 1 at 0x[0-9a-f]+ <fdbtarget_inner>",
            r"^[* ] 1 ",
            r"^[* ] 2 ",
            r"Breakpoint 1, 0x[0-9a-f]+ <fdbtarget_inner>",
            r"#1  0x[0-9a-f]+ <fdbtarget_middle\+\d+>",
            r"Switched to thread 1\.",
            r"Switched to thread 2\.",
            r"Stopped at 0x[0-9a-f]+ <fdbtarget_",
            r"(rip|pc) +0x[0-9a-f]+",
            r"Detached\.",
        )
        for pattern in required:
            if not re.search(pattern, output, re.MULTILINE):
                return f"fdb output lacks /{pattern}/{result.limit_note}"
        return None
