#!/usr/bin/env python3
"""A small OpenType reader: head, maxp, cmap (formats 4 and 12), the GPOS
`kern` feature (PairPos formats 1 and 2, through Extension) and the GSUB
`tnum` feature (SingleSubst formats 1 and 2, through Extension).

Integers only. Every read is bounds-checked and any defect raises
OpenTypeError. The pair rule is HarfBuzz's: lookups of the feature apply in
index order and their values add up; inside a lookup the first subtable whose
coverage holds the first glyph and that has an answer decides. A format 1
subtable has no answer for an unlisted pair (the next subtable is tried); a
format 2 subtable always answers, with 0 for class 0, except that a class past
its table's counts falls through, as in HarfBuzz.

Lookup flags, mark filtering and contextual lookups are not modelled; the
pairs of base letters, which is all the generator uses, do not depend on them.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field

SCRIPTS = (b"DFLT", b"latn", b"grek", b"cyrl")
LOOKUP_PAIR = 2
LOOKUP_GPOS_EXTENSION = 9
LOOKUP_SINGLE = 1
LOOKUP_GSUB_EXTENSION = 7
VALUE_X_PLACEMENT = 0x1
VALUE_Y_PLACEMENT = 0x2
VALUE_X_ADVANCE = 0x4
VALUE_Y_ADVANCE = 0x8
MAXIMUM_LOOKUPS = 1024
MAXIMUM_SUBTABLES = 4096


class OpenTypeError(Exception):
    pass


@dataclass
class Face:
    units_per_em: int
    glyph_count: int
    cmap: dict[int, int]
    data: bytes
    tables: dict[bytes, tuple[int, int]] = field(default_factory=dict)
    _cache: dict = field(default_factory=dict, repr=False, compare=False)


class Reader:
    def __init__(self, data: bytes, start: int = 0, end: int | None = None):
        self.data = data
        self.start = start
        self.end = len(data) if end is None else end

    def at(self, offset: int, size: int) -> int:
        position = self.start + offset
        if offset < 0 or size < 0 or position + size > self.end:
            raise OpenTypeError(
                f"read of {size} bytes at {position} is outside the table"
            )
        return position

    def u8(self, offset: int) -> int:
        return self.data[self.at(offset, 1)]

    def u16(self, offset: int) -> int:
        return struct.unpack_from(">H", self.data, self.at(offset, 2))[0]

    def i16(self, offset: int) -> int:
        return struct.unpack_from(">h", self.data, self.at(offset, 2))[0]

    def u32(self, offset: int) -> int:
        return struct.unpack_from(">I", self.data, self.at(offset, 4))[0]

    def tag(self, offset: int) -> bytes:
        return bytes(self.data[self.at(offset, 4) : self.at(offset, 4) + 4])

    def sub(self, offset: int) -> Reader:
        if offset < 0 or self.start + offset > self.end:
            raise OpenTypeError(f"offset {offset} is outside the table")
        return Reader(self.data, self.start + offset, self.end)


def load(data: bytes) -> Face:
    data = bytes(data)
    root = Reader(data)
    if root.tag(0) not in (b"\x00\x01\x00\x00", b"OTTO", b"true"):
        raise OpenTypeError("not a single-font sfnt file")
    tables = {}
    for index in range(root.u16(4)):
        record = 12 + index * 16
        offset, length = root.u32(record + 8), root.u32(record + 12)
        if offset + length > len(data):
            raise OpenTypeError("table outside the file")
        tables.setdefault(root.tag(record), (offset, length))
    for required in (b"head", b"maxp", b"cmap"):
        if required not in tables:
            raise OpenTypeError(f"no {required.decode()} table")
    head = table_reader(data, tables, b"head")
    units_per_em = head.u16(18)
    if units_per_em == 0:
        raise OpenTypeError("units per em is 0")
    glyph_count = table_reader(data, tables, b"maxp").u16(4)
    cmap = read_cmap(table_reader(data, tables, b"cmap"), glyph_count)
    return Face(units_per_em, glyph_count, cmap, data, tables)


def table_reader(data: bytes, tables: dict, tag: bytes) -> Reader:
    offset, length = tables[tag]
    return Reader(data, offset, offset + length)


def read_cmap(table: Reader, glyph_count: int) -> dict[int, int]:
    if table.u16(0) != 0:
        raise OpenTypeError("cmap version")
    chosen = {}
    for index in range(table.u16(2)):
        platform, encoding = table.u16(4 + index * 8), table.u16(6 + index * 8)
        if (platform, encoding) in ((0, 3), (0, 4), (3, 1), (3, 10), (0, 6)):
            chosen[(platform, encoding)] = table.u32(8 + index * 8)
    cmap: dict[int, int] = {}
    # Format 4 first, then format 12 over it: the full-range table wins.
    for want in (4, 12):
        for offset in chosen.values():
            if table.u16(offset) == want:
                parse = read_format4 if want == 4 else read_format12
                for code_point, glyph in parse(table.sub(offset)).items():
                    if 0 < glyph < glyph_count:
                        cmap[code_point] = glyph
    if not cmap:
        raise OpenTypeError("no Unicode cmap of format 4 or 12")
    return cmap


def read_format4(table: Reader) -> dict[int, int]:
    count = table.u16(6) // 2
    ends = 14
    starts = ends + count * 2 + 2
    deltas = starts + count * 2
    ranges = deltas + count * 2
    result = {}
    previous = -1
    for segment in range(count):
        end, start = (
            table.u16(ends + segment * 2),
            table.u16(starts + segment * 2),
        )
        delta = table.u16(deltas + segment * 2)
        range_offset = table.u16(ranges + segment * 2)
        if start > end or start <= previous:
            raise OpenTypeError("cmap segments are not ascending")
        previous = end
        for code in range(start, end + 1):
            if code == 0xFFFF:
                continue
            if range_offset == 0:
                glyph = (code + delta) & 0xFFFF
            else:
                position = (
                    ranges + segment * 2 + range_offset + (code - start) * 2
                )
                glyph = table.u16(position)
                if glyph:
                    glyph = (glyph + delta) & 0xFFFF
            if glyph:
                result[code] = glyph
    return result


def read_format12(table: Reader) -> dict[int, int]:
    result = {}
    previous = -1
    for group in range(table.u32(12)):
        start, end, glyph = (
            table.u32(16 + group * 12 + part) for part in (0, 4, 8)
        )
        if start > end or end > 0x10FFFF or start <= previous:
            raise OpenTypeError("cmap groups are not ascending")
        previous = end
        for code in range(start, end + 1):
            result[code] = glyph + (code - start)
    return result


def read_coverage(table: Reader, offset: int) -> list[int]:
    coverage = table.sub(offset)
    form = coverage.u16(0)
    if form == 1:
        return [coverage.u16(4 + i * 2) for i in range(coverage.u16(2))]
    if form == 2:
        glyphs = []
        previous = -1
        for index in range(coverage.u16(2)):
            start, end = (
                coverage.u16(4 + index * 6),
                coverage.u16(6 + index * 6),
            )
            if start > end or start <= previous:
                raise OpenTypeError("coverage ranges are not ascending")
            previous = end
            glyphs.extend(range(start, end + 1))
        return glyphs
    raise OpenTypeError(f"coverage format {form}")


def read_class_def(table: Reader, offset: int) -> dict[int, int]:
    classes = table.sub(offset)
    form = classes.u16(0)
    result = {}
    if form == 1:
        first = classes.u16(2)
        for index in range(classes.u16(4)):
            value = classes.u16(6 + index * 2)
            if value:
                result[first + index] = value
    elif form == 2:
        previous = -1
        for index in range(classes.u16(2)):
            start, end = classes.u16(4 + index * 6), classes.u16(6 + index * 6)
            value = classes.u16(8 + index * 6)
            if start > end or start <= previous:
                raise OpenTypeError("class ranges are not ascending")
            previous = end
            if value:
                for glyph in range(start, end + 1):
                    result[glyph] = value
    else:
        raise OpenTypeError(f"class definition format {form}")
    return result


def feature_lists(table: Reader):
    """Offsets of the script list, feature list and lookup list."""
    if table.u16(0) != 1:
        raise OpenTypeError("layout table major version")
    return table.u16(4), table.u16(6), table.u16(8)


def read_features(
    table: Reader, feature_list: int
) -> list[tuple[bytes, list[int]]]:
    features = table.sub(feature_list)
    result = []
    for index in range(features.u16(0)):
        tag = features.tag(2 + index * 6)
        feature = features.sub(features.u16(6 + index * 6))
        result.append(
            (tag, [feature.u16(4 + i * 2) for i in range(feature.u16(2))])
        )
    return result


def script_lookups(table: Reader, script_list: int, features, wanted: bytes):
    """script tag -> sorted lookup indices of the wanted feature in the
    script's default language system."""
    scripts = table.sub(script_list)
    result = {}
    for index in range(scripts.u16(0)):
        tag = scripts.tag(2 + index * 6)
        script = scripts.sub(scripts.u16(6 + index * 6))
        default = script.u16(0)
        indices: set[int] = set()
        if default:
            system = script.sub(default)
            chosen = [system.u16(6 + i * 2) for i in range(system.u16(4))]
            required = system.u16(2)
            if required != 0xFFFF:
                chosen.append(required)
            for feature_index in chosen:
                if feature_index >= len(features):
                    raise OpenTypeError("feature index out of range")
                if features[feature_index][0] == wanted:
                    indices.update(features[feature_index][1])
        result[tag] = sorted(indices)
    return result


