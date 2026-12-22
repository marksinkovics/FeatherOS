#!/usr/bin/env python3
"""Fills the reserved kernel symbol table (symbol_table.h) in a linked ELF.

The table sits in a fixed-size array the linker already placed, so no
second link is needed. Layout (little endian): header {magic, count, base,
strings_offset}, then count entries {address - base, size, name_offset}
sorted by address, then the NUL-terminated names.
"""

import argparse
import struct
import sys

MAGIC = 0x4D595346  # "FSYM"
HEADER = struct.Struct("<IIQII")
ENTRY = struct.Struct("<III")
SLOT_SYMBOL = "feather_symbol_table"
SHF_EXECINSTR = 4
STT_NOTYPE, STT_FUNC = 0, 2
SHN_LORESERVE = 0xFF00


def read_elf(data):
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise SystemExit("embed_symbols: not a little-endian ELF64 file")
    (shoff,) = struct.unpack_from("<Q", data, 0x28)
    (phoff,) = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x3A)
    sections = [
        struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize)
        for i in range(shnum)
    ]
    segments = []
    for i in range(phnum):
        ptype, _, offset, vaddr, _, filesz, _, _ = struct.unpack_from(
            "<IIQQQQQQ", data, phoff + i * phentsize
        )
        if ptype == 1:
            segments.append((vaddr, offset, filesz))
    return sections, segments


def symbols(data, sections):
    table = next((s for s in sections if s[1] == 2), None)
    if table is None:
        raise SystemExit(
            "embed_symbols: no .symtab; the kernel must not be stripped"
        )
    strtab = sections[table[6]]
    out = []
    for i in range(table[5] // 24):
        name, info, _, shndx, value, size = struct.unpack_from(
            "<IBBHQQ", data, table[4] + i * 24
        )
        end = data.index(b"\0", strtab[4] + name)
        out.append(
            (
                data[strtab[4] + name : end].decode("ascii", "replace"),
                info,
                shndx,
                value,
                size,
            )
        )
    return out


def build(entries, base, capacity):
    entries.sort(key=lambda e: e[0])
    unique = []
    for address, size, name in entries:
        if unique and unique[-1][0] == address:
            continue
        unique.append((address, size, name))
    names = bytearray()
    rows = []
    for address, size, name in unique:
        rows.append(ENTRY.pack(address - base, size, len(names)))
        names += name.encode("ascii", "replace") + b"\0"
    strings_offset = HEADER.size + len(rows) * ENTRY.size
    blob = (
        HEADER.pack(MAGIC, len(rows), base, strings_offset, 0)
        + b"".join(rows)
        + bytes(names)
    )
    if len(blob) > capacity:
        raise SystemExit(
            f"embed_symbols: table needs {len(blob)} bytes, "
            f"the slot holds {capacity}; "
            "raise SymbolTableCapacity in src/kernel/symbol_table.h"
        )
    return blob


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("elf")
    args = parser.parse_args()
    with open(args.elf, "rb") as handle:
        data = bytearray(handle.read())
    sections, segments = read_elf(data)
    syms = symbols(data, sections)
    slot = next((s for s in syms if s[0] == SLOT_SYMBOL), None)
    if slot is None:
        raise SystemExit(f"embed_symbols: {SLOT_SYMBOL} not found")
    entries = []
    for name, info, shndx, value, size in syms:
        kind = info & 0xF
        if (
            name == ""
            or name.startswith("$")
            or name == SLOT_SYMBOL
            or shndx == 0
            or shndx >= SHN_LORESERVE
        ):
            continue
        if (
            kind not in (STT_NOTYPE, STT_FUNC)
            or not sections[shndx][2] & SHF_EXECINSTR
        ):
            continue
        entries.append((value, size, name))
    if not entries:
        raise SystemExit("embed_symbols: no function symbols")
    base = min(e[0] for e in entries)
    blob = build(entries, base, slot[4])
    for vaddr, offset, filesz in segments:
        if vaddr <= slot[3] < vaddr + filesz:
            start = offset + slot[3] - vaddr
            data[start : start + slot[4]] = blob + bytes(slot[4] - len(blob))
            break
    else:
        raise SystemExit(
            "embed_symbols: the table slot is not in a loaded segment"
        )
    with open(args.elf, "wb") as handle:
        handle.write(data)
    print(
        f"embed_symbols: {len(entries)} symbols, "
        f"{len(blob)} of {slot[4]} bytes",
        file=sys.stderr,
    )


if __name__ == "__main__":
    main()
