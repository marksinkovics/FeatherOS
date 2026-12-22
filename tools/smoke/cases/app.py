import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.script import Lines

REPO_ROOT = Path(__file__).resolve().parents[3]
DONE = "app-case-done"


class App(Case):
    """Runs programs from the FEATHERTOOLS disk's /opt/bin by name.

    FEATHER_APP_PROGRAMS is a ':' list of ELF files, FEATHER_APP_COMMANDS the
    lines to type (default: each program's name), and FEATHER_APP_EXPECT lines
    of regular expressions the session must match (tools/feather)."""

    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "the programs ran from the toolchain disk"
    image_name = "app.img"

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / self.image_name

    def Programs(self):
        text = os.environ.get("FEATHER_APP_PROGRAMS", "")
        return [Path(path) for path in text.split(":") if path]

    def Commands(self):
        text = os.environ.get("FEATHER_APP_COMMANDS", "")
        if text:
            return text.splitlines()
        return [
            program.name.removesuffix(".elf") for program in self.Programs()
        ]

    def Expected(self):
        text = os.environ.get("FEATHER_APP_EXPECT", "")
        return [re.compile(line, re.MULTILINE) for line in text.splitlines()]

    def Start(self):
        programs = self.Programs()
        if not programs:
            raise SkipCase("FEATHER_APP_PROGRAMS names no program")
        self.staging = Path(tempfile.mkdtemp(prefix="feather-app-"))
        bin_directory = self.staging / "bin"
        bin_directory.mkdir()
        for program in programs:
            if not program.is_file():
                raise SkipCase(f"{program} does not exist")
            target = bin_directory / program.name.removesuffix(".elf")
            shutil.copyfile(program, target)
        toolchain_disk.BuildDisk(
            self.image, "app-disk-v1", staging=self.staging, size_mib=64
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        shutil.rmtree(
            getattr(self, "staging", "/nonexistent"), ignore_errors=True
        )

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        commands = ["sleep 2", *self.Commands(), f"echo {DONE}"]
        return Lines(("\n".join(commands) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        missing = [
            pattern.pattern
            for pattern in self.Expected()
            if pattern.search(text) is None
        ]
        if re.search(rf"^{DONE}\r?$", text, re.MULTILINE) is None:
            missing.append(DONE)
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None


class Sdk(App):
    """Builds tests/sdk/hello against build/<arch>/sdk only, and runs it."""

    image_name = "sdk.img"
    passed = "a program built against the SDK alone ran"

    def Programs(self):
        return [self.built / "sdk_hello", self.built / "sdk_hello_c"]

    def Commands(self):
        return ["sdk_hello alpha beta", "sdk_hello_c one"]

    def Expected(self):
        return [
            re.compile(r"^sdk-cxx 2 args: alpha beta \r?$", re.MULTILINE),
            re.compile(r"^sdk-c 1 args, first one\r?$", re.MULTILINE),
        ]

    def Start(self):
        sdk = Path(self.args.build_dir) / "sdk"
        toolchain = sdk / "cmake" / "featheros-toolchain.cmake"
        if not toolchain.is_file():
            raise SkipCase(
                f"{sdk} is missing: run ./build.sh --arch <arch> sdk"
            )
        self.built = Path(tempfile.mkdtemp(prefix="feather-sdk-"))
        source = REPO_ROOT / "tests" / "sdk" / "hello"
        subprocess.run(
            [
                "cmake",
                "-S",
                str(source),
                "-B",
                str(self.built),
                "-G",
                "Ninja",
                f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
                "-DCMAKE_BUILD_TYPE=Debug",
            ],
            check=True,
            capture_output=True,
        )
        subprocess.run(
            ["cmake", "--build", str(self.built)],
            check=True,
            capture_output=True,
        )
        super().Start()

    def Stop(self):
        super().Stop()
        shutil.rmtree(
            getattr(self, "built", "/nonexistent"), ignore_errors=True
        )
