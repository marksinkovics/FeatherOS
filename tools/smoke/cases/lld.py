import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "lld-disk-v3"
PAGES = 262144
DONE = "lld-done"
RESPONSE_FILE = (
    "--mmap-output-file -pie --no-dynamic-linker -z text\n"
    "-T /opt/lib/linker.ld -e _start\n"
    "--build-id=none -z max-page-size=0x1000 --no-dependent-libraries\n"
    "-o /opt/work/linktest /opt/lib/crt0.o /opt/lib/main.o\n"
    "/opt/lib/helper.o\n"
    "/opt/lib/libfeatheros_c.a\n"
)
BIG_RESPONSE_FILE = (
    "--mmap-output-file -pie --no-dynamic-linker -z text\n"
    "-T /opt/lib/linker.ld -e _start\n"
    "--build-id=none -z max-page-size=0x1000 --no-dependent-libraries\n"
    "-o /opt/work/big /opt/lib/crt0.o /opt/lib/libctest.o\n"
    "/opt/lib/libfeatheros_cxx.a\n"
    "/opt/lib/libfeatheros_c.a\n"
    "/opt/lib/libc++.a\n"
    "/opt/lib/libc++abi.a\n"
    "/opt/lib/libclang_rt.builtins.a\n"
)
BIG_LINK = f"withpages {PAGES} /opt/bin/ld.lld @/opt/lib/big.rsp\n"
LINK = f"withpages {PAGES} /opt/bin/ld.lld @/opt/lib/link.rsp\n"
SCRIPT = (
    "sleep 2\n"
    f"withpages {PAGES} /opt/bin/ld.lld --version\n"
    f"withpages {PAGES} /opt/bin/ld.lld --help\n"
    + LINK
    + "/opt/work/linktest\n"
    + BIG_LINK
    + "ls -l /opt/work\n"
    f"echo {DONE}\n"
)
EXPECTED = (
    "LLD 21",
    "OVERVIEW: lld",
    "--allow-multiple-definition",
    "link-sum 42 link-table 42",
)
BIG_LISTED = re.compile(r"-rwx\S* .* \d+ \S+ \S+ big\r?$", re.MULTILINE)
ERRORS = ("ld.lld: error", "LLVM ERROR")


class Lld(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "ld.lld ran under a 1 GiB page limit, linked a program that runs and "
        "linked the libctest objects with the C and C++ archives"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "lld.img"
        self.staging = None

    def Start(self):
        lld = Path(self.args.build_dir) / "ld.lld"
        if not lld.exists():
            raise SystemExit(
                f"{lld} is missing: run ./build.sh --arch <arch> lld first"
            )
        build_dir = Path(self.args.build_dir)
        objects = build_dir / "linktest"
        self.staging = Path(tempfile.mkdtemp(prefix="lld-staging-"))
        lib = self.staging / "lib"
        lib.mkdir()
        sources = {
            "crt0.o": build_dir
            / "src/libc/CMakeFiles/featheros_crt0.dir/start.cpp.obj",
            "libfeatheros_c.a": build_dir / "src/libc/libfeatheros_c.a",
            "linker.ld": TOOLS.parent
            / "src/user"
            / f"linker_{self.args.arch}.ld",
            "main.o": objects / "main.o",
            "helper.o": objects / "helper.o",
            "libctest.o": build_dir
            / "src/user/CMakeFiles/user_libctest.dir/libctest.cpp.obj",
            "libfeatheros_cxx.a": build_dir
            / "src/libcxx/src/libfeatheros_cxx.a",
            "libc++.a": build_dir / "llvm-runtime/libc++.a",
            "libc++abi.a": build_dir / "llvm-runtime/libc++abi.a",
            "libclang_rt.builtins.a": build_dir
            / "llvm-runtime/libclang_rt.builtins.a",
        }
        (lib / "link.rsp").write_text(RESPONSE_FILE)
        (lib / "big.rsp").write_text(BIG_RESPONSE_FILE)
        for name, source in sources.items():
            shutil.copyfile(source, lib / name)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=[lld],
            staging=self.staging,
            size_mib=160,
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        return Lines(SCRIPT.encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        missing = [text for text in EXPECTED if text not in result.output]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        if not BIG_LISTED.search(result.output):
            return f"the larger link wrote no output{result.limit_note}"
        return None
