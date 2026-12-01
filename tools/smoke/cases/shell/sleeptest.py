import re

from smoke.cases.shell.part import Part
from smoke.script import Lines

KINDS = ("nanosleep", "poll", "cond")
WAITS = (1, 3, 7, 10, 20)
LINE = re.compile(
    r"^sleeptest: (\w+) (\d+) ms n (\d+) late_us median (\d+) p95 (\d+) "
    r"max (\d+) early (\d+)\r?$",
    re.MULTILINE,
)


def Check(result):
    # Back to back and after a random delay, for every kind and wait. The
    # lateness is not checked here: a wait may end early only if it is a bug.
    found = LINE.findall(result.output)
    expected = [
        f"{kind}{suffix}"
        for kind in KINDS
        for _ in WAITS
        for suffix in ("", "_random")
    ]
    if [line[0] for line in found] != expected:
        return f"sleeptest printed the lines {[line[0] for line in found]}"
    early = [line for line in found if line[6] != "0"]
    if early:
        return f"sleeptest: waits ended early: {early}"
    for _, _, count, median, p95, worst, _ in found:
        if not (int(count) == 10 and int(median) <= int(p95) <= int(worst)):
            return (
                f"sleeptest: inconsistent line {count} {median} {p95} {worst}"
            )
    return None


PART = Part(
    Lines(b"sleeptest --quick\nsleeptest -h\nsleeptest nothing\n"),
    (
        "sleeptest: done",
        "usage: sleeptest [--quick]",
        "Measures how late waits end on CLOCK_MONOTONIC",
    ),
    Check,
)
