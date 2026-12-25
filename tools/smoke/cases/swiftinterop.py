import re
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.app import GUI_SCRIPT, GUI_SCRIPT_PATH
from smoke.cases.swiftemb import (
    DONE,
    ERRORS,
    FULL_COMPILE_RESPONSE_FILE,
    FULL_LINK_RESPONSE_FILE,
    Pages,
    SwiftFull,
)
from smoke.script import Lines

SOURCES = Path(__file__).resolve().parents[3] / "tests" / "ondevice"

# The host build's flags (src/user/CMakeLists.txt, the CXX full-Swift programs)
# with the paths of the toolchain disk. The libc++ module map sits at
# /swift-cxx, its headers at /include/c++.
CXX_FLAGS = """-Xcc -nostdinc++ -Xcc -isystem/opt/include/c++ -I /opt/swift-cxx
-Xcc -fmodule-map-file=/opt/lib/swift/embedded/libcxxshim.modulemap
-cxx-interoperability-mode=default -Xcc -std=gnu++23 -Xcc -fno-exceptions
-Xcc -fno-rtti -I /opt/work/cxx
-disable-autolink-library swiftCxx -disable-autolink-library swiftCxxStdlib
"""
CXX_ARCHIVES = (
    "/opt/lib/swift-full/libfeatheros_swift_full_cxx.a "
    "/opt/lib/swift-full/libfeatheros_swift_full_cxx_stdlib.a\n"
)
# Measured floor plus 5%: see docs/plans/l4-swift-s4.md.
COMPILE_PAGES = {"x86_64": 65536, "aarch64": 65536}
LINK_PAGES = {"x86_64": 49152, "aarch64": 49152}
GUI_COMPILE_PAGES = {"x86_64": 65536, "aarch64": 81920}
GUI_LINK_PAGES = {"x86_64": 98304, "aarch64": 98304}


class SwiftInterop(SwiftFull):
    """swift-frontend compiles a Swift program that calls C++ headers."""

    directory = "swiftinterop"
    cxx = True
    timeout = 1800
    compile_pages = COMPILE_PAGES
    link_pages = LINK_PAGES
    image_name = "swift-interop.img"
    extra_link = ""
    passed = (
        "swift-frontend compiled a Swift program with C++ interoperability "
        "on the device, ld.lld linked it and it ran"
    )

    def __init__(self, args):
        super().__init__(args)
        arch = args.arch
        self.compile_response = (
            FULL_COMPILE_RESPONSE_FILE.replace("-parse-as-library ", "")
            .replace("-module-cache-path", CXX_FLAGS + "-module-cache-path")
            .replace(
                "-Xcc -D__featheros__",
                f"-Xcc -D__featheros__ -Xcc -DARCH_{arch}",
            )
        )
        self.link_response = FULL_LINK_RESPONSE_FILE.replace(
            "--start-group\n",
            "--start-group\n" + CXX_ARCHIVES + self.extra_link,
        )

    def BuildLines(self):
        lines = ["sleep 2", "uptime"]
        arch = self.args.arch
        compile_pages = Pages(
            "SWIFT_EMB_COMPILE_PAGES", self.compile_pages[arch]
        )
        for number, pages in enumerate(compile_pages):
            lines += [
                f"echo compile-limit {pages}",
                f"withpages {pages} /opt/bin/swift-frontend "
                f"@/opt/work/s{number}.rsp",
                "uptime",
            ]
        for pages in Pages("SWIFT_EMB_LINK_PAGES", self.link_pages[arch]):
            lines += [
                f"echo link-limit {pages}",
                f"withpages {pages} /opt/bin/ld.lld @/opt/lib/link.rsp",
                "uptime",
            ]
        return lines

    def Script(self, session):
        lines = self.BuildLines() + ["/opt/work/hello", f"echo {DONE}"]
        return Lines(("\n".join(lines) + "\n").encode())

    def Source(self):
        return (SOURCES / self.directory / "main.swift").read_text()

    def Stage(self, work, lib, triple):
        # A module cache per attempt, so that each compile of a sweep starts
        # cold (the shell's rm removes no directories).
        for number in range(8):
            (work / f"s{number}.rsp").write_text(
                (work / "s.rsp")
                .read_text()
                .replace("/opt/work/mc", f"/opt/work/mc{number}")
            )
        cxx = work / "cxx"
        cxx.mkdir()
        for path in (SOURCES / self.directory).iterdir():
            if path.suffix in (".h", ".modulemap", ".apinotes"):
                (cxx / path.name).write_text(path.read_text())


class SwiftInteropRun(SwiftInterop):
    expected = "swift-interop-ok"
    also_expected = tuple(
        (SOURCES / "swiftinterop" / "expected.txt").read_text().splitlines()
    )


class SwiftGuiDevice(SwiftInterop):
    """The same, then the program runs as a window under the desktop."""

    directory = "swiftgui"
    window = "swift_gui"
    user_sdk = True
    compile_pages = GUI_COMPILE_PAGES
    link_pages = GUI_LINK_PAGES
    image_name = "swift-gui-device.img"
    extra_link = "/opt/lib/libfeatheros_user.a\n"
    passed = (
        "swift-frontend compiled a Swift window program against the toolkit "
        "on the device, ld.lld linked it and uitest drove it under the desktop"
    )

    def Script(self, session):
        lines = self.BuildLines()
        lines += [
            f'echo "{line}" {">>" if number else ">"} {GUI_SCRIPT_PATH}'
            for number, line in enumerate(GUI_SCRIPT)
        ]
        lines += [
            "compositor --log --dev --start /opt/work/hello "
            f'--start-role tester "uitest --script {GUI_SCRIPT_PATH}"',
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(GUI_SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        text = result.output
        missing = [
            pattern
            for pattern in (
                rf'Window "{self.window}"',
                r'Label "Clicked 0 times"',
                r'Label "Clicked 1 times"',
                rf"^uitest: \[{len(GUI_SCRIPT)}\] exit 0",
            )
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
