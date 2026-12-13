#!/usr/bin/env python3
"""Checks the image decoder against an independent one (CTest image.oracle,
docs/design/viewer-V1.md T1, T2 and the corpus part of T8).

image_corpus.py IMAGE_DECODE DIRECTORY

Writes PNG files with Python's zlib, BMP files with struct and JPEG files with
jpeg_encode.py, works out the premultiplied ARGB pixels itself, runs the
image_decode host tool over the directory and compares its output byte for byte
(JPEG: within JPEG_TOLERANCE per channel, as the two transforms round apart).
Files named sweep_* are also
decoded at every proper prefix by the tool, and none may decode."""

from __future__ import annotations

import random
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

sys.path.append(str(Path(__file__).resolve().parent))
import jpeg_encode  # noqa: E402

SIGNATURE = b"\x89PNG\r\n\x1a\n"
JPEG_TOLERANCE = 2
JPEG_SAMPLINGS = [
    [(1, 1)],
    [(1, 1), (1, 1), (1, 1)],
    [(2, 2), (1, 1), (1, 1)],
    [(2, 1), (1, 1), (1, 1)],
    [(1, 2), (1, 1), (1, 1)],
    [(4, 1), (1, 1), (1, 1)],
    [(2, 2), (2, 1), (1, 2)],
]

FORMATS = [
    (0, 1), (0, 2), (0, 4), (0, 8), (0, 16),
    (2, 8), (2, 16),
    (3, 1), (3, 2), (3, 4), (3, 8),
    (4, 8), (4, 16),
    (6, 8), (6, 16),
]  # fmt: skip
CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
ADAM7 = [
    (0, 0, 8, 8),
    (4, 0, 8, 8),
    (0, 4, 4, 8),
    (2, 0, 4, 4),
    (0, 2, 2, 4),
    (1, 0, 2, 2),
    (0, 1, 1, 2),
]
SIZES = [(1, 1), (1, 64), (64, 1), (3, 5), (17, 13), (33, 1), (7, 9)]
COMPRESSIONS = ["stored", "fast", "default", "best", "sync"]
SPLITS = ["one", "bytes", "empty", "tail", "random"]
EXTRAS = ["none", "ancillary", "trailing", "both"]
SPECIAL16 = [0x0000, 0x00FF, 0x0100, 0x01FF, 0x7F80, 0x8000, 0xFFFF, 0x1234]


def chunk(kind: bytes, data: bytes) -> bytes:
    return (
        struct.pack(">I", len(data))
        + kind
        + data
        + struct.pack(">I", zlib.crc32(kind + data))
    )


