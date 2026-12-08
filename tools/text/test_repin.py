#!/usr/bin/env python3
"""Self test of repin.py on a fabricated run log and fabricated pictures."""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPIN = HERE / "repin.py"


def ppm(path: Path, width: int, height: int, paint) -> None:
    body = bytearray()
    for y in range(height):
        for x in range(width):
            body += bytes(paint(x, y))
    path.write_bytes(b"P6\n%d %d\n255\n" % (width, height) + bytes(body))


def run(*arguments: object) -> subprocess.CompletedProcess:
    return subprocess.run(
        [sys.executable, str(REPIN), *map(str, arguments)],
        capture_output=True,
        text=True,
    )


class RepinTest(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.before = self.root / "before"
        self.after = self.root / "after"
        self.before.mkdir()
        self.after.mkdir()
        self.source = self.root / "pins_tests.cpp"
        self.source.write_text(
            "\n".join(
                [
                    'TEST_CASE("first picture", "[x]")',
                    "{",
                    "    CHECK(sheet.Checksum() == 1648750494U);",
                    "    CHECK(0x6234ABCDU == other.Checksum());",
                    "    CHECK(width == 20); CHECK(sheet.Checksum() == 7U);",
                    "    CHECK(three == 3U && sheet.Checksum() == 3U);",
                    "}",
                    "",
                ]
            )
        )
        ppm(self.before / "6245ef9e.ppm", 4, 3, lambda x, y: (x, y, 0))
        ppm(
            self.after / "00000001.ppm",
            4,
            3,
            lambda x, y: (x, y, 9 if (x, y) in ((1, 1), (2, 2)) else 0),
        )
        ppm(self.before / "6234abcd.ppm", 2, 2, lambda x, y: (5, 5, 5))
        ppm(self.after / "00000002.ppm", 3, 2, lambda x, y: (5, 5, 5))
        for same in ("0000000b",):
            ppm(self.before / f"{same}.ppm", 2, 2, lambda x, y: (1, 2, 3))
            ppm(self.after / f"{same}.ppm", 2, 2, lambda x, y: (1, 2, 3))
        self.log = self.root / "run.txt"

    def tearDown(self) -> None:
        self.folder.cleanup()

    def write_log(self, extra: str = "") -> None:
        path = self.source
        self.log.write_text(
            "RNG seed: 1\n"
            f"{path}:3: FAILED: sheet.Checksum() == 1648750494U for: 1\n"
            "==\n1648750494 (0x6245ef9e)\n"
            f"{path}:4: FAILED: 0x6234ABCDU == other.Checksum() for: "
            "1647619021 (0x6234abcd) == 2\n"
            + extra
            + "test cases: 1 | 1 failed\nassertions: 2 | 2 failed\n"
        )

    def test_review_writes_the_page(self) -> None:
        self.write_log()
        result = run("review", self.log, self.before, self.after)
        self.assertEqual(result.returncode, 0, result.stderr)
        page = (self.root / "index.html").read_text()
        self.assertIn("2 pins, 2 pictures changed", page)
        self.assertIn("2 pixels differ", page)
        self.assertIn("the size changed", page)
        self.assertIn("1 pictures unchanged", page)
        self.assertIn("first picture", page)
        self.assertTrue((self.root / "png" / "6245ef9e.png").exists())

    def test_review_stops_on_a_failure_that_is_no_pin(self) -> None:
        self.write_log(f"{self.source}:5: FAILED: ready for: false\n")
        result = run("review", self.log, self.before, self.after)
        self.assertEqual(result.returncode, 1)
        self.assertIn("pins_tests.cpp:5", result.stderr)
        self.assertEqual(run("apply", self.log).returncode, 1)

    def test_review_stops_on_a_pin_without_pictures(self) -> None:
        self.write_log(
            f"{self.source}:5: FAILED: sheet.Checksum() == 7U for: 8 == 7\n"
        )
        result = run("review", self.log, self.before, self.after)
        self.assertEqual(result.returncode, 1)
        self.assertIn("no picture", result.stderr)

    def test_apply_rewrites_both_literals_and_keeps_their_form(self) -> None:
        self.write_log()
        result = run("apply", self.log)
        self.assertEqual(result.returncode, 0, result.stderr)
        text = self.source.read_text()
        self.assertIn("sheet.Checksum() == 1U);", text)
        self.assertIn("CHECK(0x00000002U == other", text)

    def test_apply_writes_hex_in_the_literals_case(self) -> None:
        self.source.write_text("CHECK(a == 0xABCD);\nCHECK(b == 0xabcd);\n")
        self.log.write_text(
            f"{self.source}:1: FAILED: a == 0xABCD for: 43962 (0xabba) == "
            "43981 (0xabcd)\n"
            f"{self.source}:2: FAILED: b == 0xabcd for: 4096 (0x1000) == "
            "43981 (0xabcd)\n"
        )
        self.assertEqual(run("apply", self.log).returncode, 0)
        self.assertEqual(
            self.source.read_text(),
            "CHECK(a == 0xABBA);\nCHECK(b == 0x1000);\n",
        )

    def test_apply_refuses_a_line_with_the_literal_twice(self) -> None:
        self.source.write_text("CHECK(a == 5U); CHECK(b == 5U);\n")
        self.log.write_text(f"{self.source}:1: FAILED: a == 5U for: 6 == 5\n")
        original = self.source.read_text()
        result = run("apply", self.log)
        self.assertEqual(result.returncode, 1)
        self.assertIn("exactly once", result.stderr)
        self.assertEqual(self.source.read_text(), original)

    def test_apply_writes_nothing_when_one_line_is_refused(self) -> None:
        self.write_log(
            f"{self.source}:6: FAILED: sheet.Checksum() == 9U for: 4 == 9\n"
        )
        original = self.source.read_text()
        self.assertEqual(run("apply", self.log).returncode, 1)
        self.assertEqual(self.source.read_text(), original)

    def test_a_second_apply_finds_nothing_to_rewrite(self) -> None:
        self.write_log()
        self.assertEqual(run("apply", self.log).returncode, 0)
        self.assertEqual(run("apply", self.log).returncode, 1)

    def array_log(self, line: str, shown: str) -> None:
        self.log.write_text(
            f"{self.source}:{line}: FAILED: got.Checksum() == Pins[index] "
            f"for: {shown}\n"
        )

    def test_an_array_pin_is_rewritten_where_its_literal_is(self) -> None:
        tests = self.root / "tests"
        tests.mkdir()
        table = tests / "table_tests.cpp"
        table.write_text("const uint32_t Pins[] = {0x00ABCDEF, 77};\n")
        self.source.write_text("CHECK(got.Checksum() == Pins[index]);\n")
        self.array_log("1", "5 (0x5) == 11259375 (0xabcdef)")
        result = run("apply", self.log, "--tests", tests)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(
            table.read_text(), "const uint32_t Pins[] = {0x00000005, 77};\n"
        )

    def test_an_array_pin_on_the_left_works_too(self) -> None:
        tests = self.root / "tests"
        tests.mkdir()
        table = tests / "table_tests.h"
        table.write_text("constexpr uint32_t Pins[] = {123456};\n")
        self.source.write_text("CHECK(Pins[0] == got.Checksum());\n")
        self.log.write_text(
            f"{self.source}:1: FAILED: Pins[0] == got.Checksum() for: "
            "123456 (0x1e240) == 9 (0x9)\n"
        )
        self.assertEqual(
            run("apply", self.log, "--tests", tests).returncode, 0
        )
        self.assertEqual(
            table.read_text(), "constexpr uint32_t Pins[] = {9};\n"
        )

    def test_an_array_pin_found_twice_is_refused(self) -> None:
        tests = self.root / "tests"
        tests.mkdir()
        (tests / "a_tests.cpp").write_text("uint32_t A[] = {123456};\n")
        (tests / "b_tests.cpp").write_text("uint32_t B[] = {123456};\n")
        self.source.write_text("CHECK(got.Checksum() == Pins[index]);\n")
        self.array_log("1", "9 (0x9) == 123456 (0x1e240)")
        result = run("apply", self.log, "--tests", tests)
        self.assertEqual(result.returncode, 1)
        self.assertIn("exactly once", result.stderr)
        self.assertEqual(
            (tests / "a_tests.cpp").read_text(), "uint32_t A[] = {123456};\n"
        )

    def test_two_expressions_without_a_literal_or_element_stop(self) -> None:
        self.source.write_text("CHECK(a.Checksum() == b.Checksum());\n")
        self.log.write_text(
            f"{self.source}:1: FAILED: a.Checksum() == b.Checksum() for: "
            "1 == 2\n"
        )
        self.assertEqual(run("apply", self.log).returncode, 1)


if __name__ == "__main__":
    unittest.main()
