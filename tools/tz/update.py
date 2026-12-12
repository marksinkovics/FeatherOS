#!/usr/bin/env python3
"""Rebuilds initramfs/zoneinfo/ from the pinned tzdata.zi and zone.tab.

Uses the host's zic. The zone set is the zone.tab names plus UTC; each file
is zic's slim form (TZif version 2 or later, the footer carrying the rule
that continues the table). Run by hand:
    python3 tools/tz/update.py [--check]
"""

import argparse
import hashlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parent.parent / "initramfs" / "zoneinfo"


def zone_names() -> list[str]:
    names = {"UTC"}
    for line in (HERE / "zone.tab").read_text().splitlines():
        if line and not line.startswith("#"):
            names.add(line.split("\t")[2])
    return sorted(names)


def build(target: Path) -> None:
    source = (HERE / "tzdata.zi").read_text()
    version = re.search(r"# version (\S+)", source)
    with tempfile.TemporaryDirectory() as scratch:
        compiled = Path(scratch)
        subprocess.run(
            [
                "zic",
                "-b",
                "slim",
                "-d",
                str(compiled),
                str(HERE / "tzdata.zi"),
            ],
            check=True,
        )
        sums = []
        for name in zone_names():
            data = (compiled / name).resolve().read_bytes()
            path = target / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            sums.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
        (target / "SHA256SUMS").write_text("".join(sums))
        (target / "VERSION").write_text(
            (version.group(1) if version else "unknown") + "\n"
        )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--check",
        action="store_true",
        help="fail if the committed files differ",
    )
    arguments = parser.parse_args()
    if not arguments.check:
        if OUT.exists():
            shutil.rmtree(OUT)
        build(OUT)
        return 0
    with tempfile.TemporaryDirectory() as scratch:
        build(Path(scratch))
        if (Path(scratch) / "SHA256SUMS").read_text() != (
            OUT / "SHA256SUMS"
        ).read_text():
            print(
                "initramfs/zoneinfo differs from tools/tz/update.py's output",
                file=sys.stderr,
            )
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
