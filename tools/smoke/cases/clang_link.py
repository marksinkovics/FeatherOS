import os
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "clang-link-disk-v1"
# Lowest passing withpages limits, found by bisection in steps of 250 pages,
# and the limits used (lowest passing plus about 5 %, rounded up to 50). The
# clang binary alone is about 22,800 pages (x86-64) and ld.lld about 12,600, so
# the limits sit just above the image. Rule: when clang, lld, the C library or
# the headers change, sweep again with CLANG_COMPILE_PAGES / CLANG_LINK_PAGES
# (comma separated lists run in one boot) and redo the numbers. Lowest passing
# on x86-64: compile 23,750, link 15,500; on AArch64: compile 22,000, link
# 14,500 (one 250 step below each fails).
COMPILE_PAGES = {"x86_64": 25000, "aarch64": 23100}
LINK_PAGES = {"x86_64": 16300, "aarch64": 15250}
DONE = "clang-link-done"
SOURCE = """#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

static uint32_t Sum(const uint32_t *values, size_t count)
{
    uint32_t total = 0;
    for (size_t index = 0; index < count; index++)
        total += values[index];
    return total;
}

int main(void)
{
    const uint32_t values[] = {10, 20, 12};
    printf("clang-link-sum %u\\n", (unsigned)Sum(values, 3));
    return 0;
}
"""
EXPECTED = "clang-link-sum 42"
CONFIG = {
    "x86_64": "--target=x86_64-unknown-none-elf -mno-red-zone\n",
    "aarch64": (
        "--target=aarch64-unknown-none-elf -mcpu=generic -march=armv8-a "
        "-mno-outline-atomics -mcmodel=small\n"
    ),
}
# The configuration file (clang.cfg beside the binary) carries the target and
# the include path, so the line typed on the device stays short.
COMPILE_RESPONSE_FILE = (
    "-c -O0 -ffreestanding -fpie -fno-stack-protector -isystem /opt/include\n"
    "/opt/work/hello.c -o /opt/work/hello.o\n"
)
LINK_RESPONSE_FILE = (
    "--mmap-output-file -pie --no-dynamic-linker -z text\n"
    "-T /opt/lib/linker.ld -e _start\n"
    "--build-id=none -z max-page-size=0x1000 --no-dependent-libraries\n"
    "-o /opt/work/hello /opt/lib/crt0.o /opt/work/hello.o\n"
    "/opt/lib/libfeatheros_c.a\n"
)


def Pages(name, default):
    """The limits to run under: the environment variable (comma separated, to
    sweep several limits in one boot) or the default."""
    text = os.environ.get(name)
    return [int(item) for item in text.split(",")] if text else [default]


ERRORS = ("clang: error", "error:", "ld.lld: error", "LLVM ERROR")


class ClangLink(Case):
    expected = EXPECTED
    compile_pages = COMPILE_PAGES
    link_pages = LINK_PAGES
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "clang compiled a C file that includes <stdio.h> and <stdint.h>, "
        "ld.lld linked it with the C library and the program ran"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "clang-link.img"
        self.staging = None

    def Source(self):
        return SOURCE

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [build_dir / "clang", build_dir / "ld.lld"]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(
                    f"{tool} is missing: run ./build.sh --arch <arch> clang "
                    "and lld first"
                )
        sdk = build_dir / "sdk"
        headers = TOOLS.parent / "deps/llvm/clang/lib/Headers"
        self.staging = Path(tempfile.mkdtemp(prefix="clang-link-staging-"))
        work = self.staging / "work"
        work.mkdir()
        (work / "hello.c").write_text(self.Source())
        (work / "c.rsp").write_text(COMPILE_RESPONSE_FILE)
        bin_dir = self.staging / "bin"
        bin_dir.mkdir()
        (bin_dir / "clang.cfg").write_text(CONFIG[self.args.arch])
        lib = self.staging / "lib"
        lib.mkdir()
        (lib / "link.rsp").write_text(LINK_RESPONSE_FILE)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=384,
            sdk_dir=sdk,
            clang_headers=headers,
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = ["sleep 2", "uptime"]
        for pages in Pages(
            "CLANG_COMPILE_PAGES", self.compile_pages[self.args.arch]
        ):
            lines += [
                f"echo compile-limit {pages}",
                f"withpages {pages} /opt/bin/clang @/opt/work/c.rsp",
                "uptime",
            ]
        for pages in Pages(
            "CLANG_LINK_PAGES", self.link_pages[self.args.arch]
        ):
            lines += [
                f"echo link-limit {pages}",
                f"withpages {pages} /opt/bin/ld.lld @/opt/lib/link.rsp",
                "uptime",
            ]
        lines += ["/opt/work/hello", f"echo {DONE}"]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        if self.expected not in result.output:
            return (
                f"the program printed no '{self.expected}'{result.limit_note}"
            )
        return None


FUNCTIONS = 2000
BIG_EXPECTED = "clang-big-sum "


def BigSource():
    lines = ["#include <stdio.h>", ""]
    for index in range(FUNCTIONS):
        lines.append(
            f"static unsigned F{index}(unsigned x)\n{{\n"
            f"    unsigned y = x * {index * 2 + 3}u + {index}u;\n"
            f"    if (y & 1u)\n        y ^= {index * 7 + 1}u;\n"
            f"    return y + (x >> 3);\n}}\n"
        )
    lines.append("typedef unsigned (*Function)(unsigned);")
    lines.append("static const Function kTable[] = {")
    lines += [f"    F{index}," for index in range(FUNCTIONS)]
    lines.append("};\n")
    lines.append(
        "int main(void)\n{\n    unsigned total = 0;\n"
        f"    for (unsigned i = 0; i < {FUNCTIONS}u; i++)\n"
        "        total += kTable[i](i + 1u);\n"
        f'    printf("{BIG_EXPECTED}%u\\n", total);\n    return 0;\n}}\n'
    )
    return "\n".join(lines)


def BigExpected():
    total = 0
    for index in range(FUNCTIONS):
        x = index + 1
        y = (x * (index * 2 + 3) + index) & 0xFFFFFFFF
        if y & 1:
            y ^= index * 7 + 1
        total = (total + y + (x >> 3)) & 0xFFFFFFFF
    return f"{BIG_EXPECTED}{total}"


class ClangBig(ClangLink):
    expected = BigExpected()
    compile_pages = {"x86_64": 262144, "aarch64": 262144}
    link_pages = {"x86_64": 262144, "aarch64": 262144}
    passed = (
        f"clang compiled a {FUNCTIONS}-function C file, ld.lld linked it and "
        "the program ran"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "clang-big.img"

    def Source(self):
        return BigSource()
