import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

VERSION = "llvm-ar-mc-disk-v1"
PAGES = 262144
DONE = "arasm-done"
FIRST = "first-member-payload"
SECOND = "second-member-payload"
ASSEMBLY = {
    "x86_64": (
        "x86_64-unknown-none-elf",
        ".text\n.globl f\nf:\n\tmovl $42, %eax\n\tret\n",
    ),
    "aarch64": (
        "aarch64-unknown-none-elf",
        ".text\n.globl f\nf:\n\tmov w0, #42\n\tret\n",
    ),
}
WORK = "/opt/work"
MC = f"withpages {PAGES} /opt/bin/llvm-mc"
AR = f"withpages {PAGES} /opt/bin/llvm-ar"


class LlvmArMc(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "llvm-ar round trip and llvm-mc assembly ran from /opt/bin"

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "llvm-ar-mc.img"

    def Start(self):
        build = Path(self.args.build_dir)
        for name in ("llvm-ar", "llvm-mc"):
            if not (build / name).exists():
                raise SystemExit(
                    f"{build / name} is missing: run "
                    "./build.sh --arch <arch> llvm-tools first"
                )
        with tempfile.TemporaryDirectory() as staging:
            work = Path(staging) / "work"
            work.mkdir()
            (work / "a.txt").write_text(FIRST + "\n")
            (work / "b.txt").write_text(SECOND + "\n")
            (work / "t.s").write_text(ASSEMBLY[self.args.arch][1])
            toolchain_disk.BuildDisk(
                self.image,
                VERSION,
                programs=[build / "llvm-ar", build / "llvm-mc"],
                staging=staging,
                size_mib=160,
            )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        triple = ASSEMBLY[self.args.arch][0]
        lines = [
            "sleep 2",
            f"{AR} --version",
            f"{AR} rcs {WORK}/lib.a {WORK}/a.txt {WORK}/b.txt",
            f"{AR} t {WORK}/lib.a",
            "mkdir /opt/work/out",
            "cd /opt/work/out",
            f"{AR} x {WORK}/lib.a",
            "cat /opt/work/out/a.txt",
            "cat /opt/work/out/b.txt",
            f"{MC} -filetype=obj -triple={triple} {WORK}/t.s -o {WORK}/t.o",
            f"{AR} rcs {WORK}/obj.a {WORK}/t.o",
            f"{AR} t {WORK}/obj.a",
            f"wc {WORK}/t.o",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        missing = []
        if re.search(r"LLVM version \d+", text) is None:
            missing.append("LLVM version")
        for payload in (FIRST, SECOND):
            if len(re.findall(rf"^{payload}\r?$", text, re.MULTILINE)) != 1:
                missing.append(f"extracted {payload}")
        for name in ("a.txt", "b.txt"):
            if len(re.findall(rf"^{name}\r?$", text, re.MULTILINE)) != 1:
                missing.append(f"archive member {name}")
        if len(re.findall(r"^t\.o\r?$", text, re.MULTILINE)) != 1:
            missing.append("archive member t.o")
        if re.search(r"\d+\s+/opt/work/t\.o\r?$", text, re.MULTILINE) is None:
            missing.append("the object t.o")
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
