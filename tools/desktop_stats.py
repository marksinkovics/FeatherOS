#!/usr/bin/env python3
"""Runs the desktop's measurement (COMPOSITOR_STATS_TEST, M39 T15, M40
design 8) for every architecture, screen size, build type and activity,
several times each, one run after another, and writes a markdown table of the
medians of the runs.

    python3 tools/desktop_stats.py [--out FILE] [--runs 3]
        [--arch x86_64,aarch64] [--screen 1024x768,1920x1080]
        [--build-type Debug,Release]
        [--activity drag,resize,transition,switcher,overview] [--dry-run]

The activity is COMPOSITOR_STATS_ACTIVITY (default drag, the M39 table).

Run `./build.sh unit-test` first (the case compares with guirender). Run it
on an idle host: the runs are timed, and another QEMU or a build alongside
changes every number. The table goes outside the repository by default.
"""

import argparse
import datetime
import itertools
import os
import platform
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUT = Path.home() / "desktop-stats.md"
METRICS = (
    "frame_us",
    "paint_us",
    "present_us",
    "late_us",
    "timeout_us",
    "input_us",
    "pixels",
)
ACTIVITIES = ("drag", "resize", "transition", "switcher", "overview")
HEAD = re.compile(
    r"compositor: stats \w+ frames (\d+) slipped (\d+) skipped (\d+) "
    r"inputs (\d+) stored (\d+)"
)
LINE = re.compile(
    r"compositor: stats (\w+) n (\d+) median (\d+) p95 (\d+) max (\d+)"
)
ACTIVITY_FRAMES = re.compile(r"compositor: stats activity (\w+) frames (\d+)")
ACTIVITY_LINE = re.compile(
    r"compositor: stats activity (\w+) (frame_us|input_us) n (\d+) "
    r"median (\d+) p95 (\d+) max (\d+)"
)
RESIZE_LINE = re.compile(
    r"compositor: stats resize answers (\d+) n (\d+) median (\d+) "
    r"p95 (\d+) max (\d+)"
)
BUDGET_LINE = re.compile(r"compositor: stats budget ended (\d+)")
LOCKHOLD = re.compile(r"shmtest: lockhold (\S+) (\d+) pages: (.*)")
PASS_LINE = re.compile(r"^PASS", re.MULTILINE)
RUN_LIMIT_SECONDS = 900


def Combinations(arches, screens, types, activities=("drag",)):
    return list(itertools.product(arches, types, screens, activities))


def BuildDirectory(arch, build_type):
    return (
        ROOT
        / "build"
        / (arch + ("-release" if build_type == "Release" else ""))
    )


def Parse(text):
    """The numbers one run printed: the head, the metric triples and the
    lockhold lines."""
    head = HEAD.search(text)
    if head is None:
        raise ValueError("no 'compositor: stats drag' line")
    result = {
        "frames": int(head.group(1)),
        "slipped": int(head.group(2)),
        "skipped": int(head.group(3)),
        "inputs": int(head.group(4)),
    }
    for found in LINE.finditer(text):
        name = found.group(1)
        if name in METRICS:
            result[name] = tuple(int(found.group(i)) for i in (3, 4, 5))
    missing = [name for name in METRICS if name not in result]
    if missing:
        raise ValueError(f"no stats line for {', '.join(missing)}")
    result["activity_frames"] = {
        found.group(1): int(found.group(2))
        for found in ACTIVITY_FRAMES.finditer(text)
    }
    result["activity_us"] = {
        (found.group(1), found.group(2)): tuple(
            int(found.group(i)) for i in (4, 5, 6)
        )
        for found in ACTIVITY_LINE.finditer(text)
    }
    resize = RESIZE_LINE.search(text)
    budget = BUDGET_LINE.search(text)
    if resize is None or budget is None:
        raise ValueError("no 'stats resize' or 'stats budget' line")
    result["resize"] = tuple(int(group) for group in resize.groups())
    result["budget"] = int(budget.group(1))
    result["lockhold"] = [
        f"{found.group(1)} {found.group(2)} pages: {found.group(3).strip()}"
        for found in LOCKHOLD.finditer(text)
    ]
    return result


