import json
import os
import re
import shutil
import struct
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.script import Lines

VERSION = "swiftplugin-disk-v1"
DONE = "swiftplugin-done"
MODULE = "macroplugin"
LOCATION = {
    "fileID": "Test/t.swift",
    "fileName": "t.swift",
    "offset": 0,
    "line": 1,
    "column": 1,
}


def Frame(message):
    payload = json.dumps(message, separators=(",", ":")).encode()
    return struct.pack("<Q", len(payload)) + payload


def Messages(count):
    stringify = {
        "expandFreestandingMacro": {
            "macro": {
                "moduleName": MODULE,
                "typeName": "StringifyMacro",
                "name": "stringify",
            },
            "macroRole": "expression",
            "discriminator": "$s1",
            "syntax": {
                "kind": "expression",
                "source": "#stringify(width + 2)",
                "location": LOCATION,
            },
        }
    }
    member = {
        "expandAttachedMacro": {
            "macro": {
                "moduleName": MODULE,
                "typeName": "AddDescriptionMacro",
                "name": "AddDescription",
            },
            "macroRole": "member",
            "discriminator": "$s2",
            "attributeSyntax": {
                "kind": "attribute",
                "source": "@AddDescription",
                "location": LOCATION,
            },
            "declSyntax": {
                "kind": "declaration",
                "source": "struct Widget {\n}",
                "location": LOCATION,
            },
        }
    }
    missing = {
        "expandFreestandingMacro": {
            "macro": {
                "moduleName": MODULE,
                "typeName": "NoSuchMacro",
                "name": "nosuch",
            },
            "macroRole": "expression",
            "discriminator": "$s3",
            "syntax": {
                "kind": "expression",
                "source": "#nosuch()",
                "location": LOCATION,
            },
        }
    }
    messages = [{"getCapability": {"capability": {"protocolVersion": 8}}}]
    messages += [stringify] * count
    messages += [member, missing]
    return b"".join(Frame(message) for message in messages)


EXPECTED = (
    re.compile(r'"getCapabilityResult"'),
    re.compile(r'\(width \+ 2, \\?"width \+ 2\\?"\)'),
    re.compile(r'var macroDescription: String \{\\n\s*\\"Widget\\"'),
    re.compile(r"could not be found"),
)


class SwiftPlugin(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "the swift-syntax macro plugin answered the handshake, a freestanding "
        "and an attached expansion, and an unknown macro on the toolchain disk"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "swiftplugin.img"
        self.staging = None
        # SWIFT_PLUGIN_PAGES and SWIFT_PLUGIN_MESSAGES are for measuring
        # (docs/plans/l4-plugin.md); the matrix sets neither.
        self.pages = int(os.environ.get("SWIFT_PLUGIN_PAGES", "262144"))
        self.count = int(os.environ.get("SWIFT_PLUGIN_MESSAGES", "1"))

    def Start(self):
        plugin = (
            Path(self.args.build_dir)
            / "programs"
            / (f"{MODULE}-{self.args.arch}.elf")
        )
        if not plugin.is_file():
            raise SkipCase(
                f"{plugin} is missing: "
                "run ./build.sh --arch <arch> swift-syntax"
            )
        self.staging = Path(tempfile.mkdtemp(prefix="swiftplugin-staging-"))
        work = self.staging / "work"
        work.mkdir()
        (work / "in.bin").write_bytes(Messages(self.count))
        bin_dir = self.staging / "bin"
        bin_dir.mkdir()
        shutil.copyfile(plugin, bin_dir / MODULE)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            staging=self.staging,
            size_mib=max(128, plugin.stat().st_size // (1024 * 1024) * 2 + 32),
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        if self.staging is not None:
            shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = [
            "sleep 2",
            "date",
            f"withpages {self.pages} /opt/bin/{MODULE} < /opt/work/in.bin"
            " > /opt/work/out.bin 2> /opt/work/err.txt",
            "date",
            "cat /opt/work/err.txt",
            "cat /opt/work/out.bin",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        missing = [
            pattern.pattern
            for pattern in EXPECTED
            if pattern.search(text) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
