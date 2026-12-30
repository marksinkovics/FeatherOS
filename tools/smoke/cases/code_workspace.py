import re
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.code_build import PROJECT, CodeBuild
from smoke.cases.code_editor import Echoed
from smoke.script import Lines

VERSION = "code-workspace-disk-v1"
SECOND = "/opt/work/proj2"
LOOSE = "/tmp/loose.c"
SCRIPT_PATH = "/tmp/code-workspace"
FIRST_SOURCE = "int putchar(int);int main(void){putchar(90);return 0;}\n"
SECOND_SOURCE = "int putchar(int);int main(void){putchar(81);return 0;}\n"
NINJA = "rule cc\n  command = cc -g -O0 $in -o $out\nbuild app: cc {}\n"
SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "advance 500",
    "dump",
    "click Button Run --window code",
    "wait Label Done --window code --timeout 200000",
    "advance 500",
    "click Tab Build --window code",
    "advance 300",
    "dump",
    "click Tab main.c --window code",
    "advance 500",
    "dump",
    "click MenuItem File --window shell --timeout 10000",
    "wait MenuItem 'Close Folder' --window shell --timeout 10000",
    "click MenuItem 'Close Folder' --window shell",
    "advance 800",
    "dump",
)
ERRORS = ("PATH lacks", "toolrun:", "ld.lld: error", "LLVM ERROR", "Alert ")


class CodeWorkspace(CodeBuild):
    Version = VERSION
    passed = (
        "code opened two folders and a loose file as one workspace, built "
        "and ran the folder of the focused file, switched the active root "
        "with the tab and closed a folder with its tab"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-workspace.img"

    def ExtraProjects(self, staging):
        project = staging / "work" / "proj2"
        (project / ".code").mkdir(parents=True)
        (project / "second.c").write_text(SECOND_SOURCE)
        (project / "build.ninja").write_text(NINJA.format("second.c"))
        (project / ".code" / "run").write_text("./app\n")

    def Source(self):
        return FIRST_SOURCE, NINJA.format("main.c"), "0\tmain.c\n"

    def Script(self, session):
        owned = [
            f"{root}{name}"
            for root, names in (
                (
                    PROJECT,
                    ("", "/main.c", "/build.ninja", "/.code", "/.code/run"),
                ),
                (
                    SECOND,
                    ("", "/second.c", "/build.ninja", "/.code", "/.code/run"),
                ),
            )
            for name in names
        ]
        lines = [
            "sleep 3",
            f'echo "int x;" > {LOOSE}',
            *(f"chown 1000 {path}" for path in [*owned, LOOSE]),
            *Echoed(SCRIPT_PATH, SCRIPT),
            "compositor --log --dev --start "
            f'"code {SECOND}/second.c {PROJECT} {SECOND} {LOOSE} '
            f'{PROJECT}/main.c" '
            f'--start-role tester "uitest --script {SCRIPT_PATH}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        checks = {
            "both roots": r'ListItem "proj" \{[^}]*\}[\s\S]*ListItem "proj2"',
            "the loose file node": r'ListItem "Other files"',
            "the root count": r'Label "2 folders"',
            "the active root chip": r'Label "proj2: ninja \. build\.ninja"',
            "the other chip": r'Label "proj: ninja \. build\.ninja"',
            "the root named in the output": (
                r'TextArea "Build output" =".*Root: proj2'
            ),
            "the finished run": r'Label "Done"',
            "the script end": rf"^uitest: \[{len(SCRIPT)}\] exit 0",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        _, found, after = text.partition('Label "proj2"\n')
        tail = after if found else text[text.rfind('Label "proj: ninja') :]
        if 'Tab "main.c"' in tail:
            return f"the closed folder's tab is still open{result.limit_note}"
        return None
