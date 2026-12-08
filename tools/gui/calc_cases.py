#!/usr/bin/env python3
"""Writes tests/unit/user/apps/calc_cases.inc: random key sequences for the
Calculator's keypad (design M44 1.8, T28) with the display each leaves, worked
out in Python's exact `fractions` and a rounding written here on integers, not
with the code under test.

A key is one character: 0-9 . + - * / = C, n (the sign key), % and b
(backspace). `calc_cases.py --check` compares the committed file."""

from __future__ import annotations

import random
import sys
from fractions import Fraction
from pathlib import Path

OUTPUT = (
    Path(__file__).resolve().parents[2] / "tests/unit/user/apps/calc_cases.inc"
)
CASES = 500
SEED = 38
DIGITS = 10
# The values of the 64-bit fractions stay far from overflow, so the machine
# under test and this model agree.
LIMIT = 10**8


def display(value: Fraction) -> str:
    if value == 0:
        return "0"
    sign = "-" if value < 0 else ""
    magnitude = abs(value)
    exponent = 0
    while magnitude >= 10 ** (exponent + 1):
        exponent += 1
    while magnitude < 10**exponent:
        exponent -= 1
    scaled = magnitude / Fraction(10) ** (exponent - DIGITS)
    shown = int(scaled)
    digits = str(shown // 10)
    if shown % 10 >= 5:
        digits = str(int(digits) + 1)
        if len(digits) > DIGITS:
            digits = digits[:DIGITS]
            exponent += 1
    digits = digits.rstrip("0") or "0"
    if exponent >= DIGITS or exponent < -4:
        mantissa = digits[0] + ("." + digits[1:] if len(digits) > 1 else "")
        return (
            f"{sign}{mantissa}e{'-' if exponent < 0 else '+'}{abs(exponent)}"
        )
    if exponent >= 0:
        whole = digits[: exponent + 1].ljust(exponent + 1, "0")
        fraction = digits[exponent + 1 :]
        return sign + whole + ("." + fraction if fraction else "")
    return f"{sign}0.{'0' * (-exponent - 1)}{digits}"


def parse(text: str) -> Fraction:
    value = Fraction(text.lstrip("-") or "0")
    return -value if text.startswith("-") else value


class Model:
    def __init__(self) -> None:
        self.reset()

    def reset(self) -> None:
        self.text = "0"
        self.value = Fraction(0)
        self.accumulator = Fraction(0)
        self.operator = None
        self.fresh = True
        self.replace = False
        self.error = False

    def digit_count(self) -> int:
        return sum(c.isdigit() for c in self.text)

    def press(self, key: str) -> None:
        if key == "C":
            self.reset()
            return
        if self.error:
            return
        if key.isdigit():
            if self.fresh or self.replace or self.text == "0":
                self.set(key)
            elif self.digit_count() < DIGITS:
                self.set(self.text + key)
            self.fresh = self.replace = False
        elif key == ".":
            if self.fresh or self.replace:
                self.set("0.")
            elif "." not in self.text and self.digit_count() < DIGITS:
                self.set(self.text + ".")
            self.fresh = self.replace = False
        elif key == "n":
            if self.value != 0:
                self.value = -self.value
                self.text = (
                    self.text[1:] if self.text[0] == "-" else "-" + self.text
                )
        elif key == "%":
            self.value = self.value / 100
            self.text = display(self.value)
            self.replace = True
        elif key == "b":
            if not (self.fresh or self.replace):
                self.set(
                    self.text[:-1] if self.text[:-1] not in ("", "-") else "0"
                )
        else:
            self.operate(key)

    def set(self, text: str) -> None:
        self.text = text
        self.value = parse(text)

    def operate(self, key: str) -> None:
        if self.operator is not None and not self.fresh:
            if self.operator == "/" and self.value == 0:
                self.error = True
                self.text = "Error"
                return
            left, right = self.accumulator, self.value
            self.value = {
                "+": left + right,
                "-": left - right,
                "*": left * right,
                "/": left / right if right else left,
            }[self.operator]
            self.text = display(self.value)
        self.accumulator = self.value
        self.operator = None if key == "=" else key
        self.fresh = True
        self.replace = False

    def within_limits(self) -> bool:
        return all(
            abs(f.numerator) < LIMIT and f.denominator < LIMIT
            for f in (self.value, self.accumulator)
        )


def entry(rng: random.Random) -> str:
    whole = str(rng.randint(0, 10 ** rng.randint(0, 3)))
    if rng.random() < 0.3:
        whole += "." + "".join(
            rng.choice("0123456789") for _ in range(rng.randint(0, 2))
        )
    return whole


def sequence(rng: random.Random) -> str:
    keys = entry(rng)
    for _ in range(rng.randint(1, 4)):
        if rng.random() < 0.08:
            keys += rng.choice(["n", "%", "b", "C"])
        keys += rng.choice("+-*/") + entry(rng)
    if rng.random() < 0.8:
        keys += "="
        if rng.random() < 0.2:
            keys += rng.choice(["=", "+1=", "n", "%"])
    return keys


def cases() -> list[tuple[str, str]]:
    rng = random.Random(SEED)
    found: list[tuple[str, str]] = []
    while len(found) < CASES:
        keys = sequence(rng)
        model = Model()
        ok = True
        for key in keys:
            model.press(key)
            if not model.error and not model.within_limits():
                ok = False
                break
        if ok:
            found.append((keys, model.text))
    return found


def render() -> str:
    lines = ["// Generated by tools/gui/calc_cases.py; do not edit."]
    lines += [f'{{"{keys}", "{shown}"}},' for keys, shown in cases()]
    return "\n".join(lines) + "\n"


def main() -> int:
    text = render()
    if "--check" in sys.argv[1:]:
        if OUTPUT.read_text() != text:
            print(f"{OUTPUT} is out of date", file=sys.stderr)
            return 1
        return 0
    OUTPUT.write_text(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
