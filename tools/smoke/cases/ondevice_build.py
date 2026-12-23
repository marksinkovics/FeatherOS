import os
import re
import shutil
import tempfile
from pathlib import Path

from smoke import ondevice_project
from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.cases.clangxx import CONFIG, CXX_CONFIG
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "ondevice-build-disk-v1"
DONE = "ondevice-build-done"
ERRORS = ("clang: error", " error:", "ld.lld: error", "LLVM ERROR", "FAILED:")
# The lowest passing limits of the single-file cases (docs/limits.md) plus 5
# percent; the project's compiles and links peak below them.
COMPILE_PAGES = {"x86_64": 30900, "aarch64": 29300}
LINK_PAGES = {"x86_64": 17650, "aarch64": 16550}
PHASES = ("first", "again", "parse_h", "geom_h")
# Steps ninja reruns after an edit: the first build has 5 compiles, the
# archive and 2 links.
REBUILT = {"first": 8, "again": 0, "parse_h": 3, "geom_h": 8}


def Script(jobs):
    lines = [
        "sleep 2",
        "cd /opt/work",
        "echo phase first",
        "uptime",
        f"ninja -j{jobs}",
        "uptime",
        "./area_main",
        "./parse_main",
        "echo phase again",
        f"ninja -j{jobs}",
        "echo phase parse_h",
        "sleep 2",
        "echo // edited >> parse.h",
        "uptime",
        f"ninja -j{jobs}",
        "uptime",
        "./parse_main",
        "echo phase geom_h",
        "sleep 2",
        "echo // edited >> geom.h",
        "uptime",
        f"ninja -j{jobs}",
        "uptime",
        "ninja -t deps parse_main.o",
        "ls -l /opt/work",
        f"echo {DONE}",
    ]
    return "\n".join(lines) + "\n"


class OndeviceBuild(Case):
    timeout = 900
    serial_input = True
    passed = (
        "ninja built a multi-file C++ project with clang++, llvm-ar and "
        "ld.lld on the device, ran it and rebuilt only what an edit touched"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "ondevice-build.img"
        self.staging = None
        arch = args.arch
        self.compile_pages = int(
            os.environ.get("ONDEVICE_BUILD_PAGES", COMPILE_PAGES[arch])
        )
        self.link_pages = int(
            os.environ.get("ONDEVICE_BUILD_LINK_PAGES", LINK_PAGES[arch])
        )
        self.jobs = int(os.environ.get("ONDEVICE_BUILD_JOBS", "1"))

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
        ondevice_project.Populate(work, self.compile_pages, self.link_pages)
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
        return Lines(Script(self.jobs).encode())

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
        for phase in PHASES:
            section = sections.get(phase)
            if section is None:
                return f"the session has no phase {phase}{result.limit_note}"
            steps = re.findall(r"^\[(\d+)/(\d+)\] ", section, re.MULTILINE)
            expected = REBUILT[phase]
            if expected == 0:
                if "ninja: no work to do." not in section:
                    return f"phase {phase}: ninja found work to do"
            elif len(steps) != expected or steps[-1] != (
                str(expected),
                str(expected),
            ):
                return (
                    f"phase {phase}: ninja ran {len(steps)} steps, "
                    f"expected {expected}{result.limit_note}"
                )
        if "CXX vec.o" in sections["parse_h"] or (
            "LINK area_main" in sections["parse_h"]
        ):
            return "an edit of parse.h rebuilt what does not include it"
        for line in (
            "area-main: 4-gon, twice the area 32",
            "parse-main: 3-gon, twice the area 24",
            "parse-main: caught runtime_error: bad point list: 0,0;6;",
            "parse-main: caught logic_error: fewer than three points",
            "parse-main: 0 failed",
        ):
            if line not in text:
                return f"the session shows no '{line}'{result.limit_note}"
        if "geom.h" not in sections["geom_h"]:
            return "ninja -t deps lists no geom.h for parse_main.o"
        return None
