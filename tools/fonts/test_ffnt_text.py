#!/usr/bin/env python3
"""Tests of ffnt.py's shape, measure and render_text on a small font with a
kerning matrix and a tabular substitution (T8 to T10 of docs/design/text-x3.md,
the Python half)."""

from __future__ import annotations

import unittest

import ffnt
from ffnt import Font, Glyph, Kerning

EM = 13
FIRST = {"A": 1, "T": 2}
SECOND = {"V": 1, "A": 2}


def glyph(code_point: int, advance: int, first=0, second=0) -> Glyph:
    return Glyph(code_point, 0, 8, advance, [bytes([15, 15])], first, second)


def make_font(values: list[int]) -> Font:
    encoded = [
        glyph(ord(c), 6 + ord(c) % 3, FIRST.get(c, 0), SECOND.get(c, 0))
        for c in "12 AFTVa"
    ]
    encoded.sort(key=lambda g: g.code_point)
    font = Font("test", "n", False, EM, 16, 13, 3, 0)
    font.glyphs = [glyph(0, 7), *encoded]
    font.kerning = Kerning(3, 3, values)
    tabular = glyph(ffnt.UNENCODED, 7)
    font.glyphs.append(tabular)
    one = next(
        i for i, g in enumerate(font.glyphs) if g.code_point == ord("1")
    )
    font.substitutions = [(ffnt.FEATURE_TABULAR, one, len(font.glyphs) - 1)]
    return font


class ShapeTests(unittest.TestCase):
    def setUp(self) -> None:
        self.font = make_font([0, 0, 0, 0, -2, 0, 0, 0, -1])
        self.adv = {c: self.font.find(ord(c)).advance for c in "AVTa "}

    def test_pair_kerning(self) -> None:
        clusters = ffnt.shape(self.font, "AV")
        self.assertEqual(
            [a for _, a in clusters], [self.adv["A"] - 2, self.adv["V"]]
        )
        self.assertEqual(ffnt.shape(self.font, "TA")[0][1], self.adv["T"] - 1)
        self.assertEqual(ffnt.shape(self.font, "VA")[0][1], self.adv["V"])

    def test_nothing_across_controls_boxes_or_the_end(self) -> None:
        self.assertEqual(ffnt.shape(self.font, "A")[0][1], self.adv["A"])
        self.assertEqual(ffnt.shape(self.font, "A\x01V")[0][1], self.adv["A"])
        self.assertEqual(ffnt.shape(self.font, "A中")[0][1], self.adv["A"])
        self.assertEqual(ffnt.shape(self.font, "A ")[0][1], self.adv["A"])
        self.assertEqual(ffnt.shape(self.font, "\x01")[0], (ffnt.NO_GLYPH, 0))

    def test_measure_is_the_clusters_sum(self) -> None:
        self.assertEqual(
            ffnt.measure(self.font, "AVATAR a"),
            sum(a for _, a in ffnt.shape(self.font, "AVATAR a")),
        )
        self.assertEqual(
            ffnt.measure(self.font, "AV"), self.adv["A"] - 2 + self.adv["V"]
        )

    def test_tabular_takes_the_form(self) -> None:
        plain = ffnt.shape(self.font, "1a")
        forms = ffnt.shape(self.font, "1a", tabular=True)
        self.assertNotEqual(plain[0][0], forms[0][0])
        self.assertEqual(forms[0][1], 7)
        self.assertEqual(plain[1], forms[1])

    def test_render_ends_where_the_pen_ends(self) -> None:
        width, height, pixels = ffnt.render_text(
            self.font, "AV", 0, 0xFFFFFF, margin=2
        )
        self.assertEqual(width, ffnt.measure(self.font, "AV") + 4)
        self.assertEqual(height, 16 + 4)
        self.assertEqual(len(pixels), width * height)
        flat = ffnt.render_text(
            make_font([0] * 9), "AV", 0, 0xFFFFFF, margin=2
        )
        self.assertEqual(flat[0], width + 2)

    def test_written_font_reads_back(self) -> None:
        again = ffnt.read(ffnt.write(self.font))
        self.assertEqual(
            ffnt.shape(again, "AVT"), ffnt.shape(self.font, "AVT")
        )
        self.assertEqual(
            ffnt.shape(again, "1", tabular=True),
            ffnt.shape(self.font, "1", tabular=True),
        )


if __name__ == "__main__":
    unittest.main()