def Median(values):
    return int(statistics.median(values))


def Combine(runs):
    """Medians over the runs of each number."""
    combined = {
        "runs": len(runs),
        "frames": Median([run["frames"] for run in runs]),
        "slipped": Median([run["slipped"] for run in runs]),
        "skipped": Median([run["skipped"] for run in runs]),
        "inputs": Median([run["inputs"] for run in runs]),
    }
    for name in METRICS:
        combined[name] = tuple(
            Median([run[name][index] for run in runs]) for index in range(3)
        )
    combined["activity_frames"] = {
        name: Median([run["activity_frames"].get(name, 0) for run in runs])
        for name in runs[0]["activity_frames"]
    }
    combined["activity_us"] = {
        key: tuple(
            Median(
                [run["activity_us"].get(key, (0, 0, 0))[index] for run in runs]
            )
            for index in range(3)
        )
        for key in runs[0]["activity_us"]
    }
    combined["resize"] = tuple(
        Median([run["resize"][index] for run in runs]) for index in range(5)
    )
    combined["budget"] = Median([run["budget"] for run in runs])
    return combined


def Cell(triple):
    return " / ".join(str(value) for value in triple)


def Table(results):
    lines = [
        "| arch | build | screen | activity | runs | frames | slipped "
        "| skipped | frame_us | paint_us | present_us | late_us "
        "| timeout_us | input_us | pixels |",
        "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|",
    ]
    for (arch, build_type, screen, activity), runs in results.items():
        if not runs:
            lines.append(
                f"| {arch} | {build_type} | {screen} | {activity} | 0 "
                "| failed |" + " |" * 9
            )
            continue
        combined = Combine(runs)
        lines.append(
            f"| {arch} | {build_type} | {screen} | {activity} | "
            f"{combined['runs']} | {combined['frames']} | "
            f"{combined['slipped']} | {combined['skipped']} | "
            + " | ".join(Cell(combined[name]) for name in METRICS)
            + " |"
        )
    return "\n".join(lines)


def ActivityTable(results):
    """The frames of the activity itself, the size requests it made and the
    transitions the budget ended."""
    lines = [
        "| arch | build | screen | activity | frames of it | frame_us "
        "| input_us | size requests | request to shown (us) | budget ended |",
        "|---|---|---|---|---|---|---|---|---|---|",
    ]
    for (arch, build_type, screen, activity), runs in results.items():
        if not runs:
            continue
        combined = Combine(runs)
        frames = combined["activity_frames"].get(activity, 0)
        resize = combined["resize"]
        by_us = combined["activity_us"]
        frame_us = Cell(by_us.get((activity, "frame_us"), (0, 0, 0)))
        input_us = Cell(by_us.get((activity, "input_us"), (0, 0, 0)))
        lines.append(
            f"| {arch} | {build_type} | {screen} | {activity} | {frames} | "
            f"{frame_us} | {input_us} | {resize[0]} | {Cell(resize[2:])} | "
            f"{combined['budget']} |"
        )
    return "\n".join(lines)


def LockholdTable(lockholds):
    lines = []
    for (arch, build_type), entries in lockholds.items():
        lines.append(f"- {arch} {build_type}:")
        lines += [f"  - {entry}" for entry in entries]
    return "\n".join(lines)


def Report(results, lockholds, runs, started, commit):
    return "\n".join(
        [
            "# Desktop measurement (M39 T15, M40 design 8)",
            "",
            f"- When: {started:%Y-%m-%d %H:%M}, commit {commit}, host "
            f"{platform.system()} {platform.machine()}.",
            f"- Each cell is the median over {runs} runs of that run's "
            "median / p95 / max, in microseconds (pixels: painted per "
            "frame). frames, slipped and skipped are medians of the runs' "
            "counts; timeout_us counts only frames whose poll ran out its "
            "timeout.",
            "- 200 pointer steps, one every 20 ms from the harness over QMP "
            "(a drag, a resize by the south-east handle, or a sweep over the "
            "switcher or the overview; the transition runs have none); "
            "input_us starts at the pointer report's tick (10 ms), so it "
            "reads up to 10 ms high.",
            "",
            Table(results),
            "",
            "## By activity (the activity's own frames; medians over the "
            "runs of median / p95 / max)",
            "",
            ActivityTable(results),
            "",
            "## mmap and munmap (the first run of each architecture and "
            "build type)",
            "",
            LockholdTable(lockholds),
            "",
        ]
    )


