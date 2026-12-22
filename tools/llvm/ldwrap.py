#!/usr/bin/env python3
"""CMake link rule wrapper: runs ld.lld without the compiler driver's flags.

SWIFT_TOOLCHAIN_BIN names the toolchain's bin directory.
"""

import os
import subprocess
import sys

DROPPED_PREFIXES = (
    "--target",
    "-f",
    "-O",
    "-D",
    "-nostd",
    "-m",
    "-std",
    "-g",
    "-I",
    "-W",
    "-U",
)
DROPPED_LINKER_FLAGS = ("--no-undefined-version", "-undefined-version")


def Main():
    toolchain = os.environ["SWIFT_TOOLCHAIN_BIN"]
    out = []
    args = sys.argv[1:]
    i = 0
    while i < len(args):
        arg = args[i]
        if arg.startswith("-Wl,"):
            out += arg[4:].split(",")
        elif arg in ("-isystem", "-include", "-x"):
            i += 1
        elif arg.startswith(DROPPED_PREFIXES) and arg != "-fuse-ld":
            pass
        elif arg == "-pthread":
            pass
        else:
            out.append(arg)
        i += 1
    out = [
        o
        for o in out
        if o not in DROPPED_LINKER_FLAGS
        and not o.startswith("--version-script")
    ]
    sys.exit(subprocess.call([toolchain + "/ld.lld"] + out))


Main()
