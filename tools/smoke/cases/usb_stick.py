import io
import os
import re
import shutil
import struct
import subprocess
import tarfile
import time
from pathlib import Path

from create_usb_disks import SECTOR_SIZE

from smoke.boot import PANIC_MARKER
from smoke.cases.base import (
    INPUT_TIMEOUT_SECONDS,
    SHELL_TIMEOUT_SECONDS,
    Case,
    SkipCase,
)
from smoke.cases.screen import ScreenCase
from smoke.disk_checks import (
    FatCopiesAgree,
    FindFsckFat,
    FsckFat,
    Mdir,
    MtoolsSpec,
    Mtype,
    PartitionBytes,
)
from smoke.script import Lines, WaitFor

ROOT_DIRECTORY = Path(__file__).resolve().parents[3]
LOG_FILE = "dmesg-1.txt"
REPORT_FILE = "report-1.txt"
REPORT_SAVED = f"hwreport: saved logs/{REPORT_FILE} on sda2 and ejected sda"
# What a report holds when every part of it ran.
REPORT_PARTS = (
    "FeatherOS hardware report",
    "local APIC: xAPIC",
    "framebuffer: ",
    "KERN/I: Display: ",
    "== lsusb",
    "== /proc/partitions",
    "== fbbench --quick",
    "fbbench: done",
    "== dmesg",
    "Limine transferred control",
    "== end",
)
DESKTOP_SCREEN = (1920, 1080)
DESKTOP_STARTED = "Splash: owner"
DESKTOP_TIMEOUT_SECONDS = 240
# A text console is two colours and their blends; the desktop has far more.
DESKTOP_COLOURS = 64
APP_NAME = "calculator"
PROCESS_FILE = "ps.txt"
MOUNTS_FILE = "mounts.txt"
WORK_FILE = "work.txt"
# Typed on tty2 after the login, each with the pause after it. The first sudo
# asks for the password, which is empty; sudo remembers it for the rest.
DESKTOP_COMMANDS = (
    ("ps > /tmp/ps\n", 4.0),
    ("sudo mkdir /mnt\n", 4.0),
    ("\n", 8.0),
    ("sudo mount -t fat16 sda2 /mnt\n", 6.0),
    (f"sudo cp /tmp/ps /mnt/logs/{PROCESS_FILE}\n", 6.0),
    ("sudo umount /mnt\n", 6.0),
    ("sudo hwreport --save\n", 8.0),
)
KEY_NAMES = {
    " ": "spc",
    "-": "minus",
    "\n": "ret",
    "/": "slash",
    ".": "dot",
    ">": "shift-dot",
}
LOG_MARKER = b"Limine transferred control"
SHELL_INPUT = f"""cat /proc/partitions
mkdir /mnt
mount -t fat16 sda2 /mnt
dmesg > /mnt/logs/{LOG_FILE}
ls /mnt/logs
umount /mnt
hwreport --save
echo stick saved
""".encode()
PARTITION_LINES = (
    r"^sda +\d+ 512 usb removable rw\r?$",
    r"^sda2 +32768 512 fat16\r?$",
)
SHELL_OUTPUT = (f"{LOG_FILE} ", REPORT_SAVED, "stick saved")


def GptPartitions(image):
    """(first, end) sectors of GPT entries 1 and 2."""
    with open(image, "rb") as disk:
        disk.seek(2 * SECTOR_SIZE)
        entries = disk.read(2 * 128)
    return [
        (
            struct.unpack_from("<Q", entries, index * 128 + 32)[0],
            struct.unpack_from("<Q", entries, index * 128 + 40)[0] + 1,
        )
        for index in range(2)
    ]


# What make_usb_stick.sh appends to the built initramfs.
STICK_FILES = {"etc/changes.txt", "etc/session"}


def TarEntries(data):
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        return [
            (
                member.name,
                member.type,
                member.mode,
                member.linkname,
                archive.extractfile(member).read() if member.isfile() else b"",
            )
            for member in archive.getmembers()
        ]


def SameButForStickFiles(built, written):
    if written is None:
        return False
    expected = TarEntries(built)
    entries = TarEntries(written)
    extra = [entry[0] for entry in entries[len(expected) :]]
    return entries[: len(expected)] == expected and set(extra) <= STICK_FILES


