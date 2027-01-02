import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.cases.code_editor import Echoed
from smoke.script import INTERRUPT_RUNNING, Lines, WaitFor

FOLDER = "/tmp/tp"
SOURCE_PATH = f"{FOLDER}/main.c"
SCRIPT_PATH = "/tmp/code-terminal"
SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "advance 300",
    "click Tab Terminal --window code",
    "advance 4000",
    "dump",
    "key T O U C H Space D O N E Enter",
    "advance 2000",
    "click Tab Build --window code",
    "advance 300",
    "click Tab Terminal --window code",
    "advance 500",
    "dump",
)


class CodeTerminal(Case):
    timeout = 600
    serial_input = True
    passed = (
        "code showed a working shell in its Terminal tab: the shell "
        "started in the project folder and ran a typed command"
    )

    def Script(self, session):
        lines = [
            "sleep 3",
            f"mkdir {FOLDER}",
            f'echo "int main(void) {{ return 0; }}" > {SOURCE_PATH}',
            f'echo "all:" > {FOLDER}/Makefile',
            f"chown 1000 {FOLDER} {SOURCE_PATH} {FOLDER}/Makefile",
            *Echoed(SCRIPT_PATH, SCRIPT),
            "compositor --log --dev --start "
            f'"code {SOURCE_PATH}" '
            f'--start-role tester "uitest --script {SCRIPT_PATH}"',
        ]
        after = ["echo term-begin", f"ls {FOLDER}", "echo term-end"]
        return [
            *Lines(("\n".join(lines) + "\n").encode()),
            WaitFor(rf"uitest: [{len(SCRIPT)}] exit 0", fresh=True),
            INTERRUPT_RUNNING,
            *Lines(("\n".join(after) + "\n").encode()),
        ]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return (
            re.search(rb"^term-end\r?$", clean_output, re.MULTILINE)
            is not None
        )

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        if "Alert " in text:
            return f"the editor showed an alert{result.limit_note}"
        checks = {
            "the Terminal tab selected": r'Tab "Terminal" \{[^}]*Selected',
            "the script end": rf"^uitest: \[{len(SCRIPT)}\] exit 0",
            "the typed command's file in the project folder": (
                r"^term-begin\r?\n(?:.*\r?\n)*?done +0\r?$"
            ),
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
