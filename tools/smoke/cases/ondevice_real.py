import os
import re
import shutil
import tempfile
from pathlib import Path

from smoke import ondevice_real
from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.cases.clangxx import CONFIG, CXX_CONFIG
from smoke.cases.ondevice_build import COMPILE_PAGES, ERRORS, LINK_PAGES
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "ondevice-real-disk-v1"
DONE = "ondevice-real-done"
PROGRAMS = ("wc", "calc", "cppbench")
# First build: 6 compiles and 3 links. An edit of command_line.h reruns
# wc.o, command_line.o, calc.o, cppbench.o and the 3 links.
REBUILT = {"first": 9, "again": 0, "header": 7}


def Script(opt, jobs):
    lines = [
        "sleep 2",
        "cd /opt/work",
        "echo phase first",
        "uptime",
        f"ninja -j{jobs}",
        "uptime",
        "echo phase run",
        "echo a b c > t.txt",
        "./calc_dev 1+2*3",
        "/bin/calc 1+2*3",
        "./calc_dev (2+3)*4/8",
        "/bin/calc (2+3)*4/8",
        "./wc_dev t.txt",
        "/bin/wc t.txt",
        "./wc_dev -lw calculator.cpp",
        "/bin/wc -lw calculator.cpp",
        "./cppbench_dev -n 1 sieve sort json",
        "/bin/cppbench -n 1 sieve sort json",
        "echo phase again",
        f"ninja -j{jobs}",
        "echo phase header",
        "sleep 2",
        "echo // edited >> command_line.h",
        "uptime",
        f"ninja -j{jobs}",
        "uptime",
        "./wc_dev t.txt",
        "ls -l /opt/work",
        f"echo {DONE}",
    ]
    return "\n".join(lines) + "\n"


class OndeviceReal(Case):
    timeout = 1200
    serial_input = True
    passed = (
        "ninja built wc and calc from src/user on the device, they printed "
        "what the host-built programs print, and a header edit rebuilt "
        "only its dependents"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "ondevice-real.img"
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
        ondevice_real.Populate(
            work, PROGRAMS, self.opt, self.compile_pages, self.link_pages
        )
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=384,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        if self.staging is not None:
            shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        return Lines(Script(self.opt, self.jobs).encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        parts = re.split(r"^phase (\w+)\r?$", text, flags=re.MULTILINE)
        sections = dict(zip(parts[1::2], parts[2::2]))
        for phase in ("first", "run", "again", "header"):
            if phase not in sections:
                return f"the session has no phase {phase}{result.limit_note}"
        for phase, expected in REBUILT.items():
            steps = re.findall(
                r"^\[(\d+)/(\d+)\] ", sections[phase], re.MULTILINE
            )
            if expected == 0:
                if "ninja: no work to do." not in sections[phase]:
                    return f"phase {phase}: ninja found work to do"
            elif len(steps) != expected or steps[-1] != (
                str(expected),
                str(expected),
            ):
                return (
                    f"phase {phase}: ninja ran {len(steps)} steps, "
                    f"expected {expected}{result.limit_note}"
                )
        lines = [line.strip() for line in sections["run"].splitlines() if line]
        for command, answer in (
            ("./calc_dev 1+2*3", "7"),
            ("./calc_dev (2+3)*4/8", "2.5"),
            ("./wc_dev t.txt", "1 3 6 t.txt"),
        ):
            if not self.Prints(lines, command, answer):
                return (
                    f"'{command}' did not print '{answer}'{result.limit_note}"
                )
        for built, host in (
            ("./calc_dev 1+2*3", "/bin/calc 1+2*3"),
            ("./calc_dev (2+3)*4/8", "/bin/calc (2+3)*4/8"),
            ("./wc_dev t.txt", "/bin/wc t.txt"),
            ("./wc_dev -lw calculator.cpp", "/bin/wc -lw calculator.cpp"),
        ):
            if self.Output(lines, built) != self.Output(lines, host):
                return f"'{built}' and '{host}' print different output"
        built = re.findall(r"check (\d+)", self.Block(lines, "./cppbench_dev"))
        host = re.findall(r"check (\d+)", self.Block(lines, "/bin/cppbench"))
        if len(built) != 3 or built != host:
            return f"cppbench checks differ: {built} and {host}"
        return None

    @staticmethod
    def Block(lines, command):
        for index, line in enumerate(lines):
            if line.endswith(command + " -n 1 sieve sort json"):
                return "\n".join(lines[index + 1 : index + 4])
        return ""

    @staticmethod
    def Output(lines, command):
        for index, line in enumerate(lines):
            if line.endswith(command) and index + 1 < len(lines):
                return lines[index + 1]
        return None

    def Prints(self, lines, command, answer):
        return self.Output(lines, command) == answer