class UsbStick(Case):
    """The image tools/make_usb_stick.sh builds (a FAT32 ESP with Limine and
    the kernel, then a FAT16 log partition) boots under OVMF from QEMU's
    usb-storage drive with no virtio disk, here its text console entry. The
    shell mounts the log partition as sda2, saves dmesg to it and unmounts
    it, then `hwreport --save` writes its report and ejects the stick. The
    harness then reads both files with mtools, runs fsck.fat -n on the log
    partition and checks that the ESP is byte for byte what the script wrote.
    The harness works on a copy of the image made for each run."""

    timeout = INPUT_TIMEOUT_SECONDS
    serial_input = True
    shuts_down = False
    has_disk = False
    virtio_keyboard = False
    passed = (
        "booted from the stick, saved dmesg and a hardware report to its "
        "FAT16 log partition, ejected it, and the host found both and an "
        "unchanged ESP"
    )
    entry = "2"
    build_environment = {}

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.iso).parent / "usb-stick-run.img"
        self.pristine = Path(args.iso).parent / "usb-stick-pristine.img"
        self.fsck_note = ""

    def BootMedia(self):
        return self.image

    def Start(self):
        if shutil.which("mformat") is None:
            raise SkipCase("mtools not found; install mtools")
        build = subprocess.run(
            [
                "bash",
                str(ROOT_DIRECTORY / "tools" / "make_usb_stick.sh"),
                str(self.pristine),
            ],
            env={
                **self.build_environment,
                "PATH": os.environ["PATH"],
                "BUILD_DIR": str(self.args.build_dir),
                "LIMINE_TIMEOUT": "1",
                "LIMINE_DEFAULT_ENTRY": self.entry,
            },
            capture_output=True,
            text=True,
            check=False,
        )
        if build.returncode != 0:
            raise RuntimeError(f"make_usb_stick.sh failed: {build.stderr}")
        shutil.copyfile(self.pristine, self.image)

    def QemuArguments(self):
        return [
            "-device",
            "qemu-xhci,id=xhci",
            "-drive",
            f"if=none,id=stick,file={self.image},format=raw",
            "-device",
            "usb-storage,bus=xhci.0,drive=stick,removable=on,bootindex=0",
        ]

    def Script(self, session):
        return [WaitFor("Storage: sda2: fat16"), *Lines(SHELL_INPUT)]

    def Markers(self):
        return (PANIC_MARKER.encode(), b"\nstick saved")

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        for pattern in PARTITION_LINES:
            if re.search(pattern, output, re.MULTILINE) is None:
                return f"/proc/partitions lacks a line matching {pattern}"
        for text in (
            "Storage: sda1: fat32",
            "Storage: sda2: fat16",
            "Storage: no disk",
        ):
            if text not in output:
                return f"the log lacks '{text}'{result.limit_note}"
        for line in SHELL_OUTPUT:
            if re.search(rf"^{re.escape(line)}", output, re.MULTILINE) is None:
                return (
                    f"the shell session never printed '{line}'"
                    f"{result.limit_note}"
                )
        if "ejected" not in output:
            return "eject did not log the ejection"
        failure = self.CheckImage()
        if failure is None:
            self.image.unlink(missing_ok=True)
            self.pristine.unlink(missing_ok=True)
        return failure

    def CheckImage(self):
        (esp_first, esp_end), (log_first, log_end) = GptPartitions(self.image)
        log_spec = MtoolsSpec(self.image, log_first)
        failure = self.CheckFiles(log_spec)
        if failure is not None:
            return failure
        if not FatCopiesAgree(self.image, log_first):
            return "the log partition's FAT copies differ"
        failure = FsckFat(self.image, log_first, log_end)
        if failure is not None:
            return failure
        if FindFsckFat() is None:
            self.fsck_note = " (fsck.fat not installed: not checked)"
        pristine_log = PartitionBytes(self.pristine, log_first, log_end)
        if PartitionBytes(self.image, log_first, log_end) == pristine_log:
            return "the log partition is unchanged: nothing was saved"
        esp_spec = MtoolsSpec(self.image, esp_first)
        pristine_spec = MtoolsSpec(self.pristine, esp_first)
        if Mdir(esp_spec) != Mdir(pristine_spec) or Mdir(esp_spec) is None:
            return "the ESP's directory listing changed"
        for name, source in (
            ("kernel.elf", "kernel.elf"),
            ("initramfs.tar", "initramfs.tar"),
        ):
            built = (Path(self.args.build_dir) / source).read_bytes()
            written = Mtype(esp_spec, name)
            if name == "initramfs.tar":
                if not SameButForStickFiles(built, written):
                    return f"the ESP's {name} is more than the built file"
            elif written != built:
                return f"the ESP's {name} is not the built file"
        if PartitionBytes(self.image, esp_first, esp_end) != PartitionBytes(
            self.pristine, esp_first, esp_end
        ):
            return "the ESP's bytes changed"
        return None

    def CheckFiles(self, log_spec):
        saved = Mtype(log_spec, f"logs/{LOG_FILE}")
        if saved is None:
            return f"mtools cannot read logs/{LOG_FILE} on the log partition"
        if LOG_MARKER not in saved:
            return f"logs/{LOG_FILE} lacks '{LOG_MARKER.decode()}'"
        return self.CheckReport(log_spec)

    def CheckReport(self, log_spec):
        report = Mtype(log_spec, f"logs/{REPORT_FILE}")
        if report is None:
            return f"mtools cannot read logs/{REPORT_FILE}"
        text = report.decode("utf-8", "replace")
        for part in REPORT_PARTS:
            if part not in text:
                return f"logs/{REPORT_FILE} lacks '{part}'"
        return None

    def PassMessage(self, result):
        return self.passed + self.fsck_note


