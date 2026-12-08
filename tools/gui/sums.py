"""The lines of initramfs/gui/SHA256SUMS, which outlines.py and boot.py each
write their own file's line of, keeping the others.

A line is `<sha256 hex>  <name>`, and the lines are sorted by name."""

from __future__ import annotations


def merged(existing: str, name: str, digest: str) -> str:
    lines = {}
    for line in existing.splitlines():
        known_digest, _, known_name = line.partition("  ")
        if known_name and known_name != name:
            lines[known_name] = known_digest
    lines[name] = digest
    return "".join(f"{lines[key]}  {key}\n" for key in sorted(lines))
