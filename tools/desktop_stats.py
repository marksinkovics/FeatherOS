#!/usr/bin/env python3
"""Runs the desktop's drag measurement (COMPOSITOR_STATS_TEST, M39 T15) for
every architecture, screen size and build type, several times each, one run
after another, and writes a markdown table of the medians of the runs.

    python3 tools/desktop_stats.py [--out FILE] [--runs 3]
        [--arch x86_64,aarch64] [--screen 1024x768,1920x1080]
        [--build-type Debug,Release] [--dry-run]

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
HEAD = re.compile(
    r"compositor: stats drag frames (\d+) slipped (\d+) skipped (\d+) "
    r"inputs (\d+) stored (\d+)"
)
LINE = re.compile(
    r"compositor: stats (\w+) n (\d+) median (\d+) p95 (\d+) max (\d+)"
)
LOCKHOLD = re.compile(r"shmtest: lockhold (\S+) (\d+) pages: (.*)")
PASS_LINE = re.compile(r"^PASS", re.MULTILINE)
RUN_LIMIT_SECONDS = 900


def Combinations(arches, screens, types):
    return list(itertools.product(arches, types, screens))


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
    return combined


def Cell(triple):
    return " / ".join(str(value) for value in triple)


def Table(results):
    lines = [
        "| arch | build | screen | runs | frames | slipped | skipped "
        "| frame_us | paint_us | present_us | late_us | timeout_us "
        "| input_us | pixels |",
        "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|",
    ]
    for (arch, build_type, screen), runs in results.items():
        if not runs:
            lines.append(
                f"| {arch} | {build_type} | {screen} | 0 | failed |" + " |" * 9
            )
            continue
        combined = Combine(runs)
        lines.append(
            f"| {arch} | {build_type} | {screen} | {combined['runs']} | "
            f"{combined['frames']} | {combined['slipped']} | "
            f"{combined['skipped']} | "
            + " | ".join(Cell(combined[name]) for name in METRICS)
            + " |"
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
            "# Desktop drag measurement (M39 T15)",
            "",
            f"- When: {started:%Y-%m-%d %H:%M}, commit {commit}, host "
            f"{platform.system()} {platform.machine()}.",
            f"- Each cell is the median over {runs} runs of that run's "
            "median / p95 / max, in microseconds (pixels: painted per "
            "frame). frames, slipped and skipped are medians of the runs' "
            "counts; timeout_us counts only frames whose poll ran out its "
            "timeout.",
            "- 200 drag steps, one every 20 ms from the harness over QMP; "
            "input_us starts at the pointer report's tick (10 ms), so it "
            "reads up to 10 ms high.",
            "",
            Table(results),
            "",
            "## mmap and munmap (the first run of each architecture and "
            "build type)",
            "",
            LockholdTable(lockholds),
            "",
        ]
    )


def RunOne(arch, build_type, screen, log_path):
    environment = os.environ.copy()
    environment.update(
        {
            "COMPOSITOR_STATS_TEST": "ON",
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
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args(argv)
    try:
        args.out.resolve().relative_to(ROOT)
    except ValueError:
        pass
    else:
        parser.error("--out must be outside the repository")
    combinations = Combinations(
        args.arch.split(","),
        args.screen.split(","),
        args.build_type.split(","),
    )
    if args.dry_run:
        for arch, build_type, screen in combinations:
            print(f"{arch} {build_type} {screen} x {args.runs}")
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
    for arch, build_type, screen in combinations:
        runs = []
        for number in range(1, args.runs + 1):
            name = f"{arch}-{build_type}-{screen}-{number}"
            try:
                result, elapsed, why = RunOne(
                    arch, build_type, screen, log_directory / f"{name}.log"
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
        results[(arch, build_type, screen)] = runs
        args.out.write_text(
            Report(results, lockholds, args.runs, started, commit),
            encoding="utf-8",
        )
    print(f"wrote {args.out}; {failures} failed runs", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(Main(sys.argv[1:]))