def read_subtables(
    table: Reader, lookup_list: int, index: int, kind: int, extension: int
):
    """The subtable readers of one lookup, with extensions resolved."""
    lookups = table.sub(lookup_list)
    if index >= lookups.u16(0):
        raise OpenTypeError("lookup index out of range")
    lookup = lookups.sub(lookups.u16(2 + index * 2))
    lookup_type = lookup.u16(0)
    count = lookup.u16(4)
    if count > MAXIMUM_SUBTABLES:
        raise OpenTypeError("too many subtables")
    result = []
    for position in range(count):
        subtable = lookup.sub(lookup.u16(6 + position * 2))
        actual = lookup_type
        if lookup_type == extension:
            if subtable.u16(0) != 1:
                raise OpenTypeError("extension format")
            actual = subtable.u16(2)
            subtable = subtable.sub(subtable.u32(4))
        if actual != kind:
            raise OpenTypeError(
                f"lookup {index} has a subtable of type {actual}, not {kind}"
            )
        result.append(subtable)
    return result


def value_size(value_format: int) -> int:
    return 2 * bin(value_format & 0xFF).count("1")


def read_value(
    table: Reader, offset: int, value_format: int, notes: set[str], where: str
) -> int:
    """The XAdvance of a value record; other fields are reported if not 0."""
    x_advance = 0
    for bit, name in (
        (VALUE_X_PLACEMENT, "XPlacement"),
        (VALUE_Y_PLACEMENT, "YPlacement"),
        (VALUE_X_ADVANCE, "XAdvance"),
        (VALUE_Y_ADVANCE, "YAdvance"),
        (0x10, "XPlaDevice"),
        (0x20, "YPlaDevice"),
        (0x40, "XAdvDevice"),
        (0x80, "YAdvDevice"),
    ):
        if value_format & bit:
            value = table.i16(offset) if bit < 0x10 else table.u16(offset)
            offset += 2
            if bit == VALUE_X_ADVANCE:
                x_advance = value
            elif value:
                notes.add(f"{where}: {name} {value} ignored")
    return x_advance


