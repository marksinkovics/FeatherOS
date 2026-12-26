import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.script import INTERRUPT_RUNNING, Lines, WaitFor

SOURCE_PATH = "/tmp/t.c"
EDIT_PATH = "/tmp/code-edit"
REOPEN_PATH = "/tmp/code-reopen"
EDIT_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "dump",
    "click ListItem t.c --window code",
    "advance 200",
    "dump",
    "focus TextArea Code",
    "key Ctrl+End",
    "key Q W",
    "key Ctrl+Z",
    "key Z",
    "key Ctrl+F",
    "do TextField Find SetText main",
    "advance 300",
    "dump",
    "key Enter",
    "key Ctrl+S",
    "advance 500",
    "dump",
)
WELCOME_PATH = "/tmp/code-welcome"
WELCOME_SCRIPT = (
    "wait Button 'Open Folder...' --window code --timeout 600000",
    "click Button 'Open Folder...' --window code",
    "wait Button Choose --window code --timeout 30000",
    "advance 300",
    "dump",
    "click Button Cancel --window code",
    "advance 300",
    "dump",
    "click Button 'Open File...' --window code",
    "wait Button Open --window code --timeout 30000",
    "advance 300",
    "dump",
)
REOPEN_SCRIPT = ("wait TextArea Code --window code --timeout 600000", "dump")


def Echoed(path, lines):
    return [
        f'echo "{line}" {">>" if number else ">"} {path}'
        for number, line in enumerate(lines)
    ]


class CodeEditor(Case):
    timeout = 600
    serial_input = True
    passed = (
        "code showed the welcome dialogs, opened a C file, took typing, "
        "undo and find, saved it, and opened the saved file again"
    )

    def Script(self, session):
        welcome = [
            "sleep 3",
            *Echoed(WELCOME_PATH, WELCOME_SCRIPT),
            "compositor --log --dev --start code "
            f'--start-role tester "uitest --script {WELCOME_PATH}"',
        ]
        first = [
            f'echo "int main(void) {{ return 0; }}" > {SOURCE_PATH}',
            f"chown 1000 {SOURCE_PATH}",
            *Echoed(EDIT_PATH, EDIT_SCRIPT),
            "compositor --log --dev --start "
            f'"code {SOURCE_PATH}" '
            f'--start-role tester "uitest --script {EDIT_PATH}"',
        ]
        second = [
            f"cat {SOURCE_PATH}",
            "echo code-saved",
            *Echoed(REOPEN_PATH, REOPEN_SCRIPT),
            "compositor --log --dev --start "
            f'"code {SOURCE_PATH}" '
            f'--start-role tester "uitest --script {REOPEN_PATH}"',
        ]
        return [
            *Lines(("\n".join(welcome) + "\n").encode()),
            WaitFor(rf"uitest: [{len(WELCOME_SCRIPT)}] exit 0", fresh=True),
            INTERRUPT_RUNNING,
            *Lines(("\n".join(first) + "\n").encode()),
            WaitFor(rf"uitest: [{len(EDIT_SCRIPT)}] exit 0", fresh=True),
            INTERRUPT_RUNNING,
            *Lines(("\n".join(second) + "\n").encode()),
        ]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        _, saved, rest = clean_output.partition(b"\ncode-saved")
        last = rf"^uitest: \[{len(REOPEN_SCRIPT)}\] exit".encode()
        return bool(saved) and re.search(last, rest, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        checks = {
            "the editor window": r'== code "t\.c - Code"',
            "the dirty title": r'== code "t\.c \u2022 - Code"',
            "no alert": None,
            "the tree row": r'ListItem "t\.c" \{[^}]*Selected',
            "the tab": r'Tab "t\.c" \{[^}]*Selected',
            "one find match": r'Label "1 of 1"',
            "the saved file": (r"^int main\(void\) \{ return 0; \}\r?\nz\r?$"),
            "the first script end": rf"^uitest: \[{len(EDIT_SCRIPT)}\] exit 0",
            "the second script end": (
                rf"^uitest: \[{len(REOPEN_SCRIPT)}\] exit 0"
            ),
        }
        if "Alert " in text:
            return f"the editor showed an alert{result.limit_note}"
        checks.pop("no alert")
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
