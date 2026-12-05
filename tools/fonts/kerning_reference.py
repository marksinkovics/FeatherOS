#!/usr/bin/env python3
"""Writes tests/unit/user/data/kerning_reference.txt: what HarfBuzz's hb-shape
gives for Inter, the oracle for opentype.py (test T6 of
docs/design/text-x3.md).

    kerning_reference.py              write the file (needs hb-shape)
    kerning_reference.py --check      the file is what the script writes now
    kerning_reference.py --verify-hb
        every pair of the repertoire against hb-shape; exit 77 when hb-shape
        is absent or its version differs from the file's

Lines (the first four '#' lines are the header):
    S <code points, hex> <glyphs> <kerning in units after each glyph>
    P <first code point, hex> <95 values: the kerning before U+0020..U+007E>
    N <digit code point, hex> <glyph> <glyph of tnum>
    U <units> <em64> <units per em> <pixels>   to_pixels, from exact fractions
"""

from __future__ import annotations

import argparse
import hashlib
import json
import random
import shutil
import subprocess
import sys
import unicodedata
from fractions import Fraction
from pathlib import Path

import ffnt
import opentype

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
FONT = HERE / "sources" / "Inter-Regular.ttf"
OUTPUT = ROOT / "tests" / "unit" / "user" / "data" / "kerning_reference.txt"
FEATURES = "-liga,-calt,-ccmp"
STRING_COUNT = 200
SEED = 0x4B45524E
CHUNK = 20000

PRINTABLE = range(0x20, 0x7F)
LATIN = (
    [chr(c) for c in range(0x41, 0x5B)]
    + [chr(c) for c in range(0x61, 0x7B)]
    + list(
        "ÀÁÂÃÄÅÇÈÉÊËÌÍÎÏÑÒÓÔÕÖÙÚÛÜÝàáâãäåçèéêëìíîïñòóôõöùúûüýÿŁłŠšŽžĀāĒēŌōŪū"
    )
)
GREEK = [chr(c) for c in range(0x391, 0x3AA) if c != 0x3A2] + [
    chr(c) for c in range(0x3B1, 0x3CA)
]
CYRILLIC = [chr(c) for c in range(0x410, 0x450)] + list(
    "ЁЂЃЄІЇЈЉЊЋЌЎЏёђѓєіїјљњћќўџ"
)
PUNCTUATION = list(".,:;!?-()'\"/ ")
DIGITS = list("0123456789")
FIXED = [
    "AVATAR To LT T. Wo",
    "AV AW AY AT AC AG AO AQ",
    "Te To Tr Ty Tu Tw",
    "P. P, F. F, V. V, Y. Y,",
    "LT LV LW LY L' L\"",
    "r. r, v. v, w. w, y. y,",
    "ΑΛΑΤΑ ΤΟ ΛΥ",
    "ТОРТ ТАТАР АЛЛА",
    "Vo Va Ve Wa We Ya Yo",
    "11:11 00:00 12,345.67",
]


def die(message: str) -> None:
    sys.exit(f"kerning_reference.py: {message}")


def hb_version() -> str | None:
    binary = shutil.which("hb-shape")
    if binary is None:
        return None
    out = subprocess.run([binary, "--version"], capture_output=True, text=True)
    words = out.stdout.split()
    return words[-1] if out.returncode == 0 and words else None


def hb_run(lines: list[str], features: str) -> list[list[dict]]:
    result: list[list[dict]] = []
    for start in range(0, len(lines), CHUNK):
        chunk = lines[start : start + CHUNK]
        out = subprocess.run(
            [
                "hb-shape",
                f"--font-file={FONT}",
                "--text-file=-",
                f"--features={features}",
                "--output-format=json",
                "--no-glyph-names",
            ],
            input="\n".join(chunk) + "\n",
            capture_output=True,
            text=True,
            check=True,
        )
        rows = out.stdout.splitlines()
        if len(rows) != len(chunk):
            die("hb-shape gave a different number of lines than it was given")
        result.extend(json.loads(row) for row in rows)
    return result


def hb_kerning(lines: list[str]) -> list[tuple[list[int], list[int]]]:
    """(glyphs, kerning units after each glyph) per line: the advances with
    kern, less the advances without it."""
    on = hb_run(lines, FEATURES)
    off = hb_run(lines, FEATURES + ",-kern")
    result = []
    for text, with_kern, without in zip(lines, on, off):
        if len(with_kern) != len(without) or len(with_kern) != len(text):
            die(f"{text!r} did not shape one glyph per character")
        glyphs, kerns = [], []
        for a, b in zip(with_kern, without):
            if a["g"] != b["g"] or a["dx"] != b["dx"] or a["dy"] != b["dy"]:
                die(f"{text!r}: kern changed a glyph or an offset")
            glyphs.append(a["g"])
            kerns.append(a["ax"] - b["ax"])
        result.append((glyphs, kerns))
    return result


