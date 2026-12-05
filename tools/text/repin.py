#!/usr/bin/env python3
"""Reviews and rewrites the picture pins of the unit tests after a change
that moves pixels on purpose (docs/design/text-x3.md, section 8).

  FEATHEROS_PICTURE_DUMP=build/pins/before featheros_unit_tests
  ... change the fonts ...
  FEATHEROS_PICTURE_DUMP=build/pins/after featheros_unit_tests -r compact \\
      > build/pins/run.txt
  repin.py review build/pins/run.txt build/pins/before build/pins/after
  repin.py apply build/pins/run.txt

A pin is a failing `expr == literal` (or `literal == expr`) whose two values
are integers and whose old value names a picture in the before folder and
whose new value one in the after folder. The pinned side may also be an
array element (`Pins[index]`): its literal is not on the reported line, so
`apply` looks for the old value in the .cpp and .h files under tests/unit and
refuses it unless it occurs exactly once there. Any other failure stops both
commands. `apply` replaces the old literal on the reported line and refuses a
line where it does not occur exactly once, before it writes anything.
"""

from __future__ import annotations

import argparse
import html
import re
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path

FAILURE = re.compile(r"^(\S[^\n]*?):(\d+): FAILED:", re.MULTILINE)
SUMMARY = re.compile(
    r"^(test cases|assertions|All tests passed|RNG seed|Filters)", re.MULTILINE
)
VALUES = re.compile(
    r"(\d+)(?: \(0x[0-9a-f]+\))? == (\d+)(?: \(0x[0-9a-f]+\))?"
)
LITERAL = re.compile(r"0[xX][0-9a-fA-F']+[uUlL]*|\d[\d']*[uUlL]*")
SPLIT = re.compile(r"(0[xX][0-9a-fA-F']+|\d[\d']*)([uUlL]*)")
ELEMENT = re.compile(r"[\w:.>-]+\[[^\[\]]+\]")
TESTS = Path(__file__).resolve().parents[2] / "tests" / "unit"
IN_SOURCE = re.compile(
    r"(?<![\w.'])(0[xX][0-9a-fA-F']+|\d[\d']*)([uUlL]*)(?![\w.'])"
)


@dataclass(frozen=True)
class Pin:
    path: str
    line: int
    expression: str
    old: int
    new: int
    array: bool = False


def literal_value(text: str) -> int | None:
    if not LITERAL.fullmatch(text):
        return None
    number = SPLIT.fullmatch(text)
    assert number is not None
    digits = number.group(1).replace("'", "")
    return int(digits, 16) if digits[:2] in ("0x", "0X") else int(digits)


def parse_run(text: str) -> tuple[list[Pin], list[str]]:
    pins: list[Pin] = []
    others: list[str] = []
    seen = set()
    matches = list(FAILURE.finditer(text))
    for index, match in enumerate(matches):
        end = (
            matches[index + 1].start()
            if index + 1 < len(matches)
            else len(text)
        )
        summary = SUMMARY.search(text, match.end(), end)
        if summary:
            end = summary.start()
        body = " ".join(text[match.end() : end].split())
        where = f"{match.group(1)}:{match.group(2)}"
        expression, found, values = body.partition(" for: ")
        parts = expression.split(" == ")
        numbers = VALUES.match(values) if found else None
        if numbers is None or len(parts) != 2:
            others.append(f"{where}: {body[:160]}")
            continue
        left, right = literal_value(parts[0]), literal_value(parts[1])
        shown = int(numbers.group(1)), int(numbers.group(2))
        array = False
        if left is None and right is None:
            on_left = ELEMENT.fullmatch(parts[0]) is not None
            on_right = ELEMENT.fullmatch(parts[1]) is not None
            if on_left == on_right:
                others.append(f"{where}: no single pin in {expression!r}")
                continue
            array = True
            left = shown[0] if on_left else None
            right = None if on_left else shown[1]
        elif (left is None) == (right is None):
            others.append(f"{where}: no single literal in {expression!r}")
            continue
        old, new = (
            (shown[0], shown[1]) if left is not None else (shown[1], shown[0])
        )
        pin = Pin(
            match.group(1), int(match.group(2)), expression, old, new, array
        )
        if pin not in seen:
            seen.add(pin)
            pins.append(pin)
    return pins, others


