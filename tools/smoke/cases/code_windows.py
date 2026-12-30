import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.cases.code_editor import Echoed
from smoke.script import Lines

FIRST = "/tmp/pa"
SECOND = "/tmp/pb"
OPEN_PATH = "/tmp/code-windows"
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
    "key Super+N",
    "advance 1500",
    "dump",
    "key Super+W",
    "advance 1500",
    "dump",
)


class CodeWindows(Case):
    timeout = 900
    serial_input = True
    passed = (
        "code opened a second project in its own window of the same "
        "process, added and closed a blank window, and both projects "
        "kept their windows"
    )

    def Script(self, session):
        first = [
            "sleep 3",
            f"mkdir {FIRST}",
            f"mkdir {SECOND}",
            f'echo "int a;" > {FIRST}/a.c',
            f'echo "int b;" > {SECOND}/b.c',
            *(
                f"chown 1000 {path}"
                for path in (FIRST, SECOND, f"{FIRST}/a.c", f"{SECOND}/b.c")
            ),
            *Echoed(OPEN_PATH, OPEN_SCRIPT),
            "compositor --log --dev --start "
            f'"code {FIRST}" '
            f'--start-role tester "uitest --script {OPEN_PATH}"',
        ]
        return Lines(("\n".join(first) + "\n").encode())

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(OPEN_SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        if "Alert " in text:
            return f"the editor showed an alert{result.limit_note}"
        counts = {
            "Untitled - pa - Code": 3,
            "Untitled - pb - Code": 3,
            "Untitled - Code": 1,
        }
        wrong = []
        for title, expected in counts.items():
            found = len(re.findall(rf'== code "{re.escape(title)}"', text))
            if found != expected:
                wrong.append(f"{title}: {found}")
        if wrong:
            return f"the window titles differ {wrong}{result.limit_note}"
        for name, pattern in {
            "the first script end": (
                rf"^uitest: \[{len(OPEN_SCRIPT)}\] exit 0"
            )
        }.items():
            if re.search(pattern, text, re.MULTILINE) is None:
                return f"the session lacks {name}{result.limit_note}"
        return None
