"""A small baseline JPEG writer and reference reconstruction for the tests
(tools/image_corpus.py and the Viewer's smoke picture).
Standard library only."""

from __future__ import annotations

import math
import struct

ZIGZAG = sorted(
    range(64),
    key=lambda i: (i // 8 + i % 8, i // 8 if (i // 8 + i % 8) % 2 else i % 8),
)
COSINES = [
    [
        (math.sqrt(0.5) if u == 0 else 1.0)
        / 2
        * math.cos((2 * x + 1) * u * math.pi / 16)
        for u in range(8)
    ]
    for x in range(8)
]


def segment(marker: int, body: bytes) -> bytes:
    return struct.pack(">BBH", 0xFF, marker, len(body) + 2) + body


def huffman_tables(long_codes: bool):
    """(counts per length 1..16, symbols) for DC and for AC."""
    ac = [0x00, 0x01, 0x02, 0x11, 0x03, 0x21, 0x04, 0x12, 0xF0]
    ac += [
        run << 4 | size
        for run in range(16)
        for size in range(1, 11)
        if run << 4 | size not in ac
    ]
    if long_codes:
        dc_counts = [0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0]
        ac_counts = [0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, len(ac) - 8]
    else:
        dc_counts = [0, 0, 0, 12] + [0] * 12
        ac_counts = [0] * 7 + [len(ac)] + [0] * 8
    return (dc_counts, list(range(12))), (ac_counts, ac)


def codes(table) -> dict[int, tuple[int, int]]:
    counts, symbols = table
    result, code, index = {}, 0, 0
    for length in range(1, 17):
        for _ in range(counts[length - 1]):
            result[symbols[index]] = (code, length)
            code += 1
            index += 1
        code <<= 1
    return result


class BitWriter:
    def __init__(self):
        self.out = bytearray()
        self.value = 0
        self.count = 0

    def put(self, value: int, length: int) -> None:
        self.value = self.value << length | (value & ((1 << length) - 1))
        self.count += length
        while self.count >= 8:
            byte = self.value >> (self.count - 8) & 0xFF
            self.out.append(byte)
            if byte == 0xFF:
                self.out.append(0)
            self.count -= 8

    def pad(self) -> None:
        if self.count:
            self.put(0xFF, 8 - self.count)


def put_value(writer: BitWriter, table, run: int, value: int) -> None:
    size = abs(value).bit_length()
    writer.put(*table[run << 4 | size])
    writer.put(value if value >= 0 else value - 1, size)


def forward(samples: list[int], quant: list[int]) -> list[int]:
    """Quantized coefficients in zigzag order; quant is in zigzag order too."""
    shifted = [s - 128 for s in samples]
    rows = [
        [
            sum(COSINES[x][u] * shifted[y * 8 + x] for x in range(8))
            for u in range(8)
        ]
        for y in range(8)
    ]
    result = []
    for position, natural in enumerate(ZIGZAG):
        v, u = divmod(natural, 8)
        value = sum(COSINES[y][v] * rows[y][u] for y in range(8))
        result.append(round(value / quant[position]))
    return result


def inverse(block: list[int], quant: list[int]) -> list[int]:
    natural = [0] * 64
    for position, index in enumerate(ZIGZAG):
        natural[index] = block[position] * quant[position]
    columns = [
        [
            sum(COSINES[y][v] * natural[v * 8 + u] for v in range(8))
            for u in range(8)
        ]
        for y in range(8)
    ]
    return [
        min(
            255,
            max(
                0,
                round(
                    128 + sum(COSINES[x][u] * columns[y][u] for u in range(8))
                ),
            ),
        )
        for y in range(8)
        for x in range(8)
    ]


def encode(
    width: int,
    height: int,
    planes,
    sampling: list[tuple[int, int]],
    quants: list[list[int]],
    restart: int = 0,
    long_codes: bool = False,
    frame_marker: int = 0xC0,
    wide_quant: bool = False,
    ids: bytes = b"\x01\x02\x03",
    jfif: bool = True,
):
    """`planes[c](x, y)` gives component c's sample at picture position x, y.
    Returns the file and, per component, the reconstructed plane as a function
    of the picture position (nearest upsampling)."""
    h_max = max(h for h, _ in sampling)
    v_max = max(v for _, v in sampling)
    if len(sampling) == 1:
        h_max, v_max = 1, 1
        sampling = [(1, 1)]
    dc_table, ac_table = huffman_tables(long_codes)
    dc_codes, ac_codes = codes(dc_table), codes(ac_table)
    out = bytearray(b"\xff\xd8")
    if jfif:
        out += segment(0xE0, b"JFIF\0\1\1\0\0\1\0\1\0\0")
    out += segment(0xFE, b"test")
    for index, quant in enumerate(quants):
        body = bytes([(16 if wide_quant else 0) | index])
        if wide_quant:
            body += struct.pack(">64H", *quant)
        else:
            body += bytes(quant)
        out += segment(0xDB, body)
    frame = struct.pack(">BHHB", 8, height, width, len(sampling))
    for c, (h, v) in enumerate(sampling):
        frame += bytes([ids[c], h << 4 | v, min(c, len(quants) - 1)])
    out += segment(frame_marker, frame)
    for kind, table in ((0, dc_table), (1, ac_table)):
        out += segment(0xC4, bytes([kind << 4] + table[0]) + bytes(table[1]))
    if restart:
        out += segment(0xDD, struct.pack(">H", restart))
    scan = bytes([len(sampling)])
    for c in range(len(sampling)):
        scan += bytes([ids[c], 0])
    out += segment(0xDA, scan + b"\x00\x3f\x00")

    across = (width + 8 * h_max - 1) // (8 * h_max)
    down = (height + 8 * v_max - 1) // (8 * v_max)
    decoded = [{} for _ in sampling]
    writer = BitWriter()
    previous = [0] * len(sampling)
    for unit in range(across * down):
        row, column = divmod(unit, across)
        if restart and unit and unit % restart == 0:
            writer.pad()
            writer.out += bytes([0xFF, 0xD0 + (unit // restart - 1) % 8])
            previous = [0] * len(sampling)
        for c, (h, v) in enumerate(sampling):
            quant = quants[min(c, len(quants) - 1)]
            step_x, step_y = h_max // h, v_max // v
            for by in range(v):
                for bx in range(h):
                    left = (column * h + bx) * 8
                    top = (row * v + by) * 8
                    samples = [
                        planes[c](
                            min(width - 1, (left + x) * step_x),
                            min(height - 1, (top + y) * step_y),
                        )
                        for y in range(8)
                        for x in range(8)
                    ]
                    block = forward(samples, quant)
                    put_value(writer, dc_codes, 0, block[0] - previous[c])
                    previous[c] = block[0]
                    run = 0
                    for value in block[1:]:
                        if value == 0:
                            run += 1
                            continue
                        while run > 15:
                            writer.put(*ac_codes[0xF0])
                            run -= 16
                        put_value(writer, ac_codes, run, value)
                        run = 0
                    if run:
                        writer.put(*ac_codes[0])
                    for i, sample in enumerate(inverse(block, quant)):
                        decoded[c][(left + i % 8, top + i // 8)] = sample
    writer.pad()
    out += writer.out + b"\xff\xd9"

    def reader(c):
        h, v = sampling[c]
        return lambda x, y: decoded[c][(x * h // h_max, y * v // v_max)]

    return bytes(out), [reader(c) for c in range(len(sampling))]


def rgb_of(y: int, cb: int, cr: int) -> tuple[int, int, int]:
    def clamp(value: float) -> int:
        return min(255, max(0, round(value)))

    return (
        clamp(y + 1.402 * (cr - 128)),
        clamp(y - 0.344136 * (cb - 128) - 0.714136 * (cr - 128)),
        clamp(y + 1.772 * (cb - 128)),
    )


def ycbcr_of(r: int, g: int, b: int) -> tuple[int, int, int]:
    def clamp(value: float) -> int:
        return min(255, max(0, round(value)))

    return (
        clamp(0.299 * r + 0.587 * g + 0.114 * b),
        clamp(128 - 0.168736 * r - 0.331264 * g + 0.5 * b),
        clamp(128 + 0.5 * r - 0.418688 * g - 0.081312 * b),
    )
