import re
import shutil
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.swiftemb import DONE, FULL_COMPILE_RESPONSE_FILE, SwiftFull
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
UI_PROJECT = TOOLS / "usb_projects" / "hello-ui-swift"
HELLO_PROJECT = TOOLS / "usb_projects" / "hello-swift"
BROKEN = 'let broken: Int = "text"\n'
PROJECTS = ("hello-swift", "hello-ui-swift")
# swift-frontend's -typecheck peak (withpages) plus 25 percent is the page
# limit of the toolchain disk's link; docs/limits.md.
PEAK_PAGES = 98304
MEASURE = f"withpages {PEAK_PAGES} /opt/bin/swift-frontend @typecheck.rsp"


class SwiftDiag(SwiftFull):
    """swift-frontend -typecheck of the hello-swift and hello-ui-swift
    projects with a deliberate error, run by swiftdiag_probe through the
    editor's checker."""

    image_name = "swift-diag.img"
    timeout = 3600
    dev_ux = True
    cxx = True
    user_sdk = True
    expected = "swiftdiag-ok"
    passed = (
        "swiftdiag_probe type-checked the hello-swift and hello-ui-swift "
        "projects with swift-frontend on the device, parsed the deliberate "
        "error and answered a go-to-definition query"
    )

    def Stage(self, work, lib, triple):
        hello = work / "hello-swift"
        hello.mkdir()
        (hello / "main.swift").write_text(
            (HELLO_PROJECT / "main.swift").read_text() + BROKEN
        )
        response = FULL_COMPILE_RESPONSE_FILE.format(triple=triple).replace(
            "-c /opt/work/hello.swift", "-c main.swift"
        )
        (hello / "compile.rsp").write_text(response)
        (hello / "typecheck.rsp").write_text(
            response.replace(
                "-c main.swift\n-o /opt/work/hello.o", "-typecheck main.swift"
            )
            .replace("-c main.swift", "-typecheck main.swift")
            .replace("-o /opt/work/hello.o ", "")
        )
        ui = work / "hello-ui-swift"
        ui.mkdir()
        for name in (
            "main.swift",
            "compile.rsp",
            "toolkit.h",
            "module.modulemap",
            "Toolkit.apinotes",
        ):
            shutil.copy(UI_PROJECT / name, ui / name)
        with open(ui / "main.swift", "a") as handle:
            handle.write("\n" + BROKEN)
        compile = (UI_PROJECT / "compile.rsp").read_text()
        (ui / "typecheck.rsp").write_text(
            compile.replace(
                "-c main.swift -o build/hello.o", "-typecheck main.swift"
            ).replace(" -g\n", "\n")
        )
        (work / "mc").mkdir()
        (work / ".swift-module-cache").mkdir()

    def Script(self, session):
        lines = ["sleep 2", "uptime"]
        for name in PROJECTS:
            directory = f"/opt/work/{name}"
            line = self.Query(name)
            peak = name == "hello-swift"
            lines += [
                f"echo project {name}",
                f"cd {directory}",
                *([MEASURE] if peak else []),
                f"swiftdiag_probe {directory} compile.rsp main.swift {line}",
            ]
        lines.append(f"echo {DONE}")
        return Lines(("\n".join(lines) + "\n").encode())

    def Query(self, name):
        # A use of a declared name: its line and column in the source.
        hello = name == "hello-swift"
        path = (HELLO_PROJECT if hello else UI_PROJECT) / "main.swift"
        pattern = r"\bwords\.joined" if hello else r"\(name\)"
        for number, row in enumerate(path.read_text().splitlines(), 1):
            found = re.search(pattern, row)
            if found:
                column = found.start() + (1 if hello else 2)
                return f"{number} {column}"
        raise SystemExit(f"no query position in {path}")

    def Check(self, result):
        wanted = len(PROJECTS)
        note = result.limit_note
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{note}"
        count = result.output.count(self.expected)
        if count < wanted:
            return f"'{self.expected}' printed {count} of {wanted} times{note}"
        broken = result.output.count("cannot convert value of type")
        if broken < wanted:
            return f"the broken line was reported {broken} times{note}"
        return None
