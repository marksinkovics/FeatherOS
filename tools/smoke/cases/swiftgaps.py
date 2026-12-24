from pathlib import Path

from smoke.cases.swiftemb import (
    DONE,
    FULL_COMPILE_RESPONSE_FILE,
    FULL_LINK_RESPONSE_FILE,
    Pages,
    SwiftFull,
)
from smoke.cases.swiftinterop import SwiftGuiDevice
from smoke.script import Lines

SOURCES = Path(__file__).resolve().parents[3] / "tests" / "ondevice"

# Lowest passing withpages limits plus 5%: docs/plans/l4-swift-gaps.md.
GAPS_COMPILE_PAGES = {"x86_64": 48300, "aarch64": 46250}
GAPS_LINK_PAGES = {"x86_64": 52500, "aarch64": 68300}
PACKAGE_COMPILE_PAGES = {"x86_64": 48300, "aarch64": 46250}
PACKAGE_LINK_PAGES = {"x86_64": 52500, "aarch64": 68300}


class SwiftGaps(SwiftFull):
    """Regex literals and the implicit _Concurrency import."""

    expected = "swift-gaps-ok"
    also_expected = tuple(
        (SOURCES / "swiftgaps" / "expected.txt").read_text().splitlines()
    )
    compile_response = (
        FULL_COMPILE_RESPONSE_FILE.replace(
            "-module-name hello", "-module-name gaps"
        )
        + "-enable-bare-slash-regex\n"
    )
    compile_pages = GAPS_COMPILE_PAGES
    link_pages = GAPS_LINK_PAGES
    image_name = "swift-gaps.img"
    timeout = 900
    passed = (
        "swift-frontend compiled regex literals, async main, Task, actors "
        "and task groups with no explicit _Concurrency import, ld.lld "
        "linked it and it ran"
    )

    def Source(self):
        return (SOURCES / "swiftgaps" / "main.swift").read_text()


PACKAGE_FLAGS = (
    "-resource-dir /opt/lib/swift -runtime-compatibility-version none "
    "-disable-stack-protector -Onone -I /opt/swift -I /opt/lib/swift/full "
    "-I /opt/work -Xcc -I/opt/include -Xcc -ffreestanding "
    "-Xcc -D__featheros__ -module-cache-path /opt/work/mc\n"
)
APP_FILES = ("main", "format")


class SwiftPackage(SwiftFull):
    """A library module (wmo, -emit-module) and a two-file executable
    compiled one -primary-file at a time."""

    expected = "swift-package-ok"
    also_expected = tuple(
        (SOURCES / "swiftpackage" / "expected.txt").read_text().splitlines()
    )
    compile_pages = PACKAGE_COMPILE_PAGES
    link_pages = PACKAGE_LINK_PAGES
    image_name = "swift-package.img"
    timeout = 1200
    link_response = FULL_LINK_RESPONSE_FILE.replace(
        "/opt/work/hello.o",
        "/opt/work/main.o /opt/work/format.o /opt/work/Shapes.o",
    )
    passed = (
        "swift-frontend built a library module and a two-file executable "
        "that imports it (wmo library, per-file primary compiles), ld.lld "
        "linked them and the program ran"
    )

    def Source(self):
        return (SOURCES / "swiftpackage" / "main.swift").read_text()

    def Stage(self, work, lib, triple):
        directory = SOURCES / "swiftpackage"
        (work / "lib").mkdir()
        (work / "app").mkdir()
        files = sorted((directory / "lib").glob("*.swift"))
        for path in files:
            (work / "lib" / path.name).write_text(path.read_text())
        for name in APP_FILES:
            (work / "app" / f"{name}.swift").write_text(
                (directory / f"{name}.swift").read_text()
            )
        sources = " ".join(f"/opt/work/lib/{path.name}" for path in files)
        (work / "lib.rsp").write_text(
            f"-frontend -c {sources} -o /opt/work/Shapes.o -target {triple}\n"
            "-wmo -parse-as-library -module-name Shapes "
            "-emit-module-path /opt/work/Shapes.swiftmodule " + PACKAGE_FLAGS
        )
        for name in APP_FILES:
            others = " ".join(
                f"/opt/work/app/{other}.swift"
                for other in APP_FILES
                if other != name
            )
            (work / f"{name}.rsp").write_text(
                f"-frontend -c -primary-file /opt/work/app/{name}.swift "
                f"{others} -o /opt/work/{name}.o -target {triple} "
                "-module-name app " + PACKAGE_FLAGS
            )

    def Script(self, session):
        arch = self.args.arch
        lines = ["sleep 2", "uptime"]
        for pages in Pages(
            "SWIFT_EMB_COMPILE_PAGES", self.compile_pages[arch]
        ):
            for step in ("lib", *APP_FILES):
                lines += [
                    f"echo compile-limit {step} {pages}",
                    f"withpages {pages} /opt/bin/swift-frontend "
                    f"@/opt/work/{step}.rsp",
                    "uptime",
                ]
        for pages in Pages("SWIFT_EMB_LINK_PAGES", self.link_pages[arch]):
            lines += [
                f"echo link-limit {pages}",
                f"withpages {pages} /opt/bin/ld.lld @/opt/lib/link.rsp",
                "uptime",
            ]
        lines += ["/opt/work/hello", f"echo {DONE}"]
        return Lines(("\n".join(lines) + "\n").encode())


# Measured floor plus 5%: docs/plans/l4-swift-gaps.md.
TOOLKIT_COMPILE_PAGES = {"x86_64": 84600, "aarch64": 81800}
TOOLKIT_LINK_PAGES = {"x86_64": 82000, "aarch64": 84200}


class SwiftToolkitDirect(SwiftGuiDevice):
    """The window program calls the toolkit's classes from Swift, with no
    application-level shim."""

    directory = "swifttoolkit"
    window = "swift_toolkit"
    compile_pages = TOOLKIT_COMPILE_PAGES
    link_pages = TOOLKIT_LINK_PAGES
    image_name = "swift-toolkit-direct.img"
    passed = (
        "swift-frontend compiled a Swift window program that calls the "
        "toolkit's classes directly on the device, ld.lld linked it and "
        "uitest drove it under the desktop"
    )
