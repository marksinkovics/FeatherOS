import os
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.cases.clang_link import Pages
from smoke.cases.clangxx import CONFIG, CXX_CONFIG, LINK_RESPONSE_FILE
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
SOURCE_ROOT = TOOLS.parent / "src/user"
CLANGXX = "/opt/bin/clang++"
LLD = "/opt/bin/ld.lld"
DONE = "clangxx-opt-done"
ERRORS = ("clang: error", "error:", "ld.lld: error", "LLVM ERROR")
# Lowest passing limits measured in 500-page steps (docs/limits.md); the
# matrix runs a little above them. The environment variables are comma lists
# for sweeping, see docs/plans/l3-clangxx.md.
OPT_PAGES = {"x86_64": 29400, "aarch64": 27900}
OPT_LINK_PAGES = {"x86_64": 16800, "aarch64": 15750}
REAL_PAGES = {"x86_64": 25800, "aarch64": 24200}
REAL_LINK_PAGES = {"x86_64": 16800, "aarch64": 15750}
LEVELS = ("O1", "O2", "O3", "Os", "g")
FLAGS = {"O1": "-O1", "O2": "-O2", "O3": "-O3", "Os": "-Os", "g": "-g"}
OPT_SOURCE = """#include <stdio.h>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace
{
int Mix(int value)
{
    return (value * value + 3) % 11;
}
} // namespace

int main(int, char **argv)
{
    std::vector<int> values;
    for (int index = 1; index <= 40; index++)
        values.push_back(Mix(index));
    std::sort(values.begin(), values.end());
    unsigned sum = 0;
    for (int value : values)
        sum = sum * 31 + (unsigned)value;
    std::map<std::string, int> counts;
    const std::string word = "optimisation";
    for (char letter : word)
        counts[std::string(1, letter)]++;
    int top = 0;
    for (const auto &entry : counts)
        top = std::max(top, entry.second);
    printf("clangxx-opt %s %u %u %d\\n", argv[1], sum,
           (unsigned)counts.size(), top);
    return 0;
}
"""


def OptExpected(level):
    values = sorted((index * index + 3) % 11 for index in range(1, 41))
    total = 0
    for value in values:
        total = (total * 31 + value) & 0xFFFFFFFF
    return f"clangxx-opt {level} {total} 8 3"


def CompileResponse(flags, sources, output=None):
    text = (
        f"-std=c++20 -c {flags} -fno-builtin -fpie -fno-stack-protector\n"
        "-fno-exceptions -fno-rtti -isystem /opt/include\n"
    )
    return text + sources + (f" -o {output}\n" if output else "\n")


def LinkResponse(output, objects):
    head, tail = LINK_RESPONSE_FILE.split(
        "-o /opt/work/hello /opt/lib/crt0.o /opt/work/hello.o\n"
    )
    return head + f"-o {output} /opt/lib/crt0.o {objects}\n" + tail


