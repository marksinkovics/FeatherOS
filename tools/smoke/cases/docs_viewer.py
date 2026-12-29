import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.cases.code_editor import Echoed
from smoke.script import Lines

SCRIPT_PATH = "/tmp/docs-viewer"
SCRIPT = (
    "wait TextField Search --window docs --timeout 600000",
    "dump",
    "click Button C++ --window docs",
    "advance 300",
    "dump",
    "dump --bounds",
    "drag Separator 'Resize topics' TextField Search --window docs",
    "advance 300",
    "dump --bounds",
    "click --double Separator 'Resize topics' --window docs",
    "advance 300",
    "dump --bounds",
    "click ListItem 'Open a window' --window docs",
    "advance 300",
    "dump",
    "do TextField Search SetText console",
    "advance 300",
    "dump",
    "do TextField Search SetText zzqqxx",
    "advance 300",
    "dump",
)


class DocsViewer(Case):
    timeout = 600
    serial_input = True
    passed = (
        "docs opened the sdk book, switched the language, opened a topic "
        "and filtered the topic list by a search"
    )

    def Script(self, session):
        lines = [
            "sleep 3",
            *Echoed(SCRIPT_PATH, SCRIPT),
            "compositor --log --dev --start docs "
            f'--start-role tester "uitest --script {SCRIPT_PATH}"',
        ]
        return [*Lines(("\n".join(lines) + "\n").encode())]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        if "Alert " in text:
            return f"docs showed an alert{result.limit_note}"
        _, _, filtered = text.rpartition(
            f"uitest: [{len(SCRIPT) - 1}] advance"
        )
        if 'ListItem "Open a window' in filtered:
            return f"the search did not filter the topics{result.limit_note}"
        edges = [
            int(x)
            for x in re.findall(
                r'Separator "Resize topics" \{[^}]*\} (-?\d+),', text
            )
        ]
        if len(edges) < 3:
            return f"the divider was dumped {len(edges)} times"
        if not edges[1] < edges[0]:
            return f"dragging the divider did not narrow the tree {edges}"
        if edges[2] != edges[0]:
            return f"a double click did not reset the tree {edges}"
        checks = {
            "the window": r'== docs "Documentation"',
            "the first topic": r'ListItem "Your first console app',
            "the second topic": r'ListItem "Open a window',
            "the swift button": r'Button "Swift"',
            "the C++ button": r'Button "C\+\+"',
            "the search field": r'TextField "Search"',
            "the script end": rf"^uitest: \[{len(SCRIPT)}\] exit 0",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
