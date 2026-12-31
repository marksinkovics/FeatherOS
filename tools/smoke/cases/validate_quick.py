import os
import re
import struct
import subprocess
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.dev_perf import UsbStickDevPerf
from smoke.cases.usb_stick import DEV_DONE
from smoke.disk_checks import FindE2fsprogs
from smoke.script import Lines, WaitFor

# A slow stick: 8 MB/s and about 7 ms per read, 1.5 MB/s and 7 ms per write.
SLOW_STICK = {
    "PERF_STICK_BPS": "8000000",
    "PERF_STICK_WBPS": "1500000",
    "PERF_STICK_IOPS": "150",
    "PERF_STICK_WIOPS": "150",
}
QUICK_LIMIT_SECONDS = 60
START = re.compile(
    r"^\[(\d+)/(\d+)\] (.+) \.\.\. \(total (\d+)s\)\r?$", re.MULTILINE
)
TOTAL = re.compile(r"^validate: .*, total (\d+) s\r?$", re.MULTILINE)
RESULT = re.compile(
    r"^(PASS|FAIL|SKIP|TIMEOUT) +(\d+)s +(.+?)\r?$", re.MULTILINE
)


def WriteWorkScript(image, name):
    """Writes this tree's tools/usb_projects/<name> (a script, or the files of
    a project) into /work of a reused stick image, which carries older ones."""
    with open(image, "rb") as file:
        file.seek(1024)
        entries = file.read(128 * 3)
    first_lba = struct.unpack_from("<Q", entries, 128 * 2 + 32)[0]
    script = Path(__file__).resolve().parents[2] / "usb_projects" / name
    if script.is_dir():
        commands = f"mkdir /work/{name}\n"
        for path in sorted(script.iterdir()):
            if path.is_file():
                commands += f"rm /work/{name}/{path.name}\n"
                commands += f"write {path} /work/{name}/{path.name}\n"
    else:
        commands = (
            f"rm /work/{name}\n"
            f"write {script} /work/{name}\n"
            f"sif /work/{name} mode 0100755\n"
        )
    with tempfile.NamedTemporaryFile("w", suffix=".cmd") as file:
        file.write(commands)
        file.flush()
        subprocess.run(
            [
                FindE2fsprogs("debugfs"),
                "-w",
                "-f",
                file.name,
                f"{image}?offset={first_lba * 512}",
            ],
            check=True,
            capture_output=True,
        )


class UsbStickValidateQuick(UsbStickDevPerf):
    """`/opt/work/validate quick` on the dev stick (throttled USB drive when
    PERF_STICK_IMAGE is set): every step prints its start line, the report
    file holds every step, and the whole run stays short."""

    passed = "ran validate quick on the stick with progress lines and a report"

    def QemuArguments(self):
        for name, value in SLOW_STICK.items():
            os.environ.setdefault(name, value)
        return super().QemuArguments()

    def Start(self):
        super().Start()
        if os.environ.get("PERF_STICK_IMAGE"):
            WriteWorkScript(self.image, "validate")

    def Script(self, session):
        lines = [
            "sleep 2",
            os.environ.get(
                "VALIDATE_COMMAND", "sudo /opt/work/validate quick"
            ),
            "cat /opt/work/validate-report.txt",
            f"echo {DEV_DONE}",
            "",
        ]
        return [
            WaitFor("Storage: sda3: ext4"),
            *Lines("\n".join(lines).encode()),
        ]

    def Check(self, result):
        output = result.output
        (Path(self.args.build_dir) / "validate-session.txt").write_text(output)
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        text = output
        if f"\n{DEV_DONE}" not in text:
            return f"the session did not finish{result.limit_note}"
        starts = START.findall(text)
        results = RESULT.findall(text)
        if len(starts) < 10 or len(results) < len(starts):
            return (
                f"{len(starts)} start lines and {len(results)} result lines"
                f"{result.limit_note}"
            )
        for word, _, name in results:
            if word in ("FAIL", "TIMEOUT"):
                return f"{word} {name}{result.limit_note}"
        if "validate: " not in text or ", 0 failed" not in text:
            return f"validate quick reported a failure{result.limit_note}"
        if "PATH=/bin:/sbin:/system:/opt/dev:/opt/bin" not in text:
            return f"validate did not add /opt to PATH{result.limit_note}"
        report = text.split("cat /opt/work/validate-report.txt", 1)[-1]
        if report.count("\n=== ") < len(starts) or "\nPASS " not in report:
            return f"the report file lacks steps{result.limit_note}"
        if (
            "slowest:" not in text
            or "first run reads the toolchain" not in text
        ):
            return f"no slowest steps or cold-read line{result.limit_note}"
        found = TOTAL.findall(text)
        total = int(found[-1]) if found else 10**6
        if total > QUICK_LIMIT_SECONDS:
            return f"quick took {total} s (limit {QUICK_LIMIT_SECONDS} s)"
        self.image.unlink(missing_ok=True)
        self.pristine.unlink(missing_ok=True)
        return None
