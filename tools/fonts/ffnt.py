"""FFNT font files: reader, writer and the reference renderer."""

from __future__ import annotations

import struct
from dataclasses import dataclass, field

MAGIC = b"FFNT"
VERSION = 2
HEADER_SIZE = 96
RECORD_SIZE = 20
COVERAGE_BITS = 4
MAXIMUM_FILE_SIZE = 4 * 1024 * 1024
MAXIMUM_BITMAP_SIDE = 256
CHECKSUM_OFFSET = 56
FLAG_MONOSPACE = 1
UNENCODED = 0xFFFFFFFF
MAXIMUM_RECORDS = 65535
KERNING_HEADER = 4
SUBSTITUTION_HEADER = 4
SUBSTITUTION_SIZE = 8
FEATURE_TABULAR = 1

FNV64_OFFSET = 0xCBF29CE484222325
FNV64_PRIME = 0x100000001B3
FNV64_MASK = (1 << 64) - 1


class FfntError(Exception):
    def __init__(self, status: str) -> None:
        super().__init__(status)
        self.status = status


@dataclass
class Glyph:
    code_point: int
    left: int
    top: int
    advance: int
    rows: list[bytes] = field(default_factory=list)
    first_class: int = 0
    second_class: int = 0

    @property
    def width(self) -> int:
        return len(self.rows[0]) if self.rows else 0

    @property
    def height(self) -> int:
        return len(self.rows)


@dataclass
class Kerning:
    rows: int
    columns: int
    values: list[int]


@dataclass
class Font:
    name: str
    notice: str
    monospace: bool
    em: int
    line_height: int
    ascent: int
    descent: int
    cell_width: int
    glyphs: list[Glyph] = field(default_factory=list)
    x_height: int = 0
    cap_height: int = 0
    kerning: Kerning | None = None
    substitutions: list[tuple[int, int, int]] = field(default_factory=list)

    @property
    def encoded(self) -> int:
        return sum(1 for g in self.glyphs if g.code_point != UNENCODED)

    def find(self, code_point: int) -> Glyph:
        for glyph in self.glyphs[: self.encoded]:
            if glyph.code_point == code_point:
                return glyph
        return self.glyphs[0]


def fnv1a64(data: bytes) -> int:
    value = FNV64_OFFSET
    for byte in data:
        value = ((value ^ byte) * FNV64_PRIME) & FNV64_MASK
    return value


def file_checksum(data: bytes) -> int:
    zeroed = bytearray(data)
    zeroed[CHECKSUM_OFFSET : CHECKSUM_OFFSET + 8] = bytes(8)
    return fnv1a64(bytes(zeroed))


def pack_rows(rows: list[bytes]) -> bytes:
    out = bytearray()
    for row in rows:
        for x in range(0, len(row), 2):
            high = row[x]
            low = row[x + 1] if x + 1 < len(row) else 0
            out.append((high << 4) | low)
    return bytes(out)


def align4(value: int) -> int:
    return (value + 3) & ~3


def write(font: Font) -> bytes:
    table = bytearray()
    bitmaps = bytearray()
    for glyph in font.glyphs:
        packed = pack_rows(glyph.rows)
        table += struct.pack(
            "<IIHHhhHBB",
            glyph.code_point,
            len(bitmaps),
            glyph.width,
            glyph.height,
            glyph.left,
            glyph.top,
            glyph.advance,
            glyph.first_class,
            glyph.second_class,
        )
        bitmaps += packed
    kerning = b""
    if font.kerning is not None:
        k = font.kerning
        kerning = struct.pack("<BBH", k.rows, k.columns, 0) + struct.pack(
            f"<{len(k.values)}b", *k.values
        )
        kerning += bytes(align4(len(kerning)) - len(kerning))
    substitutions = b""
    if font.substitutions:
        substitutions = struct.pack("<I", len(font.substitutions))
        for feature, source, target in font.substitutions:
            substitutions += struct.pack(
                "<BBHHH", feature, 0, source, target, 0
            )
    text = (
        font.name.encode("utf-8") + b"\0" + font.notice.encode("utf-8") + b"\0"
    )
    table_offset = HEADER_SIZE
    bitmaps_offset = table_offset + len(table)
    cursor = bitmaps_offset + len(bitmaps)
    kerning_offset = 0
    if kerning:
        kerning_offset = align4(cursor)
        cursor = kerning_offset + len(kerning)
    substitutions_offset = 0
    if substitutions:
        substitutions_offset = align4(cursor)
        cursor = substitutions_offset + len(substitutions)
    text_offset = align4(cursor)
    size = text_offset + len(text)
    flags = FLAG_MONOSPACE if font.monospace else 0
    header = struct.pack(
        "<4sHHIIHHhhHBBI6I",
        MAGIC,
        VERSION,
        HEADER_SIZE,
        size,
        flags,
        font.em,
        font.line_height,
        font.ascent,
        font.descent,
        font.cell_width,
        COVERAGE_BITS,
        0,
        len(font.glyphs),
        table_offset,
        len(table),
        bitmaps_offset,
        len(bitmaps),
        text_offset,
        len(text),
    )
    tail = struct.pack(
        "<HHIIIII8x",
        font.x_height,
        font.cap_height,
        font.encoded,
        kerning_offset,
        len(kerning),
        substitutions_offset,
        len(substitutions),
    )
    data = bytearray(header + bytes(8) + tail)
    assert len(data) == HEADER_SIZE
    data += table
    data += bitmaps
    for offset, section in (
        (kerning_offset, kerning),
        (substitutions_offset, substitutions),
    ):
        if section:
            data += bytes(offset - len(data))
            data += section
    data += bytes(text_offset - len(data))
    data += text
    assert len(data) == size
    data[CHECKSUM_OFFSET : CHECKSUM_OFFSET + 8] = struct.pack(
        "<Q", file_checksum(bytes(data))
    )
    return bytes(data)


