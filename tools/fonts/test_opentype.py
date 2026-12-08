#!/usr/bin/env python3
"""Tests of opentype.py: synthetic tables for each rule, then Inter against
the HarfBuzz reference in tests/unit/user/data/kerning_reference.txt (T6 of
docs/design/text-x3.md).
Needs no freetype-py and no hb-shape."""

from __future__ import annotations

import hashlib
import random
import struct
import unittest
from pathlib import Path

import opentype

HERE = Path(__file__).resolve().parent
FONT = HERE / "sources" / "Inter-Regular.ttf"
REFERENCE = (
    HERE.parent.parent
    / "tests"
    / "unit"
    / "user"
    / "data"
    / "kerning_reference.txt"
)


def u16(*values: int) -> bytes:
    return b"".join(struct.pack(">H", v & 0xFFFF) for v in values)


def coverage(glyphs) -> bytes:
    return u16(1, len(glyphs), *glyphs)


def lay_out(parts: list[bytes]) -> tuple[bytes, list[int]]:
    offsets, body = [], b""
    for part in parts:
        offsets.append(len(body))
        body += part
    return body, offsets


def pair_format1(rows: dict[int, dict[int, int]]) -> bytes:
    firsts = sorted(rows)
    sets = [
        u16(
            len(rows[a]),
            *[w for b in sorted(rows[a]) for w in (b, rows[a][b])],
        )
        for a in firsts
    ]
    head = 10 + 2 * len(firsts)
    cov = coverage(firsts)
    body, offsets = lay_out(sets)
    start = head + len(cov)
    return (
        u16(1, head, 4, 0, len(firsts))
        + u16(*[start + o for o in offsets])
        + cov
        + body
    )


def pair_format2(
    firsts, class1: dict[int, int], class2: dict[int, int], matrix
) -> bytes:
    def class_def(mapping):
        glyphs = sorted(mapping)
        return u16(
            2, len(glyphs), *[w for g in glyphs for w in (g, g, mapping[g])]
        )

    cov, c1, c2 = coverage(firsts), class_def(class1), class_def(class2)
    values = u16(*[v for row in matrix for v in row])
    base = 16 + len(values)
    return (
        u16(
            2,
            base,
            4,
            0,
            base + len(cov),
            base + len(cov) + len(c1),
            len(matrix),
            len(matrix[0]),
        )
        + values
        + cov
        + c1
        + c2
    )


def extension(kind: int, subtable: bytes) -> bytes:
    return u16(1, kind) + struct.pack(">I", 8) + subtable


def lookup(kind: int, subtables: list[bytes]) -> bytes:
    body, offsets = lay_out(subtables)
    start = 6 + 2 * len(subtables)
    return u16(kind, 0, len(subtables), *[start + o for o in offsets]) + body


def layout_table(
    tag: bytes, lookups: list[bytes], tnum: bool = False
) -> bytes:
    feature = u16(0, len(lookups), *range(len(lookups)))
    features = u16(1) + tag + u16(8) + feature
    langsys = u16(0, 0xFFFF, 1, 0)
    script = u16(4, 0) + langsys
    scripts = u16(1) + b"DFLT" + u16(8) + script
    body, offsets = lay_out(lookups)
    lookup_list = (
        u16(len(lookups), *[2 + 2 * len(lookups) + o for o in offsets]) + body
    )
    head = 10
    script_at = head
    feature_at = script_at + len(scripts)
    lookup_at = feature_at + len(features)
    return (
        u16(1, 0, script_at, feature_at, lookup_at)
        + scripts
        + features
        + lookup_list
    )


def cmap_table(subtables: list[tuple[int, int, bytes]]) -> bytes:
    head = u16(0, len(subtables))
    offset = 4 + 8 * len(subtables)
    records, body = b"", b""
    for platform, encoding, data in subtables:
        records += u16(platform, encoding) + struct.pack(
            ">I", offset + len(body)
        )
        body += data
    return head + records + body


def sfnt(tables: dict[bytes, bytes]) -> bytes:
    count = len(tables)
    out = b"\x00\x01\x00\x00" + u16(count, 0, 0, 0)
    offset = 12 + 16 * count
    body = b""
    for tag, data in sorted(tables.items()):
        out += tag + struct.pack(">III", 0, offset + len(body), len(data))
        body += data + bytes(-len(data) % 4)
    return out + body


def head_table(upem: int) -> bytes:
    return bytes(18) + u16(upem) + bytes(36)


