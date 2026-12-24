import os
import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

SAMPLE = re.compile(r"^entropytest: sample ([0-9a-f]{32})\r?$", re.MULTILINE)
SOURCES = re.compile(r"^sources ([a-z,\-]+)\r?$", re.MULTILINE)
MIXED = re.compile(r"^mixed ([a-z,\-]+)\r?$", re.MULTILINE)


class Entropy(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "getrandom, /dev/urandom, /dev/random and arc4random are random; "
        "/proc/entropy names virtio-rng"
    )

    def Script(self, session):
        return Lines(
            b"entropytest\nsocktest\ncat /proc/clock\necho entropy-done\n"
        )

    def Markers(self):
        return (b"\nentropy-done", PANIC_MARKER.encode())

    def Check(self, result):
        output = result.output
        failed = re.findall(
            r"^(?:entropytest|socktest): FAIL .*$", output, re.MULTILINE
        )
        if failed:
            return f"entropytest: {failed}"
        if "socktest: ok" not in output:
            return f"socktest did not finish{result.limit_note}"
        if "entropytest: ok" not in output:
            return f"entropytest did not finish{result.limit_note}"
        boot = re.search(r"Entropy: sources ([a-z,\-]+), (\d+) bits", output)
        if boot is None or "virtio-rng" not in boot.group(1):
            return "the boot log has no 'Entropy: sources ... virtio-rng' line"
        sources = SOURCES.search(output)
        mixed = MIXED.search(output)
        if sources is None or "virtio-rng" not in sources.group(1):
            return "/proc/entropy does not credit virtio-rng"
        if mixed is None or not {"jitter", "rtc", "timing"} <= set(
            mixed.group(1).split(",")
        ):
            return (
                "/proc/entropy does not list jitter, rtc and timing as mixed"
            )
        for line in ("quality strong", "seeded 1", "source rtc", "rtc utc"):
            if line not in output:
                return f"missing output: {line}"
        sample = SAMPLE.search(output)
        if sample is None:
            return "entropytest printed no sample"
        # Two boots must not repeat: the last sample of this architecture
        # is kept in the build folder.
        path = os.path.join(self.args.build_dir, "entropy-sample.txt")
        try:
            with open(path) as previous:
                if previous.read().strip() == sample.group(1):
                    return "two boots printed the same random sample"
        except OSError:
            pass
        with open(path, "w") as record:
            record.write(sample.group(1) + "\n")
        return None
