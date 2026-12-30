import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.cases.code_editor import Echoed
from smoke.script import INTERRUPT_RUNNING, Lines, WaitFor

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "code-check-disk-v1"
PROJECT = "/opt/work/proj"
FIRST_SCRIPT = "/tmp/code-check-1"
SECOND_SCRIPT = "/tmp/code-check-2"
BROKEN = "int putchar(int);\nint main(void)\n{ putchar(66); return 0 }\n"
NOTES = "nothing to see here\n"
HIT = "main.c:3  { putchar(66); return 0 }"
FIRST = (
    "wait TextArea Code --window code --timeout 600000",
    "focus TextArea Code",
    "key Ctrl+End",
    "key Q",
    "key Ctrl+S",
    "wait Label 'Checked main.c' --window code --timeout 400000",
    "advance 500",
    "dump",
    "click Button Search --window code",
    "focus TextField 'Search in folder'",
    "do TextField 'Search in folder' SetText putchar",
    "key Enter",
    f"wait ListItem '{HIT}' --window code --timeout 100000",
    "advance 1000",
    "dump",
    f"click ListItem '{HIT}' --window code",
    "advance 300",
    "dump",
    "click Button Bookmarks --window code",
    "key Ctrl+F2",
    "advance 300",
    "dump",
    "click Button Git --window code",
    "advance 3000",
    "dump",
    "wait ListItem 'M  main.c' --window code --timeout 200000",
    "advance 300",
    "dump",
)
SECOND = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Bookmarks --window code",
    "advance 500",
    "dump",
)
ERRORS = ("PATH lacks", "toolrun:", "LLVM ERROR", "Alert ")


class CodeCheck(Case):
    timeout = 1800
    serial_input = True
    passed = (
        "code checked a saved C file in the background and listed the error, "
        "searched the project, kept a bookmark across a restart and listed "
        "the git change"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-check.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name for name in ("clang", "ld.lld", "llvm-ar", "git")
        ]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(
                    f"{tool} is missing: run ./build.sh --arch <arch> clang, "
                    "lld, llvm-tools and git first"
                )
        self.staging = Path(tempfile.mkdtemp(prefix="code-check-staging-"))
        project = self.staging / "work" / "proj"
        project.mkdir(parents=True)
        (project / "main.c").write_text(BROKEN)
        (project / "notes.txt").write_text(NOTES)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=384,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
            dev_ux=self.args.arch,
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        if self.staging is not None:
            shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        first = [
            "sleep 3",
            f"cd {PROJECT}",
            "git init -q --template= .",
            "git config user.name Feather",
            "git config user.email feather@example.org",
            "git add main.c notes.txt",
            "git commit -q -m first",
            "cd /",
            *(
                f"chown 1000 {PROJECT}{name}"
                for name in ("", "/main.c", "/notes.txt", "/.git")
            ),
            *Echoed(FIRST_SCRIPT, FIRST),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.c" '
            f'--start-role tester "uitest --script {FIRST_SCRIPT}"',
        ]
        second = [
            *Echoed(SECOND_SCRIPT, SECOND),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.c" '
            f'--start-role tester "uitest --script {SECOND_SCRIPT}"',
        ]
        return [
            *Lines(("\n".join(first) + "\n").encode()),
            WaitFor(f"uitest: [{len(FIRST)}] exit 0", fresh=True),
            INTERRUPT_RUNNING,
            *Lines(("\n".join(second) + "\n").encode()),
        ]

    def Markers(self):
        return (PANIC_MARKER.encode(), b"usage: compositor")

    def Finished(self, clean_output):
        marker = rf"^uitest: \[{len(FIRST)}\] exit".encode()
        first = re.search(marker, clean_output, re.MULTILINE)
        if first is None:
            return False
        last = rf"^uitest: \[{len(SECOND)}\] exit".encode()
        return (
            re.search(last, clean_output[first.end() :], re.MULTILINE)
            is not None
        )

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        checks = {
            "the check problem": r'ListItem "main\.c:\d+:\d+  error: ',
            "the marked code view": r'TextArea "Code".*\{[^}]*Invalid',
            "the search hit": r'ListItem "main\.c:1  int putchar\(int\);"',
            "the jump": r'Label "Ln 3, Col \d+"',
            "the bookmark row": r'ListItem "main\.c:3  \{ putchar\(66\)',
            "the git row": r'ListItem "M  main\.c"',
            "the first script end": rf"^uitest: \[{len(FIRST)}\] exit 0",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        first = re.search(checks["the first script end"], text, re.MULTILINE)
        second = rf"^uitest: \[{len(SECOND)}\] exit 0"
        if (
            first is not None
            and re.search(second, text[first.end() :], re.MULTILINE) is None
        ):
            missing.append("the second script end")
        bookmark = list(re.finditer(checks["the bookmark row"], text))
        if len(bookmark) < 2:
            missing.append("the bookmark row after the restart")
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
