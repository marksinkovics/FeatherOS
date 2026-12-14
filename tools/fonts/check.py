#!/usr/bin/env python3
"""Checks the committed font files without freetype-py: SHA256SUMS, every
FFNT file parsed, the licence files, and console_font.c against mono-16."""

from __future__ import annotations

import hashlib
import math
import re
import sys
from fractions import Fraction
from pathlib import Path

import ffnt
import opentype

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
FONTS = ROOT / "initramfs" / "fonts"
CONSOLE_C = ROOT / "src/kernel/framebuffer/console_font.c"
SOURCES = HERE / "sources"

LICENCES = {
    "LICENSE-JetBrainsMono.txt": "OFL-JetBrainsMono.txt",
    "LICENSE-Inter.txt": "OFL-Inter.txt",
}
EXPECTED = {
    "mono": (True, (16, 20, 24, 32)),
    "sans": (False, (16, 20, 24, 32, 40, 48, 64)),
    "sans-bold": (False, (20, 24, 32, 40, 48)),
}
TRUETYPE = {"sans": "Inter-Regular.ttf", "sans-bold": "Inter-Bold.ttf"}
RESERVED_NAMES = ("jetbrains", "inter")
MARKS = (
    *range(0x300, 0x305),
    *range(0x306, 0x309),
    *range(0x30A, 0x30D),
    0x327,
    0x328,
)
SPACES = (0x20, 0xA0, 0xFFFD)
DRAWN_BY_THE_GENERATOR = range(0x2500, 0x25A0)
TNUM = 1


