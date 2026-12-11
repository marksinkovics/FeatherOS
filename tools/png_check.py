#!/usr/bin/env python3
"""Decodes the PNG writer's output with Python's zlib (CTest
graphics.png_oracle, docs/design/screenshot.md T10).

png_check.py PNG_DUMP DIRECTORY

Runs the png_dump host tool, which writes pictures as <name>.png with their
input in <name>.raw, then checks every chunk's CRC, inflates, unfilters and
compares."""

from __future__ import annotations

import array
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

SIGNATURE = b"\x89PNG\r\n\x1a\n"
PICTURES = 6


def chunks(data: bytes) -> list[tuple[bytes, bytes]]:
    if not data.startswith(SIGNATURE):
        raise ValueError("bad signature")
    found = []
    offset = len(SIGNATURE)
    while offset < len(data):
        (length,) = struct.unpack_from(">I", data, offset)
        kind = data[offset + 4 : offset + 8]
        body = data[offset + 8 : offset + 8 + length]
        (crc,) = struct.unpack_from(">I", data, offset + 8 + length)
        if len(body) != length or zlib.crc32(kind + body) != crc:
            raise ValueError(f"bad {kind!r} chunk")
        found.append((kind, body))
        offset += length + 12
    return found


def decode(data: bytes) -> tuple[int, int, int, bytes]:
    found = chunks(data)
    kinds = [kind for kind, _ in found]
    wanted = [b"IHDR", *[b"IDAT"] * (len(kinds) - 2), b"IEND"]
    if kinds != wanted or found[-1][1]:
        raise ValueError(f"unexpected chunks {kinds}")
    header = struct.unpack(">IIBBBBB", found[0][1])
    width, height, depth, colour = header[:4]
    if depth != 8 or colour not in (2, 6) or header[4:] != (0, 0, 0):
        raise ValueError(f"unexpected header {header}")
    channels = 3 if colour == 2 else 4

    inflater = zlib.decompressobj()
    packed = b"".join(body for kind, body in found if kind == b"IDAT")
    stream = inflater.decompress(packed)
    if not inflater.eof or inflater.unused_data:
        raise ValueError("the zlib stream does not end with the last IDAT")
    length = width * channels
    if len(stream) != (length + 1) * height:
        raise ValueError("wrong amount of image data")

    samples = bytearray()
    above = bytearray(length)
    for y in range(height):
        start = y * (length + 1)
        kind = stream[start]
        row = bytearray(stream[start + 1 : start + 1 + length])
        if kind == 1:
            for index in range(channels, length):
                row[index] = (row[index] + row[index - channels]) & 0xFF
        elif kind == 2:
            for index in range(length):
                row[index] = (row[index] + above[index]) & 0xFF
        elif kind != 0:
            raise ValueError(f"unexpected filter {kind}")
        samples += row
        above = row
    return width, height, channels, bytes(samples)


def expected(raw: bytes) -> tuple[int, int, int, bytes]:
    words = array.array("I", raw)
    if sys.byteorder == "big":
        words.byteswap()
    width, height, premultiplied = words[:3]
    pixels = words[3:]
    opaque = not premultiplied or all(pixel >> 24 == 255 for pixel in pixels)
    samples = bytearray()
    for pixel in pixels:
        colour = ((pixel >> 16) & 0xFF, (pixel >> 8) & 0xFF, pixel & 0xFF)
        if opaque:
            samples.extend(colour)
            continue
        alpha = pixel >> 24
        for value in colour:
            straight = (value * 255 + alpha // 2) // alpha if alpha else 0
            samples.append(straight)
        samples.append(alpha)
    return width, height, 3 if opaque else 4, bytes(samples)


def main(arguments: list[str]) -> int:
    if len(arguments) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    tool, directory = arguments[0], Path(arguments[1])
    shutil.rmtree(directory, ignore_errors=True)
    directory.mkdir(parents=True)
    subprocess.run([tool, str(directory)], check=True)

    pictures = sorted(directory.glob("*.png"))
    if len(pictures) != PICTURES:
        found = len(pictures)
        print(f"expected {PICTURES} pictures, found {found}", file=sys.stderr)
        return 1
    failed = 0
    for path in pictures:
        try:
            raw = path.with_suffix(".raw").read_bytes()
            same = decode(path.read_bytes()) == expected(raw)
            problem = "" if same else "differs from its input"
        except (ValueError, struct.error, zlib.error) as error:
            problem = str(error)
        if problem:
            print(f"{path.name}: {problem}", file=sys.stderr)
            failed += 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
