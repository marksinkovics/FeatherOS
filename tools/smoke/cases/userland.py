import io
import re
import shutil
import tarfile
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case, SkipCase
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "userland-disk-v1"
DONE = "userland-done"
SCRIPT = [
    "sleep 3",
    "cd /opt/work",
    "tar -xzf zlib.tar.gz",
    "echo seg-extract-done",
    "cd zlib-src",
    'sh -c "test -f configure && test -f zlib.h && echo src-present"',
    "echo seg-configure",
    "sh ./configure --static",
    "echo seg-configure-end",
    "make",
    "echo seg-make-end",
    "make test",
    "echo seg-test-end",
    "echo ulrt hello userland | ./minigzip | ./minigzip -d",
    "echo roundtrip-end",
    "sh -c \"printf 'x,3\\ny,1\\nz,2\\n' | sort -t, -k2,2n | head -2\"",
    "echo sortk-end",
    f"echo {DONE}",
]


def Archive(source):
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w:gz") as archive:
        for path in sorted(source.rglob("*")):
            parts = path.relative_to(source).parts
            if ".git" in parts:
                continue
            archive.add(
                path, arcname=str(Path("zlib-src", *parts)), recursive=False
            )
    return buffer.getvalue()


class Userland(Case):
    timeout = 2400
    serial_input = True
    passed = (
        "the userland tools extracted a zlib source tarball, ran its "
        "configure and make, and its tests passed"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "userland.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name
            for name in ("make", "clang", "ld.lld", "llvm-ar", "llvm-mc")
        ]
        for tool in tools:
            if not tool.exists():
                raise SkipCase(
                    f"{tool} is missing: run ./build.sh --arch <arch> make, "
                    "clang, lld and llvm-tools first"
                )
        zlib = TOOLS.parent / "deps/zlib"
        if not (zlib / "configure").exists():
            raise SkipCase(
                "deps/zlib is missing: run ./build.sh --arch <arch> zlib"
            )
        self.staging = Path(tempfile.mkdtemp(prefix="userland-staging-"))
        work = self.staging / "work"
        work.mkdir()
        (work / "zlib.tar.gz").write_bytes(Archive(zlib))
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
        return Lines(("\n".join(SCRIPT) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        problems = []
        for marker in (
            "seg-extract-done",
            "seg-configure-end",
            "seg-make-end",
            "seg-test-end",
        ):
            if re.search(rf"^{marker}\r?$", text, re.MULTILINE) is None:
                problems.append(marker)
        if "src-present" not in text:
            problems.append("the extracted sources")
        if "*** zlib test OK ***" not in text:
            problems.append("the zlib test result")
        if re.search(r"^ulrt hello userland\r?$", text, re.MULTILINE) is None:
            problems.append("the minigzip round trip")
        if re.search(r"^y,1\r?\nz,2\r?$", text, re.MULTILINE) is None:
            problems.append("sort -t -k")
        for marker in ("make: ***", "error:", "No such file", "not found"):
            if marker in text:
                problems.append(f"the session shows {marker!r}")
        if problems:
            return f"the session lacks {problems}{result.limit_note}"
        return None