class UsbStickDesktop(ScreenCase, UsbStick):
    """The stick's default entry: the splash and the desktop at 1920x1080 on
    the RAM root, with no password so no login screen. On the USB keyboard,
    Quill (Super+Space) opens Calculator, found in the default /system/apps.
    Then the steps of docs/hardware-test.md: Alt+F2, log in as feather, and
    `sudo hwreport --save`, with the process list copied to the stick first.
    tty2 does not reach serial, so the keys are paced and the files on the
    stick are what shows they worked."""

    timeout = DESKTOP_TIMEOUT_SECONDS
    entry = "1"
    passed = (
        "the stick's desktop entry showed the desktop at 1920x1080, opened "
        "Calculator, and a login on tty2 saved a hardware report to the stick"
    )

    def __init__(self, args):
        super().__init__(args)
        self.InitScreen()
        self.width, self.height = DESKTOP_SCREEN
        self.step = 0
        self.not_before = 0.0

    def QemuArguments(self):
        return [*UsbStick.QemuArguments(self), "-device", "usb-kbd,bus=xhci.0"]

    def Script(self, session):
        return []

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Stop(self):
        self.CloseScreen()

    def OnOutput(self, session, clean_output):
        self.Advance(clean_output)

    def OnIdle(self, session, clean_output):
        self.Advance(clean_output)

    def Finished(self, clean_output):
        return self.failure is not None or (
            self.step >= len(self.Actions()) and b"ejected" in clean_output
        )

    def Actions(self):
        """(action, pause after it) in order, after the desktop starts."""
        return [
            (self.OpenScreen, 10.0),
            (self.ShowDesktop, 1.0),
            (lambda: self.Tap("meta_l", "spc"), 3.0),
            (lambda: self.Type(APP_NAME), 3.0),
            (lambda: self.Type("\n"), 10.0),
            (lambda: self.Tap("alt", "f2"), 4.0),
            (lambda: self.Type("feather\n"), 4.0),
            (lambda: self.Type("\n"), 8.0),
            *(
                (lambda text=text: self.Type(text), pause)
                for text, pause in DESKTOP_COMMANDS
            ),
        ]

    def Advance(self, clean_output):
        actions = self.Actions()
        if time.monotonic() < self.not_before or self.step >= len(actions):
            return
        if self.step == 0 and DESKTOP_STARTED.encode() not in clean_output:
            return
        action, pause = actions[self.step]
        action()
        self.step += 1
        self.not_before = time.monotonic() + pause

    def ShowDesktop(self):
        self.Step("the desktop", self.ShowsDesktop)

    def Type(self, text):
        self.Keys(
            tuple(KEY_NAMES.get(character, character) for character in text)
        )

    def ShowsDesktop(self, pixels):
        colours = {
            bytes(pixels[at : at + 3]) for at in range(0, len(pixels), 3)
        }
        if len(colours) < DESKTOP_COLOURS:
            return f"only {len(colours)} colours on the screen"
        return None

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        if self.failure is not None:
            return self.failure
        for text in (
            "Display: 1920x1080",
            "Storage: no disk",
            DESKTOP_STARTED,
            "ejected",
        ):
            if text not in output:
                return f"the log lacks '{text}'{result.limit_note}"
        (_, _), (log_first, log_end) = GptPartitions(self.image)
        log_spec = MtoolsSpec(self.image, log_first)
        failure = self.CheckProcesses(log_spec) or self.CheckReport(log_spec)
        if failure is None:
            failure = FsckFat(self.image, log_first, log_end)
        if failure is None:
            self.image.unlink(missing_ok=True)
            self.pristine.unlink(missing_ok=True)
        return failure

    def CheckProcesses(self, log_spec):
        processes = Mtype(log_spec, f"logs/{PROCESS_FILE}")
        if processes is None:
            return f"mtools cannot read logs/{PROCESS_FILE}"
        if (
            re.search(rf"{APP_NAME}\r?$".encode(), processes, re.MULTILINE)
            is None
        ):
            return "Calculator was not running: Quill did not open it"
        return None


