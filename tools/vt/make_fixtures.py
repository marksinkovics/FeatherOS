#!/usr/bin/env python3
"""Writes tests/unit/user/vt/vt_fixtures.h: streams and what tmux shows.

Run by hand after changing STREAMS; needs tmux. The unit tests feed the same
bytes to Vt::Screen and compare, so tmux is the outside oracle. The pane's tty
turns a newline into carriage return and line feed, as Vt::Screen does itself.
"""

import os
import re
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "tests/unit/user/vt/vt_fixtures.h"
SOCKET = f"featheros-vt-{os.getpid()}"
CSI = "\x1b["


def lines(count, prefix="line"):
    return "".join(
        f"\n{prefix}{n}" if n > 1 else f"{prefix}{n}"
        for n in range(1, count + 1)
    )


def at(row, column):
    return f"{CSI}{row};{column}H"


def border(rows, columns):
    """vttest's first screen: a frame by cursor addressing around E's."""
    out = CSI + "2J"
    for column in range(1, columns + 1):
        out += at(1, column) + "*" + at(rows, column) + "*"
    for row in range(2, rows):
        out += at(row, 1) + "+" + at(row, columns) + "+"
    for row in range(3, rows - 1):
        out += at(row, 3) + "E" * (columns - 4)
    return out + at(rows // 2, 5) + CSI + "1K" + CSI + "10C" + CSI + "K"


def autowrap(rows, columns):
    """vttest's autowrap page: the last column while a region scrolls."""
    out = f"{CSI}3;{rows - 2}r" + at(rows - 2, 1)
    for index in range(12):
        left = chr(ord("A") + index)
        right = chr(ord("a") + index)
        out += at(rows - 2, columns) + right + at(rows - 2, 1) + left + "\n"
    return out + CSI + "r" + at(1, 1)


# name, rows, columns, stream
STREAMS = [
    (
        "movement",
        8,
        20,
        f"{CSI}2J{at(4, 8)}x{CSI}2Ay{CSI}3Bz{CSI}5Dw{CSI}9Cv{CSI}99Au"
        f"{CSI}99Bt{CSI}99Ds{CSI}99Cr{CSI}3Gq{CSI}6dp{at(0, 0)}o{CSI};5Hn"
        f"{CSI}3Hm{CSI}7;7fk",
    ),
    (
        "clamping",
        5,
        12,
        f"{CSI}999;999Ha{CSI}65535Ab{CSI}70000Dc{CSI}2147483647Cd",
    ),
    ("erase_screen_below", 5, 10, lines(5, "abcdefg") + at(3, 4) + CSI + "J"),
    ("erase_screen_above", 5, 10, lines(5, "abcdefg") + at(3, 4) + CSI + "1J"),
    ("erase_screen", 5, 10, lines(5, "abcdefg") + at(3, 4) + CSI + "2Jz"),
    (
        "erase_line",
        4,
        10,
        lines(4, "abcdefg")
        + at(1, 4)
        + CSI
        + "K"
        + at(2, 4)
        + CSI
        + "1K"
        + at(3, 4)
        + CSI
        + "2K"
        + at(4, 3)
        + CSI
        + "3X",
    ),
    ("wrap", 4, 10, "0123456789abc\nABCDEFGHIJ"),
    ("wrap_waits", 3, 10, lines(2, "x") + "\n0123456789"),
    ("wrap_then_return", 3, 10, "0123456789\rX\n0123456789\nY"),
    ("wrap_scrolls", 3, 5, "aaaaabbbbbcccccd"),
    (
        "wrap_off",
        3,
        10,
        CSI + "?7l0123456789abc" + at(2, 1) + CSI + "?7hdefghijklmn",
    ),
    ("scroll", 4, 10, lines(7)),
    ("scroll_up_down", 6, 10, lines(6) + CSI + "2S" + CSI + "T"),
    ("scroll_past", 4, 10, lines(4) + CSI + "9S" + "x"),
    ("region", 6, 10, lines(6) + CSI + "2;5r" + at(5, 1) + "\n\nnew"),
    ("region_home", 6, 10, lines(6) + CSI + "3;4rX"),
    (
        "region_below",
        6,
        10,
        lines(6) + CSI + "1;3r" + at(6, 1) + "\n\nZ" + CSI + "99A^",
    ),
    (
        "region_movement",
        8,
        10,
        CSI
        + "3;6r"
        + at(4, 1)
        + CSI
        + "99Aa"
        + CSI
        + "99Bb"
        + at(1, 3)
        + CSI
        + "99Bc"
        + at(8, 4)
        + CSI
        + "99Ad",
    ),
    (
        "region_scroll_commands",
        6,
        10,
        lines(6)
        + CSI
        + "2;4r"
        + CSI
        + "S"
        + CSI
        + "r"
        + at(1, 1)
        + CSI
        + "3;6r"
        + CSI
        + "2T",
    ),
    (
        "region_refused",
        5,
        10,
        lines(5) + CSI + "4;2r" + "a" + CSI + "3;3r" + "b",
    ),
    (
        "index",
        5,
        10,
        lines(5)
        + CSI
        + "2;4r"
        + at(4, 3)
        + "\x1bDi"
        + at(2, 3)
        + "\x1bMr"
        + at(3, 3)
        + "\x1bEe",
    ),
    ("reverse_index_top", 4, 10, lines(4) + at(1, 5) + "\x1bMx"),
    ("insert_lines", 6, 10, lines(6) + at(3, 4) + CSI + "2LZ"),
    ("delete_lines", 6, 10, lines(6) + at(2, 4) + CSI + "2MZ"),
    (
        "lines_in_region",
        6,
        10,
        lines(6)
        + CSI
        + "2;5r"
        + at(3, 2)
        + CSI
        + "Lx"
        + at(4, 2)
        + CSI
        + "9My"
        + at(6, 5)
        + CSI
        + "L"
        + "z",
    ),
    (
        "insert_characters",
        3,
        10,
        "abcdefghij"
        + at(1, 3)
        + CSI
        + "3@Z"
        + at(2, 1)
        + "12345"
        + at(2, 2)
        + CSI
        + "4@",
    ),
    (
        "delete_characters",
        3,
        10,
        "abcdefghij"
        + at(1, 3)
        + CSI
        + "3PZ"
        + at(2, 1)
        + "12345"
        + at(2, 2)
        + CSI
        + "99P",
    ),
    (
        "tabs",
        3,
        30,
        "a\tb\tc\td\te" + at(2, 8) + "\tf" + at(3, 1) + "1234567\tg\th",
    ),
    ("backspace", 3, 10, "abc\b\bX\n\b\bY"),
    (
        "save_restore",
        5,
        10,
        at(2, 3)
        + "\x1b7"
        + at(4, 6)
        + "a\x1b8b"
        + at(5, 1)
        + CSI
        + "s"
        + at(1, 1)
        + "c"
        + CSI
        + "ud",
    ),
    (
        "alternate",
        4,
        10,
        "main\ntext"
        + CSI
        + "?1049h"
        + at(1, 1)
        + "other\nscreen"
        + CSI
        + "?1049lX",
    ),
    ("alternate_shown", 4, 10, "main\ntext" + CSI + "?1049h" + CSI + "Hother"),
    (
        "colours",
        4,
        20,
        CSI
        + "31ma"
        + CSI
        + "42mb"
        + CSI
        + "39mc"
        + CSI
        + "49md"
        + CSI
        + "7me"
        + CSI
        + "27;94mf"
        + CSI
        + "107mg"
        + CSI
        + "0mh\n"
        + CSI
        + "30;47mi"
        + CSI
        + "37;40mj"
        + CSI
        + "90;100mk"
        + CSI
        + "97;103ml"
        + CSI
        + "mm",
    ),
    (
        "colour_erase",
        4,
        8,
        "abcdefgh\nijklmnop"
        + CSI
        + "44m"
        + at(1, 4)
        + CSI
        + "K"
        + at(3, 1)
        + CSI
        + "2Kz"
        + CSI
        + "0m",
    ),
    (
        "colour_restored",
        3,
        10,
        CSI + "32ma\x1b7" + CSI + "31mb\x1b8c" + CSI + "0md",
    ),
    (
        "sequences_without_effect",
        3,
        40,
        "a\x1b]0;title\x07b\x1b]52;c;aGk=\x1b\\c"
        "\x1bPzz\x1b\\d\x1b(Be\x1b[?1000hf\x1b[2 qg\x1b[>4;2mh\x1b^pm\x1b\\i",
    ),
    ("frame", 12, 40, border(12, 40)),
    ("autowrap_page", 10, 20, autowrap(10, 20)),
]


def tmux(config, *arguments):
    return subprocess.run(
        ["tmux", "-L", SOCKET, "-f", config, *arguments],
        check=True,
        capture_output=True,
        text=True,
    ).stdout


def parse(captured, columns):
    """capture-pane -e output into (character, fg, bg, reverse) cells."""
    fg = bg = reverse = 0
    rows = []
    for line in captured.split("\n"):
        cells = []
        for sgr, character in re.findall(r"\x1b\[([0-9;]*)m|([^\x1b])", line):
            if character:
                cells.append((character, fg, bg, reverse))
                continue
            values = [int(value or 0) for value in sgr.split(";")]
            while values:
                value = values.pop(0)
                if value == 0:
                    fg = bg = reverse = 0
                elif value == 7:
                    reverse = 1
                elif value == 27:
                    reverse = 0
                elif 30 <= value <= 37:
                    fg = value - 29
                elif value == 39:
                    fg = 0
                elif 40 <= value <= 47:
                    bg = value - 39
                elif value == 49:
                    bg = 0
                elif 90 <= value <= 97:
                    fg = value - 81
                elif 100 <= value <= 107:
                    bg = value - 91
                elif value in (38, 48):
                    raise ValueError(
                        "a stream left an extended colour on the screen"
                    )
        cells += [(" ", 0, 0, 0)] * (columns - len(cells))
        rows.append(cells)
    return rows


def capture(config, directory, name, rows, columns, stream):
    path = Path(directory) / name
    path.write_bytes(stream.encode())
    tmux(
        config,
        "new-session",
        "-d",
        "-s",
        name,
        "-x",
        str(columns),
        "-y",
        str(rows),
        f"cat '{path}'; sleep 30",
    )
    previous = None
    for _ in range(50):
        time.sleep(0.2)
        shown = tmux(config, "capture-pane", "-p", "-e", "-N", "-t", name)
        cursor = tmux(
            config,
            "display-message",
            "-p",
            "-t",
            name,
            "#{cursor_x} #{cursor_y}",
        )
        if (shown, cursor) == previous:
            break
        previous = (shown, cursor)
    tmux(config, "kill-session", "-t", name)
    column, row = (int(value) for value in cursor.split())
    cells = parse(shown.removesuffix("\n"), columns)
    assert len(cells) == rows, (name, len(cells))
    # A pending wrap leaves tmux's cursor one past the last column.
    return cells, row, min(column, columns - 1)


def quoted(text):
    out = ""
    for byte in text.encode():
        if byte in (0x22, 0x5C):
            out += "\\" + chr(byte)
        elif 0x20 <= byte < 0x7F:
            out += chr(byte)
        else:
            out += f"\\{byte:03o}"
    return f'"{out}"'


def literal(text, indent):
    pieces = [
        text[start : start + 40] for start in range(0, len(text), 40)
    ] or [""]
    return f"\n{indent}".join(quoted(piece) for piece in pieces)


def attribute_runs(cells):
    runs = []
    for row, line in enumerate(cells):
        for column, (_, fg, bg, reverse) in enumerate(line):
            if not (fg or bg or reverse):
                continue
            last = runs[-1] if runs else None
            if (
                last
                and last[0] == row
                and last[1] + last[2] == column
                and last[3:] == [fg, bg, reverse]
            ):
                last[2] += 1
            else:
                runs.append([row, column, 1, fg, bg, reverse])
    return runs


def main():
    version = subprocess.run(
        ["tmux", "-V"], check=True, capture_output=True, text=True
    ).stdout.strip()
    fixtures = []
    with tempfile.TemporaryDirectory() as directory:
        config = os.path.join(directory, "tmux.conf")
        Path(config).write_text(
            "set -g status off\nset -g default-terminal screen\n"
        )
        # Keeps the server: ending one session must not end it under the next.
        tmux(config, "new-session", "-d", "-s", "keep", "sleep 600")
        try:
            for name, rows, columns, stream in STREAMS:
                fixtures.append(
                    (
                        name,
                        rows,
                        columns,
                        stream,
                        *capture(
                            config, directory, name, rows, columns, stream
                        ),
                    )
                )
        finally:
            tmux(config, "kill-server")

    out = [
        "// Generated by tools/vt/make_fixtures.py; do not edit.",
        f"// The screens are what {version} showed.",
        "#ifndef FEATHEROS_TESTS_VT_FIXTURES_H",
        "#define FEATHEROS_TESTS_VT_FIXTURES_H",
        "",
        "#include <cstdint>",
        "#include <string_view>",
        "",
        "// clang-format off",
        "namespace VtFixtures",
        "{",
        "",
        "// Cells of one row with one rendition that is not the default.",
        "struct Run",
        "{",
        "    uint32_t row, column, count, foreground, background, reverse;",
        "};",
        "",
        "struct Fixture",
        "{",
        "    const char* name;",
        "    uint32_t rows, columns;",
        "    std::string_view stream;",
        "    // All rows one after the other, rows * columns characters.",
        "    std::string_view text;",
        "    const Run* runs;",
        "    uint32_t run_count;",
        "    uint32_t cursor_row, cursor_column;",
        "};",
        "",
    ]
    for name, _, _, _, cells, _, _ in fixtures:
        runs = attribute_runs(cells)
        if runs:
            out.append(f"inline constexpr Run {name}_runs[] = {{")
            out += [
                f"    {{{', '.join(str(value) for value in run)}}},"
                for run in runs
            ]
            out.append("};")
            out.append("")
    out.append("inline constexpr Fixture All[] = {")
    for (
        name,
        rows,
        columns,
        stream,
        cells,
        cursor_row,
        cursor_column,
    ) in fixtures:
        text = "".join(cell[0] for line in cells for cell in line)
        runs = attribute_runs(cells)
        out.append(f'    {{"{name}", {rows}, {columns},')
        out.append(
            f"     {{{literal(stream, '      ')}, {len(stream.encode())}}},"
        )
        out.append(f"     {literal(text, '     ')},")
        out.append(
            f"     {name + '_runs' if runs else 'nullptr'}, {len(runs)}, "
            f"{cursor_row}, {cursor_column}}},"
        )
    out += [
        "};",
        "",
        "} // namespace VtFixtures",
        "// clang-format on",
        "",
        "#endif",
        "",
    ]
    OUTPUT.write_text("\n".join(out))
    print(
        f"{OUTPUT.relative_to(ROOT)}: {len(fixtures)} fixtures from {version}"
    )


if __name__ == "__main__":
    main()
