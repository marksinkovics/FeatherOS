import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.script import Lines

VERSION = "git-disk-v1"
DONE = "git-done"
SCRIPT = (
    "sleep 2\n"
    "uptime\n"
    "git --version\n"
    "cd /opt/work\n"
    "git init -q --template= repo\n"
    "cd repo\n"
    "git config user.name Feather\n"
    "git config user.email feather@example.org\n"
    "echo alpha > a.txt\n"
    "echo beta > b.txt\n"
    "uptime\n"
    "git add a.txt b.txt\n"
    "uptime\n"
    "git commit -q -m first\n"
    "uptime\n"
    "echo gamma >> a.txt\n"
    "git diff\n"
    "git add a.txt\n"
    "git commit -q -m second\n"
    "git log --oneline\n"
    "git status --short\n"
    "echo delta > c.txt\n"
    "git status --short\n"
    "git branch topic\n"
    "git checkout -q -b feature\n"
    "git branch\n"
    "git cat-file -p HEAD:a.txt\n"
    "git count-objects -v\n"
    "ls .git/objects\n"
    "uptime\n"
    "ls .git\n"
    f"echo {DONE}\n"
)


class Git(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "git ran init, add, commit, log, status, diff, branch and checkout"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "git.img"

    def Start(self):
        git = Path(self.args.build_dir) / "git"
        if not git.is_file():
            raise SkipCase(
                f"{git} is missing: run ./build.sh --arch <arch> git"
            )
        with tempfile.TemporaryDirectory() as staging:
            toolchain_disk.BuildDisk(
                self.image, VERSION, programs=[git], staging=staging
            )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        return Lines(SCRIPT.encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        checks = {
            "version 2.56.1": r"^git version 2\.56\.1\r?$",
            "diff shows the edit": r"^\+gamma\r?$",
            "log lists both commits": r"^[0-9a-f]{7,} .*second\r?$",
            "log lists the first commit": r"^[0-9a-f]{7,} first\r?$",
            "status shows the new file": r"^\?\? c\.txt\r?$",
            "branch list": r"^\* feature\r?$",
            "topic branch": r"^ +topic\r?$",
            "committed content": r"^alpha\r?$\n^gamma\r?$",
            "git directory": r"^objects/ +<dir>\r?$",
            "loose objects": r"^count: [1-9]\d*\r?$",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