def check_marks(name: str, font: ffnt.Font) -> list[str]:
    problems = []
    if font.monospace:
        reference = font.cell_width
    else:
        reference = font.find(ord("o")).advance
    for code_point in MARKS:
        glyph = font.find(code_point)
        if glyph.code_point != code_point:
            problems.append(f"{name} lacks the mark U+{code_point:04X}")
            continue
        label = f"{name} mark U+{code_point:04X}"
        if glyph.advance != 0:
            problems.append(f"{label} has an advance")
        if glyph.first_class or glyph.second_class:
            problems.append(f"{label} has a class")
        if not glyph.rows or not any(any(row) for row in glyph.rows):
            problems.append(f"{label} has no ink")
        elif glyph.left != -((reference + glyph.width) // 2):
            problems.append(f"{label} is not centred over the letter before")
    for code_point in SPACES:
        glyph = font.find(code_point)
        if glyph.code_point == code_point and (
            glyph.first_class or glyph.second_class
        ):
            problems.append(f"{name} U+{code_point:04X} has a class")
    return problems


def check_heights(name: str, font: ffnt.Font) -> list[str]:
    problems = []
    for letter, value in (("x", font.x_height), ("H", font.cap_height)):
        if font.find(ord(letter)).top != value:
            problems.append(f"{name} has the wrong {letter} height")
    return problems


def check_substitutions(
    name: str, truetype: str, font: ffnt.Font
) -> list[str]:
    if font.monospace:
        return []
    problems = []
    sfnt = opentype.load((SOURCES / truetype).read_bytes())
    forms = opentype.substitutions(sfnt)
    encoded = font.encoded
    expected = set()
    for record in range(1, encoded):
        code_point = font.glyphs[record].code_point
        index = sfnt.cmap.get(code_point)
        if (
            index in forms
            and code_point not in DRAWN_BY_THE_GENERATOR
            and code_point != 0xFFFD
        ):
            expected.add(record)
    found = {source for _, source, _ in font.substitutions}
    if any(feature != TNUM for feature, _, _ in font.substitutions):
        problems.append(f"{name} has a feature other than tnum")
    if found != expected:
        problems.append(f"{name} substitutes the wrong sources")
    targets = {target for _, _, target in font.substitutions}
    for target in targets:
        if target >= encoded:
            continue
        if sfnt.cmap.get(font.glyphs[target].code_point) not in forms.values():
            problems.append(f"{name} has a tnum target that is no form")
    unencoded = set(range(encoded, len(font.glyphs)))
    if unencoded != {t for t in targets if t >= encoded}:
        problems.append(f"{name} has an unencoded record that is no target")
    advances = set()
    for digit in "0123456789":
        record = font.find(ord(digit))
        entry = [
            t for _, s, t in font.substitutions if font.glyphs[s] is record
        ]
        if len(entry) != 1:
            problems.append(f"{name} has no tnum form of {digit!r}")
            continue
        advances.add(font.glyphs[entry[0]].advance)
    if len(advances) > 1:
        problems.append(f"{name} has tnum digits of different advances")
    return problems


def pixels_of(units: int, em64: int, units_per_em: int) -> int:
    """Not opentype.to_pixels, on purpose: half away from zero."""
    exact = Fraction(units * em64, units_per_em * 64)
    magnitude = math.floor(abs(exact) + Fraction(1, 2))
    return int(math.copysign(magnitude, exact)) if magnitude else 0


def check_kerning(
    name: str, truetype: str, size: int, font: ffnt.Font
) -> list[str]:
    if font.monospace:
        return []
    kerning = font.kerning
    if kerning is None:
        return [f"{name} has no kerning matrix"]
    problems = []
    if any(kerning.values[i] for i in range(kerning.columns)) or any(
        kerning.values[i * kerning.columns] for i in range(kerning.rows)
    ):
        problems.append(f"{name} has a kerning row or column 0 that is not 0")
    if any(abs(v) * 2 > font.line_height for v in kerning.values):
        problems.append(f"{name} has kerning beyond line/2")
    sfnt = opentype.load((SOURCES / truetype).read_bytes())
    forms = opentype.substitutions(sfnt)
    em64 = int(round(size * 5 / 6 * 64))
    encoded = font.encoded
    indices: dict[int, int] = {}
    for record, glyph in enumerate(font.glyphs):
        if (
            record == 0
            or record >= encoded
            or glyph.code_point in SPACES
            or glyph.code_point in DRAWN_BY_THE_GENERATOR
            or glyph.advance == 0
        ):
            continue
        index = sfnt.cmap.get(glyph.code_point)
        if index is not None:
            indices[record] = index
    for _, source, target in font.substitutions:
        if target >= encoded and source in indices:
            indices[target] = forms[indices[source]]
    pool = set(indices.values())
    units, _ = opentype.kerning(sfnt, pool)
    mismatches = 0
    for a, glyph_a in enumerate(font.glyphs):
        for b, glyph_b in enumerate(font.glyphs):
            expected = 0
            if a in indices and b in indices:
                value = units.get((indices[a], indices[b]), 0)
                expected = pixels_of(value, em64, sfnt.units_per_em)
            got = kerning.values[
                glyph_a.first_class * kerning.columns + glyph_b.second_class
            ]
            if got != expected:
                mismatches += 1
                if mismatches <= 3:
                    problems.append(
                        f"{name} kerns records {a}, {b} by {got}, "
                        f"the font says {expected}"
                    )
    if mismatches > 3:
        problems.append(f"{name} has {mismatches} wrong kerning pairs")
    return problems


def check_sample() -> list[str]:
    path = FONTS / "sample.txt"
    if not path.exists():
        return ["sample.txt is missing"]
    if path.read_bytes() != (HERE / "sample.txt").read_bytes():
        return ["sample.txt differs from tools/fonts/sample.txt"]
    mono = FONTS / "mono-16.ffnt"
    if not mono.exists():
        return []
    have = {glyph.code_point for glyph in ffnt.read(mono.read_bytes()).glyphs}
    problems = []
    for number, line in enumerate(path.read_bytes().split(b"\n"), 1):
        text = line.decode("utf-8", errors="replace")
        lacking = sorted(
            {
                c
                for c in text
                if ord(c) not in have and not 0x80 <= ord(c) <= 0x9F
            }
        )
        if lacking:
            problems.append(f"sample.txt line {number} has {lacking!r}")
    return problems


def check() -> list[str]:
    problems = []
    for name, original in LICENCES.items():
        path = FONTS / name
        if not path.exists():
            problems.append(f"{name} is missing")
        elif path.read_bytes() != (SOURCES / original).read_bytes():
            problems.append(f"{name} differs from sources/{original}")
    if not (FONTS / "README.txt").exists():
        problems.append("README.txt is missing")
    problems += check_sample()

    sums = FONTS / "SHA256SUMS"
    listed = {}
    if not sums.exists():
        problems.append("SHA256SUMS is missing")
    else:
        for line in sums.read_text(encoding="utf-8").splitlines():
            digest, _, name = line.partition("  ")
            listed[name] = digest
    others = sorted(p.name for p in FONTS.iterdir() if p.name != "SHA256SUMS")
    if sorted(listed) != others:
        problems.append("SHA256SUMS does not list exactly the other files")
    for name, digest in listed.items():
        path = FONTS / name
        if path.exists() and hashlib.sha256(path.read_bytes()).hexdigest() != (
            digest
        ):
            problems.append(f"{name} does not match SHA256SUMS")

    for family, (monospace, sizes) in EXPECTED.items():
        for size in sizes:
            name = f"{family}-{size}.ffnt"
            path = FONTS / name
            if not path.exists():
                problems.append(f"{name} is missing")
                continue
            try:
                font = ffnt.read(path.read_bytes())
            except ffnt.FfntError as error:
                problems.append(f"{name} is refused: {error.status}")
                continue
            if font.name != f"{family} {size}":
                problems.append(f"{name} is named {font.name!r}")
            if any(word in font.name.lower() for word in RESERVED_NAMES):
                problems.append(f"{name} has a family name in its name")
            if font.monospace != monospace or font.line_height != size:
                problems.append(f"{name} has the wrong metrics")
            if monospace and font.cell_width != size // 2:
                problems.append(f"{name} has the wrong cell width")
            if not 0 < font.x_height <= font.cap_height <= font.line_height:
                problems.append(f"{name} has the wrong x-height or cap height")
            if monospace and (font.kerning or font.substitutions):
                problems.append(f"{name} is monospace and has sections")
            if not monospace and not font.substitutions:
                problems.append(f"{name} has no tnum substitutions")
            problems += check_marks(name, font)
            problems += check_heights(name, font)
            truetype = TRUETYPE.get(family, "")
            problems += check_substitutions(name, truetype, font)
            problems += check_kerning(name, truetype, size, font)
            if font.kerning is None and any(
                g.first_class or g.second_class for g in font.glyphs
            ):
                problems.append(f"{name} has classes and no kerning")
            if "SIL Open Font License 1.1" not in font.notice:
                problems.append(f"{name} has no licence in its notice")
    extra = [
        p.name
        for p in FONTS.glob("*.ffnt")
        if not re.fullmatch(r"(mono|sans|sans-bold)-\d+\.ffnt", p.name)
    ]
    if extra:
        problems.append(f"unexpected font files {extra}")

    source = CONSOLE_C.read_text(encoding="utf-8")
    bytes_in_c = bytes(
        int(value, 16) for value in re.findall(r"0x([0-9A-Fa-f]{2})", source)
    )
    mono = FONTS / "mono-16.ffnt"
    if mono.exists() and bytes_in_c != mono.read_bytes():
        problems.append("console_font.c differs from mono-16.ffnt")
    return problems


def main() -> int:
    problems = check()
    for problem in problems:
        print(f"check.py: {problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
