import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.cases.code_editor import Echoed
from smoke.script import INTERRUPT_RUNNING, Lines, WaitFor

FIRST = "/tmp/pa"
SECOND = "/tmp/pb"
HOME = "/tmp/codehome"
OPEN_PATH = "/tmp/code-restart-open"
BACK_PATH = "/tmp/code-restart-back"
OPEN_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click TextArea Code --window code",
    "advance 500",
    "key Super+Shift+N",
    "wait Button Choose --window code --timeout 30000",
    "click TextField Path --window code",
    f"do TextField Path SetText {SECOND}",
    "key Enter",
    "advance 500",
    "click Button Choose --window code",
    "advance 1500",
    "dump",
)
BACK_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "advance 3000",
    "dump",
)
MARKER = "restart-second-run"


class CodeWindowsRestart(Case):
    timeout = 900
    serial_input = True
    passed = (
        "code opened two projects in two windows, the process ended, and a "
        "new code process brought both windows back from the saved list"
    )

    def Script(self, session):
        first = [
            "sleep 3",
            f"mkdir {FIRST}",
            f"mkdir {SECOND}",
            f"mkdir {HOME}",
            f'echo "int a;" > {FIRST}/a.c',
            f'echo "int b;" > {SECOND}/b.c',
            *(
                f"chown 1000 {path}"
                for path in (
                    FIRST,
                    SECOND,
                    HOME,
                    f"{FIRST}/a.c",
                    f"{SECOND}/b.c",
                )
            ),
            *Echoed(OPEN_PATH, OPEN_SCRIPT),
            *Echoed(BACK_PATH, BACK_SCRIPT),
            "compositor --log --dev --start "
            f'"code --home {HOME} {FIRST}" '
            f'--start-role tester "uitest --script {OPEN_PATH}"',
        ]
        second = [
            f"echo {MARKER}",
            f"ls {HOME}/.config/code",
            f"cat {HOME}/.config/code/windows",
            f"ls {HOME}/.config/code/projects",
            f'compositor --log --dev --start "code --home {HOME}" '
            f'--start-role tester "uitest --script {BACK_PATH}"',
        ]
        return [
            *Lines(("\n".join(first) + "\n").encode()),
            WaitFor(f"uitest: [{len(OPEN_SCRIPT)}] exit 0", fresh=True),
            INTERRUPT_RUNNING,
            *Lines(("\n".join(second) + "\n").encode()),
        ]

    def Finished(self, clean_output):
        _, marked, rest = clean_output.partition(MARKER.encode())
        last = rf"^uitest: \[{len(BACK_SCRIPT)}\] exit".encode()
        return bool(marked) and re.search(last, rest, re.MULTILINE) is not None

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        if "Alert " in text:
            return f"the editor showed an alert{result.limit_note}"
        first, marked, back = text.partition(MARKER)
        if not marked:
            return f"the first run did not end{result.limit_note}"
        for title in ("Untitled - pa - Code", "Untitled - pb - Code"):
            pattern = rf'== code "{re.escape(title)}"'
            if re.search(pattern, first) is None:
                return f"the first run lacks {title}{result.limit_note}"
            if re.search(pattern, back) is None:
                return f"the second run lacks {title}{result.limit_note}"
        if (
            re.search(
                rf"^uitest: \[{len(BACK_SCRIPT)}\] exit 0", back, re.MULTILINE
            )
            is None
        ):
            return f"the second script did not end{result.limit_note}"
        return None
