#!/usr/bin/env python3
"""Checks a tree at an interface scale against the same tree at 100% (I14).

scale_check.py --guirender PATH --system DIR [--target layout|elements]

`guirender <target> --scale N --tree FILE` writes the semantic tree with
bounds. Each node of the tree at a scale must be the node of the 100% tree,
with every edge within one pixel of the 100% edge times the scale (rounded
half up). The oracle is that arithmetic on the unscaled tree, not the
toolkit's own Px.

`layout` is a tree of containers and design-pixel leaves and must pass. The
`elements` gallery has text: a font at twice the size has glyph advances that
are not exactly twice the advances of the smaller one (each is rounded to
whole pixels), so a left or right edge may differ by 2% of its position on
top of the pixel. Top and bottom edges, which depend on line heights that do
scale exactly, keep the single pixel.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

NODE = re.compile(
    r'^(?P<indent> *)(?P<role>\S+) "(?P<name>.*?)"(?: =.*?)? \{[^}]*\} '
    r"(?P<x>-?\d+),(?P<y>-?\d+) (?P<w>\d+)x(?P<h>\d+)$"
)
TARGET_SIZES = {"layout": (220, 300), "elements": (800, 600)}
DEFAULT_SCALES = (1000, 2000)
TOLERANCE = 1
TEXT_SLACK_DIVISOR = 50


def scaled(value: int, scale: int) -> int:
    return (value * scale + 500) // 1000


def parse_tree(text: str) -> list[tuple[int, str, str, tuple[int, ...]]]:
    nodes = []
    for line in text.splitlines():
        match = NODE.match(line)
        if match is None:
            raise ValueError(f"unreadable tree line: {line!r}")
        x, y = int(match["x"]), int(match["y"])
        w, h = int(match["w"]), int(match["h"])
        nodes.append(
            (
                len(match["indent"]) // 2,
                match["role"],
                match["name"],
                (x, y, x + w, y + h),
            )
        )
    return nodes


def render(guirender: str, system: str, target: str, scale: int) -> str:
    width, height = TARGET_SIZES[target]
    with tempfile.TemporaryDirectory() as folder:
        tree = Path(folder) / "tree.txt"
        command = [
            guirender,
            target,
            "--size",
            f"{scaled(width, scale)}x{scaled(height, scale)}",
            "--scale",
            str(scale),
            "--system",
            system,
            "--tree",
            str(tree),
            "--out",
            str(Path(folder) / "out.ppm"),
        ]
        subprocess.run(command, check=True, capture_output=True)
        return tree.read_text(encoding="utf-8")


def compare(base: str, other: str, scale: int) -> list[str]:
    problems = []
    first = parse_tree(base)
    second = parse_tree(other)
    if len(first) != len(second):
        return [f"{len(first)} nodes at 100%, {len(second)} at {scale}"]
    for index, (a, b) in enumerate(zip(first, second)):
        if a[:3] != b[:3]:
            problems.append(f"node {index}: {a[:3]} became {b[:3]}")
            continue
        for edge, (before, after) in enumerate(zip(a[3], b[3])):
            allowed = TOLERANCE
            if edge in (0, 2):
                allowed += abs(scaled(before, scale)) // TEXT_SLACK_DIVISOR
            if abs(after - scaled(before, scale)) > allowed:
                name = ("left", "top", "right", "bottom")[edge]
                problems.append(
                    f"node {index} ({a[1]} {a[2]!r}) {name}: {before} at "
                    f"100% is {after} at {scale}, expected "
                    f"{scaled(before, scale)}"
                )
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--guirender", required=True)
    parser.add_argument("--system", required=True)
    parser.add_argument("--target", choices=TARGET_SIZES, default="layout")
    parser.add_argument(
        "--scales", type=int, nargs="+", default=list(DEFAULT_SCALES)
    )
    args = parser.parse_args()
    base = render(args.guirender, args.system, args.target, 1000)
    failed = False
    for scale in args.scales:
        if scale == 1000:
            continue
        other = render(args.guirender, args.system, args.target, scale)
        for problem in compare(base, other, scale):
            print(f"scale_check: {args.target} at {scale}: {problem}")
            failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