def read_ppm(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    fields = data.split(None, 4)
    if len(fields) < 5 or fields[0] != b"P6" or fields[3] != b"255":
        raise ValueError(f"{path} is not a binary PPM")
    width, height = int(fields[1]), int(fields[2])
    pixels = data[len(data) - width * height * 3 :]
    if len(pixels) != width * height * 3:
        raise ValueError(f"{path} is truncated")
    return width, height, pixels


def png(width: int, height: int, rgb: bytes) -> bytes:
    def chunk(kind: bytes, body: bytes) -> bytes:
        crc = zlib.crc32(kind + body) & 0xFFFFFFFF
        return (
            struct.pack(">I", len(body)) + kind + body + struct.pack(">I", crc)
        )

    stride = width * 3
    raw = b"".join(
        b"\0" + rgb[y * stride : (y + 1) * stride] for y in range(height)
    )
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw, 9))
        + chunk(b"IEND", b"")
    )


def compare(before: Path, after: Path) -> tuple[int | None, bytes | None]:
    """The count of different pixels and a mask picture, or (None, None)
    when the sizes differ."""
    bw, bh, old = read_ppm(before)
    aw, ah, new = read_ppm(after)
    if (bw, bh) != (aw, ah):
        return None, None
    mask = bytearray(len(old))
    changed = 0
    for pixel in range(bw * bh):
        a = old[pixel * 3 : pixel * 3 + 3]
        b = new[pixel * 3 : pixel * 3 + 3]
        if a != b:
            changed += 1
            mask[pixel * 3 : pixel * 3 + 3] = b"\xff\x40\x40"
        else:
            mask[pixel * 3 : pixel * 3 + 3] = bytes(
                v // 4
                for v in b  # a dimmed copy keeps the context
            )
    return changed, png(bw, bh, bytes(mask))


def test_case_of(path: str, line: int) -> str:
    try:
        lines = Path(path).read_text(encoding="utf-8").splitlines()
    except OSError:
        return ""
    for text in reversed(lines[:line]):
        found = re.match(r'\s*TEST_CASE\("((?:[^"\\]|\\.)*)"', text)
        if found:
            return found.group(1)
    return ""


def name(value: int) -> str:
    return f"{value:08x}.ppm"


def save_png(source: Path, folder: Path) -> str:
    target = folder / (source.stem + ".png")
    if not target.exists():
        width, height, pixels = read_ppm(source)
        target.write_bytes(png(width, height, pixels))
    return f"png/{target.name}"


def review(run: Path, before: Path, after: Path, out: Path) -> int:
    pins, others = parse_run(run.read_text(encoding="utf-8", errors="replace"))
    problems = list(others)
    out.parent.mkdir(parents=True, exist_ok=True)
    pictures = out.parent / "png"
    pictures.mkdir(exist_ok=True)
    changes: dict[tuple[int, int], list[Pin]] = {}
    for pin in pins:
        missing = [
            str(folder / name(value))
            for folder, value in ((before, pin.old), (after, pin.new))
            if not (folder / name(value)).exists()
        ]
        if missing:
            problems.append(
                f"{pin.path}:{pin.line}: no picture {', '.join(missing)}"
            )
        else:
            changes.setdefault((pin.old, pin.new), []).append(pin)
    rows = []
    total = 0
    for (old, new), where in sorted(changes.items()):
        changed, mask = compare(before / name(old), after / name(new))
        total += changed or 0
        if mask is not None:
            (pictures / f"mask-{old:08x}-{new:08x}.png").write_bytes(mask)
        cells = [
            f'<img src="{save_png(before / name(old), pictures)}">',
            f'<img src="{save_png(after / name(new), pictures)}">',
        ]
        if mask is None:
            cells.append("<p>the size changed</p>")
        else:
            cells.append(
                f'<img src="png/mask-{old:08x}-{new:08x}.png">'
                f"<p>{changed} pixels differ</p>"
            )
        sites = "".join(
            f"<li>{html.escape(p.path)}:{p.line} "
            f"{html.escape(test_case_of(p.path, p.line))}</li>"
            for p in where
        )
        rows.append(
            f"<section><h3>{old:08x} to {new:08x}</h3><ul>{sites}</ul>"
            f"<div class=row>{''.join(f'<figure>{c}</figure>' for c in cells)}"
            "</div></section>"
        )
    kept = sorted(
        {p.name for p in before.glob("*.ppm")}
        & {p.name for p in after.glob("*.ppm")}
    )
    unchanged = "".join(
        f'<img loading=lazy title="{n[:-4]}" '
        f'src="{save_png(before / n, pictures)}">'
        for n in kept
    )
    failures = "".join(f"<li>{html.escape(p)}</li>" for p in problems)
    out.write_text(
        "<!doctype html><meta charset=utf-8><title>Pins to re-pin</title>"
        "<style>body{font:14px sans-serif;margin:1em}img{image-rendering:"
        "pixelated;border:1px solid #888;margin:2px}.row{display:flex;"
        "gap:1em;flex-wrap:wrap}figure{margin:0}</style>"
        f"<h1>{len(pins)} pins, {len(changes)} pictures changed, "
        f"{total} pixels differ, {len(kept)} pictures unchanged</h1>"
        + (f"<h2>Not pins</h2><ul>{failures}</ul>" if problems else "")
        + "<h2>Changed</h2>"
        + "".join(rows)
        + "<h2>Unchanged</h2>"
        + unchanged,
        encoding="utf-8",
    )
    for problem in problems:
        print(f"repin.py: {problem}", file=sys.stderr)
    print(
        f"repin.py: {len(pins)} pins in {len(changes)} pictures, "
        f"{len(kept)} unchanged, {len(problems)} problems; {out}"
    )
    return 1 if problems else 0


