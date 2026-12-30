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
VERSION = "code-build-disk-v1"
PROJECT = "/opt/work/proj"
SCRIPT_PATH = "/tmp/code-build"
BROKEN = "int putchar(int);\nint main(void)\n{ putchar(66); return 0 }\n"
BUILD_NINJA = "rule cc\n  command = cc $in -o $out\nbuild app: cc main.c\n"
FIXED = "int putchar(int);int main(void){putchar(90);putchar(81);return 0;}"
SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Build --window code",
    "wait Label Failed --window code --timeout 200000",
    "click Tab Build --window code",
    "advance 300",
    "dump",
    "advance 500",
    "click Tab Problems --window code",
    "advance 300",
    "dump",
    f"do TextArea Code SetText '{FIXED}'",
    "advance 300",
    "dump",
    "click Button Run --window code",
    "wait Label Done --window code --timeout 150000",
    "advance 500",
    "click Tab Build --window code",
    "advance 300",
    "dump",
    "advance 500",
    "dump",
)
ERRORS = ("PATH lacks", "toolrun:", "ld.lld: error", "LLVM ERROR", "Alert ")


class CodeBuild(Case):
    Version = VERSION
    timeout = 1500
    serial_input = True
    passed = (
        "code built a C project with ninja and cc on the device, listed the "
        "error in Problems and marked it, built the fixed file and ran it"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-build.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name
            for name in ("clang", "ld.lld", "llvm-ar", "ninja")
        ]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(
                    f"{tool} is missing: run ./build.sh --arch <arch> clang, "
                    "lld, llvm-tools and ninja first"
                )
        self.staging = Path(tempfile.mkdtemp(prefix="code-build-staging-"))
        project = self.staging / "work" / "proj"
        (project / ".code").mkdir(parents=True)
        self.ExtraProjects(self.staging)
        source, ninja, breakpoints = self.Source()
        (project / "main.c").write_text(source)
        (project / "build.ninja").write_text(ninja)
        (project / ".code" / "run").write_text("./app\n")
        if breakpoints:
            (project / ".code" / "breakpoints").write_text(breakpoints)
        toolchain_disk.BuildDisk(
            self.image,
            self.Version,
            programs=tools,
            staging=self.staging,
            size_mib=384,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
            dev_ux=self.args.arch,
        )

    def ExtraProjects(self, staging):
        pass

    def Source(self):
        return BROKEN, BUILD_NINJA, ""

    def Stop(self):
        self.image.unlink(missing_ok=True)
        if self.staging is not None:
            shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = [
            "sleep 3",
            *(
                f"chown 1000 {PROJECT}{name}"
                for name in (
                    "",
                    "/main.c",
                    "/build.ninja",
                    "/.code",
                    "/.code/run",
                )
            ),
            *Echoed(SCRIPT_PATH, SCRIPT),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.c" '
            f'--start-role tester "uitest --script {SCRIPT_PATH}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (PANIC_MARKER.encode(), b"usage: compositor")

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        checks = {
            "the ninja chip": r'Label "ninja \. build\.ninja"',
            "the error count": r'Label "1 error"',
            "the problems row": r'ListItem "main\.c:3:\d+  error: ',
            "the marked code view": r'TextArea "Code".*\{[^}]*Invalid',
            "the finished run": r'Label "Done"',
            "the build times in the output": (
                r'TextArea "Build output" =".*Build times for proj \(Debug\): '
            ),
            "the build line in the kernel log": (
                r"KERN/I: build: proj Debug total=\d+\.\d{3} steps=\d+ "
                r"slowest=\S+:\d+\.\d battery=[01?]"
            ),
            "the run timer": r'Label "ran \d+\.\d s"',
            "the build time beside it": r'Label "built in \d+ s"',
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
