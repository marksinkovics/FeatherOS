#!/usr/bin/env python3
"""Demangles the names in KERN/BACKTRACE lines of a smoke log or serial dump.

Usage: demangle_backtrace.py [FILE]   (stdin when FILE is missing or "-")

Uses c++filt (or llvm-cxxfilt) when installed; otherwise a minimal fallback
that restores the qualified name of plain and nested functions and drops the
parameter types. Lines that are not backtrace lines pass through unchanged."""

from __future__ import annotations

import re
import shutil
import subprocess
import sys

LINE = re.compile(
    r"^(?P<head>.*KERN/BACKTRACE #\d+ \S+ )(?P<name>\S+?)"
    r"(?P<tail>\+0x[0-9a-fA-F]+|\+\d+)?\s*$"
)


def fallback(name: str) -> str:
    """Handles _Z<len><id>, _ZN(<len><id>)+E and the C1/C2/D0/D1/D2 forms."""
    if not name.startswith("_Z"):
        return name
    pos = 2
    parts: list[str] = []
    nested = name.startswith("N", pos)
    if nested:
        pos += 1
        while pos < len(name) and name[pos] in "KVr":
            pos += 1
    while pos < len(name):
        match = re.compile(r"\d+").match(name, pos)
        if not match:
            break
        length = int(match.group())
        start = match.end()
        if start + length > len(name):
            return name
        parts.append(name[start : start + length])
        pos = start + length
        if not nested:
            break
    if not parts:
        return name
    rest = name[pos:]
    if nested:
        ctor = re.match(r"([CD])([0-2])", rest)
        if ctor:
            leaf = parts[-1]
            parts.append(("~" if ctor.group(1) == "D" else "") + leaf)
            rest = rest[2:]
        if rest.startswith("E"):
            rest = rest[1:]
    return "::".join(parts) + ("(...)" if rest else "")


def make_demangler():
    for tool in ("c++filt", "llvm-cxxfilt"):
        path = shutil.which(tool)
        if path:

            def run(names: list[str], path: str = path) -> list[str]:
                out = subprocess.run(
                    [path],
                    input="\n".join(names) + "\n",
                    capture_output=True,
                    text=True,
                    check=True,
                ).stdout.splitlines()
                return out if len(out) == len(names) else names

            return run
    return lambda names: [fallback(n) for n in names]


def demangle_lines(lines: list[str], demangle=None) -> list[str]:
    demangle = demangle or make_demangler()
    hits = [(i, LINE.match(line.rstrip("\n"))) for i, line in enumerate(lines)]
    hits = [(i, m) for i, m in hits if m]
    names = demangle([m.group("name") for _, m in hits]) if hits else []
    result = list(lines)
    for (i, m), new in zip(hits, names):
        result[i] = f"{m.group('head')}{new}{m.group('tail') or ''}\n"
    return result


def main() -> int:
    source = sys.argv[1] if len(sys.argv) > 1 else "-"
    handle = sys.stdin if source == "-" else open(source, errors="replace")
    with handle:
        lines = handle.readlines()
    sys.stdout.write("".join(demangle_lines(lines)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