class ClangxxBase(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    image_name = "clangxx-opt.img"
    version = "clangxx-opt-disk-v1"
    pages_variable = "CLANGXX_OPT_PAGES"
    link_pages_variable = "CLANGXX_OPT_LINK_PAGES"
    default_pages = OPT_PAGES
    default_link_pages = OPT_LINK_PAGES

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / self.image_name
        self.staging = None
        arch = args.arch
        self.compile_pages = Pages(
            self.pages_variable, self.default_pages[arch]
        )
        self.link_pages = Pages(
            self.link_pages_variable, self.default_link_pages[arch]
        )
        self.sweeping = (
            self.pages_variable in os.environ
            or self.link_pages_variable in os.environ
        )

    def Populate(self, work, lib):
        raise NotImplementedError

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [build_dir / "clang", build_dir / "ld.lld"]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(
                    f"{tool} is missing: run ./build.sh --arch <arch> clang "
                    "and lld first"
                )
        self.staging = Path(tempfile.mkdtemp(prefix="clangxx-opt-staging-"))
        work = self.staging / "work"
        work.mkdir()
        bin_dir = self.staging / "bin"
        bin_dir.mkdir()
        for name in ("clang.cfg", "clang++.cfg"):
            (bin_dir / name).write_text(CONFIG[self.args.arch] + CXX_CONFIG)
        lib = self.staging / "lib"
        lib.mkdir()
        self.Populate(work, lib)
        toolchain_disk.BuildDisk(
            self.image,
            self.version,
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

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Expected(self):
        raise NotImplementedError

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        if self.sweeping:
            return None
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        for line in self.Expected():
            if line not in result.output:
                return f"the session shows no '{line}'{result.limit_note}"
        return None


class ClangxxOpt(ClangxxBase):
    # Five compiles take 25-55 s each on AArch64 under QEMU.
    timeout = 600
    passed = (
        "clang++ compiled a C++ file at -O1, -O2, -O3, -Os and -g, ld.lld "
        "linked each and the programs ran"
    )

    def __init__(self, args):
        super().__init__(args)
        text = os.environ.get("CLANGXX_OPT_LEVELS")
        self.levels = text.split(",") if text else list(LEVELS)

    def Populate(self, work, lib):
        (work / "opt.cpp").write_text(OPT_SOURCE)
        for level in self.levels:
            (work / f"c_{level}.rsp").write_text(
                CompileResponse(
                    FLAGS[level],
                    "/opt/work/opt.cpp",
                    f"/opt/work/opt_{level}.o",
                )
            )
            (lib / f"link_{level}.rsp").write_text(
                LinkResponse(
                    f"/opt/work/opt_{level}", f"/opt/work/opt_{level}.o"
                )
            )

    def Script(self, session):
        lines = ["sleep 2", "uptime"]
        for level in self.levels:
            for pages in self.compile_pages:
                lines += [
                    f"echo compile {level} limit {pages}",
                    f"withpages {pages} {CLANGXX} @/opt/work/c_{level}.rsp",
                ]
            for pages in self.link_pages:
                lines += [
                    f"echo link {level} limit {pages}",
                    f"withpages {pages} {LLD} @/opt/lib/link_{level}.rsp",
                ]
            lines.append(f"/opt/work/opt_{level} {level}")
        lines += ["ls -l /opt/work", f"echo {DONE}"]
        return Lines(("\n".join(lines) + "\n").encode())

    def Expected(self):
        return [OptExpected(level) for level in self.levels]


REAL_SOURCES = ("calculator.cpp", "calc.cpp", "command_line.cpp")
REAL_HEADERS = ("calculator.h", "command_line.h")
REAL_CASES = (("7", "1+2*3"), ("20", "(2+3)*4"))


class ClangxxReal(ClangxxBase):
    image_name = "clangxx-real.img"
    version = "clangxx-real-disk-v1"
    pages_variable = "CLANGXX_REAL_PAGES"
    link_pages_variable = "CLANGXX_REAL_LINK_PAGES"
    default_pages = REAL_PAGES
    default_link_pages = REAL_LINK_PAGES
    passed = (
        "clang++ -O2 compiled calc (three source files of src/user), ld.lld "
        "linked it and it evaluated expressions"
    )

    def Populate(self, work, lib):
        for name in (*REAL_SOURCES, *REAL_HEADERS):
            shutil.copyfile(SOURCE_ROOT / name, work / name)
        for source in REAL_SOURCES:
            stem = source.removesuffix(".cpp")
            (work / f"c_{stem}.rsp").write_text(
                CompileResponse(
                    "-O2 -I /opt/work",
                    f"/opt/work/{source}",
                    f"/opt/work/{stem}.o",
                )
            )
        objects = " ".join(
            f"/opt/work/{source.removesuffix('.cpp')}.o"
            for source in REAL_SOURCES
        )
        (lib / "link_calc.rsp").write_text(
            LinkResponse("/opt/work/calc", objects)
        )

    def Script(self, session):
        lines = ["sleep 2", "uptime"]
        for source in REAL_SOURCES:
            stem = source.removesuffix(".cpp")
            for pages in self.compile_pages:
                lines += [
                    f"echo compile {stem} limit {pages}",
                    f"withpages {pages} {CLANGXX} @/opt/work/c_{stem}.rsp",
                ]
        for pages in self.link_pages:
            lines += [
                f"echo link limit {pages}",
                f"withpages {pages} {LLD} @/opt/lib/link_calc.rsp",
            ]
        for _, expression in REAL_CASES:
            lines.append(f"/opt/work/calc {expression}")
        lines += ["ls -l /opt/work", f"echo {DONE}"]
        return Lines(("\n".join(lines) + "\n").encode())

    def Expected(self):
        return [f"\n{answer}\r" for answer, _ in REAL_CASES]
