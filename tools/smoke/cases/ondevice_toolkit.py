import os
import re
import shutil
import tempfile
from pathlib import Path

from smoke import ondevice_toolkit
from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.app import GUI_SCRIPT, GUI_SCRIPT_PATH
from smoke.cases.base import Case
from smoke.cases.clangxx import CONFIG, CXX_CONFIG
from smoke.cases.ondevice_build import ERRORS
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "ondevice-toolkit-disk-v1"
BUILT = f"/opt/work/{ondevice_toolkit.NAME}_dev"
EXPECTED = (
    rf'Window "{ondevice_toolkit.NAME}"',
    r'Label "Clicked 0 times"',
    r'Label "Clicked 1 times"',
)
# Sampled peaks plus 5 percent (docs/plans/d5-ondevice-build.md): the
# toolkit's headers push the compile, and lld maps the 37 MB library.
COMPILE_PAGES = {"x86_64": 31950, "aarch64": 31350}
LINK_PAGES = {"x86_64": 29400, "aarch64": 29200}
STRIP = {"x86_64": "x86_64-elf-strip", "aarch64": "aarch64-elf-strip"}


class OndeviceToolkit(Case):
    timeout = 1800
    serial_input = True
    passed = (
        "ninja built the GUI template on the device against the SDK toolkit "
        "and the app ran under the compositor like the host-built one"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "ondevice-toolkit.img"
        self.staging = None
        arch = args.arch
        self.compile_pages = int(
            os.environ.get("ONDEVICE_BUILD_PAGES", COMPILE_PAGES[arch])
        )
        self.link_pages = int(
            os.environ.get("ONDEVICE_BUILD_LINK_PAGES", LINK_PAGES[arch])
        )
        self.jobs = int(os.environ.get("ONDEVICE_BUILD_JOBS", "1"))
        self.opt = os.environ.get("ONDEVICE_REAL_OPT", "-O1")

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
        self.staging = Path(tempfile.mkdtemp(prefix="ondevice-staging-"))
        work = self.staging / "work"
        work.mkdir()
        bin_dir = self.staging / "bin"
        bin_dir.mkdir()
        for name in ("clang.cfg", "clang++.cfg"):
            (bin_dir / name).write_text(CONFIG[self.args.arch] + CXX_CONFIG)
        ondevice_toolkit.Populate(
            work, self.args.arch, self.opt, self.compile_pages, self.link_pages
        )
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=448,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
            sdk_toolkit=True,
            strip_tool=shutil.which(STRIP[self.args.arch]),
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
            "cd /opt/work",
            "echo phase build",
            "uptime",
            f"ninja -j{self.jobs}",
            "uptime",
            "ls -l /opt/work",
            "echo phase gui",
            *(
                f'echo "{line}" {">>" if number else ">"} {GUI_SCRIPT_PATH}'
                for number, line in enumerate(GUI_SCRIPT)
            ),
            f"compositor --log --dev --start {BUILT} "
            f'--start-role tester "uitest --script {GUI_SCRIPT_PATH}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (
            PANIC_MARKER.encode(),
            b"ninja: build stopped",
            b"usage: compositor",
        )

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(GUI_SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        parts = re.split(r"^phase (\w+)\r?$", text, flags=re.MULTILINE)
        sections = dict(zip(parts[1::2], parts[2::2]))
        for phase in ("build", "gui"):
            if phase not in sections:
                return f"the session has no phase {phase}{result.limit_note}"
        steps = re.findall(r"^\[(\d+)/(\d+)\] ", sections["build"], re.M)
        if steps != [("1", "2"), ("2", "2")]:
            return f"ninja ran {steps}, expected 2 steps{result.limit_note}"
        missing = [
            pattern
            for pattern in EXPECTED
            if re.search(pattern, sections["gui"], re.MULTILINE) is None
        ]
        last = rf"^uitest: \[{len(GUI_SCRIPT)}\] exit 0"
        if re.search(last, sections["gui"], re.MULTILINE) is None:
            missing.append("the uitest script's end")
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
