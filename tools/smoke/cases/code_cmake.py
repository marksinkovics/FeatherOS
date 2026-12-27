import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case, SkipCase
from smoke.cases.code_editor import Echoed
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "code-cmake-disk-v1"
PROJECT = "/opt/work/proj"
SCRIPT_PATH = "/tmp/code-cmake"
SOURCE = TOOLS / "usb_projects" / "hello-cpp"
FILES = ("CMakeLists.txt", "main.cpp")
SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Run --window code",
    "wait Label Done --window code --timeout 1500000",
    "advance 500",
    "click Tab Build --window code",
    "advance 300",
    "dump",
    "click Button Run --window code",
    "advance 20000",
    "wait Label Done --window code --timeout 300000",
    "dump",
)
OUTPUT = r'TextArea "Build output" =".*'
ERRORS = ("PATH lacks", "toolrun:", "ld.lld: error", "LLVM ERROR", "Alert ")


class CodeCmake(Case):
    timeout = 3600
    serial_input = True
    passed = (
        "code configured hello-cpp with cmake -G Ninja, built it with ninja "
        "and ran its first executable target on the device"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-cmake.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name
            for name in (
                "cmake",
                "ninja",
                "clang",
                "ld.lld",
                "llvm-ar",
                "llvm-mc",
            )
        ]
        for tool in tools:
            if not tool.exists():
                raise SkipCase(
                    f"{tool} is missing: run ./build.sh --arch <arch> cmake, "
                    "ninja, clang, lld and llvm-tools first"
                )
        share = build_dir / "cmake-share"
        if not share.is_dir():
            raise SkipCase(f"{share} is missing: run ./build.sh cmake")
        self.staging = Path(tempfile.mkdtemp(prefix="code-cmake-staging-"))
        project = self.staging / "work" / "proj"
        project.mkdir(parents=True)
        for name in FILES:
            shutil.copy(SOURCE / name, project / name)
        self.Extra(project)
        shutil.copytree(share, self.staging / "share")
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=768,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
            dev_ux=self.args.arch,
        )

    def Extra(self, project):
        pass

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
                for name in ("", "/main.cpp", "/CMakeLists.txt")
            ),
            *Echoed(SCRIPT_PATH, SCRIPT),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.cpp" '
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
            "the cmake chip": r'Label "cmake \. CMakeLists\.txt"',
            "the configure line": OUTPUT + r"cmake -G Ninja -S ",
            "the second run without configure": OUTPUT + r"\$ ninja -C ",
            "the program output": OUTPUT + r"hello from FeatherOS C\+\+",
            "the second output line": OUTPUT + r"sum of squares 1\.\.10 = 385",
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
        return None