def rewrite(line: str, old: int, new: int) -> str | None:
    spans = [
        m for m in IN_SOURCE.finditer(line) if literal_value(m.group(0)) == old
    ]
    if len(spans) != 1:
        return None
    match = spans[0]
    digits, suffix = match.group(1), match.group(2)
    if digits[:2] in ("0x", "0X"):
        body = digits[2:].replace("'", "")
        text = f"{new:0{len(body)}x}"
        if any(c in "ABCDEF" for c in body):
            text = text.upper()
        replacement = digits[:2] + text + suffix
    else:
        replacement = f"{new}{suffix}"
    return line[: match.start()] + replacement + line[match.end() :]


def find_element(
    old: int, files: dict[str, list[str]], tests: Path
) -> tuple[str, int] | None:
    """The one line under tests/unit that holds `old`, loaded into `files`."""
    found: list[tuple[str, int]] = []
    for source in sorted(tests.rglob("*")):
        if source.suffix not in (".cpp", ".h"):
            continue
        path = str(source)
        lines = files.get(path)
        if lines is None:
            lines = source.read_text(encoding="utf-8").split("\n")
        for number, line in enumerate(lines, 1):
            spans = [
                m
                for m in IN_SOURCE.finditer(line)
                if literal_value(m.group(0)) == old
            ]
            found += [(path, number)] * len(spans)
    if len(found) != 1:
        return None
    files.setdefault(
        found[0][0], Path(found[0][0]).read_text(encoding="utf-8").split("\n")
    )
    return found[0]


def apply(run: Path, tests: Path = TESTS) -> int:
    pins, others = parse_run(run.read_text(encoding="utf-8", errors="replace"))
    for other in others:
        print(f"repin.py: not a pin: {other}", file=sys.stderr)
    if others:
        return 1
    files: dict[str, list[str]] = {}
    chosen: dict[tuple[str, int, int], int] = {}
    for pin in pins:
        key = ("", 0, pin.old) if pin.array else (pin.path, pin.line, pin.old)
        if chosen.setdefault(key, pin.new) != pin.new:
            print(
                f"repin.py: {pin.path}:{pin.line} has two new values for "
                f"{pin.old}",
                file=sys.stderr,
            )
            return 1
    for (path, number, old), new in sorted(chosen.items()):
        if not path:
            found = find_element(old, files, tests)
            if found is None:
                print(
                    f"repin.py: {old} is not in the tests exactly once",
                    file=sys.stderr,
                )
                return 1
            path, number = found
            lines = files[path]
            lines[number - 1] = rewrite(lines[number - 1], old, new) or ""
            continue
        if path not in files:
            files[path] = Path(path).read_text(encoding="utf-8").split("\n")
        lines = files[path]
        if not 1 <= number <= len(lines):
            print(
                f"repin.py: {path}:{number} is outside the file",
                file=sys.stderr,
            )
            return 1
        changed = rewrite(lines[number - 1], old, new)
        if changed is None:
            print(
                f"repin.py: {path}:{number} does not hold {old} exactly once",
                file=sys.stderr,
            )
            return 1
        lines[number - 1] = changed
    for path, lines in files.items():
        Path(path).write_text("\n".join(lines), encoding="utf-8")
    print(f"repin.py: {len(chosen)} literals in {len(files)} files")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    one = commands.add_parser("review")
    one.add_argument("run", type=Path)
    one.add_argument("before", type=Path)
    one.add_argument("after", type=Path)
    one.add_argument("-o", "--output", type=Path)
    two = commands.add_parser("apply")
    two.add_argument("run", type=Path)
    two.add_argument("--tests", type=Path, default=TESTS)
    args = parser.parse_args()
    if args.command == "review":
        output = args.output or args.run.parent / "index.html"
        return review(args.run, args.before, args.after, output)
    return apply(args.run, args.tests)


if __name__ == "__main__":
    sys.exit(main())