class PairSubtable:
    """One PairPos subtable; answer(a, b) is None for 'try the next one'."""

    def __init__(self, table: Reader, notes: set[str], where: str):
        self.form = table.u16(0)
        self.coverage = set(read_coverage(table, table.u16(2)))
        format1, format2 = table.u16(4), table.u16(6)
        if format2:
            notes.add(f"{where}: second value format {format2:#x} ignored")
        if self.form == 1:
            self.pairs: dict[int, dict[int, int]] = {}
            sets = table.u16(8)
            covered = read_coverage(table, table.u16(2))
            if sets != len(covered):
                raise OpenTypeError(
                    "PairPos 1: pair set count differs from the coverage"
                )
            record = 2 + value_size(format1) + value_size(format2)
            for position, first in enumerate(covered):
                pair_set = table.sub(table.u16(10 + position * 2))
                row = {}
                for index in range(pair_set.u16(0)):
                    base = 2 + index * record
                    second = pair_set.u16(base)
                    value = read_value(
                        pair_set, base + 2, format1, notes, where
                    )
                    row.setdefault(second, value)
                self.pairs[first] = row
        elif self.form == 2:
            self.class1 = read_class_def(table, table.u16(8))
            self.class2 = read_class_def(table, table.u16(10))
            self.class1_count, self.class2_count = table.u16(12), table.u16(14)
            width = value_size(format1) + value_size(format2)
            self.rows = []
            for row in range(self.class1_count):
                values = []
                for column in range(self.class2_count):
                    base = 16 + (row * self.class2_count + column) * width
                    values.append(
                        read_value(table, base, format1, notes, where)
                    )
                self.rows.append(values)
        else:
            raise OpenTypeError(f"PairPos format {self.form}")

    def answer(self, first: int, second: int) -> int | None:
        if first not in self.coverage:
            return None
        if self.form == 1:
            return self.pairs[first].get(second)
        row, column = self.class1.get(first, 0), self.class2.get(second, 0)
        if row >= self.class1_count or column >= self.class2_count:
            return None
        return self.rows[row][column]