class UsbStickDevDesktop(UsbStickDesktop):
    """DEV_STICK=1, default entry: the desktop session must mount the tools
    partition at /opt like the text entry does. tty2 lists /proc/mounts and
    /opt/work, copied to the stick's log partition for the host to read.
    DEV_DESKTOP_HWREPORT_FIRST=1 runs hwreport --save before the copy, keeping
    its error text, to look at a failure of it."""

    build_environment = {"DEV_STICK": "1", "TOOLS_VERSION": "stick-dev-v3"}
    passed = (
        "the dev stick's desktop entry mounted the tools partition at /opt "
        "and /opt/work was listed"
    )

    def Actions(self):
        actions = super().Actions()
        keep = len(actions) - len(DESKTOP_COMMANDS)
        first = os.environ.get("DEV_DESKTOP_HWREPORT_FIRST") == "1"
        commands = [
            ("cat /proc/mounts > /tmp/mounts\n", 4.0),
            ("ls /opt/work > /tmp/work\n", 4.0),
        ]
        if first:
            commands.append(("sudo hwreport --save 2> /tmp/hw.err\n", 20.0))
        commands += [
            ("sudo mkdir /mnt\n", 4.0),
            ("\n", 8.0),
            ("sudo mount -t fat16 sda2 /mnt\n", 6.0),
            (f"sudo cp /tmp/mounts /mnt/logs/{MOUNTS_FILE}\n", 6.0),
            (f"sudo cp /tmp/work /mnt/logs/{WORK_FILE}\n", 6.0),
        ]
        if first:
            commands.append(("sudo cp /tmp/hw.err /mnt/logs/hw.err\n", 6.0))
        commands.append(("sudo umount /mnt\n", 6.0))
        return [
            *actions[:keep],
            *(
                (lambda text=text: self.Type(text), pause)
                for text, pause in commands
            ),
        ]

    def Finished(self, clean_output):
        return self.failure is not None or self.step >= len(self.Actions())

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        if self.failure is not None:
            return self.failure
        (_, _), (log_first, log_end) = GptPartitions(self.image)
        log_spec = MtoolsSpec(self.image, log_first)
        mounts = Mtype(log_spec, f"logs/{MOUNTS_FILE}")
        if mounts is None:
            return f"mtools cannot read logs/{MOUNTS_FILE}"
        if re.search(rb"^\S+ /opt ext4 ", mounts, re.MULTILINE) is None:
            return "/proc/mounts has no ext4 mount at /opt"
        listing = Mtype(log_spec, f"logs/{WORK_FILE}")
        if listing is None or b"hello-cpp" not in listing:
            return "ls /opt/work did not list hello-cpp"
        self.image.unlink(missing_ok=True)
        self.pristine.unlink(missing_ok=True)
        return None


