#!/usr/bin/env python3
"""Writes tests/unit/user/data/ffnt_cases.txt: seeded mutations of FFNT files,
each with the status ffnt.py gives it. font_data_tests.cpp applies the same
edits and requires the same status from the C++ parser (T1, T5 of
docs/design/text-x3.md).

    ffnt_cases.py            write the file
    ffnt_cases.py --check    the file is what the script writes now

File format:
    base <name> file <path in initramfs/fonts> <size> <fnv1a64 of the file>
    base <name> hex <bytes>
    case <base> <status> <edit>...        edits apply in order:
        p<offset>:<hex>   overwrite bytes
        t<length>         truncate
        a<hex>            append bytes
        s                 write the file checksum (skipped under 64 bytes)
"""

from __future__ import annotations

import argparse
import random
import struct
import sys
from pathlib import Path

import ffnt

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
FONTS = ROOT / "initramfs" / "fonts"
OUTPUT = ROOT / "tests" / "unit" / "user" / "data" / "ffnt_cases.txt"
SEED = 0x464E5432
CASES = {"sans-16": 600, "mono-16": 500, "mini": 900}

HEADER_FIELDS = (
    8,
    12,
    16,
    18,
    20,
    22,
    24,
    26,
    28,
    32,
    36,
    40,
    44,
    48,
    52,
    64,
    66,
    68,
    72,
    76,
    80,
    84,
)
WIDE_FIELDS = (8, 12, 28, 32, 36, 40, 44, 48, 52, 68, 72, 76, 80, 84)


def mini_font() -> ffnt.Font:
    def glyph(code_point, width, advance, first=0, second=0):
        rows = [
            bytes((x * 5 + y * 3 + code_point) % 16 for x in range(width))
            for y in range(3 if width else 0)
        ]
        return ffnt.Glyph(code_point, 0, 3, advance, rows, first, second)

    glyphs = [
        glyph(0, 3, 4),
        glyph(0x20, 0, 3),
        glyph(0x31, 3, 5),
        glyph(0x32, 4, 5),
        glyph(0x41, 3, 5, 1, 2),
        glyph(0x54, 4, 5, 2, 0),
        glyph(0x56, 3, 5, 0, 1),
        glyph(ffnt.UNENCODED, 3, 6),
        glyph(ffnt.UNENCODED, 3, 6),
    ]
    return ffnt.Font(
        name="Mini",
        notice="Test",
        monospace=False,
        em=8,
        line_height=10,
        ascent=7,
        descent=3,
        cell_width=0,
        glyphs=glyphs,
        x_height=4,
        cap_height=6,
        kerning=ffnt.Kerning(3, 3, [0, 0, 0, 0, -2, 0, 0, 0, -1]),
        substitutions=[(1, 2, 7), (1, 3, 8)],
    )


def seal(data: bytearray) -> None:
    if len(data) >= 64:
        data[ffnt.CHECKSUM_OFFSET : ffnt.CHECKSUM_OFFSET + 8] = struct.pack(
            "<Q", ffnt.file_checksum(bytes(data))
        )


def apply(base: bytes, edits: list[str]) -> bytes:
    data = bytearray(base)
    for edit in edits:
        kind, rest = edit[0], edit[1:]
        if kind == "p":
            offset, hexed = rest.split(":")
            patch = bytes.fromhex(hexed)
            data[int(offset) : int(offset) + len(patch)] = patch
        elif kind == "t":
            del data[int(rest) :]
        elif kind == "a":
            data += bytes.fromhex(rest)
        elif kind == "s":
            seal(data)
        else:
            raise ValueError(edit)
    return bytes(data)


def verdict(data: bytes) -> str:
    try:
        ffnt.read(data)
    except ffnt.FfntError as error:
        return error.status
    return "ok"


