#!/usr/bin/env python3
import os
import subprocess
import sys

TC = os.environ["SWIFT_TOOLCHAIN_BIN"]
out = []
a = sys.argv[1:]
i = 0
while i < len(a):
    x = a[i]
    if x.startswith("-Wl,"):
        out += x[4:].split(",")
    elif x == "-isystem" or x == "-include" or x == "-x":
        i += 1
    elif x.startswith(
        (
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
    ) and x not in ("-fuse-ld",):
        pass
    elif x == "-pthread":
        pass
    else:
        out.append(x)
    i += 1
out = [
    o
    for o in out
    if o not in ("--no-undefined-version", "-undefined-version")
    and not o.startswith("--version-script")
]
sys.exit(subprocess.call([TC + "/ld.lld"] + out))