TOOLS_VERSION = "stick-tools-v1"
TOOLS_NOTE = "stick-note"
TOOLS_INPUT = f"""sleep 2
cat /opt/VERSION
write /opt/work/note.txt {TOOLS_NOTE}
umount /opt
mount -t ext4 LABEL=FEATHERTOOLS /opt
cat /opt/work/note.txt
"""


class UsbStickTools(UsbStick):
    """The image with TOOLS_MIB set: its third partition, the toolchain
    volume, is mounted at /opt by init's waiting `later` line, written to,
    unmounted and mounted again."""

    build_environment = {
        "TOOLS_MIB": "64",
        "TOOLS_VERSION": TOOLS_VERSION,
        "LLVM_TOOLS_DIR": "none",
    }
    passed = (
        "booted from the stick, mounted its tools partition and wrote to it"
    )

    def Script(self, session):
        return [WaitFor("Storage: sda3: ext4"), *Lines(TOOLS_INPUT.encode())]

    def Markers(self):
        return (PANIC_MARKER.encode(), f"\n{TOOLS_NOTE}\r".encode())

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        for pattern in (rf"^{TOOLS_VERSION}\r?$", rf"^{TOOLS_NOTE}\r?$"):
            if re.search(pattern, output, re.MULTILINE) is None:
                return f"the session lacks {pattern}{result.limit_note}"
        self.image.unlink(missing_ok=True)
        self.pristine.unlink(missing_ok=True)
        return None


CLANG_NOTE = "stick-clang-sum 42"
# The shell strips quotes, so the string is spelled as character codes.
CLANG_CHARS = ", ".join(str(code) for code in CLANG_NOTE.encode())
CLANG_COMPILE_ARGUMENTS = (
    "-c -O0 -ffreestanding -fpie -fno-stack-protector "
    "--target=x86_64-unknown-none-elf -mno-red-zone -isystem /opt/include "
    "-include stdio.h /opt/work/hello.c -o /opt/work/hello.o"
)
CLANG_LINK_ARGUMENTS = (
    "--mmap-output-file -pie --no-dynamic-linker -z text "
    "-T /opt/lib/linker.ld -e _start --build-id=none -z max-page-size=0x1000 "
    "--no-dependent-libraries -o /opt/work/hello /opt/lib/crt0.o "
    "/opt/work/hello.o /opt/lib/libfeatheros_c.a"
)
CLANG_INPUT = "\n".join(
    [
        "sleep 2",
        "withpages 262144 /opt/bin/clang --version",
        "write /opt/work/hello.c int main(void) { char m[] = { "
        f"{CLANG_CHARS}, 0 }}; puts(m); return 0; }}",
        f"write /opt/work/c.rsp {CLANG_COMPILE_ARGUMENTS}",
        f"write /opt/work/link.rsp {CLANG_LINK_ARGUMENTS}",
        "withpages 262144 /opt/bin/clang @/opt/work/c.rsp",
        "withpages 262144 /opt/bin/ld.lld @/opt/work/link.rsp",
        "/opt/work/hello",
        "",
    ]
)


class UsbStickClang(UsbStick):
    """The stick with the whole toolchain (clang, ld.lld, the SDK and the
    headers from make_usb_stick.sh) on its third partition: clang --version,
    then a C program compiled, linked and run from the stick."""

    timeout = SHELL_TIMEOUT_SECONDS
    build_environment = {
        "TOOLS_MIB": "512",
        "TOOLS_VERSION": "stick-clang-v1",
        "LLVM_TOOLS_DIR": str(ROOT_DIRECTORY / "build"),
    }
    passed = (
        "booted from the stick, then compiled, linked and ran a C program "
        "with clang and ld.lld from its tools partition"
    )

    def Script(self, session):
        return [WaitFor("Storage: sda3: ext4"), *Lines(CLANG_INPUT.encode())]

    def Markers(self):
        return (PANIC_MARKER.encode(), f"\n{CLANG_NOTE}\r".encode())

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        if re.search(r"clang version \d+", output) is None:
            return f"the session lacks the clang version{result.limit_note}"
        if re.search(rf"^{CLANG_NOTE}\r?$", output, re.MULTILINE) is None:
            return f"the program printed no '{CLANG_NOTE}'{result.limit_note}"
        self.image.unlink(missing_ok=True)
        self.pristine.unlink(missing_ok=True)
        return None


