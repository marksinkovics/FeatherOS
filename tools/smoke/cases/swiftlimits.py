import os
from pathlib import Path

from smoke.boot import PANIC_MARKER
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
HELLO = SOURCES.parent.parent / "tools" / "usb_projects" / "hello-swift"
FILES = ("main", "Vec", "Shape", "Stats", "Format")

# (compile, link) page limits per scenario: the peak sampled by withpages plus
# 25 percent, rounded up to 16384 pages; docs/limits.md. SWIFT_LIMITS_PAGES
# (one number) and SWIFT_LIMITS_ONLY (a scenario name) are for measuring: the
# peaks are in the "withpages:" lines of the session.
LIMITS = {
    "hello": {"x86_64": (49152, 49152), "aarch64": (49152, 49152)},
    "hello_o": {"x86_64": (49152, 49152), "aarch64": (49152, 49152)},
    "five": {"x86_64": (49152, 49152), "aarch64": (49152, 49152)},
    "five_o": {"x86_64": (49152, 49152), "aarch64": (49152, 49152)},
}
OPTIMISATION = {
    "hello": "-Onone",
    "hello_o": "-O",
    "five": "-Onone",
    "five_o": "-O",
}


class SwiftLimits(SwiftFull):
    """swiftc-style whole-module compiles of the hello-swift sample and of a
    five-file module, -Onone and -O, each under its own page limits."""

    image_name = "swift-limits.img"
    timeout = 2400
    also_expected = (
        "hello from FeatherOS Swift",
        "sum of squares 1..10 = 385",
        *(SOURCES / "swiftlimits" / "expected.txt").read_text().splitlines(),
    )
    expected = "swift-limits-ok"
    passed = (
        "swift-frontend compiled the hello-swift sample and a five-file "
        "module at -Onone and -O within their page limits, ld.lld linked "
        "them and they ran"
    )

    def Scenarios(self):
        only = os.environ.get("SWIFT_LIMITS_ONLY")
        return [name for name in LIMITS if not only or name == only]

    def Stage(self, work, lib, triple):
        (work / "hello.swift").write_text((HELLO / "main.swift").read_text())
        for name in FILES:
            (work / f"{name}.swift").write_text(
                (SOURCES / "swiftlimits" / f"{name}.swift").read_text()
            )
        for name in LIMITS:
            hello = name.startswith("hello")
            sources = (
                "/opt/work/hello.swift"
                if hello
                else " ".join(f"/opt/work/{item}.swift" for item in FILES)
            )
            compile_response = (
                FULL_COMPILE_RESPONSE_FILE.replace(
                    "-c /opt/work/hello.swift", f"-c {sources}"
                )
                .replace("hello.o", f"{name}.o")
                .replace("-module-name hello", f"-module-name {name}")
                .replace("-Onone", OPTIMISATION[name])
                .format(triple=triple)
            )
            (work / f"{name}.rsp").write_text(compile_response)
            (lib / f"{name}.rsp").write_text(
                FULL_LINK_RESPONSE_FILE.replace("hello", name)
            )

    def Script(self, session):
        arch = self.args.arch
        override = Pages("SWIFT_LIMITS_PAGES", 0)[0]
        lines = ["sleep 2", "uptime"]
        for name in self.Scenarios():
            compile_pages, link_pages = LIMITS[name][arch]
            if override:
                compile_pages = link_pages = override
            lines += [
                f"echo scenario {name}",
                f"withpages {compile_pages} /opt/bin/swift-frontend "
                f"@/opt/work/{name}.rsp",
                "uptime",
                f"withpages {link_pages} /opt/bin/ld.lld @/opt/lib/{name}.rsp",
                "uptime",
                f"/opt/work/{name}",
            ]
        lines.append(f"echo {DONE}")
        return Lines(("\n".join(lines) + "\n").encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        scenarios = self.Scenarios()
        hellos = sum(name.startswith("hello") for name in scenarios)
        for text in (*self.also_expected, self.expected):
            wanted = (
                hellos
                if text.startswith(("hello", "sum"))
                else len(scenarios) - hellos
            )
            count = result.output.count(text)
            if count < wanted:
                return (
                    f"'{text}' printed {count} of {wanted} times"
                    f"{result.limit_note}"
                )
        return None
