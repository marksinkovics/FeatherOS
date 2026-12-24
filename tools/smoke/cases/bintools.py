import os
import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.script import Lines, TypeWhen

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "bintools-disk-v1"
DONE = "bintools-done"
BINUTILS = (
    "llvm-nm",
    "llvm-objdump",
    "llvm-objcopy",
    "llvm-size",
    "llvm-readobj",
    "llvm-symbolizer",
    "llvm-cxxfilt",
)
TWO_SOURCE = """int Add(int a, int b)
{
    return a + b;
}

int Mul(int a, int b)
{
    return a * b;
}
"""
CRASH_SOURCE = """#include <stdio.h>

__attribute__((noinline)) int Deref(volatile int *pointer)
{
    return *pointer;
}

__attribute__((noinline)) int Outer(int value)
{
    return Deref(0) + value;
}

int main(void)
{
    printf("crash-start\\n");
    return Outer(1);
}
"""
FAULT = re.compile(rb"KERN/USERFAULT pc (0x[0-9a-f]+) .*? image (0x[0-9a-f]+)")
ERRORS = ("clang: error", "error:", "LLVM ERROR", "toolrun:")


def Symbolize(output):
    match = FAULT.search(output, output.rfind(b"\nbt-crash"))
    relative = int(match.group(1), 16) - int(match.group(2), 16)
    address = f"0x{relative:x}"
    return (
        f"symbolizer -e /opt/work/crash {address}\n"
        f"addr2line -f -e /opt/work/crash {address}\n"
    ).encode()


class Bintools(Case):
    timeout = 1500
    serial_input = True
    passed = (
        "nm, objdump, size, readelf, strip, ranlib, cxxfilt ran on an object "
        "compiled on the device and symbolizer resolved a crash address"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "bintools.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name
            for name in ("clang", "ld.lld", "llvm-ar", *BINUTILS)
        ]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(
                    f"{tool} is missing: run ./build.sh --arch <arch> clang "
                    "and lld and llvm-tools first"
                )
        self.staging = Path(tempfile.mkdtemp(prefix="bintools-staging-"))
        work = self.staging / "work"
        work.mkdir()
        (work / "two.c").write_text(TWO_SOURCE)
        (work / "crash.c").write_text(CRASH_SOURCE)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=640,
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
        # BINTOOLS_COMMANDS (separated by ';;') replaces the commands after
        # the build of two.o and crash, for measuring page limits.
        override = os.environ.get("BINTOOLS_COMMANDS")
        if override:
            lines = [
                "sleep 3",
                "cd /opt/work",
                "cc -c -g two.c",
                "cc -g -fno-omit-frame-pointer crash.c -o crash",
                *override.split(";;"),
                f"echo {DONE}",
            ]
            return Lines(("\n".join(lines) + "\n").encode())
        lines = [
            "sleep 3",
            "cd /opt/work",
            "cc -c -g two.c",
            "echo bt-nm",
            "nm two.o",
            "echo bt-objdump",
            "objdump -d two.o",
            "echo bt-size",
            "size two.o",
            "echo bt-readelf",
            "readelf -h two.o",
            "echo bt-strip",
            "strip -o two-stripped.o two.o",
            "wc two.o",
            "wc two-stripped.o",
            "echo bt-ranlib",
            "ar rcs libtwo.a two.o",
            "ranlib libtwo.a",
            "nm --print-armap libtwo.a",
            "echo bt-cxxfilt",
            "c++filt _ZN3foo3barEv",
            "cc -g -fno-omit-frame-pointer crash.c -o crash",
            "echo bt-crash",
            "./crash",
        ]
        script = Lines(("\n".join(lines) + "\n").encode())
        script.append(
            TypeWhen("<address minus image>)", Symbolize, fresh=True)
        )
        script += Lines(f"echo {DONE}\n".encode())
        return script

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        missing = []

        def Section(start, end):
            first = text.rfind(f"\n{start}\r")
            last = text.find(f"\n{end}\r", first)
            return text[first:last] if first >= 0 and last >= 0 else ""

        names = Section("bt-nm", "bt-objdump")
        if re.search(r"\bT Add\b[\s\S]*\bT Mul\b", names) is None:
            missing.append("nm: Add before Mul")
        if "<Add>:" not in Section("bt-objdump", "bt-size"):
            missing.append("objdump: <Add>:")
        if (
            re.search(r"text\s+data\s+bss", Section("bt-size", "bt-readelf"))
            is None
        ):
            missing.append("size header")
        header = Section("bt-readelf", "bt-strip")
        if re.search(r"Class:\s+ELF64", header) is None or "REL" not in header:
            missing.append("readelf -h")
        sizes = re.findall(
            r"^\s*\d+\s+\d+\s+(\d+)\s+(?:\S*/)?(two(?:-stripped)?\.o)\r?$",
            text,
            re.M,
        )
        by_name = {name: int(size) for size, name in sizes}
        if (
            "two.o" not in by_name
            or "two-stripped.o" not in by_name
            or by_name["two-stripped.o"] >= by_name["two.o"]
        ):
            missing.append(f"strip made the object smaller ({by_name})")
        ranlib = Section("bt-ranlib", "bt-cxxfilt")
        if "Archive map" not in ranlib or "Add in two.o" not in ranlib:
            missing.append("ranlib: archive map")
        if "foo::bar()" not in Section("bt-cxxfilt", "bt-crash"):
            missing.append("cxxfilt")
        crash = text[text.rfind("\nbt-crash\r") :]
        if FAULT.search(crash.encode()) is None:
            missing.append("KERN/USERFAULT line with the image base")
        if len(re.findall(r"^Deref\r?$", crash, re.M)) != 2:
            missing.append("symbolizer and addr2line: Deref")
        if len(re.findall(r"crash\.c:5", crash)) < 2:
            missing.append("crash.c:5 twice")
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
