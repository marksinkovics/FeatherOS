#!/usr/bin/env python3
"""Assembles the FeatherOS SDK for one architecture.

See "Host SDK" in docs/development/build.md. The SDK folder holds include/c
(the C library's headers), include/c++ (the C++ library's), include/user and
what it includes from src/ (the toolkit's headers, found by following the
quoted includes from the roots below), lib/ (static libraries, crt0.o and the
linker script) and cmake/featheros-toolchain.cmake."""

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)

# Headers an app uses directly; everything they include comes along.
ROOT_DIRECTORIES = (
    "user/ui",
    "user/graphics",
    "user/image",
    "user/text",
    "user/desktop/client",
    "user/desktop/wire",
)
ROOT_FILES = ("user/command_line.h", "user/process.h")

ARCH_FLAGS = {
    "x86_64": "-mno-red-zone",
    "aarch64": (
        "-mcpu=generic -march=armv8-a -mno-outline-atomics -mcmodel=small"
    ),
}


def resolve(source_root, current, name):
    for candidate in (current.parent / name, source_root / name):
        if candidate.is_file():
            return candidate.resolve()
    return None


def header_closure(source_root):
    pending = []
    for directory in ROOT_DIRECTORIES:
        pending += sorted((source_root / directory).glob("**/*.h"))
    pending += [source_root / name for name in ROOT_FILES]
    seen = set()
    missing = set()
    while pending:
        path = pending.pop().resolve()
        if path in seen:
            continue
        seen.add(path)
        for name in INCLUDE.findall(path.read_text(encoding="utf-8")):
            found = resolve(source_root, path, name)
            if found is None:
                missing.add(f"{path.relative_to(source_root)}: {name}")
            else:
                pending.append(found)
    return sorted(seen), sorted(missing)


def copy_tree(source, target):
    shutil.copytree(source, target, dirs_exist_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", required=True, choices=sorted(ARCH_FLAGS))
    parser.add_argument("--source-root", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--linker-script", required=True, type=Path)
    parser.add_argument("--crt0", required=True, type=Path)
    parser.add_argument("--library", action="append", default=[], type=Path)
    parser.add_argument(
        "--eh-library",
        type=Path,
        help="libfeatheros_eh.a (tools/llvm/build_eh.sh), copied if it exists",
    )
    parser.add_argument(
        "--zlib-dir",
        type=Path,
        help="libz.a, zlib.h and zconf.h (tools/zlib), copied if they exist",
    )
    arguments = parser.parse_args()

    src = arguments.source_root.resolve()
    out = arguments.out
    if out.exists():
        shutil.rmtree(out)
    (out / "lib").mkdir(parents=True)
    (out / "cmake").mkdir()

    copy_tree(src / "libc" / "include", out / "include" / "c")
    copy_tree(src / "libcxx" / "include", out / "include" / "c++")
    headers, missing = header_closure(src)
    if missing:
        sys.exit(
            "make_sdk.py: unresolved includes:\n  " + "\n  ".join(missing)
        )
    for header in headers:
        target = out / "include" / header.relative_to(src)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(header, target)

    for library in arguments.library:
        name = library.name.replace("_user_support", "_user")
        shutil.copyfile(library, out / "lib" / name)
    has_eh = (
        arguments.eh_library is not None and arguments.eh_library.is_file()
    )
    if has_eh:
        shutil.copyfile(
            arguments.eh_library, out / "lib" / "libfeatheros_eh.a"
        )
    zlib = arguments.zlib_dir
    if zlib is not None and (zlib / "libz.a").is_file():
        shutil.copyfile(zlib / "libz.a", out / "lib" / "libz.a")
        for header in ("zlib.h", "zconf.h"):
            shutil.copyfile(zlib / header, out / "include" / "c" / header)
    shutil.copyfile(arguments.crt0, out / "lib" / "crt0.o")
    shutil.copyfile(arguments.linker_script, out / "lib" / "linker.ld")

    template = (
        Path(__file__).parent / "featheros-toolchain.cmake.in"
    ).read_text()
    toolchain = template.replace(
        "@ARCH_FLAGS@", ARCH_FLAGS[arguments.arch]
    ).replace("@ARCH@", arguments.arch)
    (out / "cmake" / "featheros-toolchain.cmake").write_text(toolchain)
    revision = subprocess.run(
        ["git", "describe", "--always", "--dirty"],
        cwd=Path(__file__).parent,
        capture_output=True,
        text=True,
    ).stdout.strip()
    (out / "VERSION").write_text(
        f"featheros-sdk {arguments.arch} {revision or 'unknown'}\n"
    )
    print(f"SDK for {arguments.arch}: {out} ({len(headers)} toolkit headers)")


if __name__ == "__main__":
    main()