def hot_ranges(base: bytes) -> list[tuple[int, int]]:
    """Regions worth hitting: header, record table, sections, text."""
    (
        kerning_offset,
        kerning_size,
        substitutions_offset,
        substitutions_size,
    ) = struct.unpack_from("<IIII", base, 72)
    ranges = [
        (0, ffnt.HEADER_SIZE),
        (ffnt.HEADER_SIZE, ffnt.HEADER_SIZE + 20 * 12),
    ]
    if kerning_size:
        ranges.append((kerning_offset, kerning_offset + kerning_size))
    if substitutions_size:
        ranges.append(
            (substitutions_offset, substitutions_offset + substitutions_size)
        )
    (text_offset,) = struct.unpack_from("<I", base, 48)
    ranges.append((text_offset, len(base)))
    return [(a, min(b, len(base))) for a, b in ranges if a < len(base)]


def one_case(base: bytes, rng: random.Random) -> list[str]:
    size = len(base)
    kind = rng.randrange(10)
    edits: list[str] = []
    ranges = hot_ranges(base)

    def byte_edit(offset: int) -> str:
        return f"p{offset}:{rng.randrange(256):02x}"

    if kind <= 2:
        for _ in range(rng.randint(1, 4)):
            edits.append(byte_edit(rng.randrange(size)))
        edits.append("s")
    elif kind <= 5:
        for _ in range(rng.randint(1, 3)):
            low, high = rng.choice(ranges)
            edits.append(byte_edit(rng.randrange(low, max(high, low + 1))))
        edits.append("s")
    elif kind == 6:
        edits.append(byte_edit(rng.randrange(size)))
    elif kind == 7:
        if rng.random() < 0.6:
            cut = rng.randrange(0, size + 1)
        else:
            cut = size - rng.randint(1, 8)
        edits.append(f"t{cut}")
        if rng.random() < 0.5:
            edits.append("s")
    elif kind == 8:
        for _ in range(rng.randint(1, 2)):
            field = rng.choice(HEADER_FIELDS)
            width = 4 if field in WIDE_FIELDS else 2
            choices = [
                0,
                1,
                2,
                3,
                4,
                96,
                size,
                size - 1,
                size + 1,
                size - 4,
                size + 4,
                0xFFFF,
                0xFFFFFFFF,
                0x7FFFFFFF,
            ]
            if rng.random() < 0.3:
                value = rng.randrange(1 << (8 * width))
            else:
                value = rng.choice(choices)
            value &= (1 << (8 * width)) - 1
            edits.append(f"p{field}:{value.to_bytes(width, 'little').hex()}")
        edits.append("s")
    else:
        tail = bytes(rng.randrange(256) for _ in range(rng.randint(1, 8)))
        edits.append(f"a{tail.hex()}")
        if rng.random() < 0.5:
            edits.append("s")
    return edits


def bases() -> dict[str, bytes]:
    return {
        "sans-16": (FONTS / "sans-16.ffnt").read_bytes(),
        "mono-16": (FONTS / "mono-16.ffnt").read_bytes(),
        "mini": ffnt.write(mini_font()),
    }


def build() -> str:
    files = bases()
    rng = random.Random(SEED)
    lines = [
        "# ffnt_cases.txt: mutated FFNT files, each with ffnt.py's status.",
        "# Written by tools/fonts/ffnt_cases.py; do not edit.",
    ]
    for name, data in files.items():
        if name == "mini":
            lines.append(f"base {name} hex {data.hex()}")
        else:
            lines.append(
                f"base {name} file {name}.ffnt {len(data)} "
                f"{ffnt.fnv1a64(data):016x}"
            )
    for name, count in CASES.items():
        base = files[name]
        assert verdict(base) == "ok", name
        for _ in range(count):
            edits = one_case(base, rng)
            status = verdict(apply(base, edits))
            lines.append(f"case {name} {status} {' '.join(edits)}")
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    text = build()
    if args.check:
        if not OUTPUT.exists() or OUTPUT.read_text(encoding="utf-8") != text:
            print("ffnt_cases.txt is not what ffnt_cases.py writes")
            return 1
        return 0
    OUTPUT.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
