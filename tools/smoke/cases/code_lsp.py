import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.cases.code_editor import Echoed
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "code-lsp-disk-v1"
PROJECT = "/opt/work/proj"
SCRIPT = "/tmp/code-lsp"
BROKEN = "int putchar(int);\nint main(void)\n{ putchar(66); return 0 }\n"
SERVED = "Checked main.c (clangd)"
STEPS = (
    "wait TextArea Code --window code --timeout 600000",
    f"wait Label '{SERVED}' --window code --timeout 1500000",
    "advance 500",
    "dump",
)
ERRORS = ("PATH lacks", "toolrun:", "LLVM ERROR", "Alert ")


class CodeLsp(Case):
    timeout = 1800
    serial_input = True
    passed = (
        "code started clangd for an opened C file and listed its error "
        "from publishDiagnostics"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-lsp.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        clangd = build_dir / "clangd"
        if not clangd.exists():
            raise SystemExit(
                f"{clangd} is missing: run ./build.sh --arch <arch> clangd "
                "and sdk first"
            )
        self.staging = Path(tempfile.mkdtemp(prefix="code-lsp-staging-"))
        project = self.staging / "work" / "proj"
        project.mkdir(parents=True)
        (project / "main.c").write_text(BROKEN)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=[clangd],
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
        lines = [
            "sleep 3",
            f"chown 1000 {PROJECT} {PROJECT}/main.c",
            *Echoed(SCRIPT, STEPS),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.c" '
            f'--start-role tester "uitest --script {SCRIPT}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (PANIC_MARKER.encode(), b"usage: compositor")

    def Finished(self, clean_output):
        marker = rf"^uitest: \[{len(STEPS)}\] exit".encode()
        return re.search(marker, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        checks = {
            "the clangd problem": r'ListItem "main\.c:\d+:\d+  error: ',
            "the status": rf'Label "{re.escape(SERVED)}"',
            "the marked code view": r'TextArea "Code".*\{[^}]*Invalid',
            "the script end": rf"^uitest: \[{len(STEPS)}\] exit 0",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
