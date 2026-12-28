import os
import re
import shutil
import subprocess
import time
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.usb_stick import DEV_DONE, UsbStickDev
from smoke.script import Lines, WaitFor

MARK = "devperf-mark"
# The throttle models a USB 3 stick that streams at about 35 MB/s. An
# operation limit also slows the firmware's boot reads: off by default.
STICK_BYTES_PER_SECOND = 35_000_000
STICK_OPERATIONS_PER_SECOND = 0
STEPS = (
    ("ui-swift first build", "/opt/work/hello-ui-swift", "ninja"),
    (
        "ui-swift second build",
        "/opt/work/hello-ui-swift",
        "rm hello hello.o;;ninja",
    ),
    ("hello-swift make", "/opt/work/hello-swift", "make"),
    ("hello-cpp make", "/opt/work/hello-cpp", "make"),
)


def Steps():
    chosen = os.environ.get("DEVPERF_STEPS")
    if not chosen:
        return STEPS
    return tuple(STEPS[int(index)] for index in chosen.split(","))


EVENT = re.compile(r"^event (\w+) (\d+) (\d+) (\d+)\r?$", re.MULTILINE)
READ_SIZE = re.compile(r"^readsize (\d+) (\d+)\r?$", re.MULTILINE)
WRITE_SIZE = re.compile(r"^writesize (\d+) (\d+)\r?$", re.MULTILINE)
CACHE = re.compile(r"^cache ((?:\d+ ?){7})\r?$", re.MULTILINE)
SYSCALL = re.compile(r"^syscall (\d+) (\d+) (\d+)\r?$", re.MULTILINE)
WSRC = re.compile(r"^wsrc (\S+) (\d+) (\d+) (\d+) (\d+)\r?$", re.MULTILINE)
WCALL = re.compile(r"^wcall (\S+) (\d+) (\d+)\r?$", re.MULTILINE)
FREQ = re.compile(r"^freq (\d+)\r?$", re.MULTILINE)


def Snapshots(output):
    pieces = re.split(rf"\n{MARK} (\d+)\r?\n", output)
    result = {}
    for index in range(1, len(pieces) - 1, 2):
        text = pieces[index + 1]
        text = text.split(f"\n{MARK}")[0]
        freq = FREQ.search(text)
        cache = CACHE.search(text)
        result[int(pieces[index])] = {
            "freq": int(freq.group(1)) if freq else 0,
            "event": {
                name: (int(a), int(b), int(c))
                for name, a, b, c in EVENT.findall(text)
            },
            "sizes": {int(a): int(b) for a, b in READ_SIZE.findall(text)},
            "wsizes": {int(a): int(b) for a, b in WRITE_SIZE.findall(text)},
            "cache": [int(x) for x in cache.group(1).split()] if cache else [],
            "wsrc": {
                (n, int(a), int(b)): (int(c), int(d))
                for n, a, b, c, d in WSRC.findall(text)
            },
            "wcall": {(n, int(a)): int(b) for n, a, b in WCALL.findall(text)},
            "syscall": {
                int(a): (int(b), int(c)) for a, b, c in SYSCALL.findall(text)
            },
        }
    return result


def WriteProblems(marks):
    """Writes must reach the stick in large commands: 512-byte kernel chunks
    once made 39 000 4 KiB writes for 20 MB of file data."""
    problems = []
    steps = Steps()
    for number in range(1, len(steps) + 1):
        if number not in marks or number - 1 not in marks:
            continue
        wrote = marks[number]["event"].get("disk_write", (0, 0, 0))
        base = marks[number - 1]["event"].get("disk_write", (0, 0, 0))
        commands = wrote[0] - base[0]
        bytes_written = (wrote[2] - base[2]) * 512
        if (
            bytes_written > 4_000_000
            and bytes_written // max(commands, 1) < 8192
        ):
            problems.append(
                f"{steps[number - 1][0]}: {commands} writes for "
                f"{bytes_written} bytes"
            )
    return problems


def Report(marks):
    lines = []
    steps = Steps()
    for number in range(1, len(steps) + 1):
        if number not in marks or number - 1 not in marks:
            continue
        before, after = marks[number - 1], marks[number]
        read = after["event"].get("disk_read", (0, 0, 0))
        base = before["event"].get("disk_read", (0, 0, 0))
        reads = read[0] - base[0]
        ticks = read[1] - base[1]
        sectors = read[2] - base[2]
        seconds = ticks / max(after["freq"], 1)
        sizes = {
            size: count - before["sizes"].get(size, 0)
            for size, count in after["sizes"].items()
            if count != before["sizes"].get(size, 0)
        }
        wrote = after["event"].get("disk_write", (0, 0, 0))
        wbase = before["event"].get("disk_write", (0, 0, 0))
        wsizes = {
            size: count - before["wsizes"].get(size, 0)
            for size, count in after["wsizes"].items()
            if count != before["wsizes"].get(size, 0)
        }
        cache = [
            a - b for a, b in zip(after["cache"][2:], before["cache"][2:])
        ]
        for key, (count, sectors) in sorted(
            after["wsrc"].items(), key=lambda item: -item[1][1]
        ):
            old = before["wsrc"].get(key, (0, 0))
            if count != old[0]:
                lines.append(
                    f"DEVPERF-SRC {steps[number - 1][0]}: {key[0]} syscall "
                    f"{key[1]} write<={key[2]}: {count - old[0]} writes, "
                    f"{(sectors - old[1]) * 512} bytes"
                )
        for key, count in sorted(after["wcall"].items()):
            old = before["wcall"].get(key, 0)
            if count != old:
                lines.append(
                    f"DEVPERF-CALL {steps[number - 1][0]}: {key[0]} "
                    f"write<={key[1]}: {count - old} calls"
                )
        lines.append(
            f"DEVPERF {steps[number - 1][0]}: {reads} reads, "
            f"{sectors * 512 / 1e6:.1f} MB, {seconds:.1f} s in disk, "
            f"sizes(sectors:count) {sorted(sizes.items())}, "
            f"writes {wrote[0] - wbase[0]}, "
            f"{(wrote[2] - wbase[2]) * 512 / 1e6:.1f} MB, "
            f"{(wrote[1] - wbase[1]) / max(after['freq'], 1):.1f} s, "
            f"sizes {sorted(wsizes.items())}; "
            f"cache pages {after['cache'][:2]} hits/misses/bypass/evict/"
            f"reclaim {cache}"
        )
    return "\n".join(lines)


