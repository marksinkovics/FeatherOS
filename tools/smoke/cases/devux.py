import os
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "devux-disk-v1"
DONE = "devux-done"
C_SOURCE = """#include <stdio.h>

int main(void)
{
    printf("devux-c %d\\n", 6 * 7);
    return 0;
}
"""
CXX_SOURCE = """#include <stdio.h>
#include <stdexcept>
#include <string>
#include <vector>

int main()
{
    std::vector<std::string> words = {"dev", "ux"};
    std::string joined;
    for (const auto &word : words)
        joined += word;
    try
    {
        throw std::runtime_error("boom");
    }
    catch (const std::exception &error)
    {
        printf("devux-cxx %s caught %s\\n", joined.c_str(), error.what());
    }
    return 0;
}
"""
HELPER_SOURCE = """int Twice(int value)
{
    return value * 2;
}
"""
MAIN_SOURCE = """#include <stdio.h>

int Twice(int value);

int main(void)
{
    printf("devux-two %d\\n", Twice(21));
    return 0;
}
"""
EXPECTED = (
    "devux-c 42",
    "devux-cxx devux caught boom",
    "devux-two 42",
    "devux-opt-ok",
    "swiftc: no input files",
    "swiftc: /opt/bin/swift-frontend:",
)
ERRORS = ("clang: error", "error:", "ld.lld: error", "LLVM ERROR", "toolrun:")


class DevUx(Case):
    timeout = 1200
    serial_input = True
    passed = (
        "cc, c++, ar and ld.lld ran by name with no page-limit prefix and "
        "no flags: cc and c++ compiled and linked, C++ exceptions worked"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "devux.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [build_dir / name for name in ("clang", "ld.lld", "llvm-ar")]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(
                    f"{tool} is missing: run ./build.sh --arch <arch> clang "
                    "and lld and llvm-tools first"
                )
        if (build_dir / "ninja").exists():
            tools.append(build_dir / "ninja")
        self.staging = Path(tempfile.mkdtemp(prefix="devux-staging-"))
        work = self.staging / "work"
        work.mkdir()
        (work / "hello.c").write_text(C_SOURCE)
        (work / "hello.cpp").write_text(CXX_SOURCE)
        (work / "twice.c").write_text(HELPER_SOURCE)
        (work / "main.c").write_text(MAIN_SOURCE)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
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
        # DEV_UX_COMMANDS (separated by ';;') replaces the commands, for
        # looking at a failure on the device.
        override = os.environ.get("DEV_UX_COMMANDS")
        if override:
            lines = ["sleep 3", "cd /opt/work", *override.split(";;")]
            lines.append(f"echo {DONE}")
            return Lines(("\n".join(lines) + "\n").encode())
        lines = [
            "sleep 3",
            "cd /opt/work",
            "env",
            "ls -l /opt/dev",
            "cc hello.c -o hello_c",
            "./hello_c",
            "c++ hello.cpp -o hello_cxx",
            "./hello_cxx",
            "cc -c twice.c",
            "cc -O2 -c main.c",
            "ar rcs libtwice.a twice.o",
            "cc main.o libtwice.a -o hello_two",
            "./hello_two",
            "ld.lld --version",
            "cc -O0 hello.c -o hello_o0",
            "./hello_o0 && echo devux-opt-ok",
            "swiftc",
            "swiftc hello.swift -o hello_swift",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        failed = [item for item in ERRORS if item in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        missing = [item for item in EXPECTED if item not in result.output]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        if "/opt/dev:/opt/bin" not in result.output:
            return f"PATH lacks /opt/dev{result.limit_note}"
        return None