def RunOne(arch, build_type, screen, activity, log_path):
    environment = os.environ.copy()
    environment.update(
        {
            "COMPOSITOR_STATS_TEST": "ON",
            "COMPOSITOR_STATS_ACTIVITY": activity,
            "SCREEN": screen,
            "BUILD_TYPE": build_type,
        }
    )
    environment.pop("OUT_DIR", None)
    started = time.monotonic()
    completed = subprocess.run(
        [str(ROOT / "build.sh"), "--arch", arch, "test"],
        cwd=ROOT,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
        timeout=RUN_LIMIT_SECONDS,
    )
    output = completed.stdout + completed.stderr
    log_path.write_text(output, encoding="utf-8")
    elapsed = time.monotonic() - started
    session = BuildDirectory(arch, build_type) / "smoke-output.txt"
    text = session.read_text(errors="replace") if session.exists() else ""
    if completed.returncode != 0 or PASS_LINE.search(output) is None:
        return None, elapsed, "the case failed"
    try:
        return Parse(text.replace("\r", "")), elapsed, ""
    except ValueError as error:
        return None, elapsed, str(error)


def Main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--arch", default="x86_64,aarch64")
    parser.add_argument("--screen", default="1024x768,1920x1080")
    parser.add_argument("--build-type", default="Debug,Release")
    parser.add_argument("--activity", default="drag")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args(argv)
    try:
        args.out.resolve().relative_to(ROOT)
    except ValueError:
        pass
    else:
        parser.error("--out must be outside the repository")
    activities = (
        ACTIVITIES
        if args.activity == "all"
        else tuple(args.activity.split(","))
    )
    unknown = [name for name in activities if name not in ACTIVITIES]
    if unknown:
        parser.error(f"unknown activity {', '.join(unknown)}")
    combinations = Combinations(
        args.arch.split(","),
        args.screen.split(","),
        args.build_type.split(","),
        activities,
    )
    if args.dry_run:
        for arch, build_type, screen, activity in combinations:
            print(f"{arch} {build_type} {screen} {activity} x {args.runs}")
        return 0
    log_directory = args.out.with_name(args.out.stem + "-logs")
    log_directory.mkdir(parents=True, exist_ok=True)
    started = datetime.datetime.now()
    commit = subprocess.run(
        ["git", "rev-parse", "--short", "HEAD"],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=False,
    ).stdout.strip()
    results = {}
    lockholds = {}
    failures = 0
    for arch, build_type, screen, activity in combinations:
        runs = []
        for number in range(1, args.runs + 1):
            name = f"{arch}-{build_type}-{screen}-{activity}-{number}"
            try:
                result, elapsed, why = RunOne(
                    arch,
                    build_type,
                    screen,
                    activity,
                    log_directory / f"{name}.log",
                )
            except subprocess.TimeoutExpired:
                result, elapsed, why = None, RUN_LIMIT_SECONDS, "timed out"
            if result is None:
                failures += 1
                print(
                    f"{name}: FAILED ({why}) after {elapsed:.0f} s", flush=True
                )
                continue
            print(f"{name}: ok in {elapsed:.0f} s", flush=True)
            runs.append(result)
            lockholds.setdefault((arch, build_type), result["lockhold"])
        results[(arch, build_type, screen, activity)] = runs
        args.out.write_text(
            Report(results, lockholds, args.runs, started, commit),
            encoding="utf-8",
        )
    print(f"wrote {args.out}; {failures} failed runs", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(Main(sys.argv[1:]))
