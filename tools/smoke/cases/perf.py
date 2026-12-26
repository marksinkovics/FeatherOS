import os
import re

from smoke.boot import PANIC_MARKER
from smoke.cases.clangxx import ERRORS, EXPECTED, Clangxx
from smoke.script import Lines

DONE = "perf-done"
MARK = "perf-mark"
# Marks 0..4 are read between the steps below.
STEPS = ("version", "compile", "compile-again", "link")
# Bounds are the measured values plus 10 % (docs/plans/ondevice-perf.md);
# clang needs about 29,000 pages for a C++ file.
PAGES = {"x86_64": 31000, "aarch64": 29500}
# Device reads of the cold `clang++ --version`: measured plus 15 percent.
COLD_LOAD_READS = {"x86_64": 1700, "aarch64": 1600}
# On a USB stick (PERF_USB), measured: 109-179 reads for the second compile,
# 484-630 for the first, 535-540 for the link, 0.8-8 ms per read. Before
# read-ahead and quick polling: 2139 link reads, 27 ms per read when polled.
SECOND_COMPILE_READS = 300
LINK_READS = 900
USB_READ_MILLISECONDS = 15
LINE = re.compile(
    r"^(freq|now|syscall|event) ([\w]+)(?: (\d+))?(?: (\d+))?(?: (\d+))?\r?$",
    re.MULTILINE,
)


def Snapshots(output):
    """The /proc/perf dumps of a session: {mark: {key: [numbers]}} with keys
    freq, now, "syscall N" and "event NAME"."""
    pieces = re.split(rf"\n{MARK} (\d+)\r?\n", output)
    result = {}
    for index in range(1, len(pieces) - 1, 2):
        values = {}
        for kind, name, *numbers in LINE.findall(pieces[index + 1]):
            numbers = [int(item) for item in numbers if item]
            if kind in ("freq", "now"):
                values[kind] = [int(name)]
            else:
                values[f"{kind} {name}"] = numbers
        result[int(pieces[index])] = values
    return result


class Perf(Clangxx):
    passed = (
        "clang++ started and compiled a C++ file inside the page and time "
        "bounds, and the linked program ran"
    )

    def __init__(self, args):
        super().__init__(args)
        self.cold_reads = COLD_LOAD_READS[args.arch]
        self.pages = int(os.environ.get("PERF_PAGES", PAGES[args.arch]))
        self.link_pages = self.pages
        self.expected = EXPECTED

    def QemuArguments(self):
        if not os.environ.get("PERF_USB"):
            return super().QemuArguments()
        return [
            "-device",
            "qemu-xhci,id=xhci",
            "-drive",
            f"if=none,id=toolchain_disk,file={self.image},format=raw",
            "-device",
            "usb-storage,bus=xhci.0,drive=toolchain_disk",
        ]

    def Script(self, session):
        pages = self.pages
        lines = [
            "sleep 2",
            f"echo {MARK} 0",
            "cat /proc/perf",
            f"withpages {pages} /opt/bin/clang++ --version",
            f"echo {MARK} 1",
            "cat /proc/perf",
            f"withpages {pages} /opt/bin/clang++ @/opt/work/c.rsp",
            f"echo {MARK} 2",
            "cat /proc/perf",
            f"withpages {pages} /opt/bin/clang++ @/opt/work/c.rsp",
            f"echo {MARK} 3",
            "cat /proc/perf",
            f"withpages {pages} /opt/bin/ld.lld @/opt/lib/link.rsp",
            "/opt/work/hello",
            f"echo {MARK} 4",
            "cat /proc/perf",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        if self.expected not in result.output:
            return (
                f"the program printed no '{self.expected}'{result.limit_note}"
            )
        marks = Snapshots(result.output)
        if 0 in marks and 1 in marks:
            before = marks[0].get("event disk_read", [0])[0]
            reads = marks[1].get("event disk_read", [0])[0] - before
            if reads > self.cold_reads:
                return (
                    f"loading clang cold took {reads} disk reads (bound "
                    f"{self.cold_reads}){result.limit_note}"
                )
        if os.environ.get("PERF_USB") and all(
            index in marks for index in range(5)
        ):
            return self.CheckUsb(marks, result.limit_note)
        return None

    def CheckUsb(self, marks, note):
        def Events(first, last, index):
            read = "event disk_read"
            return (
                marks[last].get(read, [0, 0, 0])[index]
                - marks[first].get(read, [0, 0, 0])[index]
            )

        total = Events(0, 4, 0)
        milliseconds = (
            Events(0, 4, 1) * 1000 / marks[0]["freq"][0] / max(total, 1)
        )
        first = Events(1, 2, 0)
        again = Events(2, 3, 0)
        link = Events(3, 4, 0)
        if again > SECOND_COMPILE_READS or again * 2 > first:
            return (
                f"the second compile made {again} device reads, the first "
                f"{first} (bound {SECOND_COMPILE_READS}){note}"
            )
        if link > LINK_READS:
            return (
                f"the link made {link} device reads (bound {LINK_READS}){note}"
            )
        if milliseconds > USB_READ_MILLISECONDS:
            return (
                f"a device read took {milliseconds:.1f} ms on average (bound "
                f"{USB_READ_MILLISECONDS}){note}"
            )
        return None
