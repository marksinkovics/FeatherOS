#!/usr/bin/env python3
"""Symbolizes `fprof --stacks` output (fprof-base and fprof-stack lines)
against an unstripped ELF; prints top self, top inclusive and subsystems.

    tools/profile_symbolize.py session.txt ELF

Needs llvm-nm (and llvm-cxxfilt to demangle C++ names) on PATH. Frames are
absolute addresses: the image base is subtracted, and a caller's address is
looked up one byte below its return address.
"""

import argparse
import bisect
import re
import shutil
import subprocess
import sys
from collections import Counter

# First match wins; the last row is the catch-all.
CATEGORIES = (
    (
        "malloc/free/new/delete",
        r"^(malloc|free|calloc|realloc|aligned_alloc|posix_memalign|"
        r"operator new|operator delete|_Znw|_Zdl|.*TailFree|.*FreeBlock|"
        r".*AllocateBlock)",
    ),
    (
        "memcpy/memset/memmove/memcmp/str*",
        r"^(memcpy|memset|memmove|memcmp|bcmp|strlen|strcmp|"
        r"strncmp|strchr|memchr)",
    ),
    (
        "clang Lex/Preprocessor",
        r"clang::(Lexer|Preprocessor|HeaderSearch|ModuleMap|PPLexer)",
    ),
    (
        "clang Serialization/PCM",
        r"clang::(ASTReader|ASTWriter|serialization|ModuleManager|"
        r"InMemoryModuleCache)|llvm::BitstreamCursor",
    ),
    (
        "clang Sema/AST/Parse",
        r"clang::(Sema|Parser|ASTContext|Decl|Stmt|Expr|Type|Sema)",
    ),
    ("Swift ClangImporter", r"swift::(ClangImporter|importer)|ClangImporter"),
    ("Swift Sema/SIL/IRGen", r"swift::|\$s"),
    ("LLVM other", r"^llvm::"),
    ("other", r""),
)


def Read(path):
    base = 0
    stacks = []
    for line in open(path, errors="replace"):
        line = line.strip()
        match = re.match(r"^fprof-base ([0-9a-f]+)$", line)
        if match:
            base = int(match.group(1), 16)
            continue
        match = re.match(r"^fprof-stack (\d+)((?: [0-9a-f]+)+)$", line)
        if match:
            frames = [int(item, 16) for item in match.group(2).split()]
            stacks.append((int(match.group(1)), frames))
    return base, stacks


def Symbols(path):
    out = subprocess.run(
        ["llvm-nm", "--defined-only", "-n", path],
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    addresses, names = [], []
    for line in out.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[1] in "TtWwi":
            addresses.append(int(parts[0], 16))
            names.append(parts[2])
    return addresses, names


def Demangle(names):
    if not shutil.which("llvm-cxxfilt"):
        return names
    text = subprocess.run(
        ["llvm-cxxfilt"],
        input="\n".join(names),
        capture_output=True,
        text=True,
    ).stdout.splitlines()
    return text if len(text) == len(names) else names


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("session")
    parser.add_argument("elf")
    parser.add_argument("--top", type=int, default=25)
    args = parser.parse_args()
    base, stacks = Read(args.session)
    if not stacks:
        sys.exit("no fprof-stack lines in " + args.session)
    addresses, raw = Symbols(args.elf)
    cache = {}

    def Name(address, caller):
        key = address - base - (1 if caller else 0)
        if key not in cache:
            index = bisect.bisect_right(addresses, key) - 1
            cache[key] = raw[index] if index >= 0 else hex(key)
        return cache[key]

    unique = sorted(
        {
            Name(a, i > 0)
            for _, frames in stacks
            for i, a in enumerate(frames)
            for _ in [0]
        }
    )
    pretty = dict(zip(unique, Demangle(unique)))
    total = sum(count for count, _ in stacks)
    self_time, inclusive, categories, leaf_category = (
        Counter(),
        Counter(),
        Counter(),
        Counter(),
    )
    patterns = [(name, re.compile(pattern)) for name, pattern in CATEGORIES]

    def Category(name):
        for label, pattern in patterns:
            if pattern.search(name):
                return label
        return "other"

    for count, frames in stacks:
        names = [pretty[Name(a, i > 0)] for i, a in enumerate(frames)]
        self_time[names[0]] += count
        leaf_category[Category(names[0])] += count
        for name in set(names):
            inclusive[name] += count
        for label in {Category(name) for name in names}:
            categories[label] += count

    def Show(title, counter):
        print(f"\n{title}")
        for name, count in counter.most_common(args.top):
            print(f"{100 * count / total:5.1f}% {count:6d}  {name[:140]}")

    print(f"samples {total}")
    Show("top self", self_time)
    Show("top inclusive", inclusive)
    print("\nsubsystem by leaf frame")
    for label, count in leaf_category.most_common():
        print(f"{100 * count / total:5.1f}% {count:6d}  {label}")
    print("\nsubsystem anywhere in the stack (inclusive)")
    for label, count in categories.most_common():
        print(f"{100 * count / total:5.1f}% {count:6d}  {label}")


if __name__ == "__main__":
    Main()
