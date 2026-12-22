import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "clang-link-disk-v1"
PAGES = 262144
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
ERRORS = ("clang: error", "error:", "ld.lld: error", "LLVM ERROR")


class ClangLink(Case):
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
        (work / "hello.c").write_text(SOURCE)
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
        lines = [
            "sleep 2",
            f"withpages {PAGES} /opt/bin/clang @/opt/work/c.rsp",
            f"withpages {PAGES} /opt/bin/ld.lld @/opt/lib/link.rsp",
            "/opt/work/hello",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        if EXPECTED not in result.output:
            return f"the program printed no '{EXPECTED}'{result.limit_note}"
        return None