DEV_DONE = "stick-dev-done"
# The stick's compositor is not a test build (no uitest role), so the window
# programs run without a desktop and say that they found no compositor.
UI_PROJECTS = (
    ("hello-ui-cpp", "hello-ui-cpp: cannot connect to the compositor"),
    ("hello-ui-swift", "hello-ui-swift: no compositor"),
)
DEV_INPUT = "\n".join(
    [
        "sleep 2",
        "/opt/work/validate",
        "cat /opt/work/validate-report.txt",
        "cd /opt/work/hello-cpp",
        "rm -r build",
        "ninja",
        "./build/hello",
        "cmake -G Ninja -S . -B build",
        "ninja -C build",
        "./build/hello",
        "cd /opt/work/hello-ui-cpp",
        "./build/hello",
        "cd /opt/work/hello-ui-swift",
        "./build/hello",
        f"echo {DEV_DONE}",
        "",
    ]
)
DEV_EXPECTED = (
    "hello from FeatherOS C++",
    "hello from FeatherOS Swift",
    "sum of squares 1..10 = 385",
    "hello from FeatherOS CMake",
    "total area 27",
    "largest strip",
)


class UsbStickDev(UsbStick):
    """DEV_STICK=1: the stick with the whole toolchain and the sample
    projects; /opt/work/validate (the script the owner runs on the laptop)
    builds and runs every project and checks the tools, then ninja and cmake
    build hello-cpp, and the two window projects start (no desktop), on the
    device."""

    timeout = 3600
    build_environment = {"DEV_STICK": "1", "TOOLS_VERSION": "stick-dev-v3"}
    passed = (
        "booted from the stick and built and ran hello-cpp (make, ninja, "
        "cmake), hello-swift (make), hello-cmake, and built the two window "
        "projects on its tools partition"
    )

    def Script(self, session):
        # DEV_STICK_COMMANDS (separated by ';;') replaces the commands, for
        # looking at a failure on the device.
        text = DEV_INPUT
        override = os.environ.get("DEV_STICK_COMMANDS")
        if override:
            lines = ["sleep 2", *override.split(";;"), f"echo {DEV_DONE}", ""]
            text = "\n".join(lines)
        return [WaitFor("Storage: sda3: ext4"), *Lines(text.encode())]

    def Markers(self):
        return (PANIC_MARKER.encode(), f"\n{DEV_DONE}\r".encode())

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        for text in ("error:", "ld.lld: error", "LLVM ERROR", "toolrun:"):
            if text in output:
                return f"the session shows '{text}'{result.limit_note}"
        for text in DEV_EXPECTED:
            if f"\n{text}" not in output:
                return f"the session lacks '{text}'{result.limit_note}"
        if output.count("\nhello from FeatherOS C++") < 3:
            return f"hello-cpp did not run three times{result.limit_note}"
        if "validate: " not in output or ", 0 failed" not in output:
            return f"/opt/work/validate reported a failure{result.limit_note}"
        if "\nFAIL " in output:
            return f"/opt/work/validate has a FAIL line{result.limit_note}"
        for _, message in UI_PROJECTS:
            if f"\n{message}" not in output:
                return f"the session lacks '{message}'{result.limit_note}"
        self.image.unlink(missing_ok=True)
        self.pristine.unlink(missing_ok=True)
        return None


CLANGD_INPUT = "\n".join(
    [
        "sleep 2",
        "cd /opt/work/hello-cpp",
        'echo \'[{"directory":"/opt/work/hello-cpp","command":'
        '"/opt/bin/clang++ -c main.cpp -o main.o","file":"main.cpp"}]\''
        " > compile_commands.json",
        "/opt/dev/clangd --version",
        "/opt/dev/clangd --resource-dir=/opt/lib/clang/21 "
        "--check=/opt/work/hello-cpp/main.cpp",
        "rm compile_commands.json",
        f"echo {DEV_DONE}",
        "",
    ]
)


