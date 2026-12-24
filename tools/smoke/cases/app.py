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


def RunCaptured(command):
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        raise SystemExit(
            f"{' '.join(command)} failed ({result.returncode}):\n"
            f"{result.stdout[-4000:]}\n{result.stderr[-4000:]}"
        )


DONE = "app-case-done"
GUI_SCRIPT_PATH = "/tmp/feather-gui"
# A window program (feather's gui template): `uitest` waits for its button,
# dumps the tree, presses the button and dumps again.
GUI_SCRIPT = (
    "wait Button Click --timeout 600000",
    "dump",
    "do Button Click Press",
    "advance 300",
    "dump",
)


class App(Case):
    """Runs programs from the FEATHERTOOLS disk's /opt/bin by name.

    FEATHER_APP_PROGRAMS is a ':' list of ELF files, FEATHER_APP_COMMANDS the
    lines to type (default: each program's name), and FEATHER_APP_EXPECT lines
    of regular expressions the session must match (tools/feather).
    FEATHER_APP_GUI=<program> instead starts that program under the
    compositor with `uitest --script` (test builds only) and the session
    must match the expressions in the dumps."""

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

    def Gui(self):
        return os.environ.get("FEATHER_APP_GUI", "")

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
            target.chmod(0o755)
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
        if self.Gui():
            lines = ["sleep 3"] + [
                f'echo "{line}" {">>" if number else ">"} {GUI_SCRIPT_PATH}'
                for number, line in enumerate(GUI_SCRIPT)
            ]
            lines.append(
                f"compositor --log --dev --start /opt/bin/{self.Gui()} "
                f'--start-role tester "uitest --script {GUI_SCRIPT_PATH}"'
            )
            return Lines(("\n".join(lines) + "\n").encode())
        commands = ["sleep 2", *self.Commands(), f"echo {DONE}"]
        return Lines(("\n".join(commands) + "\n").encode())

    def Markers(self):
        if self.Gui():
            return (PANIC_MARKER.encode(),)
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Finished(self, clean_output):
        if not self.Gui():
            return False
        last = rf"^uitest: \[{len(GUI_SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        if self.Gui():
            last = rf"^uitest: \[{len(GUI_SCRIPT)}\] exit 0"
            missing = [
                pattern.pattern
                for pattern in self.Expected()
                if pattern.search(text) is None
            ]
            if re.search(last, text, re.MULTILINE) is None:
                missing.append("the uitest script's end")
            if missing:
                return f"the session lacks {missing}{result.limit_note}"
            return None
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

    cmake_options = ()

    def Start(self):
        sdk = Path(self.args.build_dir) / "sdk"
        toolchain = sdk / "cmake" / "featheros-toolchain.cmake"
        if not toolchain.is_file():
            raise SkipCase(
                f"{sdk} is missing: run ./build.sh --arch <arch> sdk"
            )
        self.built = Path(tempfile.mkdtemp(prefix="feather-sdk-"))
        source = getattr(self, "source", None) or (
            REPO_ROOT / "tests" / "sdk" / "hello"
        )
        RunCaptured(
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
                *self.cmake_options,
            ]
        )
        RunCaptured(["cmake", "--build", str(self.built)])
        super().Start()

    def Stop(self):
        super().Stop()
        shutil.rmtree(
            getattr(self, "built", "/nonexistent"), ignore_errors=True
        )


class SdkEh(Sdk):
    """Builds tests/sdk/eh (exceptions, RTTI) against the SDK, runs it."""

    image_name = "sdkeh.img"
    passed = "a program with exceptions and RTTI built against the SDK ran"
    source = REPO_ROOT / "tests" / "sdk" / "eh"
    cmake_options = ("-DFEATHEROS_EXCEPTIONS=ON",)

    def Programs(self):
        return [self.built / "eh_test"]

    def Commands(self):
        return ["eh_test", "eh_test uncaught", "eh_test uncaught-thread"]

    def Expected(self):
        return [
            re.compile(r"^eh-test: \d+ checks, 0 failed\r?$", re.MULTILINE),
            re.compile(
                r"^terminate called after throwing an instance of "
                r"'\(anonymous namespace\)::AppError'\r?\n"
                r"  what\(\):  uncaught test\r?$",
                re.MULTILINE,
            ),
            re.compile(
                r"^terminate called after throwing an instance of "
                r"'std::runtime_error'\r?\n  what\(\):  thread boom\r?$",
                re.MULTILINE,
            ),
        ]


class SdkGui(Sdk):
    """Builds the GUI template against build/<arch>/sdk alone, starts it under
    the compositor and lets uitest press its button."""

    passed = "a window program built against the SDK ran under the desktop"
    name = "sdk_gui"

    def Gui(self):
        return self.name

    def Programs(self):
        return [self.built / self.name]

    def Expected(self):
        return [
            re.compile(r'Window "sdk_gui"'),
            re.compile(r'Label "Clicked 0 times"'),
            re.compile(r'Label "Clicked 1 times"'),
        ]

    def Start(self):
        templates = REPO_ROOT / "tools" / "sdk" / "templates"
        self.project = Path(tempfile.mkdtemp(prefix="feather-sdk-gui-"))
        for source, target in (
            (templates / "gui" / "main.cpp", "main.cpp"),
            (templates / "CMakeLists.txt.in", "CMakeLists.txt"),
        ):
            text = source.read_text()
            (self.project / target).write_text(
                text.replace("@NAME@", self.name).replace("@MAIN@", "main.cpp")
            )
        self.source = self.project
        super().Start()

    def Stop(self):
        super().Stop()
        shutil.rmtree(
            getattr(self, "project", "/nonexistent"), ignore_errors=True
        )