def make_face(
    gpos=None, gsub=None, cmap=None, glyphs: int = 100, upem: int = 1000
):
    tables = {
        b"head": head_table(upem),
        b"maxp": struct.pack(">IH", 0x10000, glyphs),
        b"cmap": cmap or cmap_table([(3, 10, format12([(65, 70, 5)]))]),
    }
    if gpos is not None:
        tables[b"GPOS"] = gpos
    if gsub is not None:
        tables[b"GSUB"] = gsub
    return opentype.load(sfnt(tables))


def format12(groups) -> bytes:
    body = b"".join(struct.pack(">III", *g) for g in groups)
    return (
        u16(12, 0) + struct.pack(">III", 16 + len(body), 0, len(groups)) + body
    )


def format4(segments, glyph_array=()) -> bytes:
    """segments: (start, end, delta, index into glyph_array or None); the last
    one must end at 0xFFFF."""
    count = len(segments)
    ends = u16(*[s[1] for s in segments])
    starts = u16(*[s[0] for s in segments])
    deltas = u16(*[s[2] for s in segments])
    offsets = []
    for index, segment in enumerate(segments):
        if segment[3] is None:
            offsets.append(0)
        else:
            offsets.append(2 * (count - index) + 2 * segment[3])
    body = ends + u16(0) + starts + deltas + u16(*offsets) + u16(*glyph_array)
    return u16(4, 14 + len(body), 0, count * 2, 0, 0, 0) + body