class UsbStickDevClangd(UsbStickDev):
    """DEV_STICK=1 CLANGD=1: clangd on the stick checks hello-cpp's main.cpp
    under its page ceiling."""

    build_environment = {
        "DEV_STICK": "1",
        "CLANGD": "1",
        "TOOLS_VERSION": "stick-dev-clangd-v1",
    }
    passed = "booted from the stick and ran clangd --check on hello-cpp"

    def Script(self, session):
        return [WaitFor("Storage: sda3: ext4"), *Lines(CLANGD_INPUT.encode())]

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        for text in ("toolrun:", "LLVM ERROR", "E["):
            if text in output:
                return f"the session shows '{text}'{result.limit_note}"
        for text in ("clangd version", "All checks completed, 0 errors"):
            if text not in output:
                return f"the session lacks '{text}'{result.limit_note}"
        self.image.unlink(missing_ok=True)
        self.pristine.unlink(missing_ok=True)
        return None


CRASH_FILE = "crash-1.txt"
CRASH_SAVED = f"hwreport: crash report {CRASH_FILE} on sda2"
CRASH_DONE = "crash checked"
CRASH_INPUT = f"""memtest overflow
sleep 4
cat /tmp/crash-saved
cat /proc/crashes
hwreport > /tmp/hw.txt
grep == /tmp/hw.txt
echo {CRASH_DONE}
"""
# What the saved crash report holds.
CRASH_PARTS = (
    "FeatherOS crash report",
    "== crashes",
    " memtest at ",
    "== faults",
    "KERN/USERFAULT pc 0x",
    "== dmesg (last 200 lines)",
    "== end",
)


class UsbStickCrash(UsbStick):
    """A program faults on the text-console stick. init's crash helper saves
    logs/crash-1.txt to the log partition without being asked and leaves the
    stick plugged in; /proc/crashes names the program, and a plain `hwreport`
    has the '== crashes' and '== faults' sections. The host reads the file."""

    passed = (
        "a fault was listed in /proc/crashes and hwreport, and init saved "
        f"logs/{CRASH_FILE} to the stick without ejecting it"
    )

    def Script(self, session):
        return [WaitFor("Storage: sda2: fat16"), *Lines(CRASH_INPUT.encode())]

    def Markers(self):
        return (PANIC_MARKER.encode(), f"\n{CRASH_DONE}".encode())

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        for line in (
            CRASH_SAVED,
            CRASH_FILE,
            CRASH_DONE,
            "== crashes",
            "== faults",
        ):
            if line not in output:
                return f"the session never printed '{line}'{result.limit_note}"
        if re.search(r"^crashes [1-9]\d*\r?$", output, re.MULTILINE) is None:
            return "/proc/crashes did not count the fault"
        if "ejected" in output:
            return "the crash helper ejected the stick"
        (log_first, log_end) = GptPartitions(self.image)[1]
        saved = Mtype(MtoolsSpec(self.image, log_first), f"logs/{CRASH_FILE}")
        if saved is None:
            return f"mtools cannot read logs/{CRASH_FILE}"
        text = saved.decode("utf-8", "replace")
        for part in CRASH_PARTS:
            if part not in text:
                return f"logs/{CRASH_FILE} lacks '{part}'"
        failure = FsckFat(self.image, log_first, log_end)
        if failure is None:
            self.image.unlink(missing_ok=True)
            self.pristine.unlink(missing_ok=True)
        return failure


def UsbStickPart(args):
    from smoke.cases.dev_perf import UsbStickDevPerf
    from smoke.cases.profile_stick import UsbStickProfile
    from smoke.cases.validate_quick import UsbStickValidateQuick

    part = os.environ.get("USB_STICK_PART") or "text"
    parts = {
        "text": UsbStick,
        "desktop": UsbStickDesktop,
        "tools": UsbStickTools,
        "clang": UsbStickClang,
        "dev": UsbStickDev,
        "devdesktop": UsbStickDevDesktop,
        "devclangd": UsbStickDevClangd,
        "devperf": UsbStickDevPerf,
        "validatequick": UsbStickValidateQuick,
        "profile": UsbStickProfile,
        "crash": UsbStickCrash,
    }
    if part not in parts:
        raise ValueError(
            "USB_STICK_PART must be text, desktop, tools, clang, dev, "
            "devdesktop, devclangd, devperf, validatequick, profile or crash, "
            f"not {part}"
        )
    return parts[part](args)