def unfilter_free_pack(samples: list[int], depth: int) -> bytes:
    """A row of samples as bytes, the last byte's spare bits zero."""
    if depth == 16:
        return b"".join(struct.pack(">H", s) for s in samples)
    if depth == 8:
        return bytes(samples)
    out = bytearray()
    for start in range(0, len(samples), 8 // depth):
        byte = 0
        for i, s in enumerate(samples[start : start + 8 // depth]):
            byte |= s << (8 - depth - i * depth)
        out.append(byte)
    return bytes(out)


def paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def filter_row(kind: int, row: bytes, prior: bytes, step: int) -> bytes:
    out = bytearray([kind])
    for i, x in enumerate(row):
        a = row[i - step] if i >= step else 0
        b = prior[i]
        c = prior[i - step] if i >= step else 0
        predictor = [0, a, b, (a + b) // 2, paeth(a, b, c)][kind]
        out.append((x - predictor) & 255)
    return bytes(out)


def scale(sample: int, depth: int) -> int:
    if depth == 16:
        return sample >> 8
    return sample * 255 // ((1 << depth) - 1)


def pack(r: int, g: int, b: int, a: int) -> int:
    def mul(c: int) -> int:
        return (c * a + 127) // 255

    return a << 24 | mul(r) << 16 | mul(g) << 8 | mul(b)


class Picture:
    def __init__(
        self,
        colour: int,
        depth: int,
        width: int,
        height: int,
        rng: random.Random,
    ):
        self.colour, self.depth, self.width, self.height = (
            colour,
            depth,
            width,
            height,
        )
        channels = CHANNELS[colour]
        self.palette: list[tuple[int, int, int]] = []
        self.palette_alpha: list[int] = []
        self.transparent: tuple[int, ...] | None = None
        top = 1 << depth

        def pick() -> int:
            if depth == 16 and rng.random() < 0.4:
                return rng.choice(SPECIAL16)
            return rng.randrange(top)

        if colour == 3:
            count = rng.randint(1, min(top, 256))
            self.palette = [
                (rng.randrange(256), rng.randrange(256), rng.randrange(256))
                for _ in range(count)
            ]
            if rng.random() < 0.7:
                self.palette_alpha = [
                    rng.choice([0, 255, rng.randrange(256)])
                    for _ in range(rng.randint(1, count))
                ]
            top = count
        self.samples = [
            [
                [
                    rng.randrange(top) if colour == 3 else pick()
                    for _ in range(channels)
                ]
                for _ in range(width)
            ]
            for _ in range(height)
        ]
        if colour in (0, 2) and rng.random() < 0.7:
            # A colour that occurs, plus a near miss on one sample.
            self.transparent = tuple(rng.choice(rng.choice(self.samples)))
            self.samples[0][0] = list(self.transparent)
            if width > 1 and channels > 1:
                self.samples[0][1] = list(self.transparent)
                self.samples[0][1][-1] ^= 0x0100 if depth == 16 else 1

    def pixel(self, s: list[int]) -> int:
        d = self.depth
        if self.colour == 0:
            g = scale(s[0], d)
            clear = (
                self.transparent is not None and s[0] == self.transparent[0]
            )
            return pack(g, g, g, 0 if clear else 255)
        if self.colour == 2:
            clear = (
                self.transparent is not None and tuple(s) == self.transparent
            )
            return pack(
                scale(s[0], d),
                scale(s[1], d),
                scale(s[2], d),
                0 if clear else 255,
            )
        if self.colour == 3:
            r, g, b = self.palette[s[0]]
            a = (
                self.palette_alpha[s[0]]
                if s[0] < len(self.palette_alpha)
                else 255
            )
            return pack(r, g, b, a)
        if self.colour == 4:
            g = scale(s[0], d)
            return pack(g, g, g, scale(s[1], d))
        return pack(
            scale(s[0], d), scale(s[1], d), scale(s[2], d), scale(s[3], d)
        )

    def expected(self) -> bytes:
        words = [self.pixel(s) for row in self.samples for s in row]
        return struct.pack("<II", self.width, self.height) + struct.pack(
            f"<{len(words)}I", *words
        )

    def raw(
        self, interlaced: bool, filters: list[int] | int, rng: random.Random
    ) -> bytes:
        """The filtered scanlines of every pass. `filters` is one kind for
        all rows, -1 for a seeded mix, or a list to cycle."""
        step = max(1, CHANNELS[self.colour] * self.depth // 8)
        passes = ADAM7 if interlaced else [(0, 0, 1, 1)]
        out = bytearray()
        counter = 0
        for x0, y0, dx, dy in passes:
            xs = range(x0, self.width, dx)
            ys = range(y0, self.height, dy)
            if not xs or not ys:
                continue
            prior = bytes(
                len(
                    unfilter_free_pack(
                        [0] * (len(xs) * CHANNELS[self.colour]), self.depth
                    )
                )
            )
            for y in ys:
                flat = [v for x in xs for v in self.samples[y][x]]
                row = unfilter_free_pack(flat, self.depth)
                if filters == -1:
                    kind = rng.randrange(5)
                elif isinstance(filters, list):
                    kind = filters[counter % len(filters)]
                else:
                    kind = filters
                counter += 1
                out += filter_row(kind, row, prior, step)
                prior = row
        return bytes(out)

    def middle(self) -> bytes:
        out = b""
        if self.colour == 3:
            out += chunk(b"PLTE", bytes(c for e in self.palette for c in e))
            if self.palette_alpha:
                out += chunk(b"tRNS", bytes(self.palette_alpha))
        elif self.transparent is not None:
            out += chunk(
                b"tRNS",
                b"".join(struct.pack(">H", v) for v in self.transparent),
            )
        return out


def compress(raw: bytes, mode: str, row_length: int) -> bytes:
    levels = {"stored": 0, "fast": 1, "default": 6, "best": 9}
    if mode != "sync":
        return zlib.compress(raw, levels[mode])
    # An empty stored block after every row.
    packer = zlib.compressobj(6, zlib.DEFLATED, 15)
    out = b""
    for start in range(0, len(raw), max(row_length, 1)):
        out += packer.compress(raw[start : start + row_length])
        out += packer.flush(zlib.Z_SYNC_FLUSH)
    return out + packer.flush()


def split_idat(stream: bytes, mode: str, rng: random.Random) -> list[bytes]:
    if mode == "one":
        return [stream]
    if mode == "bytes":
        return [stream[i : i + 1] for i in range(len(stream))]
    if mode == "empty":
        pieces = [b""]
        for i in range(0, len(stream), 7):
            pieces += [stream[i : i + 7], b""]
        return pieces
    if mode == "tail":
        return [stream[:-4], stream[-4:-1], stream[-1:]]
    pieces = []
    offset = 0
    while offset < len(stream):
        size = rng.randint(0, 40)
        pieces.append(stream[offset : offset + size])
        offset += size
    return pieces + [b""]


def png_file(
    pic: Picture,
    interlaced: bool,
    filters: list[int] | int,
    compression: str,
    split: str,
    extras: str,
    rng: random.Random,
) -> bytes:
    raw = pic.raw(interlaced, filters, rng)
    row = 1 + (pic.width * CHANNELS[pic.colour] * pic.depth + 7) // 8
    stream = compress(raw, compression, row)
    header = struct.pack(
        ">IIBBBBB",
        pic.width,
        pic.height,
        pic.depth,
        pic.colour,
        0,
        0,
        int(interlaced),
    )
    ancillary = (
        chunk(b"tEXt", b"k\0v")
        + chunk(b"gAMA", struct.pack(">I", 45455))
        + chunk(b"vpAg", b"\1\2\3")
    )
    before = ancillary if extras in ("ancillary", "both") else b""
    body = SIGNATURE + chunk(b"IHDR", header) + before + pic.middle()
    body += b"".join(
        chunk(b"IDAT", piece) for piece in split_idat(stream, split, rng)
    )
    body += chunk(b"IEND", b"")
    if extras in ("trailing", "both"):
        body += b"trailing bytes \x89PNG"
    return body


def block_type(stream_file: bytes) -> int:
    """The first deflate block's type, read from the first IDAT."""
    offset = len(SIGNATURE)
    while True:
        (length,) = struct.unpack_from(">I", stream_file, offset)
        kind = stream_file[offset + 4 : offset + 8]
        if kind == b"IDAT":
            return (stream_file[offset + 8 + 2] >> 1) & 3
        offset += 12 + length


BMP_555 = (0x7C00, 0x03E0, 0x001F, 0)
BMP_RGB32 = (0x00FF0000, 0x0000FF00, 0x000000FF, 0)
BMP_MASKS = {
    16: [
        (0xF800, 0x07E0, 0x001F, 0),
        (0x0F00, 0x00F0, 0x000F, 0xF000),
        (0x7C00, 0x03E0, 0x001F, 0x8000),
        (0x001F, 0x07E0, 0xF800, 0),
    ],
    32: [
        (0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000),
        (0x00FF0000, 0x0000FF00, 0x000000FF, 0),
        (0xFF000000, 0x00FF0000, 0x0000FF00, 0x000000FF),
        (0x3FF00000, 0x000FFC00, 0x000003FF, 0xC0000000),
        (0x3FF00000, 0x000FFC00, 0x000003FF, 0),
        (0x000000FF, 0x0000FF00, 0x00FF0000, 0),
    ],
}  # fmt: skip


def field(value: int, mask: int) -> int:
    """An n-bit field scaled to 8 bits, rounded to nearest."""
    if mask == 0:
        return 255
    shift = (mask & -mask).bit_length() - 1
    bits = (mask >> shift).bit_length()
    top = (1 << bits) - 1
    return (((value & mask) >> shift) * 255 + top // 2) // top


def pack_indexed_row(indices: list[int], bits: int) -> bytes:
    out = bytearray((len(indices) * bits + 7) // 8)
    for x, index in enumerate(indices):
        bit = x * bits
        out[bit // 8] |= index << (8 - bits - bit % 8)
    return bytes(out)


def bmp_file(
    bits: int,
    width: int,
    height: int,
    rng: random.Random,
    *,
    top_down: bool = False,
    header: int = 40,
    compression: int = 0,
    masks: tuple[int, int, int, int] | None = None,
    clr_used: int = 0,
    gap: int = 0,
) -> tuple[bytes, bytes]:
    """A BMP file and the expected `.raw` of its decode."""
    full = 1 << bits if bits <= 8 else 0
    count = clr_used or full
    palette = [
        tuple(rng.randrange(256) for _ in range(3)) for _ in range(count)
    ]
    if masks is None:
        masks = BMP_555 if bits == 16 else BMP_RGB32
    rows: list[list[int]] = []
    for _ in range(height):
        if bits <= 8:
            rows.append([rng.randrange(count) for _ in range(width)])
        else:
            rows.append([rng.getrandbits(bits) for _ in range(width)])

    stride = (width * bits + 31) // 32 * 4
    encoded = []
    for row in rows:
        if bits <= 8:
            data = pack_indexed_row(row, bits)
        elif bits == 24:
            data = b"".join(
                bytes([v & 255, v >> 8 & 255, v >> 16]) for v in row
            )
        else:
            data = struct.pack(f"<{width}{'H' if bits == 16 else 'I'}", *row)
        encoded.append(
            data + bytes(rng.randrange(256) for _ in range(stride - len(data)))
        )
    body = b"".join(encoded if top_down else encoded[::-1])

    words: list[int] = []
    for row in rows:
        for v in row:
            if bits <= 8:
                r, g, b = palette[v]
                a = 255
            elif bits == 24:
                r, g, b, a = v >> 16, v >> 8 & 255, v & 255, 255
            else:
                r, g, b = (field(v, masks[i]) for i in range(3))
                a = field(v, masks[3])
            words.append(pack(r, g, b, a))
    want = struct.pack("<II", width, abs(height)) + struct.pack(
        f"<{len(words)}I", *words
    )

    shown_masks = (
        masks
        if compression == 3
        else tuple(rng.getrandbits(32) for _ in range(4))
    )
    dib = struct.pack(
        "<IiiHHIIiiII", header, width, -height if top_down else height, 1,
        bits, compression, 0, 2835, 2835, clr_used, 0,
    )  # fmt: skip
    after = b""
    if header >= 52:
        dib += struct.pack("<3I", *shown_masks[:3])
    if header >= 56:
        dib += struct.pack("<I", shown_masks[3])
    dib += bytes(header - len(dib))
    if header == 40 and compression == 3:
        after = struct.pack("<3I", *masks[:3])
    table = b"".join(
        bytes([b, g, r, rng.randrange(256)]) for r, g, b in palette
    )
    pixels_at = 14 + len(dib) + len(after) + len(table) + gap
    head = b"BM" + struct.pack("<IHHI", 0, 0, 0, pixels_at)
    file = (
        head
        + dib
        + after
        + table
        + bytes(rng.randrange(256) for _ in range(gap))
        + body
    )
    return file, want


def build_bmp(
    directory: Path, rng: random.Random, expected: dict[str, bytes]
) -> None:
    count = 0

    def add(name: str, *args, **kwargs) -> None:
        file, want = bmp_file(*args, rng=rng, **kwargs)
        (directory / f"{name}.bmp").write_bytes(file)
        expected[name] = want

    headers = [40, 108, 124]
    for bits in (1, 4, 8):
        full = 1 << bits
        for width in [*range(1, 10), 33]:
            for top_down in (False, True):
                count += 1
                used = [0, 1, 2, max(1, full - 1), full][count % 5]
                add(
                    f"bmp{bits}_{width}_{'t' if top_down else 'b'}",
                    bits, width, 1 + count % 3,
                    top_down=top_down,
                    header=headers[count % 3],
                    clr_used=used,
                    gap=count % 2 * 5,
                )  # fmt: skip
    for width in range(1, 10):
        for top_down in (False, True):
            count += 1
            add(
                f"bmp24_{width}_{'t' if top_down else 'b'}",
                24,
                width,
                1 + count % 3,
                top_down=top_down,
                header=headers[count % 3],
                gap=count % 2 * 3,
            )
    for width in range(1, 10):
        count += 1
        for bits, odd in ((16, 0), (32, 1)):
            add(
                f"bmp{bits}rgb_{width}",
                bits,
                width,
                1 + count % 3,
                top_down=count % 2 == odd,
                header=headers[count % 3],
            )
        for bits in (16, 32):
            for index, masks in enumerate(BMP_MASKS[bits]):
                # A header of 40 bytes carries no alpha mask.
                header = (
                    headers[(count + index) % 3]
                    if masks[3] == 0
                    else 108 + 16 * (index % 2)
                )
                add(
                    f"bmp{bits}bf{index}_{width}",
                    bits, width, 1 + (count + index) % 3,
                    compression=3, masks=masks, header=header,
                    top_down=(count + index) % 2 == 0, gap=index % 2 * 2,
                )  # fmt: skip


def build(directory: Path) -> dict[str, bytes]:
    rng = random.Random(20261211)
    expected: dict[str, bytes] = {}
    count = 0

    def add(
        name: str,
        pic: Picture,
        interlaced: bool,
        filters,
        compression,
        split,
        extras,
    ) -> None:
        file = png_file(
            pic, interlaced, filters, compression, split, extras, rng
        )
        (directory / f"{name}.png").write_bytes(file)
        expected[name] = pic.expected()

    for colour, depth in FORMATS:
        for interlaced in (False, True):
            for width, height in SIZES:
                for variant in range(3):
                    count += 1
                    pic = Picture(colour, depth, width, height, rng)
                    filters = [0, 1, 2, 3, 4, -1][count % 6]
                    name = (
                        f"c{colour}d{depth}_{width}x{height}"
                        f"_i{int(interlaced)}_v{variant}"
                    )
                    add(
                        name, pic, interlaced, filters,
                        COMPRESSIONS[count % len(COMPRESSIONS)],
                        SPLITS[(count // 5) % len(SPLITS)],
                        EXTRAS[(count // 3) % len(EXTRAS)],
                    )  # fmt: skip
        # Every filter on every row, and every compressor, on larger sizes.
        for interlaced in (False, True):
            for filters in (0, 1, 2, 3, 4, -1):
                pic = Picture(colour, depth, 17, 13, rng)
                add(
                    f"f{colour}d{depth}_i{int(interlaced)}_k{filters}",
                    pic,
                    interlaced,
                    filters,
                    "default",
                    "one",
                    "none",
                )
            for compression in COMPRESSIONS:
                pic = Picture(colour, depth, 33, 17, rng)
                add(
                    f"z{colour}d{depth}_i{int(interlaced)}_{compression}",
                    pic,
                    interlaced,
                    -1,
                    compression,
                    "one",
                    "none",
                )
        # Adam7 at every size from 1x1 to 9x9, so passes with no pixels occur.
        for width in range(1, 10):
            for height in range(1, 10):
                pic = Picture(colour, depth, width, height, rng)
                add(
                    f"a{colour}d{depth}_{width}x{height}",
                    pic,
                    True,
                    -1,
                    "default",
                    "one",
                    "none",
                )
    build_bmp(directory, rng, expected)
    return expected


def jpeg_file(
    width: int, height: int, sampling, rng: random.Random, **options
) -> tuple[bytes, bytes]:
    """A file of smooth gradients with some noise, and its expected pixels."""
    seeds = [rng.randrange(256) for _ in range(3)]
    noise = [[rng.randrange(-20, 21) for _ in range(97)] for _ in range(3)]

    def plane(c):
        return lambda x, y: min(
            255,
            max(0, (seeds[c] + x * (c + 3) + y * (7 - c)) % 256 // 2 + 64
                + noise[c][(x * 13 + y * 7) % 97]),
        )  # fmt: skip

    quant_step = options.pop("step", 2)
    quants = [
        [quant_step + i // 8 for i in range(64)],
        [quant_step + i // 4 for i in range(64)],
    ]
    rgb = options.get("ids") == b"RGB"
    file, parts = jpeg_encode.encode(
        width,
        height,
        [plane(c) for c in range(len(sampling))],
        sampling,
        quants,
        **options,
    )
    pixels = []
    for y in range(height):
        for x in range(width):
            values = [part(x, y) for part in parts]
            if len(values) == 1:
                colour = values * 3
            elif rgb:
                colour = values
            else:
                colour = jpeg_encode.rgb_of(*values)
            r, g, b = colour
            pixels.append(0xFF000000 | r << 16 | g << 8 | b)
    expected = struct.pack(f"<II{len(pixels)}I", width, height, *pixels)
    return file, expected


def build_jpeg(directory: Path, expected: dict[str, bytes]) -> list[str]:
    rng = random.Random(20261212)
    names = []

    def add(name: str, width: int, height: int, sampling, **options) -> None:
        file, want = jpeg_file(width, height, sampling, rng, **options)
        (directory / f"{name}.jpg").write_bytes(file)
        expected[name] = want
        names.append(name)

    for number, sampling in enumerate(JPEG_SAMPLINGS):
        for width, height in ((1, 1), (8, 8), (17, 13), (33, 9), (7, 40)):
            add(f"j{number}_{width}x{height}", width, height, sampling)
        for restart in (1, 3):
            add(f"j{number}_r{restart}", 70, 35, sampling, restart=restart)
        add(f"j{number}_long", 40, 24, sampling, long_codes=True)
    add("j_sof1", 24, 24, JPEG_SAMPLINGS[2], frame_marker=0xC1)
    add("j_wide", 24, 24, JPEG_SAMPLINGS[1], wide_quant=True)
    add("j_coarse", 48, 32, JPEG_SAMPLINGS[2], step=90)
    add("j_fine", 48, 32, JPEG_SAMPLINGS[1], step=1)
    add("j_rgb", 24, 16, JPEG_SAMPLINGS[1], ids=b"RGB", jfif=False)
    return names


def close_enough(got: bytes, want: bytes) -> bool:
    return (
        len(got) == len(want)
        and got[:8] == want[:8]
        and all(abs(a - b) <= JPEG_TOLERANCE for a, b in zip(got, want))
    )


def sweep_files(directory: Path) -> list[str]:
    """Six files whose every proper prefix the decoder must reject: PNG fixed,
    dynamic and Adam7, and BMP of 4, 24 and 32 bits."""
    rng = random.Random(7)
    names = []
    wanted = {"sweep_fixed": 1, "sweep_dynamic": 2, "sweep_adam7": 2}
    for name, kind in wanted.items():
        for _ in range(200):
            width, height = (3, 3) if kind == 1 else (48, 40)
            pic = Picture(6, 8, width, height, rng)
            # Skewed samples keep zlib from storing the data; the size
            # picks fixed or dynamic codes.
            for row in pic.samples:
                for s in row:
                    s[:] = [s[0] // 16, s[0] // 64, 7, 255]
            file = png_file(
                pic,
                name == "sweep_adam7",
                4,
                "best" if kind == 2 else "fast",
                "one",
                "none",
                rng,
            )
            if block_type(file) == kind:
                (directory / f"{name}.png").write_bytes(file)
                names.append(name)
                break
        else:
            raise SystemExit(f"no {name} file with block type {kind}")
    file, _ = jpeg_file(33, 17, JPEG_SAMPLINGS[2], random.Random(9), restart=2)
    (directory / "sweep_jpeg.jpg").write_bytes(file)
    names.append("sweep_jpeg")
    bmp_rng = random.Random(8)
    for name, bits, kwargs in (
        ("sweep_bmp4", 4, {"clr_used": 11}),
        ("sweep_bmp24", 24, {"top_down": True}),
        (
            "sweep_bmp32",
            32,
            {"compression": 3, "masks": BMP_MASKS[32][0], "header": 108},
        ),
    ):
        file, _ = bmp_file(bits, 7, 5, bmp_rng, **kwargs)
        (directory / f"{name}.bmp").write_bytes(file)
        names.append(name)
    return names


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool, directory = Path(sys.argv[1]), Path(sys.argv[2])
    shutil.rmtree(directory, ignore_errors=True)
    directory.mkdir(parents=True)
    expected = build(directory)
    jpegs = set(build_jpeg(directory, expected))
    sweeps = sweep_files(directory)
    result = subprocess.run(
        [tool, str(directory)], capture_output=True, text=True
    )
    if result.returncode != 0:
        print(result.stdout, result.stderr, file=sys.stderr)
        print("image_decode failed", file=sys.stderr)
        return 1

    failures = []
    for name, want in sorted(expected.items()):
        raw, error = directory / f"{name}.raw", directory / f"{name}.error"
        if error.exists():
            failures.append(f"{name}: decoder said {error.read_text()}")
        elif not raw.exists():
            failures.append(f"{name}: no output")
        elif name in jpegs and close_enough(raw.read_bytes(), want):
            pass
        elif raw.read_bytes() != want:
            got = raw.read_bytes()
            first = next(
                (
                    i
                    for i in range(min(len(got), len(want)))
                    if got[i] != want[i]
                ),
                None,
            )
            failures.append(f"{name}: pixels differ (first byte {first})")
    for name in sweeps:
        verdict = (directory / f"{name}.sweep").read_text()
        if verdict != "ok":
            failures.append(f"{name}: {verdict}")
        if not (directory / f"{name}.raw").exists():
            failures.append(f"{name}: the whole file did not decode")
    for line in failures[:20]:
        print(line, file=sys.stderr)
    if failures:
        print(
            f"{len(failures)} of {len(expected) + len(sweeps)} files failed",
            file=sys.stderr,
        )
        return 1
    print(
        f"image oracle: {len(expected)} files and {len(sweeps)} sweeps agree"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