def pair_lookups(face: Face):
    """(lookups, lookup indices, report); a lookup lists PairSubtables."""
    if "kern" in face._cache:
        return face._cache["kern"]
    notes: set[str] = set()
    if b"GPOS" not in face.tables:
        face._cache["kern"] = ([], [], ["no GPOS table"])
        return face._cache["kern"]
    table = table_reader(face.data, face.tables, b"GPOS")
    script_list, feature_list, lookup_list = feature_lists(table)
    features = read_features(table, feature_list)
    per_script = script_lookups(table, script_list, features, b"kern")
    base = per_script.get(b"DFLT")
    if base is None:
        notes.add("no DFLT script")
        base = []
    for tag in SCRIPTS[1:]:
        if tag in per_script and per_script[tag] != base:
            notes.add(
                f"script {tag.decode()} lists lookups {per_script[tag]}, "
                f"DFLT lists {base}"
            )
    if len(base) > MAXIMUM_LOOKUPS:
        raise OpenTypeError("too many lookups")
    lookups = []
    for index in base:
        subtables = read_subtables(
            table, lookup_list, index, LOOKUP_PAIR, LOOKUP_GPOS_EXTENSION
        )
        lookups.append(
            [PairSubtable(sub, notes, f"lookup {index}") for sub in subtables]
        )
    face._cache["kern"] = (lookups, base, sorted(notes))
    return face._cache["kern"]


def kern_pair(face: Face, first: int, second: int) -> int:
    """Kerning in font units after glyph `first` before glyph `second`."""
    lookups, _, _ = pair_lookups(face)
    total = 0
    for subtables in lookups:
        for subtable in subtables:
            value = subtable.answer(first, second)
            if value is not None:
                total += value
                break
    return total


def kerning(
    face: Face, glyphs=None
) -> tuple[dict[tuple[int, int], int], list[str]]:
    """Every non-zero pair among `glyphs` (default: all glyphs) in font units,
    and a report of whatever the reader ignored or found inconsistent."""
    _, _, report = pair_lookups(face)
    pool = sorted(
        set(range(face.glyph_count)) if glyphs is None else set(glyphs)
    )
    result = {}
    firsts = set()
    lookups, _, _ = pair_lookups(face)
    for subtables in lookups:
        for subtable in subtables:
            firsts |= subtable.coverage
    for first in pool:
        if first not in firsts:
            continue
        for second in pool:
            value = kern_pair(face, first, second)
            if value:
                result[(first, second)] = value
    return result, list(report)


def substitutions(face: Face, tag: bytes = b"tnum") -> dict[int, int]:
    """Glyph -> glyph of the feature's single substitutions, lookups applied
    in index order, each lookup's first covering subtable deciding."""
    key = ("sub", tag)
    if key in face._cache:
        return dict(face._cache[key])
    if b"GSUB" not in face.tables:
        return {}
    table = table_reader(face.data, face.tables, b"GSUB")
    _, feature_list, lookup_list = feature_lists(table)
    indices = sorted(
        {
            index
            for name, lookup_indices in read_features(table, feature_list)
            if name == tag
            for index in lookup_indices
        }
    )
    stages = []
    for index in indices:
        stage = []
        for subtable in read_subtables(
            table, lookup_list, index, LOOKUP_SINGLE, LOOKUP_GSUB_EXTENSION
        ):
            stage.append(read_single(subtable))
        stages.append(stage)
    sources = set()
    for stage in stages:
        for mapping in stage:
            sources |= mapping.keys()
    result = {}
    for glyph in sorted(sources):
        current = glyph
        for stage in stages:
            for mapping in stage:
                if current in mapping:
                    current = mapping[current]
                    break
        if current != glyph:
            result[glyph] = current
    face._cache[key] = dict(result)
    return result


def read_single(table: Reader) -> dict[int, int]:
    form = table.u16(0)
    covered = read_coverage(table, table.u16(2))
    if form == 1:
        delta = table.i16(4)
        return {glyph: (glyph + delta) & 0xFFFF for glyph in covered}
    if form == 2:
        if table.u16(4) != len(covered):
            raise OpenTypeError(
                "SingleSubst 2: glyph count differs from the coverage"
            )
        return {glyph: table.u16(6 + i * 2) for i, glyph in enumerate(covered)}
    raise OpenTypeError(f"SingleSubst format {form}")


def to_pixels(units: int, em64: int, units_per_em: int) -> int:
    """units / units_per_em of an em of em64/64 pixels, half away from zero."""
    n = units * em64
    d = units_per_em * 64
    magnitude = (2 * abs(n) + d) // (2 * d)
    return -magnitude if n < 0 else magnitude