class UsbStickDevPerf(UsbStickDev):
    """The dev stick (PERF_STICK_IMAGE: an image built with DEV_STICK=1,
    whose kernel and initramfs are replaced by this tree's) on a throttled
    USB drive; builds hello-ui-swift twice, hello-swift and hello-cpp and
    prints the disk counters of each build."""

    timeout = 7200
    build_environment = {"DEV_STICK": "1", "TOOLS_VERSION": "stick-dev-v1"}
    passed = "built the Swift and C++ samples on a throttled USB stick"

    saved = 0.0

    def Start(self):
        base = os.environ.get("PERF_STICK_IMAGE")
        if not base:
            super().Start()
            return
        shutil.copyfile(base, self.image)
        env = {**os.environ, "MTOOLS_SKIP_CHECK": "1"}
        esp = f"{self.image}@@1048576"
        config = subprocess.run(
            ["mtype", "-i", esp, "::limine.conf"],
            check=True,
            env=env,
            capture_output=True,
            text=True,
        ).stdout
        config = config.replace("timeout: 5", "timeout: 1").replace(
            "default_entry: 1", f"default_entry: {self.entry}"
        )
        scratch = Path(self.image).with_name("devperf-limine.conf")
        scratch.write_text(config)
        subprocess.run(
            ["mcopy", "-o", "-i", esp, str(scratch), "::limine.conf"],
            check=True,
            env=env,
        )
        scratch.unlink()
        for name in ("kernel.elf", "initramfs.tar"):
            subprocess.run(
                [
                    "mcopy",
                    "-o",
                    "-i",
                    esp,
                    str(Path(self.args.build_dir) / name),
                    "::",
                ],
                check=True,
                env=env,
            )

    def QemuArguments(self):
        rate = int(os.environ.get("PERF_STICK_BPS", STICK_BYTES_PER_SECOND))
        operations = int(
            os.environ.get("PERF_STICK_IOPS", STICK_OPERATIONS_PER_SECOND)
        )
        write_rate = int(os.environ.get("PERF_STICK_WBPS", rate))
        throttle = f",throttling.bps-read={rate}" if rate else ""
        if write_rate:
            throttle += f",throttling.bps-write={write_rate}"
        if operations:
            throttle += f",throttling.iops-read={operations}"
        write_operations = int(os.environ.get("PERF_STICK_WIOPS", 0))
        if write_operations:
            throttle += f",throttling.iops-write={write_operations}"
        return [
            "-device",
            "qemu-xhci,id=xhci",
            "-drive",
            f"if=none,id=stick,file={self.image},format=raw{throttle}",
            "-device",
            "usb-storage,bus=xhci.0,drive=stick,removable=on,bootindex=0",
        ]

    def OnOutput(self, session, output):
        now = time.monotonic()
        if now - self.saved >= 5:
            self.saved = now
            (Path(self.args.build_dir) / "devperf-live.txt").write_bytes(
                output
            )

    def OnIdle(self, session, output):
        (Path(self.args.build_dir) / "devperf-live.txt").write_bytes(output)

    def Script(self, session):
        lines = ["sleep 2", f"echo {MARK} 0", "cat /proc/perf"]
        for number, (_, directory, commands) in enumerate(Steps(), 1):
            lines.append(f"cd {directory}")
            lines.extend(commands.split(";;"))
            lines.extend([f"echo {MARK} {number}", "cat /proc/perf"])
        lines.extend([f"echo {DEV_DONE}", ""])
        return [
            WaitFor("Storage: sda3: ext4"),
            *Lines("\n".join(lines).encode()),
        ]

    def Check(self, result):
        output = result.output
        marks = Snapshots(output)
        report = Report(marks)
        print(report)
        report_path = Path(self.args.build_dir) / "devperf-report.txt"
        report_path.write_text(report + "\n")
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        for text in ("error:", "ld.lld: error", "LLVM ERROR", "toolrun:"):
            if text in output:
                return f"the session shows '{text}'{result.limit_note}"
        if f"\n{DEV_DONE}" not in output:
            return f"the session did not finish{result.limit_note}"
        problems = WriteProblems(marks)
        if problems:
            return "small disk writes: " + "; ".join(problems)
        return None
