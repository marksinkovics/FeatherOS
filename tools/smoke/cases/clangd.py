import os
import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "clangd-disk-v2"
PAGES = 262144
# The ceiling of /opt/dev/clangd (create_toolchain_disk.py);
# CLANGD_CHECK_PAGES raises it to measure a new peak.
CHECK_PAGES = int(os.environ.get("CLANGD_CHECK_PAGES", "32768"))
DONE = "clangd-done"
CLANGD = f"withpages {PAGES} /opt/bin/clangd"
CHECKED = "All checks completed, 0 errors"
PROJECT = "/opt/work/proj"
COMPILE_COMMANDS = (
    f'[{{"directory":"{PROJECT}",'
    '"command":"/opt/bin/clang++ -c main.cpp -o main.o",'
    '"file":"main.cpp"}]'
)


def Frame(body):
    return f"Content-Length: {len(body)}\r\n\r\n{body}"


# Read from a file, so the session needs no pipes.
REQUESTS = (
    Frame(
        '{"jsonrpc":"2.0","id":1,"method":"initialize","params":'
        '{"processId":null,"rootUri":null,"capabilities":{}}}'
    )
    + Frame('{"jsonrpc":"2.0","method":"initialized","params":{}}')
    + Frame('{"jsonrpc":"2.0","id":2,"method":"shutdown"}')
    + Frame('{"jsonrpc":"2.0","method":"exit"}')
)


class Clangd(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "clangd ran from /opt/bin: --version, an initialize / shutdown "
        "exchange "
        "and --check of a C++ file under the page ceiling"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "clangd.img"

    def Start(self):
        clangd = Path(self.args.build_dir) / "clangd"
        if not clangd.exists():
            raise SystemExit(
                f"{clangd} is missing: run ./build.sh --arch <arch> clangd "
                "first"
            )
        with tempfile.TemporaryDirectory() as staging:
            work = Path(staging) / "work"
            work.mkdir()
            (work / "req.txt").write_bytes(REQUESTS.encode())
            project = work / "proj"
            project.mkdir()
            sample = TOOLS / "usb_projects/hello-cpp/main.cpp"
            (project / "main.cpp").write_bytes(sample.read_bytes())
            (project / "compile_commands.json").write_text(COMPILE_COMMANDS)
            toolchain_disk.BuildDisk(
                self.image,
                VERSION,
                programs=[clangd],
                staging=staging,
                size_mib=512,
                sdk_dir=Path(self.args.build_dir) / "sdk",
                clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
                dev_ux=self.args.arch,
            )

    def Stop(self):
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = [
            "sleep 2",
            f"{CLANGD} --version",
            f"{CLANGD} --log=info < /opt/work/req.txt",
            f"withpages {CHECK_PAGES} /opt/bin/clangd "
            "--resource-dir=/opt/lib/clang/21 "
            f"--check={PROJECT}/main.cpp",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        if re.search(r"clangd version \d+", result.output) is None:
            return (
                f"the session lacks the clangd version line{result.limit_note}"
            )
        if '"capabilities"' not in result.output:
            return f"clangd sent no initialize result{result.limit_note}"
        if CHECKED not in result.output:
            return (
                "clangd --check of main.cpp did not end clean"
                f"{result.limit_note}"
            )
        return None