def make_strings() -> list[str]:
    rng = random.Random(SEED)
    pools = {"latin": LATIN + DIGITS, "greek": GREEK, "cyrillic": CYRILLIC}
    strings = list(FIXED)
    names = list(pools)
    while len(strings) < STRING_COUNT:
        pool = pools[names[len(strings) % len(names)]]
        words = []
        for _ in range(rng.randint(1, 3)):
            word = "".join(rng.choice(pool) for _ in range(rng.randint(2, 7)))
            if rng.random() < 0.3:
                word += rng.choice(PUNCTUATION)
            words.append(word)
        strings.append(" ".join(words))
    return strings


def half_cases() -> list[tuple[int, int, int, int]]:
    """to_pixels cases at and next to +-0.5 px; the answer is taken from exact
    fractions."""
    cases = []
    for upem in (1000, 2048):
        for em64 in (576, 768, 853, 1024, 1280, 1536, 2048, 4096):
            half = []
            for units in range(1, 3 * upem):
                n = units * em64
                d = upem * 64
                if (2 * n) % d == 0 and (2 * n // d) % 2 == 1:
                    half.append(units)
                if len(half) == 3:
                    break
            for units in half:
                for candidate in (units - 1, units, units + 1):
                    for sign in (1, -1):
                        cases.append((sign * candidate, em64, upem))
    unique = []
    for case in dict.fromkeys(cases):
        units, em64, upem = case
        exact = Fraction(units * em64, upem * 64)
        magnitude = int(abs(exact) + Fraction(1, 2))
        unique.append(
            (units, em64, upem, -magnitude if exact < 0 else magnitude)
        )
    return unique


def repertoire() -> list[int]:
    face = opentype.load(FONT.read_bytes())
    font = ffnt.read(
        (ROOT / "initramfs" / "fonts" / "sans-16.ffnt").read_bytes()
    )
    result = []
    for glyph in font.glyphs[: font.encoded]:
        category = unicodedata.category(chr(glyph.code_point))
        if glyph.code_point in face.cmap and category[0] not in "CM":
            result.append(glyph.code_point)
    return result


def build() -> str:
    version = hb_version()
    if version is None:
        die("hb-shape is not installed")
    face = opentype.load(FONT.read_bytes())
    digest = hashlib.sha256(FONT.read_bytes()).hexdigest()
    lines = [
        "# kerning_reference.txt: HarfBuzz output, the oracle of opentype.py.",
        "# Written by tools/fonts/kerning_reference.py; do not edit.",
        f"# harfbuzz {version}",
        f"# font Inter-Regular.ttf sha256 {digest}"
        f" features {FEATURES} units_per_em {face.units_per_em}",
    ]
    strings = make_strings()
    for text, (glyphs, kerns) in zip(strings, hb_kerning(strings)):
        codes = ",".join(f"{ord(c):X}" for c in text)
        glyph_list = ",".join(map(str, glyphs))
        kern_list = ",".join(map(str, kerns))
        lines.append(f"S {codes} {glyph_list} {kern_list}")
    pairs = [chr(a) + chr(b) for a in PRINTABLE for b in PRINTABLE]
    shaped = hb_kerning(pairs)
    for row, first in enumerate(PRINTABLE):
        values = [shaped[row * 95 + column][1][0] for column in range(95)]
        lines.append(f"P {first:X} {' '.join(map(str, values))}")
    digits = [c for c in DIGITS]
    plain = hb_run(digits, FEATURES)
    tabular = hb_run(digits, FEATURES + ",tnum")
    for digit, a, b in zip(digits, plain, tabular):
        if len(a) != 1 or len(b) != 1:
            die("a digit did not shape to one glyph")
        lines.append(f"N {ord(digit):X} {a[0]['g']} {b[0]['g']}")
    for units, em64, upem, pixels in half_cases():
        lines.append(f"U {units} {em64} {upem} {pixels}")
    return "\n".join(lines) + "\n"


def verify_hb() -> int:
    expected = None
    for line in OUTPUT.read_text(encoding="utf-8").splitlines():
        if line.startswith("# harfbuzz "):
            expected = line.split()[-1]
    installed = hb_version()
    if installed is None:
        print("hb-shape is not installed: skipped")
        return 77
    if installed != expected:
        print(
            f"hb-shape {installed}, the reference is from {expected}: skipped"
        )
        return 77
    face = opentype.load(FONT.read_bytes())
    codes = repertoire()
    pairs = [chr(a) + chr(b) for a in codes for b in codes]
    wrong = 0
    for text, (glyphs, kerns) in zip(pairs, hb_kerning(pairs)):
        mine = opentype.kern_pair(face, glyphs[0], glyphs[1])
        if glyphs != [face.cmap[ord(c)] for c in text] or mine != kerns[0]:
            wrong += 1
            if wrong <= 10:
                first, second = (f"U+{ord(c):04X}" for c in text)
                print(f"{first} {second}: HarfBuzz {kerns[0]}, ours {mine}")
    print(f"{len(pairs)} pairs of {len(codes)} code points, {wrong} different")
    return 1 if wrong else 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--verify-hb", action="store_true")
    args = parser.parse_args()
    if args.verify_hb:
        return verify_hb()
    text = build()
    if args.check:
        if OUTPUT.read_text(encoding="utf-8") != text:
            print(
                "kerning_reference.txt is not what kerning_reference.py writes"
            )
            return 1
        return 0
    OUTPUT.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
