import os
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "clangxx-disk-v3"
DONE = "clangxx-done"
SOURCE = """#include <stdio.h>
#include <string>
#include <vector>

class Counter
{
public:
    explicit Counter(int start) : value_(start) {}
    void Add(int amount) { value_ += amount; }
    int Value() const { return value_; }

private:
    int value_;
};

int main()
{
    std::vector<int> values;
    for (int index = 1; index <= 5; index++)
        values.push_back(index * 2);
    Counter counter(0);
    auto addAll = [&counter](const std::vector<int> &items)
    {
        for (int item : items)
            counter.Add(item);
    };
    addAll(values);
    std::string text = "clangxx-sum ";
    text += std::to_string(counter.Value());
    printf("%s size %u\\n", text.c_str(), (unsigned)values.size());
    return 0;
}
"""
EXPECTED = "clangxx-sum 30 size 5"
CONFIG = {
    "x86_64": "--target=x86_64-unknown-none-elf -mno-red-zone\n",
    "aarch64": (
        "--target=aarch64-unknown-none-elf -mcpu=generic -march=armv8-a "
        "-mno-outline-atomics -mcmodel=small\n"
    ),
}
# -ffreestanding is left out: clang then mangles main.
# clang++ is a link to clang: the driver mode comes from argv[0] (no -x c++)
# and it reads clang++.cfg, not clang.cfg.
# -nostdinc++ keeps clang from adding a libc++ include directory of its own.
CXX_CONFIG = "-nostdinc++ -isystem /opt/include/c++\n"
COMPILE_RESPONSE_FILE = (
    "-std=c++20 -c -O0 -fno-builtin -fpie -fno-stack-protector\n"
    "-fno-exceptions -fno-rtti -isystem /opt/include\n"
    "/opt/work/hello.cpp -o /opt/work/hello.o\n"
)
LINK_RESPONSE_FILE = (
    "--mmap-output-file -pie --no-dynamic-linker -z text\n"
    "-T /opt/lib/linker.ld -e _start\n"
    "--build-id=none -z max-page-size=0x1000 --no-dependent-libraries\n"
    "-o /opt/work/hello /opt/lib/crt0.o /opt/work/hello.o\n"
    "/opt/lib/libfeatheros_cxx.a\n"
    "/opt/lib/libfeatheros_c.a\n"
)
ERRORS = ("clang: error", "error:", "ld.lld: error", "LLVM ERROR")


class Clangxx(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "clang compiled a C++ file against our libcxx, ld.lld linked it "
        "with libfeatheros_cxx.a and the program ran"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "clangxx.img"
        self.staging = None
        # CLANGXX_PAGES, CLANGXX_LINK_PAGES and CLANGXX_SOURCE (a file) are
        # for measuring (docs/plans/l3-clangxx.md); the matrix sets none.
        self.pages = int(os.environ.get("CLANGXX_PAGES", "262144"))
        self.link_pages = int(os.environ.get("CLANGXX_LINK_PAGES", self.pages))
        self.source = os.environ.get("CLANGXX_SOURCE")
        self.expected = EXPECTED if self.source is None else None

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
        self.staging = Path(tempfile.mkdtemp(prefix="clangxx-staging-"))
        work = self.staging / "work"
        work.mkdir()
        text = SOURCE if self.source is None else Path(self.source).read_text()
        (work / "hello.cpp").write_text(text)
        (work / "c.rsp").write_text(COMPILE_RESPONSE_FILE)
        bin_dir = self.staging / "bin"
        bin_dir.mkdir()
        for name in ("clang.cfg", "clang++.cfg"):
            (bin_dir / name).write_text(CONFIG[self.args.arch] + CXX_CONFIG)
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
        if self.staging is not None:
            shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = [
            "sleep 2",
            f"withpages {self.pages} /opt/bin/clang++ --version",
            f"withpages {self.pages} /opt/bin/clang++ @/opt/work/c.rsp",
            f"withpages {self.link_pages} /opt/bin/ld.lld @/opt/lib/link.rsp",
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
        if self.expected and self.expected not in result.output:
            return (
                f"the program printed no '{self.expected}'{result.limit_note}"
            )
        return None