class SyntheticTests(unittest.TestCase):
    def test_cmap_format4_and_12(self):
        four = format4(
            [
                (65, 67, 100 - 65 + 0, None),
                (70, 71, 0, 0),
                (0xFFFF, 0xFFFF, 1, None),
            ],
            [9, 0],
        )
        face = make_face(cmap=cmap_table([(3, 1, four)]), glyphs=200)
        self.assertEqual(face.cmap, {65: 100, 66: 101, 67: 102, 70: 9})
        twelve = format12([(0x41, 0x43, 7), (0x1F600, 0x1F601, 50)])
        face = make_face(
            cmap=cmap_table([(3, 1, four), (3, 10, twelve)]), glyphs=200
        )
        self.assertEqual(face.cmap[0x42], 8)
        self.assertEqual(face.cmap[0x1F601], 51)
        self.assertEqual(face.cmap[70], 9)

    def test_cmap_refuses_unordered_groups(self):
        with self.assertRaises(opentype.OpenTypeError):
            make_face(
                cmap=cmap_table(
                    [(3, 10, format12([(10, 20, 1), (15, 30, 5)]))]
                )
            )

    def pair_face(self, subtables, kind=opentype.LOOKUP_PAIR, wrap=False):
        if wrap:
            subtables = [extension(kind, s) for s in subtables]
            kind = opentype.LOOKUP_GPOS_EXTENSION
        return make_face(gpos=layout_table(b"kern", [lookup(kind, subtables)]))

    def test_format1_unlisted_pair_falls_through(self):
        first = pair_format1({1: {2: -10}})
        second = pair_format1({1: {3: -20}, 4: {5: -30}})
        face = self.pair_face([first, second])
        self.assertEqual(opentype.kern_pair(face, 1, 2), -10)
        self.assertEqual(opentype.kern_pair(face, 1, 3), -20)
        self.assertEqual(opentype.kern_pair(face, 4, 5), -30)
        self.assertEqual(opentype.kern_pair(face, 1, 9), 0)

    def test_format1_listed_zero_decides(self):
        face = self.pair_face(
            [pair_format1({1: {2: 0}}), pair_format1({1: {2: -20}})]
        )
        self.assertEqual(opentype.kern_pair(face, 1, 2), 0)

    def test_format2_zero_decides(self):
        # The first subtable covers glyph 1 and answers 0 for (1, 3) through
        # class 0; the second would answer -20. HarfBuzz stops at the first.
        zero = pair_format2([1], {1: 1}, {2: 1}, [[0, 0], [0, -5]])
        later = pair_format1({1: {3: -20}})
        face = self.pair_face([zero, later])
        self.assertEqual(opentype.kern_pair(face, 1, 3), 0)
        self.assertEqual(opentype.kern_pair(face, 1, 2), -5)
        self.assertEqual(opentype.kern_pair(face, 1, 99), 0)

    def test_format2_class_past_the_counts_falls_through(self):
        short = pair_format2([1], {1: 1}, {2: 1}, [[0]])
        later = pair_format1({1: {2: -20}})
        face = self.pair_face([short, later])
        self.assertEqual(opentype.kern_pair(face, 1, 2), -20)

    def test_uncovered_first_glyph_falls_through(self):
        a = pair_format2([7], {7: 1}, {2: 1}, [[0, 0], [0, -5]])
        b = pair_format1({1: {2: -20}})
        face = self.pair_face([a, b])
        self.assertEqual(opentype.kern_pair(face, 1, 2), -20)

    def test_extension(self):
        face = self.pair_face([pair_format1({1: {2: -10}})], wrap=True)
        self.assertEqual(opentype.kern_pair(face, 1, 2), -10)
        self.assertEqual(opentype.kerning(face)[0], {(1, 2): -10})

    def test_lookups_add_up(self):
        one = lookup(opentype.LOOKUP_PAIR, [pair_format1({1: {2: -10}})])
        two = lookup(
            opentype.LOOKUP_PAIR, [pair_format1({1: {2: -4}, 3: {4: 6}})]
        )
        face = make_face(gpos=layout_table(b"kern", [one, two]))
        self.assertEqual(opentype.kerning(face)[0], {(1, 2): -14, (3, 4): 6})

    def test_other_value_fields_are_reported(self):
        # Value format 0x5: XPlacement and XAdvance.
        cov = coverage([1])
        pair_set = u16(1, 2, 3, 7)
        subtable = u16(1, 12, 5, 0, 1, 12 + len(cov)) + cov + pair_set
        face = self.pair_face([subtable])
        pairs, report = opentype.kerning(face)
        self.assertEqual(pairs, {(1, 2): 7})
        self.assertTrue(any("XPlacement" in line for line in report), report)

    def test_scripts_with_different_lists_are_reported(self):
        feature = u16(0, 1, 0)
        other = u16(0, 1, 1)
        features = (
            u16(2)
            + b"kern"
            + u16(14)
            + b"kern"
            + u16(14 + len(feature))
            + feature
            + other
        )

        def script(index):
            return u16(4, 0) + u16(0, 0xFFFF, 1, index)

        scripts = (
            u16(2)
            + b"DFLT"
            + u16(14)
            + b"latn"
            + u16(14 + 4 + 8)
            + script(0)
            + script(1)
        )
        lookups = [
            lookup(opentype.LOOKUP_PAIR, [pair_format1({1: {2: -10}})]),
            lookup(opentype.LOOKUP_PAIR, [pair_format1({1: {2: -4}})]),
        ]
        body, offsets = lay_out(lookups)
        lookup_list = u16(2, *[6 + o for o in offsets]) + body
        head = 10
        table = (
            u16(
                1,
                0,
                head,
                head + len(scripts),
                head + len(scripts) + len(features),
            )
            + scripts
            + features
            + lookup_list
        )
        face = make_face(gpos=table)
        pairs, report = opentype.kerning(face)
        self.assertEqual(pairs, {(1, 2): -10})
        self.assertTrue(any("latn" in line for line in report), report)

    def test_single_substitution(self):
        one = u16(1, 6, 5) + coverage([10, 11])
        two = u16(2, 8, 1, 30) + coverage([12])
        gsub = layout_table(b"tnum", [lookup(1, [one, two])])
        face = make_face(gsub=gsub)
        self.assertEqual(
            opentype.substitutions(face), {10: 15, 11: 16, 12: 30}
        )
        self.assertEqual(opentype.substitutions(face, b"zero"), {})

    def test_substitution_extension_and_chain(self):
        a = lookup(7, [extension(1, u16(2, 8, 1, 20) + coverage([10]))])
        b = lookup(1, [u16(2, 8, 1, 40) + coverage([20])])
        face = make_face(gsub=layout_table(b"tnum", [a, b]))
        self.assertEqual(opentype.substitutions(face), {10: 40, 20: 40})

    def test_truncation_is_refused(self):
        face = self.pair_face([pair_format1({1: {2: -10}})])
        data = face.data
        offset, length = face.tables[b"GPOS"]
        broken = bytearray(data)
        struct.pack_into(">H", broken, offset + 4, 0x7000)
        with self.assertRaises(opentype.OpenTypeError):
            opentype.kerning(opentype.load(bytes(broken)))

    def test_to_pixels(self):
        self.assertEqual(opentype.to_pixels(-140, 853, 2048), -1)
        self.assertEqual(opentype.to_pixels(64, 1024, 2048), 1)
        self.assertEqual(opentype.to_pixels(-64, 1024, 2048), -1)
        self.assertEqual(opentype.to_pixels(0, 1024, 2048), 0)
        self.assertEqual(opentype.to_pixels(63, 1024, 2048), 0)
        self.assertEqual(opentype.to_pixels(192, 1024, 2048), 2)
        self.assertEqual(opentype.to_pixels(-192, 1024, 2048), -2)


class InterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.face = opentype.load(FONT.read_bytes())
        cls.lines = [
            line
            for line in REFERENCE.read_text(encoding="utf-8").splitlines()
            if not line.startswith("#")
        ]
        cls.header = [
            line
            for line in REFERENCE.read_text(encoding="utf-8").splitlines()
            if line.startswith("#")
        ]

    def test_header_matches_the_font(self):
        digest = hashlib.sha256(FONT.read_bytes()).hexdigest()
        text = " ".join(self.header)
        self.assertIn(digest, text)
        self.assertIn(f"units_per_em {self.face.units_per_em}", text)
        self.assertIn("# harfbuzz ", text)

    def test_inter_is_consistent(self):
        self.assertEqual(self.face.units_per_em, 2048)
        _, report = opentype.kerning(
            self.face, [self.face.cmap[c] for c in range(0x20, 0x7F)]
        )
        self.assertEqual(report, [])

    def test_strings(self):
        count = nonzero = 0
        for line in self.lines:
            if not line.startswith("S "):
                continue
            _, codes, glyphs, kerns = line.split()
            codes = [int(c, 16) for c in codes.split(",")]
            glyphs = [int(g) for g in glyphs.split(",")]
            kerns = [int(k) for k in kerns.split(",")]
            self.assertEqual(glyphs, [self.face.cmap[c] for c in codes], line)
            for index in range(len(glyphs) - 1):
                self.assertEqual(
                    opentype.kern_pair(
                        self.face, glyphs[index], glyphs[index + 1]
                    ),
                    kerns[index],
                    f"{line} at {index}",
                )
                nonzero += kerns[index] != 0
            self.assertEqual(kerns[-1], 0)
            count += 1
        self.assertEqual(count, 200)
        self.assertGreater(nonzero, 100)

    def test_all_ascii_pairs(self):
        rows = [line.split() for line in self.lines if line.startswith("P ")]
        self.assertEqual(len(rows), 95)
        glyphs = [self.face.cmap[c] for c in range(0x20, 0x7F)]
        table, _ = opentype.kerning(self.face, glyphs)
        for row in rows:
            first = self.face.cmap[int(row[1], 16)]
            values = [int(v) for v in row[2:]]
            self.assertEqual(len(values), 95)
            for second, expected in zip(glyphs, values):
                self.assertEqual(
                    opentype.kern_pair(self.face, first, second), expected
                )
                self.assertEqual(table.get((first, second), 0), expected)

    def test_tabular_digits(self):
        rows = [line.split() for line in self.lines if line.startswith("N ")]
        self.assertEqual(len(rows), 10)
        mapping = opentype.substitutions(self.face)
        for _, code, plain, tabular in rows:
            self.assertEqual(self.face.cmap[int(code, 16)], int(plain))
            self.assertEqual(mapping[int(plain)], int(tabular))

    def test_to_pixels_pins(self):
        rows = [line.split() for line in self.lines if line.startswith("U ")]
        self.assertGreater(len(rows), 100)
        for _tag, units, em64, upem, pixels in rows:
            self.assertEqual(
                opentype.to_pixels(int(units), int(em64), int(upem)),
                int(pixels),
                f"{units} {em64} {upem}",
            )

    def test_damaged_tables_raise_only_opentype_errors(self):
        rng = random.Random(7)
        glyphs = [self.face.cmap[c] for c in range(0x41, 0x5B)]
        for _ in range(150):
            data = bytearray(self.face.data)
            tag = rng.choice([b"GPOS", b"GSUB", b"cmap"])
            offset, length = self.face.tables[tag]
            for _ in range(rng.randint(1, 3)):
                data[offset + rng.randrange(min(length, 4096))] = (
                    rng.randrange(256)
                )
            try:
                face = opentype.load(bytes(data))
                opentype.kerning(face, glyphs)
                opentype.substitutions(face)
            except opentype.OpenTypeError:
                pass


if __name__ == "__main__":
    unittest.main(verbosity=0)