def valid_utf8(data: bytes) -> bool:
    try:
        data.decode("utf-8", errors="strict")
    except UnicodeDecodeError:
        return False
    return True


def layout_is_valid(
    table: tuple[int, int],
    bitmaps: tuple[int, int],
    kerning: tuple[int, int],
    substitutions: tuple[int, int],
    text: tuple[int, int],
    count: int,
    size: int,
) -> bool:
    sections = (table, bitmaps, kerning, substitutions, text)
    if any(offset % 4 for offset, _ in sections):
        return False
    if table[0] < HEADER_SIZE or table[1] != count * RECORD_SIZE:
        return False
    for offset, length in (kerning, substitutions):
        if (length != 0) != (offset != 0):
            return False
    cursor = table[0] + table[1]
    if cursor > bitmaps[0]:
        return False
    cursor = bitmaps[0] + bitmaps[1]
    for offset, length in (kerning, substitutions):
        if length == 0:
            continue
        if cursor > offset:
            return False
        cursor = offset + length
    return cursor <= text[0] and text[0] + text[1] <= size


def read(data: bytes) -> Font:
    """Parses a file with the same refusals, in the same order, as the
    kernel's FontView::Parse."""
    if len(data) > MAXIMUM_FILE_SIZE:
        raise FfntError("size")
    if len(data) < HEADER_SIZE:
        raise FfntError("short")
    (
        magic,
        version,
        header_size,
        size,
        flags,
        em,
        line_height,
        ascent,
        descent,
        cell_width,
        coverage_bits,
        reserved,
        count,
        table_offset,
        table_size,
        bitmaps_offset,
        bitmaps_size,
        text_offset,
        text_size,
    ) = struct.unpack_from("<4sHHIIHHhhHBBI6I", data)
    (checksum,) = struct.unpack_from("<Q", data, CHECKSUM_OFFSET)
    (
        x_height,
        cap_height,
        encoded,
        kerning_offset,
        kerning_size,
        substitutions_offset,
        substitutions_size,
    ) = struct.unpack_from("<HHIIIII", data, 64)
    if magic != MAGIC:
        raise FfntError("magic")
    if version != VERSION:
        raise FfntError("version")
    if (
        header_size != HEADER_SIZE
        or coverage_bits != COVERAGE_BITS
        or flags & ~FLAG_MONOSPACE
    ):
        raise FfntError("header")
    if reserved != 0 or any(data[88:96]):
        raise FfntError("reserved")
    if size != len(data):
        raise FfntError("length")
    if checksum != file_checksum(data):
        raise FfntError("checksum")
    kerning_at = (kerning_offset, kerning_size)
    substitutions_at = (substitutions_offset, substitutions_size)
    if not layout_is_valid(
        (table_offset, table_size),
        (bitmaps_offset, bitmaps_size),
        kerning_at,
        substitutions_at,
        (text_offset, text_size),
        count,
        size,
    ):
        raise FfntError("layout")
    records = [
        struct.unpack_from("<IIHHhhHBB", data, table_offset + i * RECORD_SIZE)
        for i in range(count)
    ]
    for _, offset, width, height, _, _, _, _, _ in records:
        stride = (width + 1) // 2
        end = offset + height * stride
        if width % 2 and end <= bitmaps_size:
            for y in range(height):
                if (
                    data[bitmaps_offset + offset + y * stride + stride - 1]
                    & 15
                ):
                    raise FfntError("reserved")
    if kerning_size >= KERNING_HEADER:
        rows = data[kerning_offset]
        columns = data[kerning_offset + 1]
        used = KERNING_HEADER + rows * columns
        if struct.unpack_from("<H", data, kerning_offset + 2)[0] != 0 or any(
            data[kerning_offset + used : kerning_offset + kerning_size]
        ):
            raise FfntError("reserved")
    if substitutions_size >= SUBSTITUTION_HEADER:
        listed = struct.unpack_from("<I", data, substitutions_offset)[0]
        fit = (substitutions_size - SUBSTITUTION_HEADER) // SUBSTITUTION_SIZE
        for i in range(min(listed, fit)):
            entry = (
                substitutions_offset
                + SUBSTITUTION_HEADER
                + i * SUBSTITUTION_SIZE
            )
            if data[entry + 1] != 0 or any(data[entry + 6 : entry + 8]):
                raise FfntError("reserved")
    sorted_count = min(encoded, count)
    for previous, current in zip(
        records[:sorted_count], records[1:sorted_count]
    ):
        if current[0] <= previous[0]:
            raise FfntError("order")
    monospace = bool(flags & FLAG_MONOSPACE)
    if (
        em == 0
        or line_height == 0
        or ascent < 0
        or descent < 0
        or ascent + descent > line_height
        or (cell_width == 0) == monospace
        or x_height > line_height
        or cap_height > line_height
        or count > MAXIMUM_RECORDS
        or encoded > count
    ):
        raise FfntError("range")
    kerning = None
    rows = columns = 0
    if kerning_size:
        if monospace or kerning_size < KERNING_HEADER:
            raise FfntError("range")
        rows = data[kerning_offset]
        columns = data[kerning_offset + 1]
        if (
            rows == 0
            or columns == 0
            or kerning_size != align4(KERNING_HEADER + rows * columns)
        ):
            raise FfntError("range")
        start = kerning_offset + KERNING_HEADER
        values = list(struct.unpack_from(f"<{rows * columns}b", data, start))
        reach = line_height // 2
        for row in range(rows):
            for column in range(columns):
                value = values[row * columns + column]
                if (
                    value != 0
                    if row == 0 or column == 0
                    else abs(value) > reach
                ):
                    raise FfntError("range")
        kerning = Kerning(rows, columns, values)
    substitutions: list[tuple[int, int, int]] = []
    if substitutions_size:
        if substitutions_size < SUBSTITUTION_HEADER:
            raise FfntError("range")
        listed = struct.unpack_from("<I", data, substitutions_offset)[0]
        if (
            substitutions_size
            != SUBSTITUTION_HEADER + listed * SUBSTITUTION_SIZE
        ):
            raise FfntError("range")
        previous_key = -1
        for i in range(listed):
            entry = (
                substitutions_offset
                + SUBSTITUTION_HEADER
                + i * SUBSTITUTION_SIZE
            )
            feature, _, source, target, _ = struct.unpack_from(
                "<BBHHH", data, entry
            )
            key = (feature << 16) | source
            if (
                feature != FEATURE_TABULAR
                or source >= encoded
                or target >= count
                or key <= previous_key
            ):
                raise FfntError("range")
            previous_key = key
            substitutions.append((feature, source, target))
    limit = 4 * line_height
    for index, record in enumerate(records):
        (
            code_point,
            offset,
            width,
            height,
            left,
            top,
            advance,
            first,
            second,
        ) = record
        stride = (width + 1) // 2
        if index < encoded:
            code_point_bad = (
                code_point > 0x10FFFF or 0xD800 <= code_point <= 0xDFFF
            )
        else:
            code_point_bad = code_point != UNENCODED
        if kerning is None:
            class_bad = first != 0 or second != 0
        else:
            class_bad = first >= rows or second >= columns
        if (
            code_point_bad
            or class_bad
            or (index == 0 and (first != 0 or second != 0))
            or (monospace and advance not in (0, cell_width, 2 * cell_width))
            or offset + height * stride > bitmaps_size
            or width > MAXIMUM_BITMAP_SIDE
            or height > MAXIMUM_BITMAP_SIDE
            or abs(left) > limit
            or abs(top) > limit
            or advance > limit
        ):
            raise FfntError("range")
    if count == 0 or encoded == 0 or records[0][0] != 0:
        raise FfntError("missing")
    text = data[text_offset : text_offset + text_size]
    strings = text.split(b"\0")
    if (
        len(strings) < 3
        or any(strings[2:])
        or not valid_utf8(strings[0])
        or not valid_utf8(strings[1])
    ):
        raise FfntError("text")
    glyphs = []
    for (
        code_point,
        offset,
        width,
        height,
        left,
        top,
        advance,
        first,
        second,
    ) in records:
        stride = (width + 1) // 2
        rows_out = []
        for y in range(height):
            start = bitmaps_offset + offset + y * stride
            row = bytearray()
            for x in range(width):
                byte = data[start + x // 2]
                row.append(byte & 15 if x % 2 else byte >> 4)
            rows_out.append(bytes(row))
        glyphs.append(
            Glyph(code_point, left, top, advance, rows_out, first, second)
        )
    return Font(
        strings[0].decode("utf-8"),
        strings[1].decode("utf-8"),
        monospace,
        em,
        line_height,
        ascent,
        descent,
        cell_width,
        glyphs,
        x_height,
        cap_height,
        kerning,
        substitutions,
    )


def blend(background: int, foreground: int, coverage: int) -> int:
    alpha = coverage * 17
    result = 0
    for shift in (16, 8, 0):
        b = (background >> shift) & 255
        f = (foreground >> shift) & 255
        result |= ((f * alpha + b * (255 - alpha) + 127) // 255) << shift
    return result


def is_control(code_point: int) -> bool:
    return code_point < 0x20 or code_point == 0x7F


NO_GLYPH = 0xFFFF


def record_of(font: Font, code_point: int) -> int:
    for index in range(font.encoded):
        if font.glyphs[index].code_point == code_point:
            return index
    return 0


def kern(font: Font, a: int, b: int) -> int:
    """Pixels after record a before record b; 0 with no matrix."""
    if font.kerning is None:
        return 0
    k = font.kerning
    count = len(font.glyphs)
    if a >= count or b >= count:
        return 0
    row = font.glyphs[a].first_class
    column = font.glyphs[b].second_class
    return k.values[row * k.columns + column]


def substitute(font: Font, feature: int, record: int) -> int:
    for entry_feature, source, target in font.substitutions:
        if entry_feature == feature and source == record:
            return target
    return record


def shape(
    font: Font, text: str, tabular: bool = False
) -> list[tuple[int, int]]:
    """(record, advance) for each code point; a control is (NO_GLYPH, 0).
    The advance carries the kerning towards the next code point, which a
    control, the box and the end of the text have none of."""
    records = []
    for char in text:
        code_point = ord(char)
        if is_control(code_point):
            records.append(NO_GLYPH)
            continue
        record = record_of(font, code_point)
        if tabular and record != 0:
            record = substitute(font, FEATURE_TABULAR, record)
        records.append(record)
    clusters = []
    for index, record in enumerate(records):
        if record == NO_GLYPH:
            clusters.append((record, 0))
            continue
        advance = font.glyphs[record].advance
        following = (
            records[index + 1] if index + 1 < len(records) else NO_GLYPH
        )
        if record != 0 and following not in (NO_GLYPH, 0):
            advance += kern(font, record, following)
        clusters.append((record, advance))
    return clusters


def measure(font: Font, text: str, tabular: bool = False) -> int:
    return sum(advance for _, advance in shape(font, text, tabular))


def render_text(
    font: Font,
    text: str,
    background: int,
    foreground: int,
    margin: int = 4,
    tabular: bool = False,
) -> tuple[int, int, list[int]]:
    clusters = shape(font, text, tabular)
    width = sum(advance for _, advance in clusters) + 2 * margin
    height = font.line_height + 2 * margin
    pixels = [background] * (width * height)
    pen = margin
    baseline = margin + font.ascent
    for record, advance in clusters:
        if record == NO_GLYPH:
            continue
        glyph = font.glyphs[record]
        for y, row in enumerate(glyph.rows):
            py = baseline - glyph.top + y
            if not 0 <= py < height:
                continue
            for x, coverage in enumerate(row):
                px = pen + glyph.left + x
                if coverage and 0 <= px < width:
                    index = py * width + px
                    pixels[index] = blend(pixels[index], foreground, coverage)
        pen += advance
    return width, height, pixels


def checksum32(pixels: list[int]) -> int:
    value = 2166136261
    for pixel in pixels:
        pixel &= 0xFFFFFF
        for shift in (0, 8, 16, 24):
            value = (
                (value ^ ((pixel >> shift) & 255)) * 16777619
            ) & 0xFFFFFFFF
    return value
