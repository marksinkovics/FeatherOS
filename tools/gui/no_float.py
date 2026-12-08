#!/usr/bin/env python3
"""Checks that the toolkit and the pixel library use integers only (CTest
gui.no_float, docs/design/M41.md D2 and I1).

no_float.py [PATH ...]

Lexes every C++ source under each PATH (default: src/user/ui,
src/user/graphics, src/user/text and src/user/boot_picture) and fails on a
`float` or `double` keyword, an `_FloatN` type, or a floating-point literal.
Comments, string and character literals and the header names of #include
lines are skipped, so a word in prose is fine."""

from __future__ import annotations

import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
DEFAULT_PATHS = (
    ROOT / "src" / "user" / "boot_picture",
    ROOT / "src" / "user" / "ui",
    ROOT / "src" / "user" / "graphics",
    ROOT / "src" / "user" / "text",
)
SUFFIXES = {".h", ".hpp", ".c", ".cc", ".cpp", ".cxx", ".inc"}

FORBIDDEN = re.compile(r"float|double|_Float\d+x?|__float128|__bf16")
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
# A preprocessing number: digits, letters, dots, digit separators, and a sign
# after an exponent.
NUMBER = re.compile(r"\.?[0-9](?:[eEpP][+-]|[A-Za-z0-9_.]|'[A-Za-z0-9_])*")
STRING_PREFIXES = {"u8", "u", "U", "L"}
RAW_PREFIXES = {"R", "u8R", "uR", "UR", "LR"}


def is_float_literal(text: str) -> bool:
    lowered = text.lower().replace("'", "")
    if lowered.startswith("0x"):
        return "." in lowered or "p" in lowered
    if lowered.startswith("0b"):
        return False
    return "." in lowered or "e" in lowered


def skip_quoted(text: str, start: int, quote: str) -> int:
    """Index after the literal that opens at `start`; a newline ends an
    unterminated one."""
    index = start + 1
    while index < len(text):
        char = text[index]
        if char == "\\":
            index += 2
        elif char == quote:
            return index + 1
        elif char == "\n":
            return index
        else:
            index += 1
    return len(text)


def skip_raw_string(text: str, start: int) -> int:
    """`start` is the opening quote of R"delimiter( ... )delimiter"."""
    open_paren = text.find("(", start)
    if open_paren < 0:
        return len(text)
    closing = ")" + text[start + 1 : open_paren] + '"'
    end = text.find(closing, open_paren)
    return len(text) if end < 0 else end + len(closing)


def findings(text: str) -> list[tuple[int, str]]:
    """(line, token) for every forbidden token of the source text."""
    found: list[tuple[int, str]] = []
    line_start = True
    index = 0
    line = 1
    length = len(text)

    def advance(to: int) -> None:
        nonlocal index, line
        line += text.count("\n", index, to)
        index = to

    while index < length:
        char = text[index]
        if char == "\n":
            line_start = True
            advance(index + 1)
        elif char in " \t\r\f\v":
            advance(index + 1)
        elif text.startswith("//", index):
            end = index
            while end < length and text[end] != "\n":
                # A backslash before the newline continues the comment.
                end += (
                    2
                    if text[end] == "\\" and text[end + 1 : end + 2] == "\n"
                    else 1
                )
            advance(min(end, length))
        elif text.startswith("/*", index):
            end = text.find("*/", index + 2)
            advance(length if end < 0 else end + 2)
        elif char == "#" and line_start:
            match = re.match(
                r"#\s*(?:include|import|include_next)\s*<[^>\n]*>",
                text[index:],
            )
            advance(index + (match.end() if match else 1))
            line_start = False
        elif char == '"':
            advance(skip_quoted(text, index, '"'))
            line_start = False
        elif char == "'":
            advance(skip_quoted(text, index, "'"))
            line_start = False
        elif char.isdigit() or (
            char == "." and text[index + 1 : index + 2].isdigit()
        ):
            match = NUMBER.match(text, index)
            assert match is not None
            if is_float_literal(match.group()):
                found.append((line, match.group()))
            advance(match.end())
            line_start = False
        elif char.isalpha() or char == "_":
            match = IDENTIFIER.match(text, index)
            assert match is not None
            word = match.group()
            after = match.end()
            if text[after : after + 1] == '"' and word in RAW_PREFIXES:
                advance(skip_raw_string(text, after))
            elif (
                text[after : after + 1] in ('"', "'")
                and word in STRING_PREFIXES
            ):
                advance(skip_quoted(text, after, text[after]))
            else:
                if FORBIDDEN.fullmatch(word):
                    found.append((line, word))
                advance(after)
            line_start = False
        else:
            advance(index + 1)
            line_start = False
    return found


def sources(path: Path) -> list[Path]:
    if path.is_file():
        return [path]
    return sorted(
        entry
        for entry in path.rglob("*")
        if entry.is_file() and entry.suffix in SUFFIXES
    )


def main(argv: list[str]) -> int:
    paths = [Path(argument) for argument in argv] or list(DEFAULT_PATHS)
    problems = 0
    checked = 0
    for path in paths:
        if not path.exists():
            print(f"no_float: {path} does not exist")
            return 2
        for source in sources(path):
            checked += 1
            text = source.read_text(encoding="utf-8", errors="replace")
            for line, token in findings(text):
                print(f"{source}:{line}: {token}")
                problems += 1
    if problems:
        print(
            f"no_float: {problems} floating-point token(s);"
            " the toolkit is integer only"
        )
        return 1
    print(f"no_float: {checked} files, no float or double")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
