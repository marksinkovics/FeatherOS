import json
import os
import re
import time
from collections import namedtuple

from smoke.boot import PANIC_MARKER
from smoke.cases.compositor import (
    IDLE,
    READY,
    RESOURCES,
    UNMAPPED,
    Compositor,
    LastScene,
    RenderScene,
    SceneFrames,
    TabletFor,
)
from smoke.cases.screen import PixelAt
from smoke.cases.usb_keys import Button
from smoke.qemu import SendQmpCommand
from smoke.script import WaitFor, WaitUntil
from smoke.terminal import SHELL_PROMPT

WM_TIMEOUT_SECONDS = 600
SETTLE_SECONDS = 0.5
SWITCH_SECONDS = 5.0
SUPER_KEY = "meta_l"
# What the policy puts aside for a shell's bar and dock (design D15).
RESERVE = (28, 0, 62, 0)
MODE_SIZE = (1024, 768)
RESERVE_OPTION = ",".join(str(side) for side in RESERVE)
# The two windows of the first runs: title, content size, ARGB. The sizes tell
# them apart in the compositor's log.
PAIR = (("a", 320, 200, False), ("b", 240, 160, True))
# The silent window of the Force Quit run and a window that must not be
# touched by it.
HUNG = ("hang", 256, 176, False)
BYSTANDER = ("ok", 240, 160, False)
# The resize runs (design 1.5, T10): a client that takes 100 ms to draw a size,
# one that keeps its own, one that resizes itself once it is shown, and the
# silent one again.
SLOW = ("slow", 320, 200, False)
STUBBORN = ("stubborn", 240, 160, False)
SELF = ("self", 300, 180, False)
SELF_SIZE = (360, 220)
# The zones run (design 1.3, T11, T12): one window.
ZONER = ("zoner", 320, 200, False)
# The motion runs (design 1.6, T15): two windows, one of which dies at the
# first press in it, and one window.
HELD = ("held", 320, 200, False)
MORTAL = ("mortal", 240, 160, False)
LONE = ("lone", 300, 180, False)
# The workspaces run (design 1.3, 1.4, 1.6, T16, T17): two windows.
ONE = ("one", 320, 200, False)
TWO = ("two", 240, 160, False)
# The switcher run (design 1.8, T19, T20): three windows, the lowest of which
# ends itself when the pointer enters it, and one that draws all the time, as
# the elements gallery does.
DIES = ("sd", 280, 180, False)
SWITCH_A = ("sa", 320, 200, False)
SWITCH_B = ("sb", 240, 160, True)
SWITCH_WINDOWS = (DIES, SWITCH_A, SWITCH_B)
BUSY = ("elements", 520, 300, False)
# A pixel clear of the switcher's box at both screen sizes and of every
# window.
SWITCH_NEUTRAL = (900, 700)
# The overview's second run: four windows of one title, which the shell's 16
# arguments hold with the held transitions only without names; the case tells
# them apart by their order.
MANY = ("wintest", 320, 200, False)
# The window of the second run that asks for the text pointer (wintest
# --pointer 3), found by its size.
TEXT_SIZE = (240, 160)
MANY_WINDOWS = (
    MANY,
    ("wintest", 240, 160, False),
    ("wintest", 400, 150, False),
    ("wintest", 280, 220, False),
)
# The robustness runs (design 7, T23): a probe and a second window, and the
# shell the compositor starts, which the case types the hostile clients into.
# The held run (every transition held at 60 ms) has its own probe title.
PROBE = ("probe", 240, 160, False)
HELD_PROBE = ("hprobe", 240, 160, False)
BYSTANDER_ROBUST = ("other", 200, 140, False)
SHELL = ("shell", 0, 0, False)
# The notices run of the shell part has no window of its own: the app that
# sends them has one.
NOTICER = ("notices", 0, 0, False)
ROBUST = (PROBE, BYSTANDER_ROBUST, SHELL)
ROBUST_HELD = (HELD_PROBE, BYSTANDER_ROBUST, SHELL)
# The switcher's windows map in this order, so that the cascade puts `sd`
# first and nothing above it covers its upper left (the clients start together
# and the first to present would take the first slot).
MAP_DELAY_MS = 1500
OPTIONS = {
    "sd": " --die-on-enter",
    "sa": f" --delay {MAP_DELAY_MS}",
    "sb": f" --delay {2 * MAP_DELAY_MS}",
    "mortal": " --die-on-click",
    "slow": " --slow-resize 100",
    "stubborn": " --ignore-resize",
    "self": f" --self-resize {SELF_SIZE[0]}x{SELF_SIZE[1]}",
}
# What the pointer is over each handle (cursors.json names).
SHAPES = {
    "n": "ns",
    "s": "ns",
    "e": "ew",
    "w": "ew",
    "nw": "nwse",
    "se": "nwse",
    "ne": "nesw",
    "sw": "nesw",
}
# Keys the menu takes, which no client may ever be sent (Linux codes): F5,
# Down, Enter and Escape.
MENU_KEYS = ("key 63 ", "key 108 ", "key 28 ", "key 1 ")
NEUTRAL = (800, 600)
# The rows of the window menu (design 1.7): kind, height, in order.
ROW = 24
SEPARATOR = 9
HEADER = 24
# The menu of a silent client shows Force Quit within 7 s of its silence;
# the case waits for that and fails after this many seconds.
FORCE_QUIT_SECONDS = 120

Scene = namedtuple("Scene", "frames menu preview text switcher overview")
PREVIEW_LINE = re.compile(
    r"^preview (-?\d+),(-?\d+),(\d+),(\d+)$", re.MULTILINE
)
# The zones in the order the runs visit them, and the window menu's row of
# each (design 1.7: Minimize, Maximize, a separator, a header, then Left half
# to Bottom right).
ZONES = ("max", "left", "right", "tl", "tr", "bl", "br")
MENU_ROW = {
    "max": 1,
    "left": 4,
    "right": 5,
    "tl": 6,
    "tr": 7,
    "bl": 8,
    "br": 9,
}
# Linux key codes of the Super arrows, which no client may ever be sent.
ARROW_KEYS = ("key 103 ", "key 105 ", "key 106 ", "key 108 ")
# The digits 1 to 9 (codes 2 to 10), which the workspace keys take.
DIGIT_KEYS = tuple(f"key {code} " for code in range(2, 11))
# The row of the window menu that moves the window to workspace n is
# MOVE_TO_ROW + n (design 1.7).
MOVE_TO_ROW = 11
MENU_LINE = re.compile(
    r"^menu (\d+) (-?\d+),(-?\d+) (-?\d+) (\d+) (\d+) (\S+)$", re.MULTILINE
)
SWITCHER_LINE = re.compile(
    r"^switcher (\d+) (\d+) (\d+(?:,\d+)*)$", re.MULTILINE
)
# The keys the switcher takes, which no client may ever be sent (Linux codes):
# Tab, Grave, Enter, Escape, Left and Right.
SWITCHER_KEYS = tuple(f"key {code} " for code in (15, 41, 28, 1, 105, 106))
OVERVIEW_LINE = re.compile(
    r"^overview (\d+) (\d+) (\d+) (-|\d+(?:,\d+)*)"
    r"((?: (?:hover|focus|drag)=\S+)*)$",
    re.MULTILINE,
)
# The keys the overview takes: O, Escape, Tab, Enter and the arrows.
OVERVIEW_KEYS = tuple(f"key {code} " for code in (24, 1, 15, 28, 105, 106))
# The robustness runs (design 7, T23): the lines the case reads, which may
# follow whatever the shell echoed or another client printed on the line, and
# the sizes of its loops.
ROBUST_RESOURCES = re.compile(
    rb"compositor: resources clients (\d+) objects (\d+) "
    rb"fds (\d+) shared (\d+) gone (\d+)\r?\n"
)
MAPPED_ANY = re.compile(
    rb"compositor: window (\d+) mapped (-?\d+) (-?\d+) (\d+) (\d+)\r?\n"
)
UNMAPPED_ANY = re.compile(rb"compositor: window (\d+) unmapped\r?\n")
OK_DONE = re.compile(rb"wintest ok: done\r?\n")
RESOURCES_SECONDS = 40
PROMPT_NUDGE_SECONDS = 6
PUMP_SECONDS = 0.5
# The shell runs eight background jobs at most.
KILL_SIZES = (8, 8, 8, 8, 8, 8, 2)
# How far the probe is dragged in the robust runs.
DRAG_FAR = (400, 300)
MANY_ROBUST = 8
FORCE_QUIT_LINE = re.compile(
    rb"^compositor: force quit: process (\d+)\r?$", re.MULTILINE
)
PROCESS_ENDED = re.compile(
    rb"^compositor: process (\d+) (?:ended by signal (\d+)|exited with (\d+))"
    rb"\r?$",
    re.MULTILINE,
)

# The runs: theme, button layout, the windows they start, what they check.
# WM_PART picks one of PARTS or, unset, all the runs in order.
ALL_RUNS = (
    ("dusk", "left", PAIR, "frames"),
    ("hcl", "right", PAIR, "frames"),
    ("dusk", "left", (HUNG, BYSTANDER), "forcequit"),
    ("dusk", "left", (SLOW, STUBBORN), "resize"),
    ("dusk", "left", (SELF, HUNG), "resize"),
    ("dusk", "left", (ZONER,), "zones"),
    ("dusk", "left", (HELD, MORTAL), "motion"),
    ("dusk", "left", (LONE,), "motion"),
    ("dusk", "left", (ONE, TWO), "spaces"),
    ("dusk", "left", SWITCH_WINDOWS, "switcher"),
    ("dusk", "left", (BUSY,), "switcher"),
    ("dusk", "left", SWITCH_WINDOWS, "overview"),
    ("dusk", "left", MANY_WINDOWS, "overview"),
    ("dusk", "left", (LONE,), "layers"),
    ("dusk", "left", (LONE,), "shell"),
    ("dusk", "left", (NOTICER,), "shell"),
    ("dusk", "left", ROBUST, "robust"),
    ("dusk", "left", ROBUST_HELD, "robust"),
    ("dusk", "left", (ZONER,), "mode"),
)
# The robustness part runs only when asked for: with the others it would take
# the case past its limit.
DEFAULT_PARTS = (
    "frames",
    "forcequit",
    "resize",
    "zones",
    "motion",
    "spaces",
    "switcher",
    "overview",
    "layers",
    "shell",
)
PARTS = (
    "frames",
    "forcequit",
    "resize",
    "zones",
    "motion",
    "spaces",
    "switcher",
    "overview",
    "layers",
    "shell",
    "robust",
    "mode",
)
# What the compositor holds the transitions at, in ms (design 1.6): 60 ms is
# the Working pointer's drawing 0, 200 ms its drawing 2.
HOLD_MS = 60
LONE_HOLD_MS = 200
# The layers run (design M42 1.3, T6, T7): a stand-in for the shell, started
# by the compositor with the Shell role, opens a bar that reserves 28 px at the
# top and a dock that reserves 62 px at the bottom, in a buffer with a 10 px
# shadow on three sides, both transparent so that the picture is the windows'.
# A press on the bar ends it.
LAYER_DOCK_SIZE = (360, 62)
LAYER_SHADOW = 10
LAYER_BAR = "bar:edges=ltr,size=0x28,exclusive=28,draw=clear"
LAYER_DOCK_BUFFER = (
    f"{LAYER_DOCK_SIZE[0] + 2 * LAYER_SHADOW}x"
    f"{LAYER_DOCK_SIZE[1] + LAYER_SHADOW}"
)
LAYER_DOCK = (
    f"dock:edges=b,size={LAYER_DOCK_BUFFER},"
    f"inset={LAYER_SHADOW}/{LAYER_SHADOW}/{LAYER_SHADOW}/0,exclusive=62,"
    "keyboard=1,focus=2,draw=clear"
)
LAYER_LINE = re.compile(
    r"^layer (\d+) (\w+) (-?\d+),(-?\d+),(\d+),(\d+) "
    r"(-?\d+),(-?\d+),(\d+),(\d+) (\S+)$",
    re.MULTILINE,
)
# The shell run (design M42 1.5, T8, T9): a stand-in for the shell that asks
# for what it must not get, each on a connection of its own, a process with no
# role that asks the same, an app that hangs and one that answers. What each
# connection was ended with is the Error code of the wire (1 BadMessage, 8
# NotPermitted).
SHELL_COMMAND = (
    "compositor --log --dev "
    '--start-role shell "wintest --shell-hostile --target calc '
    '--bystander mn --menus mn,fl" '
    '--start "wintest --shell-hostile --no-role" '
    '--start "wintest --app calc --hang" --start "wintest --menu mn" '
    '--start "wintest --menu-flood fl"\n'
)
# The menus of design 1.6 (T8): the list of an app reaches the shell and a
# choice reaches the app; a choice from a list that was replaced does not; a
# flood of 256-item lists reaches the shell ten times a second at most and
# the shell, which stops reading for a while, is not ended.
SHELL_MENU_INTERVAL_MS = 100
SHELL_MENU_FLOOD = re.compile(
    rb"wintest shell-hostile: menu-flood: begins (\d+) in (\d+) ms, "
    rb"(survived|ended), errors (\d+), final serial (\d+)"
)
# The notifications, shortcuts and look of design 1.4, 1.9 and 1.12 (T8, T9):
# an app that sends twelve at once, a stand-in for the shell that counts what
# reaches it and clicks one, registers keys (two of them the window table's)
# and sets a look. The line is short: the guest's console takes 255
# characters of one.
NOTICE_COMMAND = (
    "compositor --log --dev "
    '--start-role shell "wintest --shell-hostile --notices nt --keys" '
    '--start "wintest --notify nt"\n'
)
# The burst of 8 passes; the refill (4 a second) may give a ninth while the
# twelve are read.
NOTICE_BURST = 8
SHELL_ENDED = {
    "attach-without-role": 8,
    "action-without-role": 8,
    "action-before-attach": 1,
    "unknown-action": 1,
    "action-zero": 1,
    "snap-zone-8": 1,
    "workspace-0": 1,
    "workspace-10": 1,
    "value-on-close": 1,
    "second-attach": 1,
    "icon-before-attach": 1,
}
SHELL_SURVIVED = ("attach", "foreign-numbers", "force-quit-numbers")
SHELL_VERDICT = re.compile(
    rb"wintest shell-hostile: ([a-z0-9-]+): (survived|ended (\d+))"
)
# The zones of a shell that ended are kept this long (5 s); the case allows a
# little for the time between the end and the line that told it.
LAYER_GRACE_SECONDS = 5
LAYER_GRACE_MINIMUM = 3.0
# The scene of a desktop with no window, for the pointer's own picture.
EMPTY_SCENE = (
    b"theme dusk\nbuttons left\nreserve "
    + RESERVE_OPTION.encode()
    + b"\nworkspace 1\n"
)
ACCENT = 0xF0A840
CURVES = {"flight": (0.4, 0.0, 0.2, 1.0), "preview": (0.25, 0.1, 0.25, 1.0)}


def Eased(curve, time):
    """The CSS cubic Bezier of the design's curves at a time in 0 to 1."""
    x1, y1, x2, y2 = CURVES[curve]

    def Bezier(s, p1, p2):
        u = 1 - s
        return 3 * u * u * s * p1 + 3 * u * s * s * p2 + s**3

    low, high = 0.0, 1.0
    for _ in range(60):
        middle = (low + high) / 2
        if Bezier(middle, x1, x2) < time:
            low = middle
        else:
            high = middle
    return Bezier((low + high) / 2, y1, y2)


def Between(first, second, curve, time):
    """A rectangle (x, y, w, h) on its way, at a time in 0 to 1."""
    eased = Eased(curve, time)
    return tuple(round(a + (b - a) * eased) for a, b in zip(first, second))


# What one stage may take, in seconds (Debug on a loaded host; the whole case
# has 300).
STAGE_SECONDS = 60
SLOW_STAGES = (
    ("waiting for the compositor", 120),
    ("waiting for the shell", 90),
    ("the menu of the hung window shows Force Quit", 150),
    ("ending the compositor", 90),
    ("every kind of bad message", 150),
    ("the shell stand-in finished", 300),
)
# The shell is given this long after its prompt before the command is typed,
# and a command that is not echoed within RETYPE_SECONDS is typed again after
# a Ctrl+C.
PROMPT_SETTLE_SECONDS = 1.5
RETYPE_SECONDS = 20
RETYPES = 3


def Border(theme):
    return 2 if theme in ("hcd", "hcl") else 1


def FrameOf(content, index, border):
    """The n-th window's frame with the shell's reserved zones: its content
    grown by the border and the 32 px title bar, at the cascade's place."""
    _, width, height, _ = content
    return (
        24 + 26 * index,
        RESERVE[0] + 12 + 22 * index,
        width + 2 * border,
        height + 32 + 2 * border,
    )


def ButtonBox(frame, part, layout, border):
    """A button of a frame (a scene `frame` dictionary), in the output."""
    width = frame["w"]
    offsets = {
        "left": {
            "close": border + 6,
            "min": border + 38,
            "max": border + 70,
            "menu": width - border - 30,
        },
        "right": {
            "menu": border + 6,
            "min": width - border - 94,
            "max": width - border - 62,
            "close": width - border - 30,
        },
    }[layout]
    return (frame["x"] + offsets[part], frame["y"] + border + 4, 26, 24)


def HandlePoint(frame, part):
    """A pixel of a handle's band (design 1.3), in the output."""
    x, y, width, height = frame["x"], frame["y"], frame["w"], frame["h"]
    return {
        "n": (x + width // 2, y),
        "s": (x + width // 2, y + height - 1),
        "w": (x, y + height // 2),
        "e": (x + width - 1, y + height // 2),
        "nw": (x, y),
        "ne": (x + width - 1, y),
        "sw": (x, y + height - 1),
        "se": (x + width - 1, y + height - 1),
    }[part]


def Centre(box):
    return (box[0] + box[2] // 2, box[1] + box[3] // 2)


def MenuRows(workspaces, force_quit):
    """Kind and height of each row of the window menu, in the model's order."""
    rows = [("action", ROW)] * 2 + [
        ("separator", SEPARATOR),
        ("header", HEADER),
    ]
    rows += [("action", ROW)] * 6
    rows += [("separator", SEPARATOR), ("header", HEADER)]
    rows += [("action", ROW)] * workspaces
    rows += [("separator", SEPARATOR), ("action", ROW)]
    if force_quit:
        rows.append(("action", ROW))
    return rows


def RowCentre(menu, row):
    """The middle of a row of the menu a scene line describes."""
    rows = MenuRows(menu["workspaces"], menu["force_quit"])
    top = sum(height for _, height in rows[:row])
    # The box's border and padding, and the rows scrolled by `scroll`.
    return (
        menu["x"] + 100,
        menu["y"] + 5 + top - menu["scroll"] + rows[row][1] // 2,
    )


def Area(width, height):
    """The work area with the shell's reserved zones (design D15)."""
    return (0, RESERVE[0], width, height - RESERVE[0] - RESERVE[2])


def OverviewStrip(width, height, workspaces):
    """The mini of each workspace, then Add while there are fewer than nine,
    as (x, y, w, h) in the output below `RESERVE[0]` (design 1.8)."""
    mini = (2 * 150 * height + width) // (2 * width)
    add = (2 * mini * 800 + 1000) // 2000
    widths = [150] * workspaces + ([add] if workspaces < 9 else [])
    total = sum(widths) + 12 * (len(widths) - 1)
    x = 12 + (width - 24 - total) // 2
    minis = []
    for each in widths:
        minis.append((x, RESERVE[0] + 14, each, mini))
        x += each + 12
    return minis


def OverviewItems(width, height, sizes):
    """Where the grid puts each window, for the frames' (w, h) in order:
    (x, y, w, h) of its item and the thumbnail's centre. Labels are taken to
    be narrower than the thumbnails, which they are for these windows."""
    count = len(sizes)
    mini = (2 * 150 * height + width) // (2 * width)
    area_width = width - 32
    area_height = height - RESERVE[0] - (mini + 43) - 26 - 32
    columns = 1
    while (
        columns < count
        and columns * columns * area_height * width
        < count * area_width * height
    ):
        columns += 1
    rows = -(-count // columns)
    box = (
        max(80, (area_width - (columns - 1) * 16 - 16 * columns) // columns),
        max(60, (area_height - (rows - 1) * 16 - 46 * rows) // rows),
    )
    thumbs = []
    for w, h in sizes:
        scale = min(box[0] / w, box[1] / h, 1.0)
        thumbs.append((int(w * scale + 0.5), int(h * scale + 0.5)))
    lines = []
    for index, (w, _) in enumerate(thumbs):
        if lines and lines[-1]["width"] + 16 + w + 16 <= area_width:
            lines[-1]["items"].append(index)
            lines[-1]["width"] += 16 + w + 16
        else:
            lines.append({"items": [index], "width": w + 16})
    for line in lines:
        line["height"] = max(thumbs[i][1] for i in line["items"]) + 40
    block = sum(line["height"] for line in lines) + 16 * (len(lines) - 1)
    top = RESERVE[0] + mini + 43 + 16
    y = top + (area_height - block) // 2 if block <= area_height else top
    items = [None] * count
    for line in lines:
        x = 16 + max((area_width - line["width"]) // 2, 0)
        for i in line["items"]:
            w = thumbs[i][0] + 16
            items[i] = (x, y, w, line["height"], thumbs[i][1])
            x += w + 16
        y += line["height"] + 16
    return [
        {
            "item": (x, y, w, h),
            "centre": (x + w // 2, y + 8 + thumb // 2),
            # The x: 22 px, 6 px beyond the padding box's top-right corner.
            "close": (x + w - 7, y + 7),
        }
        for x, y, w, h, thumb in items
    ]


def Geometry(frame):
    return (frame["x"], frame["y"], frame["w"], frame["h"])


def ZoneRect(zone, area):
    """The zone's rectangle in the work area (design 1.3): the second half
    takes the rest."""
    x, y, width, height = area
    half_width = (width + 1) // 2
    half_height = (height + 1) // 2
    return {
        "max": (x, y, width, height),
        "left": (x, y, half_width, height),
        "right": (x + half_width, y, width - half_width, height),
        "tl": (x, y, half_width, half_height),
        "tr": (x + half_width, y, width - half_width, half_height),
        "bl": (x, y + half_height, half_width, height - half_height),
        "br": (
            x + half_width,
            y + half_height,
            width - half_width,
            height - half_height,
        ),
    }[zone]


def ZonePoint(zone, area):
    """A pixel inside the zone's 10 px band that is no handle's once a window
    has snapped there: 9 px in from the edges the zone names."""
    x, y, width, height = area
    left, right = x + 9, x + width - 10
    top, bottom = y + 9, y + height - 10
    return {
        "max": (x + width // 2, top),
        "left": (left, y + height // 2),
        "right": (right, y + height // 2),
        "tl": (left, top),
        "tr": (right, top),
        "bl": (left, bottom),
        "br": (right, bottom),
    }[zone]


def MenuHeight(workspaces, force_quit):
    return 10 + sum(height for _, height in MenuRows(workspaces, force_quit))


def ThumbSize(width, height):
    """`thumb(w, 180, 112)` of the prototype: the frame fitted into the
    switcher's thumbnail, each side rounded half up."""
    if width <= 180 and height <= 112:
        return width, height
    if 180 * height <= 112 * width:
        return 180, max(1, (2 * height * 180 + width) // (2 * width))
    return max(1, (2 * width * 112 + height) // (2 * height)), 112


def SwitcherPlaces(frames, width, height):
    """The switcher's box and each item's rectangle in the output (design
    1.8: padding 12, gap 8, a 1 px border round the box and 2 px round an
    item, items 120 wide at least and as tall as the tallest, the box
    centred). The names of the case's windows are shorter than their
    thumbnails, so a label never widens an item."""
    sizes = [ThumbSize(frame["w"], frame["h"]) for frame in frames]
    widths = [max(120, thumb[0] + 20) for thumb in sizes]
    item_height = max(thumb[1] for thumb in sizes) + 45
    box_width = 12 + sum(widths) + 8 * (len(widths) - 1) + 12 + 2
    box_height = item_height + 24 + 2
    box = ((width - box_width) // 2, (height - box_height) // 2)
    box += (box_width, box_height)
    items = []
    x = box[0] + 1 + 12
    for item_width in widths:
        items.append((x, box[1] + 1 + 12, item_width, item_height))
        x += item_width + 8
    return box, items


class Wm(Compositor):
    """Window management (design M40, tests T6 and T7; A1e). Runs the
    compositor with `--reserve 28,0,62,0` and wintest clients on a USB
    keyboard and tablet and compares QEMU's screendump byte for byte with
    `guirender desktop --scene` over the scene the compositor printed, and the
    numbers with the policy's own. WM_PART=frames (the default) checks two
    decorated windows in dusk with the buttons on the left and in the light
    high-contrast theme with them on the right: a click on the lower window
    raises and focuses it, its title bar drags it by exact steps and off the
    edge and below the bottom (it ends reachable), and a double click on the
    title maximizes it and a second restores it, the pointer over each
    button lights it, the window
    menu opens by a click on its button and by Super+F5 and is walked with
    the keys and the pointer, snaps the window to a half and closes it; no
    client hears any of it. A third run keeps a wintest --hang window, which
    reads and never answers: its Close button leaves the window, its menu
    shows Force Quit once the client is unresponsive, and choosing it ends the
    window, the connection and the process the compositor started, with the
    other client untouched. WM_PART=zones (design 1.3 and 1.6, T11, T12) drags
    a title into each of the seven zones (the preview's numbers and picture,
    the snapped window's, Super+Down's restore to the pixel), then runs the
    Super arrows and the menu's rows through the zones and drags a window out
    of the maximized one. WM_PART=motion (design 1.6, T15) holds every
    transition at 60 ms (200 ms in a run of one window): the Working pointer
    is guirender's drawing 0 (2), the preview's edges, the minimize flight and
    the fade of a client that dies at a press are held where the curves put
    them, Ctrl+Alt+End ends them and the pictures are the scene file's, and
    the dead client's descriptors and objects return. WM_PART=spaces
    (design 1.3, 1.4, 1.6, T16, T17; M49 T23) takes the focused window to
    workspace 2 by Control+2 in a title drag, shows that nothing happens
    beyond the count, switches with Control+1, 2 and 3 with the switch held at
    60 ms, moves a window by the menu's Workspace 3 row, and checks that no
    client heard the digits.
    WM_PART=switcher (design 1.8, T19, T20) minimizes two of three windows
    and brings each back through the switcher (its picture with the
    minimized window's thumbnail half faded, and the restored window with the
    focus), focuses the third window by Super+Tab twice and the release,
    cancels by Escape and by Hidden, steps back with Shift and by the arrows,
    chooses by Enter and by a click, watches a window that ends itself leave
    the open list, finds nothing to switch to on an empty workspace, and in a
    second run shows the thumbnail of one window that draws all the time and
    ends its shadow with the switcher; no client hears any of its keys.
    WM_PART=overview (design 1.8, I14, T21, T22) opens the overview over three
    windows with Super+O (guirender's picture), moves over it without a
    window hearing or ending, hovers an item, its x, a mini and Add, walks
    with Tab and Shift+Tab, drags an item to workspace 2 and back, adds a
    workspace, closes a window by its x, goes to a window by a click on its
    item, closes the overview by a click on its background, by Escape,
    Super+O and Hidden, lets Super+Tab replace it and a digit change its
    grid, and in a second run of four windows holds its fade halfway and ends
    it. WM_PART=robust (design 7, T23; not in the default run) kills 50
    clients at a size request and runs the hostile modes under a drag, the
    switcher, the overview and held transitions, with Alt+F2 in each (see
    RunRobust).
    The high-contrast run
    starts with --reduce-motion and starts no transition; the
    others run with every transition, which the compositor's idle line waits
    for."""

    timeout = WM_TIMEOUT_SECONDS

    def __init__(self, args):
        super().__init__(args)
        self.part = os.environ.get("WM_PART", "") or "all"
        if self.part != "all" and self.part not in PARTS:
            raise RuntimeError(
                f"WM_PART={self.part} is not frames, forcequit, resize, "
                "zones, motion, spaces, switcher, overview, layers, "
                "shell, robust or mode"
            )
        self.runs = tuple(
            run
            for run in ALL_RUNS
            if run[3] == self.part
            or (self.part == "all" and run[3] in DEFAULT_PARTS)
        )
        self.script = None
        self.out = b""
        self.ready = None
        self.last_pointer = None
        self.stage_name = "starting"
        self.stage_since = time.monotonic()
        self.stage_limit = STAGE_SECONDS
        self.stage_log = []
        self.base = None
        self.base_clients = 0
        self.prompt_from = 0
        self.typed = 0
        self.gone = 0
        self.kills = 0
        self.timings = []
        self.pump = False
        self.pump_after = None
        self.pumped = 0.0

    @property
    def passed(self):
        if self.part == "mode":
            return (
                "a window snapped to the left half stayed in the left half of "
                "the work area when the display changed to "
                f"{MODE_SIZE[0]}x{MODE_SIZE[1]} and back, and the wallpaper, "
                "the window and the screen were guirender's at each size"
            )
        if self.part == "robust":
            return (
                f"{self.kills} clients killed mid-resize left the mapped "
                "objects, descriptors and Shared as they were; crashes by a "
                "fault and by SIGKILL, lying object sizes and opacity, 8 "
                "windows at once, a window that never answers Ping and every "
                "kind of bad message each ran "
                "under a title drag, the switcher, the overview and held "
                "transitions, left the activity as it was and returned what "
                "they held, and the compositor served a new window after "
                "each; Alt+F2 ended a drag, a resize, the switcher and a "
                "held flight, and the pointer with the button down changed "
                "nothing after Alt+F1 (" + ", ".join(self.timings) + ")"
            )
        return (
            "two decorated windows in dusk and in the light high-contrast "
            "theme drew as guirender desktop draws them at the policy's "
            "numbers, a click on the lower one raised and focused it, its "
            "title dragged it by exact steps and ended reachable off the edge "
            "and below the bottom, a double click maximized and restored it, "
            "each button lit under the pointer, the window menu opened by "
            "click and by Super+F5, was walked by pointer and keys, snapped "
            "and closed a window, no client heard any of it, and a hung "
            "client kept its window through Close, showed Force Quit once it "
            "was unresponsive, and was ended with its connection and process "
            "by choosing it; each of the eight handles showed its pointer, a "
            "slow client was never shown padded and ended at the size dragged "
            "to, a west and north drag kept the opposite edges, a client that "
            "keeps its size stayed, one that resizes itself changed its own "
            "window, and a silent one was padded; a title dragged into each "
            "of the seven zones showed its preview and snapped there, "
            "Super+Down gave back the rectangle it had, the Super arrows and "
            "the menu's rows put it in the zones they name, and a window "
            "dragged out of the maximized zone came out under the pointer; "
            "with every transition held at 60 ms (200 ms for one window) the "
            "Working pointer was guirender's drawing 0 (and 2), the held "
            "preview, minimize flight and fade of a client that died stood "
            "where the curves put them, and ending what was held gave the "
            "scene file's pictures and returned the dead client's resources; "
            "Control+2 in a title drag took the window to workspace 2, a "
            "digit beyond the count changed nothing, Control+1 and 2 showed "
            "the "
            "windows of each workspace with the switch held halfway and ended "
            "on the scene file's picture, the window menu's Move to row sent "
            "a window to workspace 3, and no client heard a digit; the "
            "switcher listed the windows of the workspace, minimized ones "
            "too, and brought each of two minimized windows back with its "
            "picture and the focus, Super+Tab twice and the release focused "
            "the third window, Escape and Hidden cancelled it, Shift, the "
            "arrows, Enter and a click chose as the design says, a window "
            "that ended left the open list, an empty workspace had nothing "
            "to switch to, a window that draws all the time had its "
            "thumbnail, its shadow ended with it, and no client heard a key "
            "of it; the overview listed the windows of the workspace in the "
            "order they were mapped and drew as guirender draws it, a pointer "
            "over it entered no window, hover marked an item, its x, a mini "
            "and Add, Tab and Shift+Tab moved the keyboard's mark, a drag of "
            "an item showed its thumbnail under the pointer and a release "
            "over workspace 2's mini sent the window there (and back), Add "
            "made a fifth workspace, the x asked a client to close and the "
            "window went with it, a click on an item went to its window and "
            "a click on the background closed the overview, Escape, Super+O "
            "and Hidden closed it, Super+Tab replaced it with the switcher, a "
            "digit showed another workspace's grid, its fade held halfway "
            "differed from both ends, and no client heard a key or a press "
            "of it; "
            "a stand-in for the shell was ended with NotPermitted when it "
            "held no role and with BadMessage for each action it must not "
            "send, an action on a number that is no window or app changed "
            "nothing, Force Quit left the app that answers and ended the one "
            "that hung, by signal 9, and no other process; an app's twelve "
            "notifications at once reached the shell as its burst of eight, a "
            "click on one reached the app, the shell's keys reached it once "
            "each and the two of the window table were ignored, and its look "
            "reached the scene; "
            "layers of a shell's stand-in reserved the zones the window "
            "maximized into, took the pointer in their boxes and not in their "
            "shadows, left the focus where it was, one was given the keyboard "
            "(the window kept its look, Super+W did nothing, a press on the "
            "window gave it back), and their zones stayed "
            "until the grace of the shell's end was over"
        )

    @property
    def stage(self):
        return self.stage_name

    @stage.setter
    def stage(self, name):
        """Names what the case waits for; the time each stage took is printed,
        and one that takes longer than its limit fails the case by name."""
        if name == self.stage_name:
            return
        now = time.monotonic()
        print(
            f"wm: {self.stage_name}: {now - self.stage_since:.1f} s",
            flush=True,
        )
        self.stage_log.append((self.stage_name, now - self.stage_since))
        self.stage_name = name
        self.stage_since = now
        self.stage_limit = next(
            (
                seconds
                for prefix, seconds in SLOW_STAGES
                if name.endswith(prefix) or name.startswith(prefix)
            ),
            STAGE_SECONDS,
        )

    def Start(self):
        self.BuildGuirender()

    def Command(self, run):
        theme, layout, windows, kind = self.runs[run]
        # The high-contrast run has reduce motion: its pictures are the
        # others' once their transitions have ended, and it has no transition
        # to wait for.
        motion = " --reduce-motion" if theme == "hcl" else ""
        if kind == "motion":
            hold = LONE_HOLD_MS if windows == (LONE,) else HOLD_MS
            motion = f" --hold-animations {hold}"
        elif (
            kind == "spaces"
            or (kind == "overview" and windows == MANY_WINDOWS)
            or (kind == "robust" and windows == ROBUST_HELD)
        ):
            motion = f" --hold-animations {HOLD_MS}"
        starts = []
        for title, width, height, argb in windows:
            if title == "wintest":
                starts.append(
                    "wintest"
                    if (width, height) == (MANY[1], MANY[2])
                    else f"wintest --size {width}x{height}"
                    + (" --pointer 3" if (width, height) == TEXT_SIZE else "")
                )
            elif title == "shell":
                starts.append("shell")
            elif title == "hang":
                starts.append("wintest --hang")
            elif title == "elements":
                starts.append(f"elements --size {width}x{height}")
            else:
                starts.append(
                    f"wintest --title {title} --size {width}x{height}"
                    + (" --argb" if argb else "")
                    + OPTIONS.get(title, "")
                )
        if kind == "mode":
            return (
                "compositor --log --dev --set-mode "
                f"{MODE_SIZE[0]}x{MODE_SIZE[1]} --reserve {RESERVE_OPTION}"
                f' --start "wintest --title {windows[0][0]}'
                f' --size {windows[0][1]}x{windows[0][2]}"\n'
            )
        if kind == "shell":
            return SHELL_COMMAND if windows == (LONE,) else NOTICE_COMMAND
        if kind == "layers":
            # The zones come from the layers, not from --reserve, and the line
            # is short: the guest's console takes 255 characters of one.
            return (
                "compositor --log --dev "
                f'--start "wintest --title {windows[0][0]}" '
                f'--start-role shell "wintest --layer {LAYER_BAR} '
                f'--layer {LAYER_DOCK} --stop-on-press bar"\n'
            )
        # The console's line is 256 bytes: the switcher run's four programs
        # fit only without the options that are the defaults.
        defaults = (
            ""
            if kind in ("switcher", "overview", "robust")
            else f"--theme {theme} --buttons {layout} "
        )
        return (
            f"compositor --log --dev {defaults}"
            f"--reserve {RESERVE_OPTION}{motion}"
            + "".join(
                f' --start "{start}"' if " " in start else f" --start {start}"
                for start in starts
            )
            + "\n"
        )

    def Script(self, session):
        # The case types its own command lines (Main), so that a line the
        # guest lost can be typed again, and has the session call OnOutput
        # every tenth of a second so that a stage that never ends is noticed
        # (8000 beats: more than WM_TIMEOUT_SECONDS).
        beat = WaitUntil(lambda: True)
        return [
            WaitFor("hid-keyboard"),
            WaitFor('"QEMU USB Tablet" hid'),
            *[beat] * 8000,
        ]

    def Type(self, text):
        self.session.process.stdin.write(text)
        self.session.process.stdin.flush()

    def StartCompositor(self, run):
        """Waits for the shell's prompt, types the run's command and waits
        for its echo, typing it again after Ctrl+C when the guest lost it."""
        command = self.Command(run).encode()
        echo = command.split(b" --start")[0]
        self.stage = "waiting for the shell"
        while SHELL_PROMPT.search(self.out, self.shell_from) is None:
            yield
        for attempt in range(RETYPES + 1):
            settle = time.monotonic() + PROMPT_SETTLE_SECONDS
            while time.monotonic() < settle:
                yield
            before = self.out.count(echo)
            if attempt:
                self.Type(b"\x03")
            self.Type(command)
            self.stage = (
                "waiting for the compositor"
                if attempt == 0
                else f"waiting for the compositor (typed again, {attempt})"
            )
            sent = time.monotonic()
            while self.out.count(echo) <= before:
                if time.monotonic() - sent > RETYPE_SECONDS:
                    break
                yield
            else:
                return
            print(
                f"wm: the command of run {run} was not echoed in "
                f"{RETYPE_SECONDS} s",
                flush=True,
            )
        self.failure = f"the shell never echoed the command of run {run}"

    # The scene the compositor printed last since `mark`, as numbers.

    def SceneOf(self, mark):
        scene = LastScene(self.out, mark)
        if scene is None:
            return None
        text = scene.decode(errors="replace")
        menu = None
        found = MENU_LINE.search(text)
        if found is not None:
            number, x, y, selected, scroll, workspaces, flags = found.groups()
            menu = {
                "window": int(number),
                "x": int(x),
                "y": int(y),
                "selected": int(selected),
                "scroll": int(scroll),
                "workspaces": int(workspaces),
                "force_quit": flags == "forcequit",
            }
        preview = None
        found = PREVIEW_LINE.search(text)
        if found is not None:
            preview = tuple(int(group) for group in found.groups())
        switcher = None
        found = SWITCHER_LINE.search(text)
        if found is not None:
            switcher = {
                "selected": int(found.group(1)),
                "scroll": int(found.group(2)),
                "windows": [int(n) for n in found.group(3).split(",")],
            }
        overview = None
        found = OVERVIEW_LINE.search(text)
        if found is not None:
            overview = {
                "scroll": int(found.group(1)),
                "strip": int(found.group(2)),
                "workspaces": int(found.group(3)),
                "windows": (
                    []
                    if found.group(4) == "-"
                    else [int(n) for n in found.group(4).split(",")]
                ),
                "hover": None,
                "focus": None,
                "drag": None,
            }
            for mark in found.group(5).split():
                name, _, value = mark.partition("=")
                overview[name] = value
        return Scene(
            SceneFrames(scene), menu, preview, scene, switcher, overview
        )

    def Until(self, mark, what, predicate):
        """Waits (a generator) for the scene printed after `mark` to satisfy
        `predicate`, and returns it."""
        self.stage = what
        while True:
            scene = self.SceneOf(mark)
            if scene is not None and predicate(scene):
                return scene
            yield

    def Look(self, name, pointer):
        """The picture must be guirender's of the scene the compositor
        printed, with the pointer where the harness put it."""
        self.stage = f"the picture {name}"
        self.Picture(name, self.out, pointer)

    # Input

    def Move(self, pixel):
        self.Absolute(
            TabletFor(pixel[0], self.width), TabletFor(pixel[1], self.height)
        )
        time.sleep(SETTLE_SECONDS)
        self.last_pointer = pixel

    def Click(self, pixel):
        self.Press(pixel, "left")
        self.last_pointer = pixel

    def Hold(self, pixel):
        """Moves the tablet to the pixel and presses the left button there,
        leaving it down."""
        self.Move(pixel)
        self.ButtonEvents((True,))

    def Drop(self):
        self.ButtonEvents((False,))

    def DoubleClick(self, pixel):
        """Two clicks as fast as QMP sends them: the compositor's limit is
        400 ms between the presses."""
        self.Move(pixel)
        self.ButtonEvents((True, False, True, False))

    def ButtonEvents(self, downs):
        # One command each: a tablet report holds one state of the buttons.
        for down in downs:
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button("left", down)]},
            )
            self.command_id += 1

    def SuperKey(self, key):
        # The keyboard and the tablet are polled apart: the Super key must be
        # seen before the key that uses it.
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        self.Tap(key)
        self.Chord((SUPER_KEY, False))

    def ControlKey(self, key):
        self.Chord(("ctrl", True))
        time.sleep(SETTLE_SECONDS)
        self.Tap(key)
        self.Chord(("ctrl", False))

    def SuperShiftKey(self, key):
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        self.Chord(("shift", True))
        self.Tap(key)
        self.Chord(("shift", False), (SUPER_KEY, False))

    def Silent(self, titles, kinds, start, what):
        """No client of these titles may have been sent anything that starts
        with one of `kinds` since `start`."""
        for title in titles:
            for report in self.Reports(self.out, title, start):
                if report.startswith(tuple(kinds)):
                    self.failure = (
                        f"{what}: client {title} was sent '{report}'"
                    )
                    return False
        return True

    # The runs

    def Main(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for run, (theme, layout, windows, kind) in enumerate(self.runs):
            self.run = run
            self.theme = theme
            self.layout = layout
            self.border = Border(theme)
            yield from self.StartCompositor(run)
            if self.failure is not None:
                return
            self.stage = "waiting for the compositor"
            while len(list(READY.finditer(self.out))) <= run:
                yield
            ready = list(READY.finditer(self.out))[run]
            if (int(ready.group(1)), int(ready.group(2))) != (
                self.width,
                self.height,
            ):
                self.failure = (
                    f"the compositor's screen is {ready.group(1).decode()}x"
                    f"{ready.group(2).decode()}, expected "
                    f"{self.width}x{self.height}"
                )
                return
            self.ready = ready
            if kind == "frames":
                yield from self.RunFrames(ready, windows)
            elif kind == "resize":
                yield from self.RunResize(ready, windows)
            elif kind == "zones":
                yield from self.RunZones(ready, windows)
            elif kind == "mode":
                yield from self.RunMode(ready, windows)
            elif kind == "motion":
                yield from self.RunMotion(ready, windows)
            elif kind == "layers":
                yield from self.RunLayers(ready, windows)
            elif kind == "shell" and windows == (NOTICER,):
                yield from self.RunNotices(ready)
            elif kind == "shell":
                yield from self.RunShell(ready)
            elif kind == "spaces":
                yield from self.RunSpaces(ready, windows)
            elif kind == "switcher":
                yield from self.RunSwitcher(ready, windows)
            elif kind == "overview":
                yield from self.RunOverview(ready, windows)
            elif kind == "robust":
                yield from self.RunRobust(ready, windows)
            else:
                yield from self.RunForceQuit(ready, windows)
            if self.failure is not None:
                return
            self.stage = "ending the compositor"
            self.shell_from = len(self.out)
            self.Tap("ctrl", "alt", "backspace")
            while SHELL_PROMPT.search(self.out, self.shell_from) is None:
                yield
            if theme == "hcl" and (
                b"compositor: transitions started 0 ended by the budget 0"
                not in self.out[self.shell_from :]
            ):
                self.failure = "reduce motion started a transition"
                return
            self.phase = run + 1

    def Windows(self, ready, windows, pinned=True):
        """Waits for the windows to be mapped and the compositor idle, checks
        the policy's pinned frames and the picture, and returns the windows
        in mapping order with their frames."""
        self.stage = "waiting for the windows to map"
        while True:
            mapped, mark = self.Mapped(self.out, ready, windows)
            if self.failure is not None:
                return None
            if mapped is not None and IDLE.search(self.out, mark):
                titles = [window["title"] for window in mapped]
                frames = self.Frames(self.out, titles, ready.end())
                if frames is not None:
                    break
            yield
        if not pinned:
            return mapped, None
        clients = {client[0]: client for client in windows}
        by_title = {
            window["title"]: FrameOf(
                clients[window["title"]], index, self.border
            )
            for index, window in enumerate(mapped)
        }
        if not self.Pinned(
            "the windows",
            frames,
            [by_title[window["title"]] for window in mapped],
        ):
            return None
        self.Look("with the windows", None)
        return mapped, by_title

    def Frame(self, scene, title):
        for frame in scene.frames:
            if frame["title"] == title:
                return frame
        return None

    def TopTitle(self, scene):
        return scene.frames[-1]["title"] if scene.frames else None

    def Focused(self, scene, title):
        """The topmost frame is `title`'s and has the focus."""
        return (
            bool(scene.frames)
            and scene.frames[-1]["title"] == title
            and "focused" in scene.frames[-1]["flags"]
        )

    def TitlePoint(self, frame):
        """A point of the title bar clear of the four buttons and the
        handles, for the narrowest frame (244 px) in either layout: the left
        layout's buttons end at 97 and the menu button starts at W - 32, the
        right layout's start at W - 96 (Minimize) after the menu button's
        end at 32."""
        offset = 120 if self.layout == "left" else 70
        return (frame["x"] + offset, frame["y"] + 10)

    def EdgePoint(self, frame):
        """A point of the title bar that stays on the screen when the window
        is at the edge it is dragged off (reachable: 90 px of it inside): the
        right end with the buttons on the left, the left end otherwise."""
        if self.layout == "left":
            return (frame["x"] + frame["w"] - 40, frame["y"] + 10)
        return (frame["x"] + 40, frame["y"] + 10)

    def RunDrag(self, title, scene):
        """The title drag by exact steps, off the edges and below the bottom,
        and the double click (design 1.3, tests T8 and T10): the window
        follows the pointer to the pixel, ends reachable, and goes back to
        where it was; a double click maximizes it and a second restores it."""
        area = Area(self.width, self.height)
        original = Geometry(self.Frame(scene, title))
        frame = self.Frame(scene, title)

        def Where(want):
            return lambda s: (
                self.Frame(s, title) is not None
                and Geometry(self.Frame(s, title)) == want
            )

        def Expect(frame, what):
            if Geometry(self.Frame(scene, title)) != frame:
                shown = Geometry(self.Frame(scene, title))
                self.failure = f"{what}: the frame is {shown}, not {frame}"
                return False
            return True

        # Exact steps: after the first 4 px the frame is where the pointer
        # less the press's place in it puts it, to the pixel.
        press = self.TitlePoint(frame)
        offset = (press[0] - frame["x"], press[1] - frame["y"])
        self.Hold(press)
        steps = ((30, 17), (-10, 60), (100, -5))
        for index, (dx, dy) in enumerate(steps):
            pointer = (press[0] + dx, press[1] + dy)
            want = (
                pointer[0] - offset[0],
                max(area[1], pointer[1] - offset[1]),
                original[2],
                original[3],
            )
            mark = len(self.out)
            self.Move(pointer)
            scene = yield from self.Until(
                mark, f"{title} dragged to step {index}", Where(want)
            )
            if index == 0:
                self.Look("while the title is dragged", self.last_pointer)
        # Nothing changes at the drop, so no scene follows it: the scene of
        # the last step stands.
        self.Drop()
        scene = yield from self.Until(mark, f"{title} dropped", Where(want))
        self.Look("after the title drag", self.last_pointer)

        # Off the left edge (right edge with the buttons on the right, which
        # leave no title pixel far enough from the window's left side), and
        # below the bottom: the window ends reachable. The pointer stops 12
        # px from the edge, outside the 10 px band of the zones.
        frame = self.Frame(scene, title)
        press = self.EdgePoint(frame)
        pointer = (12 if self.layout == "left" else self.width - 13, press[1])
        offset = (press[0] - frame["x"], press[1] - frame["y"])
        self.Hold(press)
        mark = len(self.out)
        self.Move(pointer)
        during = (pointer[0] - offset[0], frame["y"], frame["w"], frame["h"])
        scene = yield from self.Until(
            mark, f"{title} dragged off the edge", Where(during)
        )
        self.Look("while dragged off the edge", self.last_pointer)
        if self.layout == "left":
            reachable = area[0] - frame["w"] + 90
        else:
            reachable = area[0] + area[2] - 90
        want = (reachable, frame["y"], frame["w"], frame["h"])
        mark = len(self.out)
        self.Drop()
        scene = yield from self.Until(
            mark, f"{title} reachable at the edge", Where(want)
        )
        self.Look("reachable after the edge", self.last_pointer)

        frame = self.Frame(scene, title)
        press = self.EdgePoint(frame)
        offset = (press[0] - frame["x"], press[1] - frame["y"])
        self.Hold(press)
        pointer = (press[0], self.height - 1)
        during = (frame["x"], pointer[1] - offset[1], frame["w"], frame["h"])
        mark = len(self.out)
        self.Move(pointer)
        scene = yield from self.Until(
            mark, f"{title} dragged below the bottom", Where(during)
        )
        want = (frame["x"], area[1] + area[3] - 40, frame["w"], frame["h"])
        mark = len(self.out)
        self.Drop()
        scene = yield from self.Until(
            mark, f"{title} reachable at the bottom", Where(want)
        )
        self.Look("reachable after the bottom", self.last_pointer)

        # Back to where it was, by the same drag.
        frame = self.Frame(scene, title)
        press = self.EdgePoint(frame)
        pointer = (
            press[0] + original[0] - frame["x"],
            press[1] + original[1] - frame["y"],
        )
        self.Hold(press)
        mark = len(self.out)
        self.Move(pointer)
        yield from self.Until(mark, f"{title} dragged back", Where(original))
        self.Drop()
        scene = yield from self.Until(
            mark, f"{title} dropped back", Where(original)
        )

        # A double click on the title maximizes, a second restores.
        frame = self.Frame(scene, title)
        mark = len(self.out)
        self.DoubleClick(self.TitlePoint(frame))
        scene = yield from self.Until(
            mark,
            f"{title} maximized by a double click",
            lambda s: (
                self.Frame(s, title) is not None
                and self.Frame(s, title)["zone"] == "max"
                and self.Drawn(self.Frame(s, title))
            ),
        )
        if not Expect(area, "the maximized window"):
            return None
        self.Look("maximized by a double click", self.last_pointer)
        frame = self.Frame(scene, title)
        mark = len(self.out)
        point = self.TitlePoint(frame)
        self.DoubleClick(point)
        # The pointer rests where the maximized window's title was; the
        # restored window's top handle may be under it (design 1.3: 3 px
        # either side of the padding edge, between 6 px from its ends).
        left, top, width, _ = original
        border = self.border
        if (
            top + border - 3 <= point[1] < top + border + 3
            and left + border + 6 <= point[0] < left + width - border - 6
        ):
            self.last_pointer = point + (SHAPES["n"],)
        scene = yield from self.Until(
            mark,
            f"{title} restored by a double click",
            lambda s: (
                self.Frame(s, title) is not None
                and self.Frame(s, title)["zone"] == "none"
                and self.Drawn(self.Frame(s, title))
            ),
        )
        if not Expect(original, "the restored window"):
            return None
        self.Look("restored by a double click", self.last_pointer)
        return scene

    def RunFrames(self, ready, windows):
        border = self.border
        layout = self.layout
        found = yield from self.Windows(ready, windows)
        if self.failure is not None or found is None:
            return
        mapped, _ = found
        # The window mapped first is the lower one.
        first, second = mapped[0]["title"], mapped[1]["title"]
        mark0 = ready.end()
        # A click on the lower window's title raises it and gives it the focus
        # (T7). The tablet starts at the middle of the screen, so go elsewhere
        # first: a move to where it is reports nothing.
        self.Move(NEUTRAL)
        scene = self.SceneOf(mark0)
        mark = len(self.out)
        self.Click(self.TitlePoint(self.Frame(scene, first)))
        scene = yield from self.Until(
            mark,
            f"{first} raised and focused",
            lambda s: self.Focused(s, first),
        )
        self.Look(f"after a click on {first}", self.last_pointer)
        scene = yield from self.RunDrag(first, scene)
        if self.failure is not None or scene is None:
            return

        # Each button lights under the pointer.
        top = self.Frame(scene, first)
        for part in ("close", "min", "max", "menu"):
            mark = len(self.out)
            self.Move(Centre(ButtonBox(top, part, layout, border)))
            scene = yield from self.Until(
                mark,
                f"{part} hovered",
                lambda s, part=part: (
                    bool(s.frames) and f"hover={part}" in s.frames[-1]["flags"]
                ),
            )
            self.Look(f"with {part} hovered", self.last_pointer)

        # The menu opens by a click on its button, 3 px under it, with
        # nothing selected.
        button = ButtonBox(top, "menu", layout, border)
        mark = len(self.out)
        self.Click(Centre(button))
        scene = yield from self.Until(
            mark, "the menu open", lambda s: s.menu is not None
        )
        menu = scene.menu
        if menu["selected"] != -1 or menu["window"] != top["number"]:
            self.failure = (
                f"the menu opened as {menu}, not unselected on {top}"
            )
            return
        if menu["y"] != button[1] + button[3] + 3:
            self.failure = (
                f"the menu is at y {menu['y']}, 3 px under the button is "
                f"{button[1] + button[3] + 3}"
            )
            return
        self.Look("with the menu open", self.last_pointer)

        # The pointer selects the row under it.
        mark = len(self.out)
        self.Move(RowCentre(menu, 5))
        scene = yield from self.Until(
            mark,
            "Right half selected",
            lambda s: s.menu is not None and s.menu["selected"] == 5,
        )
        self.Look("with Right half under the pointer", self.last_pointer)

        # Escape closes it.
        mark = len(self.out)
        self.Tap("esc")
        scene = yield from self.Until(
            mark, "the menu closed", lambda s: s.menu is None
        )
        self.Look("with the menu closed", self.last_pointer)

        # Super+F5 opens it with the first row selected; Down, Down and Enter
        # choose Left half, which snaps the window.
        mark = len(self.out)
        self.SuperKey("f5")
        scene = yield from self.Until(
            mark,
            "the menu open by key",
            lambda s: s.menu is not None and s.menu["selected"] == 0,
        )
        self.Look("with the menu opened by Super+F5", self.last_pointer)
        mark = len(self.out)
        self.Tap("down")
        self.Tap("down")
        scene = yield from self.Until(
            mark,
            "Left half selected",
            lambda s: s.menu is not None and s.menu["selected"] == 4,
        )
        self.Look("with Left half selected by the keys", self.last_pointer)
        mark = len(self.out)
        self.Tap("ret")
        scene = yield from self.Until(
            mark,
            "the window snapped to the left half",
            lambda s: (
                s.menu is None
                and bool(s.frames)
                and s.frames[-1]["zone"] == "left"
            ),
        )
        height = self.height - RESERVE[0] - RESERVE[2]
        wanted = (0, RESERVE[0], (self.width + 1) // 2, height)
        shown = scene.frames[-1]
        if (shown["x"], shown["y"], shown["w"], shown["h"]) != wanted:
            self.failure = (
                f"the left half is "
                f"{(shown['x'], shown['y'], shown['w'], shown['h'])}, the "
                f"work area's is {wanted}"
            )
            return
        self.Look("with the window in the left half", self.last_pointer)

        # Nothing of the presses on decorations, the menu or the keys it took
        # reached a client.
        if not self.Silent(
            (first, second),
            ("pointer button",) + MENU_KEYS,
            ready.end(),
            "the decorations and the menu",
        ):
            return

        # Close: by the button in the first run, by the menu in the second.
        top = self.Frame(scene, first)
        mark = len(self.out)
        if self.run == 0:
            self.Click(Centre(ButtonBox(top, "close", layout, border)))
        else:
            self.Click(Centre(ButtonBox(top, "menu", layout, border)))
            scene = yield from self.Until(
                mark, "the menu open again", lambda s: s.menu is not None
            )
            menu = scene.menu
            # The row after the separator that follows the last workspace.
            self.Click(RowCentre(menu, 12 + menu["workspaces"] + 1))
        self.stage = f"{first} asked to close"
        while "close" not in self.Reports(self.out, first, mark):
            yield
        # The client unmaps, and the other window has the focus.
        gone = None
        self.stage = f"{first} unmapped"
        while gone is None:
            for unmapped in UNMAPPED_ANY.finditer(self.out, mark):
                gone = unmapped
            if gone is None:
                yield
        scene = yield from self.Until(
            gone.end(),
            f"{second} alone and focused",
            lambda s: (
                [f["title"] for f in s.frames] == [second]
                and "focused" in s.frames[0]["flags"]
                and s.menu is None
            ),
        )
        self.Look(f"after {first} closed", self.last_pointer)
        self.Silent(
            (first, second),
            ("pointer button",) + MENU_KEYS,
            ready.end(),
            "closing a window",
        )

    def Mismatch(self, title, start):
        """No scene the compositor printed since `start` shows this window
        with a buffer that is not its content rectangle's: a size is drawn
        when the client has drawn it (design D6), or after the patience, never
        mixed."""
        pattern = re.compile(
            rb"^frame \d+ -?\d+,-?\d+,(\d+),(\d+) \S+ \d+ (\S+) \S+ "
            + re.escape(title.encode())
            + rb"\r?$",
            re.MULTILINE,
        )
        for found in pattern.finditer(self.out, start):
            width = int(found.group(1)) - 2 * self.border
            height = int(found.group(2)) - 32 - 2 * self.border
            if f"buffer={width}x{height}".encode() not in found.group(3):
                self.failure = (
                    f"{title} was shown with a mismatched buffer: "
                    f"{found.group(0).decode(errors='replace')}"
                )
                return False
        return True

    def Geometry(self, scene, title):
        frame = self.Frame(scene, title)
        return None if frame is None else Geometry(frame)

    def Raise(self, title, ready):
        """A click on the window's title bar raises it and gives it the
        focus; the frame comes back."""
        scene = self.SceneOf(ready.end())
        if self.Focused(scene, title):
            return scene
        frame = self.Frame(scene, title)
        mark = len(self.out)
        self.Click(self.TitlePoint(frame))
        scene = yield from self.Until(
            mark,
            f"{title} raised and focused",
            lambda s: self.Focused(s, title),
        )
        return scene

    def Drag(self, title, part, delta, ready, what):
        """Presses the handle of the window's frame, moves by delta and waits
        for a scene where the window has the frame that came of it, drawn with
        no mismatching buffer; the button stays down."""
        scene = self.SceneOf(ready.end())
        start = Geometry(self.Frame(scene, title))
        point = HandlePoint(self.Frame(scene, title), part)
        self.Move(point)
        self.Look(
            f"over the {part} handle of {title}", point + (SHAPES[part],)
        )
        self.ButtonEvents((True,))
        pointer = (point[0] + delta[0], point[1] + delta[1])
        mark = len(self.out)
        self.Move(pointer)
        self.last_pointer = pointer + (SHAPES[part],)
        return start, pointer, mark

    def Told(self, mark, text, what):
        """Waits (a generator) for a line another program printed after
        `mark`."""
        self.stage = what
        while text.encode() not in self.out[mark:]:
            yield

    def RunLayers(self, ready, windows):
        """Design M42 1.3, tests T6 and T7: a stand-in for the shell, started
        with the Shell role, opens a bar and a dock. The scene file lists them
        with the places their edges and margins give, and reserves their
        zones, so Super+Up maximizes the window into the work area between
        them and the picture is the windows' alone; the pointer is told in a
        layer's box and not over its shadow, where the window below has it; a
        press on the dock leaves the window focused; and when the bar's press
        ends the shell its zones stay for the grace of 5 s and then go, the
        window following the area."""
        title = windows[0][0]
        width, height = self.width, self.height
        bar = (0, 0, width, 28)
        box = ((width - LAYER_DOCK_SIZE[0]) // 2, height - LAYER_DOCK_SIZE[1])
        dock_box = (box[0], box[1], *LAYER_DOCK_SIZE)
        dock_buffer = (
            box[0] - LAYER_SHADOW,
            box[1] - LAYER_SHADOW,
            LAYER_DOCK_SIZE[0] + 2 * LAYER_SHADOW,
            LAYER_DOCK_SIZE[1] + LAYER_SHADOW,
        )
        reserve = f"reserve {RESERVE_OPTION}"

        def Layers(scene):
            return [
                found.groups()
                for found in LAYER_LINE.finditer(scene.text.decode())
            ]

        def Mapped(scene):
            return (
                len(Layers(scene)) == 2
                and reserve in scene.text.decode()
                and self.Frame(scene, title) is not None
            )

        scene = yield from self.Until(
            ready.end(), "the layers and the window mapped", Mapped
        )
        by_kind = {layer[1]: layer for layer in Layers(scene)}
        for kind, buffer, inside, flags in (
            ("bar", bar, bar, "exclusive=28"),
            ("dock", dock_buffer, dock_box, "keyboard=1,exclusive=62"),
        ):
            layer = by_kind.get(kind)
            wanted = (*buffer, *inside)
            if layer is None or tuple(int(n) for n in layer[2:10]) != wanted:
                self.failure = (
                    f"the {kind} is {layer}, expected the buffer {buffer} "
                    f"and the box {inside}"
                )
                return
            if layer[10] != flags:
                self.failure = f"the {kind} has the flags {layer[10]}"
                return

        # The window maximizes into the area the layers leave.
        area = Area(width, height)
        mark = len(self.out)
        self.SuperKey("up")
        scene = yield from self.Until(
            mark,
            f"{title} maximized between the layers",
            self.Where(title, "max", ZoneRect("max", area)),
        )
        self.Look("maximized between the layers", None)
        if self.failure is not None:
            return

        # The box takes the pointer and the shadow does not: over the shadow
        # that the window is under, the window has it and the dock is told
        # nothing.
        mark = len(self.out)
        self.Move((dock_box[0] + 20, dock_box[1] + 20))
        yield from self.Told(
            mark,
            "wintest layer dock: pointer enter",
            "the pointer in the dock",
        )
        mark = len(self.out)
        self.Move((width // 2, height // 2))
        yield from self.Told(
            mark,
            f"wintest {title}: pointer enter",
            "the pointer in the window",
        )
        mark = len(self.out)
        self.Move((dock_box[0] + 20, dock_box[1] - 4))
        self.stage = "the pointer over the dock's shadow"
        until = time.monotonic() + 1.5
        while time.monotonic() < until:
            yield
        if b"wintest layer dock: pointer enter" in self.out[mark:]:
            self.failure = "the dock's shadow took the pointer"
            return
        # A press on the dock is its own, and the window keeps the focus.
        mark = len(self.out)
        self.Click((dock_box[0] + 20, dock_box[1] + 20))
        yield from self.Told(
            mark,
            "wintest layer dock: pointer button 272 release",
            "a click on the dock",
        )
        if not self.Silent(
            [title],
            ("key leave", "pointer button"),
            mark,
            "a click on the dock",
        ):
            return
        if not self.Focused(self.SceneOf(ready.end()), title):
            self.failure = f"{title} lost the focus to a click on the dock"
            return

        # The dock asks for the keyboard at its second press (ShellFocus, 1.4):
        # it has it, the window keeps its look and place, and the keys that act
        # on a window do nothing; a press on the window gives it back.
        mark = len(self.out)
        self.Click((dock_box[0] + 20, dock_box[1] + 20))
        yield from self.Told(
            mark,
            "wintest layer dock: key enter",
            "the dock given the keyboard",
        )
        yield from self.Told(
            mark, f"wintest {title}: key leave", "the window's key leave"
        )
        if not self.Focused(self.SceneOf(ready.end()), title):
            self.failure = (
                f"{title} lost its focused look to the dock's keyboard"
            )
            return
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Told(
            mark, "wintest layer dock: key 125", "the Super key at the dock"
        )
        self.stage = "Super+W under the dock's keyboard"
        until = time.monotonic() + 1.5
        while time.monotonic() < until:
            yield
        if not self.Silent([title], ("close", "key"), mark, "Super+W"):
            return
        mark = len(self.out)
        self.Click((width // 2, height // 2))
        yield from self.Told(
            mark,
            f"wintest {title}: key enter",
            "the keyboard back at the window",
        )

        # The bar's press ends the shell. Its zones stay for the grace, and
        # then the window has the whole screen.
        mark = len(self.out)
        self.Click((width // 2, 10))
        yield from self.Told(
            mark, "wintest layer bar: stopping", "the shell's end"
        )
        ended = time.monotonic()
        self.stage = "the zones kept for the grace"
        while time.monotonic() - ended < 2.0:
            yield
        scene = self.SceneOf(mark)
        if (
            scene is None
            or Layers(scene)
            or reserve not in scene.text.decode()
            or not self.Where(title, "max", ZoneRect("max", area))(scene)
        ):
            self.failure = (
                "the zones of the shell that ended were not kept, or its "
                "layers are still listed"
            )
            return
        full = (0, 0, width, height)
        scene = yield from self.Until(
            mark,
            "the zones given back after the grace",
            lambda s: (
                "reserve 0,0,0,0" in s.text.decode()
                and self.Where(title, "max", full)(s)
            ),
        )
        kept = time.monotonic() - ended
        if kept < LAYER_GRACE_MINIMUM:
            self.failure = (
                f"the zones of the shell that ended stayed {kept:.1f} s, "
                f"not the {LAYER_GRACE_SECONDS} s of the grace"
            )
            return
        self.Look("with the zones given back", self.last_pointer)

    def RunShell(self, ready):
        """Design M42 1.5, tests T8 and T9: see SHELL_COMMAND."""
        mark = ready.end()
        yield from self.Told(
            mark,
            "wintest shell-hostile: done without a role",
            "the process with no role asked",
        )
        yield from self.Told(
            mark,
            "wintest shell-hostile: done with the role",
            "the shell stand-in finished",
        )
        verdicts = {
            found.group(1).decode(): found.group(2).decode()
            for found in SHELL_VERDICT.finditer(self.out, mark)
        }
        for name, code in SHELL_ENDED.items():
            if verdicts.get(name) != f"ended {code}":
                self.failure = (
                    f"{name}: {verdicts.get(name)!r}, expected ended {code}"
                )
                return
        for name in SHELL_SURVIVED:
            if verdicts.get(name) != "survived":
                self.failure = (
                    f"{name}: {verdicts.get(name)!r}, expected survived"
                )
                return
        if "flood" not in verdicts:
            self.failure = "the flood of actions has no verdict"
            return
        text = self.out[mark:]
        for line in (
            b"wintest shell-hostile: force-quit mn: refused while it answers",
            b"wintest shell-hostile: target calc: unresponsive",
            b"wintest shell-hostile: force-quit calc: ended it",
        ):
            if line not in text:
                self.failure = f"missing {line.decode()!r}"
                return
        forced = list(FORCE_QUIT_LINE.finditer(self.out, mark))
        if len(forced) != 1:
            self.failure = (
                f"Force Quit ended {len(forced)} processes, expected only "
                "the one that hung"
            )
            return
        process = int(forced[0].group(1))
        self.stage = "the process Force Quit ended"
        while not any(
            int(line.group(1)) == process
            for line in PROCESS_ENDED.finditer(self.out, mark)
        ):
            yield
        ended = next(
            line
            for line in PROCESS_ENDED.finditer(self.out, mark)
            if int(line.group(1)) == process
        )
        if ended.group(2) != b"9":
            self.failure = (
                f"process {process} ended as {ended.group(0)!r}, not by "
                "signal 9"
            )
            return
        for line in PROCESS_ENDED.finditer(self.out, mark):
            if (
                int(line.group(1)) != process
                and b"shell-hostile" not in line.group(0)
                and line.group(3) not in (None, b"0")
            ):
                self.failure = f"another process failed: {line.group(0)!r}"
                return
        # The shell was told the app and then that it was gone; a hint 3, if
        # `desktop` reported the end, came first.
        if not self.CheckShellMenus(text):
            return
        listed = re.search(rb"wintest shell: app (\d+) calc flags", text)
        if listed is None:
            self.failure = "the shell was never told of the app calc"
            return
        number = listed.group(1)
        gone = re.search(rb"wintest shell: app " + number + rb" gone", text)
        if gone is None:
            self.failure = "the shell was never told that the app calc is gone"
            return
        hint = re.search(rb"wintest shell: hint 3 " + number, text)
        if hint is not None and hint.start() > gone.start():
            self.failure = "ShellHint 3 came after ShellAppGone"
            return

    def RunNotices(self, ready):
        """Design M42 1.4, 1.9, 1.12, tests T8 and T9: see NOTICE_COMMAND."""
        mark = ready.end()
        yield from self.Told(
            mark,
            "wintest shell-hostile: keys ready",
            "the shell stand-in registered its keys",
        )
        text = self.out[mark:]
        ids = [
            int(found)
            for found in re.findall(
                rb'wintest shell: notice \d+ (\d+) "wintest note', text
            )
        ]
        if len(ids) not in (NOTICE_BURST, NOTICE_BURST + 1) or ids != list(
            range(1, len(ids) + 1)
        ):
            self.failure = (
                f"the shell was sent the notifications {ids}, expected the "
                f"first {NOTICE_BURST} of twelve"
            )
            return
        for line in (
            b"wintest app nt: notified 12",
            b"wintest shell-hostile: notices: clicked 1, survived",
            b"wintest app nt: notify activated 1",
        ):
            if line not in text:
                self.failure = f"missing {line.decode()!r}"
                return
        # The click on a number that is no app's, or 0, reached nobody.
        if len(re.findall(rb"notify activated", text)) != 1:
            self.failure = "a click reached an app it did not name"
            return
        yield from self.Told(
            mark,
            "compositor: shortcut registrations ignored 2",
            "the compositor ignoring the window table's two keys",
        )
        # The look: the scene the compositor describes names the theme and
        # the buttons.
        self.stage = "the shell's look in the scene"
        # Another program's line can come between the two.
        while (
            b"theme ember teal" not in self.out[mark:]
            or b"buttons right" not in self.out[mark:]
        ):
            yield
        # The keys: Super+Q, Super+Shift+H and Super+Space are the shell's,
        # one press each.
        self.SuperKey("q")
        time.sleep(SETTLE_SECONDS)
        self.SuperShiftKey("h")
        time.sleep(SETTLE_SECONDS)
        self.SuperKey("spc")
        yield from self.Told(
            mark,
            "wintest shell-hostile: keys heard 3, survived",
            "the shell stand-in heard its keys",
        )
        pressed = re.findall(
            rb"wintest shell: shortcut (\d+)", self.out[mark:]
        )
        if pressed != [b"1", b"2", b"3"]:
            self.failure = (
                f"the shell was sent the keys {pressed!r}, not 1, 2, 3"
            )
            return
        yield from self.Told(
            mark,
            "wintest shell-hostile: done with the role",
            "the shell stand-in finished",
        )

    def CheckShellMenus(self, text):
        """The menu lines of RunShell; False with the failure set."""
        for line in (
            b"wintest shell-hostile: menu-choose: list 1 has 8 items",
            b"wintest shell-hostile: menu-choose: chose 1 2",
            b"wintest app mn: chosen 1 2",
            b"wintest app mn: exported 2 items 3",
            b"wintest shell-hostile: menu-choose: list 2, item 11 flags 0",
            b"wintest app mn: chosen 2 12",
            b"wintest shell-hostile: menu-choose: done survived",
        ):
            if line not in text:
                self.failure = f"missing {line.decode()!r}"
                return False
        chosen = re.findall(rb"wintest app mn: chosen (\d+) (\d+)", text)
        if chosen != [(b"1", b"2"), (b"2", b"12")]:
            self.failure = (
                f"the app mn was sent {chosen!r}; a choice from the "
                "replaced list, or from another app, must be dropped"
            )
            return False
        flood = SHELL_MENU_FLOOD.search(text)
        done = re.search(
            rb"wintest app fl: flood done lists (\d+) last serial (\d+)", text
        )
        if flood is None or done is None:
            self.failure = "the flood of menu lists has no verdict"
            return False
        begins, elapsed, verdict, errors, final = (
            int(flood.group(1)),
            int(flood.group(2)),
            flood.group(3),
            int(flood.group(4)),
            int(flood.group(5)),
        )
        if verdict != b"survived" or errors != 0:
            self.failure = f"the shell was {verdict.decode()} by the flood"
            return False
        limit = elapsed // SHELL_MENU_INTERVAL_MS + 2
        if not 1 <= begins <= limit:
            self.failure = (
                f"{begins} menu lists begun in {elapsed} ms, expected 1 to "
                f"{limit}"
            )
            return False
        if int(done.group(1)) <= begins:
            self.failure = (
                f"the app sent {done.group(1).decode()} lists and the shell "
                f"was told {begins}: nothing was left out"
            )
            return False
        if final != int(done.group(2)):
            self.failure = (
                f"the shell ended on list {final}, the app's last was "
                f"{done.group(2).decode()}"
            )
            return False
        return True

    def RunResize(self, ready, windows):
        """Design 1.3 and 1.5, tests T8 to T10: each handle gives its pointer;
        a client that takes 100 ms to draw is never shown padded or clipped
        and ends at the size that was dragged to, a west and north drag keeps
        the opposite edges to the pixel, a client that keeps its size stays,
        one that resizes itself changes its own window, and a silent one is
        padded after the patience."""
        pinned = windows[0][0] == "slow"
        found = yield from self.Windows(ready, windows, pinned)
        if self.failure is not None or found is None:
            return
        if pinned:
            yield from self.ResizeSlow(ready)
        else:
            yield from self.ResizeSelf(ready, found[0])

    def ResizeSlow(self, ready):
        title = "slow"
        yield from self.Raise(title, ready)
        self.Move(NEUTRAL)
        scene = self.SceneOf(ready.end())
        frame = self.Frame(scene, title)
        # Each handle's pointer, over it.
        for part, shape in SHAPES.items():
            point = HandlePoint(frame, part)
            self.Move(point)
            self.Look(f"over the {part} handle", point + (shape,))
            if self.failure is not None:
                return

        # The bottom right handle, dragged 80 and 50: the client draws it in
        # 100 ms and until then the window shows what it had.
        mark = len(self.out)
        start, pointer, drag = self.Drag(
            title, "se", (80, 50), ready, "the slow drag"
        )
        want = (start[0], start[1], start[2] + 80, start[3] + 50)
        scene = yield from self.Until(
            drag,
            f"{title} drawn at {want}",
            lambda s: self.Geometry(s, title) == want,
        )
        self.Look("while the slow window is dragged", self.last_pointer)
        self.Drop()
        if not self.Mismatch(title, mark):
            return
        if f"resize {want[2] - 2}x{want[3] - 34}" not in self.Reports(
            self.out, title, mark
        ):
            self.failure = (
                f"{title} was not asked for {want[2] - 2}x{want[3] - 34}: "
                f"{self.Reports(self.out, title, mark)}"
            )
            return
        self.Look("after the slow drag", self.last_pointer)

        # The top left handle keeps the right and bottom edges.
        mark = len(self.out)
        start, pointer, drag = self.Drag(
            title, "nw", (60, 40), ready, "the north west drag"
        )
        want = (start[0] + 60, start[1] + 40, start[2] - 60, start[3] - 40)
        scene = yield from self.Until(
            drag,
            f"{title} drawn at {want}",
            lambda s: self.Geometry(s, title) == want,
        )
        edges = (want[0] + want[2], want[1] + want[3])
        if edges != (start[0] + start[2], start[1] + start[3]):
            self.failure = f"the right and bottom edges moved to {edges}"
            return
        self.Drop()
        if not self.Mismatch(title, mark):
            return
        self.Look("after the north west drag", self.last_pointer)

        # A client that keeps its own size stays, and says so.
        other = "stubborn"
        yield from self.Raise(other, ready)
        scene = self.SceneOf(ready.end())
        mark = len(self.out)
        start, pointer, drag = self.Drag(
            other, "se", (70, 40), ready, "the ignored drag"
        )
        self.stage = f"{other} ignored the size"
        while not any(
            report.startswith("ignored")
            for report in self.Reports(self.out, other, mark)
        ):
            yield
        self.Drop()
        # Released over the desktop the pointer is the arrow again.
        self.last_pointer = pointer
        # Nothing changed, so no new scene follows: the one on the screen is
        # the one before, and the window has the frame it had.
        settle = time.monotonic() + 1.5
        while time.monotonic() < settle:
            yield
        if self.Geometry(self.SceneOf(0), other) != start:
            self.failure = (
                f"{other} is at {self.Geometry(self.SceneOf(0), other)}, "
                f"not at {start}"
            )
            return
        if not self.Mismatch(other, mark):
            return
        self.Look("after the ignored drag", self.last_pointer)

        # Nothing of any of it reached a client as a press.
        self.Silent(
            ("slow", "stubborn"),
            ("pointer button",),
            ready.end(),
            "the handles",
        )

    def ResizeSelf(self, ready, mapped):
        """A client that resizes itself once it is shown changes its own
        window; a silent one is padded by the patience."""
        own = "self"
        index = [window["title"] for window in mapped].index(own)
        # Its place is the cascade's, its size what it asked for: the top left
        # stays.
        place = FrameOf(SELF, index, self.border)
        grown = (
            place[0],
            place[1],
            SELF_SIZE[0] + 2 * self.border,
            SELF_SIZE[1] + 32 + 2 * self.border,
        )
        scene = yield from self.Until(
            ready.end(),
            f"{own} resized by itself",
            lambda s: self.Geometry(s, own) == grown,
        )
        if not self.Mismatch(own, ready.end()):
            return
        self.Look("after the window resized itself", None)
        hung = "hang"
        yield from self.Raise(hung, ready)
        scene = self.SceneOf(ready.end())
        frame = self.Frame(scene, hung)
        start = Geometry(frame)
        mark = len(self.out)
        point = HandlePoint(frame, "se")
        self.Move(point)
        self.ButtonEvents((True,))
        pointer = (point[0] + 60, point[1] + 40)
        self.Move(pointer)
        self.last_pointer = pointer + (SHAPES["se"],)
        want = (start[0], start[1], start[2] + 60, start[3] + 40)
        # The client reads nothing, so its answer never comes: the window
        # follows the pointer after the patience, its old buffer padded.
        scene = yield from self.Until(
            mark,
            f"{hung} padded to {want}",
            lambda s: self.Geometry(s, hung) == want,
        )
        shown = self.Frame(scene, hung)
        if "buffer=256x176" not in shown["flags"]:
            self.failure = (
                f"the silent window was drawn with flags {shown['flags']}, "
                "not its old buffer padded"
            )
            return
        self.Look("with the silent window padded", self.last_pointer)
        self.Drop()
        # It is not asked again, and no other window changed.
        if self.Geometry(self.SceneOf(mark), own) != grown:
            self.failure = "the other window changed during the silent resize"

    def Drawn(self, frame):
        """The client has drawn the frame's size: a window that is slow to
        draw is shown padded after the patience, and a picture taken then
        would be compared with the buffer it has a moment later."""
        width = frame["w"] - 2 * self.border
        height = frame["h"] - 32 - 2 * self.border
        return f"buffer={width}x{height}" in frame["flags"]

    def Where(self, title, zone, rect):
        """A predicate on scenes: the window is in the zone at the rectangle,
        with no preview and no menu."""

        def Matches(scene):
            frame = self.Frame(scene, title)
            return (
                frame is not None
                and frame["zone"] == zone
                and Geometry(frame) == rect
                and self.Drawn(frame)
                and scene.preview is None
                and scene.menu is None
            )

        return Matches

    def ZoneStep(self, title, scene, key, zone, rect, what):
        """One Super arrow and the state it must give."""
        mark = len(self.out)
        self.SuperKey(key)
        scene = yield from self.Until(
            mark, what, self.Where(title, zone, rect)
        )
        return scene

    def RunMode(self, ready, windows):
        """M46 A3: a window snapped to the left half follows the work area
        when the display changes mode (Ctrl+Alt+PageDown, the compositor's
        --set-mode) and again when it goes back; the wallpaper, the window and
        the screen are guirender's at each size."""
        found = yield from self.Windows(ready, windows)
        if self.failure is not None or found is None:
            return
        title = windows[0][0]
        start = (self.width, self.height)
        scene = self.SceneOf(ready.end())
        yield from self.ZoneStep(
            title,
            scene,
            "left",
            "left",
            ZoneRect("left", Area(*start)),
            f"{title} snapped to the left half",
        )
        self.Look("snapped before the mode change", self.last_pointer)
        if self.failure is not None:
            return
        for key, size in (("pgdn", MODE_SIZE), ("pgup", start)):
            mark = len(self.out)
            self.stage = f"waiting for the display to change to {size}"
            self.Tap("ctrl", "alt", key)
            line = f"compositor: resized {size[0]}x{size[1]}".encode()
            while self.out.find(line, mark) < 0:
                yield
            self.width, self.height = size
            scene = yield from self.Until(
                mark,
                f"{title} in the left half of {size[0]}x{size[1]}",
                self.Where(
                    title, "left", ZoneRect("left", Area(size[0], size[1]))
                ),
            )
            while IDLE.search(self.out, mark) is None:
                yield
            self.Look(f"at {size[0]}x{size[1]}", self.last_pointer)
            if self.failure is not None:
                return

    def RunZones(self, ready, windows):
        """Design 1.3 and 1.6, tests T11 and T12: a title dragged into each of
        the seven zones shows the preview over its rectangle and, released,
        snaps the window there; Super+Down gives the rectangle it had back to
        the pixel; the Super arrows go from none to a half or the work area,
        from a zone to another and back; the window menu's rows do the same;
        and a window dragged out of the work area's top comes out under the
        pointer, as far across as the press was."""
        found = yield from self.Windows(ready, windows)
        if self.failure is not None or found is None:
            return
        title = windows[0][0]
        area = Area(self.width, self.height)
        scene = self.SceneOf(ready.end())
        original = Geometry(self.Frame(scene, title))
        layout = self.layout
        border = self.border

        # Each zone by a drag: the preview while the pointer is in it, the
        # window in it at the release, and the same rectangle back by
        # Super+Down.
        for zone in ZONES:
            rect = ZoneRect(zone, area)
            press = self.TitlePoint(self.Frame(scene, title))
            self.Hold(press)
            mark = len(self.out)
            self.Move(ZonePoint(zone, area))
            scene = yield from self.Until(
                mark,
                f"the {zone} zone previewed",
                lambda s, rect=rect: s.preview == rect,
            )
            if self.Frame(scene, title)["zone"] != "none":
                self.failure = f"the window is snapped during the drag: {zone}"
                return
            self.Look(f"with the {zone} preview", self.last_pointer)
            if self.failure is not None:
                return
            mark = len(self.out)
            self.Drop()
            scene = yield from self.Until(
                mark,
                f"{title} snapped to the {zone} zone",
                self.Where(title, zone, rect),
            )
            self.Look(f"snapped to the {zone} zone", self.last_pointer)
            if self.failure is not None:
                return
            scene = yield from self.ZoneStep(
                title,
                scene,
                "down",
                "none",
                original,
                f"{title} restored from the {zone} zone",
            )

        # Not in a zone, 11 px from the left edge and on the bottom edge alone:
        # no preview, and the window ends where it was dragged.
        frame = self.Frame(scene, title)
        press = self.TitlePoint(frame)
        offset = (press[0] - frame["x"], press[1] - frame["y"])
        self.Hold(press)
        for pointer in (
            (area[0] + 11, area[1] + area[3] // 2),
            (area[0] + area[2] // 2, area[1] + area[3] - 1),
        ):
            want = (
                pointer[0] - offset[0],
                pointer[1] - offset[1],
                original[2],
                original[3],
            )
            mark = len(self.out)
            self.Move(pointer)
            scene = yield from self.Until(
                mark,
                f"{title} dragged to {pointer} outside the zones",
                self.Where(title, "none", want),
            )
        mark = len(self.out)
        self.Drop()
        reachable = (want[0], area[1] + area[3] - 40, original[2], original[3])
        scene = yield from self.Until(
            mark,
            f"{title} reachable at the bottom",
            self.Where(title, "none", reachable),
        )
        # Back to where it was, by the same drag.
        frame = self.Frame(scene, title)
        press = self.TitlePoint(frame)
        pointer = (
            press[0] + original[0] - frame["x"],
            press[1] + original[1] - frame["y"],
        )
        self.Hold(press)
        mark = len(self.out)
        self.Move(pointer)
        scene = yield from self.Until(
            mark, f"{title} dragged back", self.Where(title, "none", original)
        )
        self.Drop()

        # The Super arrows, from none to a zone, from a zone to another, and
        # each zone's own key restores.
        steps = (
            ("left", "left", True),
            ("left", "none", False),
            ("right", "right", True),
            ("left", "left", False),
            ("up", "max", True),
            ("up", "none", False),
            ("up", "max", False),
            ("right", "right", False),
            ("down", "none", False),
            ("up", "max", False),
            ("down", "none", False),
            ("left", "left", False),
            ("down", "none", False),
        )
        self.Move(NEUTRAL)
        for key, zone, look in steps:
            rect = original if zone == "none" else ZoneRect(zone, area)
            scene = yield from self.ZoneStep(
                title, scene, key, zone, rect, f"Super+{key}: {zone}"
            )
            if look:
                self.Look(f"after Super+{key}", self.last_pointer)
                if self.failure is not None:
                    return

        # The window menu's rows: each zone and Maximize.
        for zone in ZONES:
            rect = ZoneRect(zone, area)
            frame = self.Frame(scene, title)
            mark = len(self.out)
            self.Click(Centre(ButtonBox(frame, "menu", layout, border)))
            scene = yield from self.Until(
                mark, "the menu open", lambda s: s.menu is not None
            )
            mark = len(self.out)
            self.Click(RowCentre(scene.menu, MENU_ROW[zone]))
            scene = yield from self.Until(
                mark,
                f"{title} snapped to the {zone} zone by the menu",
                self.Where(title, zone, rect),
            )
            if zone in ("tl", "br"):
                self.Move(NEUTRAL)
                self.Look(f"menu: the {zone} zone", self.last_pointer)
                if self.failure is not None:
                    return
            scene = yield from self.ZoneStep(
                title,
                scene,
                "down",
                "none",
                original,
                f"{title} restored from the {zone} zone by Super+Down",
            )

        # A window in the work area's top zone dragged off it comes out under
        # the pointer, as far across as the press was (design 1.3).
        scene = yield from self.ZoneStep(
            title, scene, "up", "max", ZoneRect("max", area), "maximized"
        )
        frame = self.Frame(scene, title)
        press = (frame["x"] + frame["w"] * 3 // 4, frame["y"] + 10)
        self.Hold(press)
        pointer = (press[0] + 40, press[1] + 220)
        mark = len(self.out)
        self.Move(pointer)
        across = (2 * original[2] * (press[0] - area[0]) + frame["w"]) // (
            2 * frame["w"]
        )
        want = (pointer[0] - across, pointer[1] - 14, original[2], original[3])
        scene = yield from self.Until(
            mark,
            f"{title} out of the zone under the pointer",
            self.Where(title, "none", want),
        )
        self.Look("dragged out of the maximized zone", self.last_pointer)
        self.Drop()
        if self.failure is not None:
            return
        if not self.Silent(
            (title,),
            ("pointer button",) + ARROW_KEYS + MENU_KEYS,
            ready.end(),
            "the zones",
        ):
            return

    def Held(self, name, mark):
        """Waits (a generator) for the compositor to log that it held the
        named transition since `mark`: the frame that draws it is out."""
        self.stage = f"{name} held"
        line = f"compositor: held {name}".encode()
        while self.out.find(line, mark) < 0:
            yield

    def Quiet(self, mark, what):
        """Waits (a generator) for an idle line after `mark` and returns the
        scene printed with it."""
        self.stage = what
        while True:
            found = IDLE.search(self.out, mark)
            scene = self.SceneOf(mark) if found is not None else None
            if scene is not None:
                return scene
            yield

    def Region(self, name, expected, x, y, width, height):
        """The screen's rectangle is the same of guirender's picture."""

        def Check(pixels):
            for row in range(y, y + height):
                start = 3 * (row * self.width + x)
                end = start + 3 * width
                if pixels[start:end] != expected[start:end]:
                    column = next(
                        index
                        for index in range(width)
                        if pixels[start + 3 * index : start + 3 * index + 3]
                        != expected[start + 3 * index : start + 3 * index + 3]
                    )
                    return f"({x + column},{row}) differs"
            return None

        self.Step(name, Check, 5)

    def Accent(self, name, x, y, width, height, wanted=True):
        """The accent shows (or does not) somewhere in the rectangle."""

        def Check(pixels):
            found = any(
                PixelAt(pixels, column, row, self.width) == ACCENT
                for row in range(y, y + height)
                for column in range(x, x + width)
            )
            if found != wanted:
                return (
                    f"the accent is {'missing' if wanted else 'there'} in "
                    f"({x},{y},{width},{height})"
                )
            return None

        self.Step(name, Check, 5)

    def RunMotion(self, ready, windows):
        """Design 1.6, test T15: the compositor holds every transition 60 ms
        after its start (200 ms for the lone window's run). The opens and the
        Working pointer (drawing 0, or 2 at 200 ms) are held and the pointer is
        guirender's; ending what is held gives the pictures the scene file
        gives; the preview's edges, the minimize flight and the fade of a
        window whose client dies are held, each with its shape where the
        curves put it; and the client's death returns what it held."""
        hold = LONE_HOLD_MS if windows == (LONE,) else HOLD_MS
        frame = hold // 90
        self.stage = "the windows map and their opens are held"
        while True:
            mapped, after = self.Mapped(self.out, ready, windows)
            if self.failure is not None:
                return
            if mapped is not None and all(
                self.out.find(f"compositor: held {name}".encode(), after) >= 0
                for name in ("open", "working")
            ):
                break
            yield
        self.Move(NEUTRAL)
        # The pointer is the Working one at drawing `frame`, over the held
        # windows' region too; its own square is guirender's.
        expected = RenderScene(
            self.references.name,
            self.width,
            self.height,
            EMPTY_SCENE,
            (*NEUTRAL, "progress"),
            frame=frame,
        )
        self.Region(
            f"the Working pointer, drawing {frame}",
            expected,
            NEUTRAL[0] - 20,
            NEUTRAL[1] - 20,
            80,
            80,
        )
        if self.failure is not None:
            return
        # The held windows are there, but not as the final picture is: the
        # middle of a content is not the bare desktop.
        first = mapped[0]
        centre = (first["x"] + first["w"] // 2, first["y"] + first["h"] // 2)

        def Shows(pixels):
            wanted = PixelAt(expected, *centre, self.width)
            if PixelAt(pixels, *centre, self.width) == wanted:
                return f"nothing of the held window is at {centre}"
            return None

        self.Step("the held open shows the window", Shows, 5)
        if self.failure is not None:
            return

        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.Quiet(mark, "the opens ended")
        # The windows map in whichever order their processes get going.
        if sorted(f["title"] for f in scene.frames) != sorted(
            w[0] for w in windows
        ):
            self.failure = "the scene after the opens lists other windows"
            return
        self.Look("after the opens ended", self.last_pointer)
        if self.failure is not None or len(windows) == 1:
            return

        # A title drag across two zones: the second moves the edges.
        area = Area(self.width, self.height)
        title = windows[0][0]
        left = ZoneRect("left", area)
        right = ZoneRect("right", area)
        press = self.TitlePoint(self.Frame(scene, title))
        self.Hold(press)
        mark = len(self.out)
        self.Move(ZonePoint("left", area))
        scene = yield from self.Until(
            mark, "the left zone previewed", lambda s: s.preview == left
        )
        mark = len(self.out)
        self.Move(ZonePoint("right", area))
        yield from self.Held("preview", mark)
        held = Between(left, right, "preview", hold / 80)
        self.Accent(
            "the preview's top edge where its edges are held",
            held[0] + held[2] // 2 - 2,
            held[1],
            5,
            2,
        )
        self.Accent(
            "the left zone's edge is gone", left[0], left[1] + 300, 2, 2, False
        )
        if self.failure is not None:
            return
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        yield from self.Until(
            mark, "the preview ended", lambda s: s.preview == right
        )
        self.Look("with the preview ended", self.last_pointer)
        mark = len(self.out)
        self.Drop()
        scene = yield from self.Until(
            mark,
            f"{title} snapped to the right zone",
            self.Where(title, "right", right),
        )
        self.Look("snapped right", self.last_pointer)
        if self.failure is not None:
            return

        # The focused window minimizes: an outline flies to the dock.
        frame_before = Geometry(self.Frame(scene, title))
        mark = len(self.out)
        self.SuperKey("m")
        yield from self.Held("flight", mark)
        dock = (self.width // 2, self.height - 30, 30, 30)
        held = Between(frame_before, dock, "flight", hold / 140)
        self.Accent(
            "the outline's top edge where the flight is held",
            held[0] + held[2] // 2 - 2,
            held[1],
            5,
            2,
        )
        if self.failure is not None:
            return
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.Quiet(mark, "the flight ended")
        self.Look("after the flight ended", self.last_pointer)
        if self.failure is not None:
            return

        # The other window's client dies at a press in it, while its fade is
        # held; ending it leaves the one client's resources.
        other = windows[1][0]
        before = list(RESOURCES.finditer(self.out))[-1]
        centre = (
            self.Frame(scene, other)["x"] + self.Frame(scene, other)["w"] // 2,
            self.Frame(scene, other)["y"] + self.Frame(scene, other)["h"] // 2,
        )
        mark = len(self.out)
        killed = mark
        self.Click(centre)
        yield from self.Held("close", mark)
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.Quiet(
            mark, "the fade of the dead client ended"
        )
        self.Look("after the dead client's fade ended", self.last_pointer)
        self.stage = "the dead client's resources returned"
        while True:
            found = next(
                (
                    r
                    for r in RESOURCES.finditer(self.out, killed)
                    if int(r.group(1)) == 1
                ),
                None,
            )
            if found is not None:
                break
            yield
        if int(found.group(3)) >= int(before.group(3)) or int(
            found.group(2)
        ) > int(before.group(2)):
            self.failure = (
                "the dead client left its descriptors or objects: "
                f"{found.group(0)!r} after {before.group(0)!r}"
            )

    def Capture(self, name):
        """The screen's pixels now."""
        taken = []

        def Take(pixels):
            taken.append(bytes(pixels))
            return None

        self.Step(name, Take, 5)
        return taken[0] if taken else None

    def Differs(self, first, second, box):
        """Some pixel of the box is not the same in the two pictures."""
        x, y, width, height = box
        for row in range(y, y + height):
            start = 3 * (row * self.width + x)
            end = start + 3 * width
            if first[start:end] != second[start:end]:
                return True
        return False

    def Switch(self, key, target, windows, what):
        """Design 1.6, test T17: Control+`key` with the transition held at
        60 ms. The held picture shows the new workspace's windows, neither
        as the desktop is without them nor as the final picture shows them;
        ending it gives the scene file's picture. Returns the scene after."""
        self.stage = what
        mark = len(self.out)
        self.ControlKey(key)
        yield from self.Held("workspace", mark)
        held = self.Capture(f"{what}, held")
        if held is None:
            return None
        bare = RenderScene(
            self.references.name,
            self.width,
            self.height,
            EMPTY_SCENE,
            self.last_pointer,
        )
        boxes = [
            (
                max(frame["x"] - 30, 0),
                max(frame["y"] - 30, 0),
                min(frame["w"] + 60, self.width - max(frame["x"] - 30, 0)),
                min(frame["h"] + 60, self.height - max(frame["y"] - 30, 0)),
            )
            for frame in windows
        ]
        if not boxes:
            self.failure = f"{what}: no window to show"
            return None
        if not any(self.Differs(held, bare, box) for box in boxes):
            self.failure = f"{what}: nothing of the windows is shown held"
            return None
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.Quiet(mark, f"{what}, ended")
        if f"workspace {target}\n".encode() not in scene.text:
            self.failure = f"{what}: the scene is not on workspace {target}"
            return None
        self.Look(f"{what}, ended", self.last_pointer)
        if self.failure is not None:
            return None
        final = self.Capture(f"{what}, final")
        if final is None or not any(
            self.Differs(held, final, box) for box in boxes
        ):
            self.failure = f"{what}: the held picture is the final one"
            return None
        return scene

    def RunSpaces(self, ready, windows):
        """Design 1.3, 1.4, 1.6 and 1.7, tests T16 and T17, and M49 T23: two
        windows. Control+2 during a drag of the focused one's title takes it,
        still under the pointer, to workspace 2; Control+9 with four
        workspaces does nothing; Control+1 comes back to the other window,
        focused, and Control+2 to the carried one, each switch held at 60 ms
        being neither the desktop nor the final picture and ending as the
        scene file's; the window menu's Workspace 3 sends the other one away
        and leaves an empty workspace, Control+3 shows it, and Control+9 on it
        does nothing. No client hears a digit or a press on the menu."""
        self.stage = "the windows map and their opens are held"
        while True:
            mapped, after = self.Mapped(self.out, ready, windows)
            if self.failure is not None:
                return
            if mapped is not None and all(
                self.out.find(f"compositor: held {name}".encode(), after) >= 0
                for name in ("open", "working")
            ):
                break
            yield
        # The tablet stays where the run before left it, and a move to where
        # it is reports nothing.
        self.Move((NEUTRAL[0] - 40, NEUTRAL[1] - 40))
        self.Move(NEUTRAL)
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.Quiet(mark, "the opens ended")
        titles = [window[0] for window in windows]
        if sorted(f["title"] for f in scene.frames) != sorted(titles):
            self.failure = "the scene after the opens lists other windows"
            return
        self.Look("after the opens ended", self.last_pointer)
        if self.failure is not None:
            return
        away = scene.frames[-1]["title"]
        stay = next(title for title in titles if title != away)
        if not self.Focused(scene, away):
            self.failure = f"the top window {away} is not focused"
            return
        first_mark = mark

        # A drag of the focused window's title takes it to workspace 2, where
        # it goes on following the pointer; the other window stays.
        grab = self.TitlePoint(self.Frame(scene, away))
        step = (grab[0] + 40, grab[1] + 30)
        mark = len(self.out)
        self.Hold(grab)
        self.Move(step)
        start = self.Frame(scene, away)
        scene = yield from self.Until(
            mark,
            f"{away} dragged",
            lambda s: (
                self.Frame(s, away) is not None
                and self.Frame(s, away)["x"] == start["x"] + 40
                and self.Frame(s, away)["y"] == start["y"] + 30
            ),
        )
        mark = len(self.out)
        self.ControlKey("2")
        scene = yield from self.Until(
            mark,
            f"{away} carried to workspace 2",
            lambda s: (
                b"workspace 2\n" in s.text
                and self.Frame(s, away) is not None
                and self.Frame(s, away)["workspace"] == 2
                and self.Frame(s, stay)["workspace"] == 1
                and self.Focused(s, away)
            ),
        )
        mark = len(self.out)
        self.Move((step[0] + 20, step[1] + 10))
        scene = yield from self.Until(
            mark,
            f"{away} still under the pointer",
            lambda s: (
                self.Frame(s, away) is not None
                and self.Frame(s, away)["x"] == start["x"] + 60
                and self.Frame(s, away)["y"] == start["y"] + 40
            ),
        )
        mark = len(self.out)
        self.Drop()
        time.sleep(SETTLE_SECONDS)
        self.Move(NEUTRAL)
        # The release leaves the scene as it is, so none is printed.
        yield from self.Told(mark, "compositor: idle", "the carry ended")
        self.Look(f"with {away} carried to workspace 2", self.last_pointer)
        if self.failure is not None:
            return

        # Beyond the count, nothing: no new scene, no transition.
        mark = len(self.out)
        self.ControlKey("9")
        self.stage = "the key beyond the count changes nothing"
        until = time.monotonic() + 2.0
        while time.monotonic() < until:
            yield
        if (
            self.SceneOf(mark) is not None
            or b"compositor: held" in self.out[mark:]
        ):
            self.failure = "a workspace beyond the count changed the desktop"
            return

        # The view goes back to workspace 1 (held), and to 2 again (held).
        scene = yield from self.Switch(
            "1", 1, [self.Frame(scene, stay)], "Control+1"
        )
        if self.failure is not None or scene is None:
            return
        if not self.Focused(scene, stay):
            self.failure = f"{stay} is not focused again on workspace 1"
            return
        scene = yield from self.Switch(
            "2", 2, [self.Frame(scene, away)], "Control+2"
        )
        if self.failure is not None or scene is None:
            return
        if not self.Focused(scene, away):
            self.failure = f"{away} is not focused on workspace 2"
            return
        scene = yield from self.Switch(
            "1", 1, [self.Frame(scene, stay)], "Control+1 again"
        )
        if self.failure is not None or scene is None:
            return

        # The window menu's Move to row sends it to workspace 3, and its
        # workspace is left empty.
        mark = len(self.out)
        self.SuperKey("f5")
        scene = yield from self.Until(
            mark, "the menu open", lambda s: s.menu is not None
        )
        menu = scene.menu
        if menu["workspaces"] != 4:
            self.failure = f"the menu lists {menu['workspaces']} workspaces"
            return
        self.Click(RowCentre(menu, MOVE_TO_ROW + 3))
        scene = yield from self.Until(
            mark,
            f"{stay} sent to workspace 3 by the menu",
            lambda s: (
                s.menu is None
                and self.Frame(s, stay) is not None
                and self.Frame(s, stay)["workspace"] == 3
                and not any("focused" in f["flags"] for f in s.frames)
            ),
        )
        self.Look(f"with {stay} on workspace 3", self.last_pointer)
        if self.failure is not None:
            return
        scene = yield from self.Switch(
            "3", 3, [self.Frame(scene, stay)], "Control+3"
        )
        if self.failure is not None or scene is None:
            return
        if not self.Focused(scene, stay):
            self.failure = f"{stay} is not focused on workspace 3"
            return
        mark = len(self.out)
        self.ControlKey("9")
        self.stage = "Control+9 changes nothing"
        until = time.monotonic() + 2.0
        while time.monotonic() < until:
            yield
        if self.SceneOf(mark) is not None:
            self.failure = "Control+9 changed the desktop"
            return
        self.Silent(
            titles,
            DIGIT_KEYS + ("pointer button",) + MENU_KEYS,
            first_mark,
            "the workspace keys and the menu",
        )

    # The switcher (design 1.8, T19, T20)

    def SuperHold(self):
        """Presses Super and keeps it down: the keyboard and the tablet are
        polled apart, so the key must be seen before the one that uses it."""
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)

    def SuperRelease(self):
        self.Chord((SUPER_KEY, False))

    def SwitchTab(self, shift=False):
        """A tap of Tab, with Super held."""
        if shift:
            self.Chord(("shift", True))
        self.Tap("tab")
        if shift:
            self.Chord(("shift", False))
        time.sleep(0.3)

    def UncoveredPoint(self, scene, title, box):
        """A point of the content of the window `title` that no other frame
        and not the switcher's box covers."""
        mine = self.Frame(scene, title)

        def Inside(x, y, rect):
            return (
                rect[0] <= x < rect[0] + rect[2]
                and rect[1] <= y < rect[1] + rect[3]
            )

        # The resize handles reach past the frame.
        reach = 4
        others = [
            (
                f["x"] - reach,
                f["y"] - reach,
                f["w"] + 2 * reach,
                f["h"] + 2 * reach,
            )
            for f in scene.frames
            if f is not mine and "minimized" not in f["flags"]
        ]
        for y in range(mine["y"] + 40, mine["y"] + mine["h"] - 4, 4):
            for x in range(mine["x"] + 4, mine["x"] + mine["w"] - 4, 4):
                if Inside(x, y, box) or any(Inside(x, y, o) for o in others):
                    continue
                return (x, y)
        return None

    def Listed(self, scene):
        """The titles of the switcher's windows, top first."""
        titles = {frame["number"]: frame["title"] for frame in scene.frames}
        return [titles[number] for number in scene.switcher["windows"]]

    def Selected(self, scene):
        return self.Listed(scene)[scene.switcher["selected"]]

    def FocusOf(self, scene):
        """The title of the window that has the focus, None for none."""
        for frame in scene.frames:
            if "focused" in frame["flags"]:
                return frame["title"]
        return None

    def IsMinimized(self, scene, title):
        frame = self.Frame(scene, title)
        return frame is not None and "minimized" in frame["flags"]

    def Wait(self, seconds, what):
        """A generator that lets the case wait without blocking."""
        self.stage = what
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            yield

    def Opened(self, mark, what, selected=None):
        """Waits (a generator) for the scene with the switcher open, and
        with `selected` the index the selection is on when it is given."""
        scene = yield from self.Until(
            mark,
            what,
            lambda s: (
                s.switcher is not None
                and (selected is None or s.switcher["selected"] == selected)
            ),
        )
        return scene

    def StepTo(self, scene, wanted, what):
        """Taps Tab (a generator) until the selection is on a window that
        `wanted(scene, title)` accepts, at most one round of the list."""
        for _ in range(len(scene.switcher["windows"])):
            if wanted(scene, self.Selected(scene)):
                return scene
            mark = len(self.out)
            index = scene.switcher["selected"]
            count = len(scene.switcher["windows"])
            self.SwitchTab()
            scene = yield from self.Until(
                mark,
                what,
                lambda s, index=index, count=count: (
                    s.switcher is not None
                    and s.switcher["selected"] == (index + 1) % count
                ),
            )
        if wanted(scene, self.Selected(scene)):
            return scene
        self.failure = f"{what}: no window of the list is the one wanted"
        return None

    def RunSwitcher(self, ready, windows):
        """Design 1.8, tests T19 and T20. Three windows: `sd` (the lowest,
        which ends itself when the pointer enters it), `sa` and `sb`.
        Two windows are minimized and each is brought back by the switcher
        (the pictures of the open switcher, with a minimized window's
        thumbnail half faded, and of the restored window); Super+Tab twice
        and the release focus the third window; Escape, Hidden and a window
        that goes cancel or leave it; Shift goes back, the arrows step and
        wrap, Enter and a click commit; Super+Tab on an empty workspace
        does nothing. No client may hear a key or a press of it. A second run
        starts one window that draws all the time (`elements`): the
        switcher's box shows its thumbnail, and its shadow goes with it."""
        if windows == (BUSY,):
            yield from self.RunSwitcherBusy(ready, windows)
            return
        found = yield from self.Windows(ready, windows)
        if self.failure is not None or found is None:
            return
        titles = [window[0] for window in windows]
        first_mark = len(self.out)
        mark0 = ready.end()
        self.Move((SWITCH_NEUTRAL[0] - 40, SWITCH_NEUTRAL[1] - 40))
        self.Move(SWITCH_NEUTRAL)
        scene = self.SceneOf(mark0)
        if scene is None:
            self.failure = "no scene after the windows mapped"
            return
        # Two windows minimized, the focused one and the one that gets the
        # focus then (the clients map in no fixed order), and each brought
        # back by the switcher.
        minimized = []
        for _ in range(2):
            title = self.FocusOf(scene)
            if title is None:
                self.failure = "no window has the focus"
                return
            minimized.append(title)
            mark = len(self.out)
            self.SuperKey("m")
            scene = yield from self.Until(
                mark,
                f"{title} minimized",
                lambda s, title=title: self.IsMinimized(s, title),
            )
            if len(minimized) == 1:
                scene = yield from self.Until(
                    mark,
                    "the focus moved on",
                    lambda s, title=title: (
                        self.FocusOf(s) not in (None, title)
                    ),
                )
        self.Look("with two windows minimized", self.last_pointer)
        if self.failure is not None:
            return
        for title in minimized:
            mark = len(self.out)
            self.SuperHold()
            self.SwitchTab()
            scene = yield from self.Opened(mark, "the switcher open")
            scene = yield from self.StepTo(
                scene,
                lambda s, t, title=title: t == title,
                f"the switcher on {title}",
            )
            if self.failure is not None or scene is None:
                return
            if not self.IsMinimized(scene, title):
                self.failure = f"{title} is not minimized in the scene"
                return
            self.Look(
                f"with the switcher on {title}, minimized", self.last_pointer
            )
            if self.failure is not None:
                return
            mark = len(self.out)
            self.SuperRelease()
            scene = yield from self.Until(
                mark,
                f"{title} restored and focused",
                lambda s, title=title: (
                    s.switcher is None
                    and not self.IsMinimized(s, title)
                    and self.FocusOf(s) == title
                ),
            )
            self.Look(f"with {title} restored", self.last_pointer)
            if self.failure is not None:
                return

        # Super+Tab twice and the release focus the third window of the list.
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab()
        scene = yield from self.Opened(mark, "the switcher open", 1)
        listed = self.Listed(scene)
        if sorted(listed) != sorted(titles):
            self.failure = f"the switcher lists {listed}, not {titles}"
            return
        if listed[0] != self.FocusOf(scene):
            self.failure = f"the list {listed} does not start at the focus"
            return
        self.Look("with the switcher at its second window", self.last_pointer)
        mark = len(self.out)
        self.SwitchTab()
        scene = yield from self.Opened(mark, "the switcher stepped", 2)
        third = self.Selected(scene)
        self.Look("with the switcher at its third window", self.last_pointer)
        mark = len(self.out)
        self.SuperRelease()
        scene = yield from self.Until(
            mark,
            f"{third} focused",
            lambda s: s.switcher is None and self.FocusOf(s) == third,
        )
        self.Look(f"with {third} focused", self.last_pointer)
        if self.failure is not None:
            return
        if scene.frames[-1]["title"] != third:
            self.failure = f"{third} is not the top window"
            return

        # Escape cancels; the box, its shadow and its layer are gone.
        focused = self.FocusOf(scene)
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab()
        scene = yield from self.Opened(mark, "the switcher open")
        mark = len(self.out)
        self.Tap("esc")
        scene = yield from self.Until(
            mark, "the switcher cancelled", lambda s: s.switcher is None
        )
        self.SuperRelease()
        if self.FocusOf(scene) != focused:
            self.failure = "Escape moved the focus"
            return
        self.Look("after Escape", self.last_pointer)
        if self.failure is not None:
            return

        # Shift goes back, the arrows step and wrap, Enter commits.
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab(shift=True)
        scene = yield from self.Opened(
            mark, "the switcher back", len(titles) - 1
        )
        count = len(scene.switcher["windows"])
        for key, wanted in (("right", 0), ("left", count - 1)):
            mark = len(self.out)
            self.Tap(key)
            scene = yield from self.Opened(mark, f"{key} stepped", wanted)
        mark = len(self.out)
        self.SwitchTab()
        scene = yield from self.Opened(mark, "the switcher stepped", 0)
        chosen = self.Selected(scene)
        mark = len(self.out)
        self.Tap("ret")
        scene = yield from self.Until(
            mark,
            f"{chosen} chosen by Enter",
            lambda s: s.switcher is None and self.FocusOf(s) == chosen,
        )
        self.SuperRelease()
        self.Look(f"with {chosen} chosen by Enter", self.last_pointer)
        if self.failure is not None:
            return

        # The pointer selects an item, and a click on one commits it.
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab()
        scene = yield from self.Opened(mark, "the switcher open")
        frames = [
            next(f for f in scene.frames if f["number"] == number)
            for number in scene.switcher["windows"]
        ]
        _, items = SwitcherPlaces(frames, self.width, self.height)
        mark = len(self.out)
        self.Move(Centre(items[0]))
        scene = yield from self.Opened(mark, "the pointer selects", 0)
        self.Look("with the pointer on the first item", self.last_pointer)
        clicked = self.Listed(scene)[2]
        mark = len(self.out)
        self.Click(Centre(items[2]))
        scene = yield from self.Until(
            mark,
            f"{clicked} chosen by a click",
            lambda s: s.switcher is None and self.FocusOf(s) == clicked,
        )
        self.SuperRelease()
        self.Move(SWITCH_NEUTRAL)
        self.Look(f"with {clicked} chosen by a click", self.last_pointer)
        if self.failure is not None:
            return

        # A window that goes leaves the switcher; the rest of it stays.
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab()
        scene = yield from self.Opened(mark, "the switcher open")
        before = self.Listed(scene)
        if "sd" not in before:
            self.failure = f"sd is not in the list {before}"
            return
        listed = [
            next(f for f in scene.frames if f["number"] == number)
            for number in scene.switcher["windows"]
        ]
        box, _ = SwitcherPlaces(listed, self.width, self.height)
        point = self.UncoveredPoint(scene, "sd", box)
        if point is None:
            self.failure = "no point of sd's content is clear of the others"
            return
        mark = len(self.out)
        self.Move(point)
        scene = yield from self.Until(
            mark,
            "sd gone from the switcher",
            lambda s: (
                s.switcher is not None
                and "sd" not in self.Listed(s)
                and self.Frame(s, "sd") is None
            ),
        )
        after = self.Listed(scene)
        if after != [t for t in before if t != "sd"]:
            self.failure = f"the list went from {before} to {after}"
            return
        self.Move(SWITCH_NEUTRAL)
        self.Look("with sd gone from the switcher", self.last_pointer)
        mark = len(self.out)
        self.Tap("esc")
        scene = yield from self.Until(
            mark, "the switcher cancelled", lambda s: s.switcher is None
        )
        self.SuperRelease()
        titles = [title for title in titles if title != "sd"]

        # Hidden cancels it: the console is left with the switcher open.
        focused = self.FocusOf(scene)
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab()
        scene = yield from self.Opened(mark, "the switcher open")
        before = self.Capture("the switcher before Alt+F2")
        self.Tap("alt", "f2")
        failure = self.Dump(
            lambda pixels: (
                None
                if pixels != before
                else "the desktop is still on the screen"
            ),
            SWITCH_SECONDS,
        )
        if failure is not None:
            self.failure = f"Alt+F2: {failure}"
            return
        time.sleep(SETTLE_SECONDS)
        mark = len(self.out)
        self.Tap("alt", "f1")
        scene = yield from self.Until(
            mark,
            "the switcher cancelled by Hidden",
            lambda s: s.switcher is None,
        )
        self.SuperRelease()
        if self.FocusOf(scene) != focused:
            self.failure = "Hidden committed the switcher"
            return
        self.Look("after Alt+F2 and Alt+F1", self.last_pointer)
        if self.failure is not None:
            return

        # An empty workspace has nothing to switch to.
        mark = len(self.out)
        self.ControlKey("4")
        scene = yield from self.Until(
            mark, "workspace 4", lambda s: b"workspace 4\n" in s.text
        )
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab()
        yield from self.Wait(2.0, "Super+Tab changes nothing on workspace 4")
        self.SuperRelease()
        if b"switcher" in self.out[mark:]:
            self.failure = "Super+Tab opened a switcher with no window"
            return
        mark = len(self.out)
        self.ControlKey("1")
        scene = yield from self.Until(
            mark, "workspace 1", lambda s: b"workspace 1\n" in s.text
        )
        self.Look("back on workspace 1", self.last_pointer)
        self.Silent(
            titles,
            SWITCHER_KEYS + ("pointer button",),
            first_mark,
            "the switcher",
        )

    def RunSwitcherBusy(self, ready, windows):
        """One window that draws all the time: the open switcher shows its
        thumbnail (the one-window case: its only item is selected), and its
        shadow and layer end with it (design 1.8, I8)."""
        self.stage = "the window maps"
        while True:
            mapped, _ = self.Mapped(self.out, ready, windows)
            if self.failure is not None:
                return
            if mapped is not None:
                break
            yield
        yield from self.Wait(3.0, "the window draws")
        self.Move((SWITCH_NEUTRAL[0] - 40, SWITCH_NEUTRAL[1] - 40))
        self.Move(SWITCH_NEUTRAL)
        window = mapped[0]
        frame = {
            "x": window["x"] - self.border,
            "y": window["y"] - 32 - self.border,
            "w": window["w"] + 2 * self.border,
            "h": window["h"] + 32 + 2 * self.border,
        }
        box, items = SwitcherPlaces([frame], self.width, self.height)
        item = items[0]
        thumb = ThumbSize(frame["w"], frame["h"])
        thumb_box = (
            item[0] + 10 + (item[2] - 20 - thumb[0]) // 2,
            item[1] + 10,
            thumb[0],
            thumb[1],
        )
        below = (box[0] + 20, box[1] + box[3] + 4, box[2] - 40, 24)
        if frame["y"] + frame["h"] >= below[1]:
            self.failure = "the window reaches the switcher's shadow"
            return
        closed = self.Capture("before the switcher")
        self.SuperHold()
        self.SwitchTab()
        yield from self.Wait(4.0, "the switcher's thumbnail draws")
        shown = self.Capture("with the switcher")
        if closed is None or shown is None:
            return
        if not self.Differs(closed, shown, below):
            self.failure = "the switcher's shadow is not on the screen"
            return
        colours = {
            PixelAt(shown, x, y, self.width)
            for y in range(thumb_box[1] + 12, thumb_box[1] + thumb_box[3])
            for x in range(thumb_box[0], thumb_box[0] + thumb_box[2])
        }
        if len(colours) < 8:
            self.failure = (
                f"the thumbnail of the window that draws all the time has "
                f"{len(colours)} colours, it is not a picture"
            )
            return
        self.Tap("esc")
        yield from self.Wait(1.5, "the switcher cancelled")
        gone = self.Capture("after Escape")
        self.SuperRelease()
        if gone is None:
            return
        if self.Differs(closed, gone, below):
            self.failure = "the switcher's shadow is still on the screen"
            return

    def OverviewOpened(self, mark, what, count=None):
        """Waits (a generator) for the scene with the overview open, listing
        `count` windows when it is given."""
        scene = yield from self.Until(
            mark,
            what,
            lambda s: (
                s.overview is not None
                and (count is None or len(s.overview["windows"]) == count)
            ),
        )
        return scene

    def OverviewNumbers(self, scene, workspace=1):
        """The numbers of the windows of the workspace, which the overview
        lists in the order they were mapped."""
        return sorted(
            frame["number"]
            for frame in scene.frames
            if frame["workspace"] == workspace
        )

    def RunOverview(self, ready, windows):
        """Design 1.8, I14, tests T21 and T22 (A7a). Three windows, the lowest
        of which ends itself when the pointer enters it: Super+O opens the
        overview over their numbers and its picture is guirender's; a pointer
        over it enters no window and a press on it goes nowhere; Escape and a
        second Super+O close it; Alt+F2 closes it; Super+Tab replaces it with
        the switcher; a digit shows another workspace's (empty) grid. No client
        hears a key or a press of it. A second run, with four windows and
        every transition held at 60 ms, holds the overview's fade halfway and
        ends as the scene file's picture."""
        if windows == MANY_WINDOWS:
            yield from self.RunOverviewMany(ready, windows)
            return
        found = yield from self.Windows(ready, windows)
        if self.failure is not None or found is None:
            return
        titles = [window[0] for window in windows]
        first_mark = len(self.out)
        mark0 = ready.end()
        self.Move((SWITCH_NEUTRAL[0] - 40, SWITCH_NEUTRAL[1] - 40))
        self.Move(SWITCH_NEUTRAL)
        scene = self.SceneOf(mark0)
        if scene is None:
            self.failure = "no scene after the windows mapped"
            return
        numbers = self.OverviewNumbers(scene)
        if len(numbers) != len(titles):
            self.failure = f"the scene has windows {numbers}, not {titles}"
            return

        # Super+O: the grid lists the windows in the order they were mapped.
        mark = len(self.out)
        self.SuperKey("o")
        scene = yield from self.OverviewOpened(mark, "the overview open")
        overview = scene.overview
        if (
            overview["windows"] != numbers
            or overview["scroll"] != 0
            or overview["strip"] != 0
            or overview["workspaces"] != 4
        ):
            self.failure = f"the overview is {overview}, not {numbers}"
            return
        self.Look("with the overview of three windows", self.last_pointer)
        if self.failure is not None:
            return

        # The pointer over the panel enters no window and a press on the hint
        # goes nowhere: `sd` ends itself when the pointer enters it.
        sd = self.Frame(scene, "sd")
        point = (sd["x"] + sd["w"] // 2, sd["y"] + sd["h"] // 2)
        mark = len(self.out)
        self.Move(point)
        self.Click((self.width // 2, self.height - 8))
        yield from self.Wait(1.5, "the pointer over the overview")
        if UNMAPPED.search(self.out, mark) is not None:
            self.failure = "a window ended under the pointer over the overview"
            return
        scene = self.SceneOf(mark0)
        if scene is None or scene.overview is None:
            self.failure = "a press on the overview's hint closed it"
            return
        self.Move(SWITCH_NEUTRAL)

        # Escape closes it, and the screen is the one it was before.
        mark = len(self.out)
        self.Tap("esc")
        scene = yield from self.Until(
            mark, "the overview closed", lambda s: s.overview is None
        )
        self.Look("after Escape", self.last_pointer)
        if self.failure is not None:
            return

        # Super+O again closes it.
        mark = len(self.out)
        self.SuperKey("o")
        yield from self.OverviewOpened(mark, "the overview open again")
        mark = len(self.out)
        self.SuperKey("o")
        scene = yield from self.Until(
            mark,
            "the overview closed by Super+O",
            lambda s: s.overview is None,
        )
        self.Look("after Super+O", self.last_pointer)
        if self.failure is not None:
            return

        # Hidden closes it: the console is left with the overview open.
        mark = len(self.out)
        self.SuperKey("o")
        yield from self.OverviewOpened(mark, "the overview open")
        before = self.Capture("the overview before Alt+F2")
        self.Tap("alt", "f2")
        failure = self.Dump(
            lambda pixels: (
                None
                if pixels != before
                else "the desktop is still on the screen"
            ),
            SWITCH_SECONDS,
        )
        if failure is not None:
            self.failure = f"Alt+F2: {failure}"
            return
        time.sleep(SETTLE_SECONDS)
        mark = len(self.out)
        self.Tap("alt", "f1")
        scene = yield from self.Until(
            mark, "the overview closed by Hidden", lambda s: s.overview is None
        )
        self.Look("after Alt+F2 and Alt+F1", self.last_pointer)
        if self.failure is not None:
            return

        # Super+Tab: the switcher replaces it.
        mark = len(self.out)
        self.SuperKey("o")
        yield from self.OverviewOpened(mark, "the overview open")
        mark = len(self.out)
        self.SuperHold()
        self.SwitchTab()
        scene = yield from self.Until(
            mark,
            "the switcher over the overview",
            lambda s: s.switcher is not None and s.overview is None,
        )
        self.Look("with the switcher after the overview", self.last_pointer)
        mark = len(self.out)
        self.Tap("esc")
        scene = yield from self.Until(
            mark, "the switcher cancelled", lambda s: s.switcher is None
        )
        self.SuperRelease()
        if self.failure is not None:
            return

        # A digit shows another workspace, and the grid follows.
        mark = len(self.out)
        self.SuperKey("o")
        yield from self.OverviewOpened(mark, "the overview open")
        mark = len(self.out)
        self.ControlKey("4")
        scene = yield from self.Until(
            mark,
            "the overview of workspace 4",
            lambda s: (
                s.overview is not None
                and b"workspace 4\n" in s.text
                and s.overview["windows"] == []
            ),
        )
        self.Look("with the overview of an empty workspace", self.last_pointer)
        mark = len(self.out)
        self.ControlKey("1")
        scene = yield from self.Until(
            mark,
            "the overview of workspace 1",
            lambda s: (
                s.overview is not None
                and b"workspace 1\n" in s.text
                and s.overview["windows"] == numbers
            ),
        )
        self.Look("with the overview of workspace 1", self.last_pointer)
        yield from self.OverviewPointer(numbers, mark0)
        if self.failure is not None:
            return
        mark = len(self.out)
        self.Tap("esc")
        scene = yield from self.Until(
            mark, "the overview closed", lambda s: s.overview is None
        )
        self.Look("with the overview closed", self.last_pointer)
        self.Silent(
            titles,
            OVERVIEW_KEYS + DIGIT_KEYS + ("pointer button",),
            first_mark,
            "the overview",
        )

    def OverviewPlaces(self, scene):
        """The strip's minis and the grid's items of the scene's overview."""
        frames = {frame["number"]: frame for frame in scene.frames}
        sizes = [
            (frames[number]["w"], frames[number]["h"])
            for number in scene.overview["windows"]
        ]
        return (
            OverviewStrip(
                self.width, self.height, scene.overview["workspaces"]
            ),
            OverviewItems(self.width, self.height, sizes),
        )

    def OverviewAt(self, mark, what, pixel, **marks):
        """Moves the pointer to the pixel and waits (a generator) for the
        scene to name what it is on and what the keyboard is on."""

        def Named(scene):
            return scene.overview is not None and all(
                scene.overview[name] == value for name, value in marks.items()
            )

        self.Move(pixel)
        scene = yield from self.Until(mark, what, Named)
        return scene

    def OverviewPointer(self, numbers, mark0):
        """Design 1.8 (A7b), I9, I10, test T22, over the open overview of the
        three windows: hover marks an item, its x, a mini and Add; Tab and
        Shift+Tab move the keyboard's mark; a drag of an item to workspace 2
        and back, with the thumbnail under the pointer; Add; the x closes one
        window through its client; a click on an item goes to the window; a
        click on the background closes the overview. The pictures are
        guirender's."""
        # The windows' own titles, by number, for what the scene says last.
        scene = self.SceneOf(mark0)
        minis, items = self.OverviewPlaces(scene)
        centre = lambda r: (r[0] + r[2] // 2, r[1] + r[3] // 2)  # noqa: E731
        first, second, third = numbers
        # Clear of every item at both screen sizes: above the block of items,
        # which is centred in the main area.
        background = (self.width // 2, RESERVE[0] + minis[0][3] + 43 + 16 + 30)

        # A hover that is where the pointer rested prints no new scene, so
        # these wait for the last scene since the windows mapped.
        mark = mark0
        yield from self.OverviewAt(
            mark, "an item hovered", items[1]["centre"], hover=f"w{second}"
        )
        self.Look("with an item hovered", items[1]["centre"])
        yield from self.OverviewAt(
            mark, "its x hovered", items[1]["close"], hover=f"x{second}"
        )
        self.Look("with an x hovered", items[1]["close"])
        yield from self.OverviewAt(
            mark, "a mini hovered", centre(minis[2]), hover="s3"
        )
        self.Look("with a mini hovered", centre(minis[2]))
        yield from self.OverviewAt(
            mark, "Add hovered", centre(minis[-1]), hover="a"
        )
        self.Look("with Add hovered", centre(minis[-1]))
        yield from self.OverviewAt(
            mark, "nothing hovered", background, hover=None
        )
        if self.failure is not None:
            return

        # Tab starts at the first workspace and Shift+Tab at the last item.
        mark = len(self.out)
        self.Tap("tab")
        yield from self.Until(
            mark,
            "the first mini focused",
            lambda s: s.overview["focus"] == "s1",
        )
        self.Look("with the first mini focused", background)
        mark = len(self.out)
        self.Tap("shift", "tab")
        yield from self.Until(
            mark,
            "the keyboard back on the last item",
            lambda s: s.overview["focus"] == f"w{third}",
        )
        self.Look("with the last item focused", background)
        if self.failure is not None:
            return

        # A drag of the second item onto workspace 2: the thumbnail follows
        # the pointer, the mini under it is marked, the release sends the
        # window there and the overview stays.
        start = items[1]["centre"]
        self.Move(start)
        mark = len(self.out)
        self.Hold(start)
        lifted = (start[0] + 30, start[1] + 30)
        self.Move(lifted)
        yield from self.Until(
            mark,
            "the thumbnail lifted",
            lambda s: (
                s.overview["drag"] == f"{second},{lifted[0]},{lifted[1]}"
            ),
        )
        self.Look("with a thumbnail dragged", lifted + ("grabbing",))
        over = centre(minis[1])
        self.Move(over)
        yield from self.Until(
            mark,
            "the thumbnail over workspace 2",
            lambda s: s.overview["drag"] == f"{second},{over[0]},{over[1]}",
        )
        self.Look("with the drop on workspace 2", over + ("grabbing",))
        if self.failure is not None:
            return
        mark = len(self.out)
        self.Drop()
        scene = yield from self.Until(
            mark,
            "the window on workspace 2",
            lambda s: (
                s.overview["drag"] is None
                and s.overview["windows"] == [first, third]
            ),
        )
        moved = [f for f in scene.frames if f["number"] == second]
        if not moved or moved[0]["workspace"] != 2:
            self.failure = f"the dragged window is {moved}, not on workspace 2"
            return
        self.Look("after the drop", over)
        if self.failure is not None:
            return

        # Workspace 2 holds it; a drag of the same item onto workspace 1 (the
        # current one's mini is a drop too, but a release there moves nothing
        # when it is the window's own) brings it back.
        mark = len(self.out)
        self.Click(centre(minis[1]))
        yield from self.Until(
            mark,
            "workspace 2 shown",
            lambda s: (
                b"workspace 2\n" in s.text
                and s.overview["windows"] == [second]
            ),
        )
        self.Look("with the overview of workspace 2", centre(minis[1]))
        _, items = self.OverviewPlaces(self.SceneOf(mark0))
        start = items[0]["centre"]
        self.Move(start)
        mark = len(self.out)
        self.Hold(start)
        back = centre(minis[0])
        self.Move((start[0], start[1] + 30))
        self.Move(back)
        yield from self.Until(
            mark,
            "the thumbnail over workspace 1",
            lambda s: s.overview["drag"] == f"{second},{back[0]},{back[1]}",
        )
        mark = len(self.out)
        self.Drop()
        yield from self.Until(
            mark,
            "the window back on workspace 1",
            lambda s: (
                s.overview["windows"] == [] and s.overview["drag"] is None
            ),
        )
        mark = len(self.out)
        self.Click(centre(minis[0]))
        scene = yield from self.Until(
            mark,
            "workspace 1 shown",
            lambda s: (
                b"workspace 1\n" in s.text
                and sorted(s.overview["windows"]) == sorted(numbers)
            ),
        )
        minis, items = self.OverviewPlaces(scene)
        self.Look("with all three windows back", centre(minis[0]))
        if self.failure is not None:
            return

        # Add: a fifth workspace.
        mark = len(self.out)
        clicked = centre(minis[-1])
        self.Click(clicked)
        scene = yield from self.Until(
            mark, "a fifth workspace", lambda s: s.overview["workspaces"] == 5
        )
        minis, items = self.OverviewPlaces(scene)
        self.Look("with a fifth workspace", clicked)
        if self.failure is not None:
            return

        # The x of the last item asks that window's client to close; the
        # window goes when the client does, and the grid is laid out again.
        victim = scene.overview["windows"][-1]
        mark = len(self.out)
        clicked = items[-1]["close"]
        self.Click(clicked)
        wanted = f"compositor: window {victim} close requested".encode()
        self.stage = "the x pressed on the last item"
        while wanted not in self.out[mark:]:
            yield
        scene = yield from self.Until(
            mark,
            "the window closed by its client",
            lambda s: victim not in s.overview["windows"],
        )
        if len(scene.overview["windows"]) != 2:
            self.failure = f"after the x: {scene.overview['windows']}"
            return
        minis, items = self.OverviewPlaces(scene)
        self.Look("after the x", clicked)
        if self.failure is not None:
            return

        # A click on an item goes to its window and closes the overview.
        target = scene.overview["windows"][1]
        mark = len(self.out)
        self.Click(items[1]["centre"])
        scene = yield from self.Until(
            mark,
            "the overview closed by a click",
            lambda s: s.overview is None,
        )
        if not scene.frames or scene.frames[-1]["number"] != target:
            self.failure = f"after the click the top window is not {target}"
            return
        self.Move(SWITCH_NEUTRAL)
        self.Look("after the click on an item", SWITCH_NEUTRAL)
        if self.failure is not None:
            return

        # A click on the background closes it too; the focus stays.
        mark = len(self.out)
        self.SuperKey("o")
        yield from self.OverviewOpened(mark, "the overview open again")
        mark = len(self.out)
        self.Click(background)
        scene = yield from self.Until(
            mark,
            "the overview closed by the background",
            lambda s: s.overview is None,
        )
        if scene.frames[-1]["number"] != target:
            self.failure = "the focus changed with the background's click"
            return
        mark = len(self.out)
        self.SuperKey("o")
        yield from self.OverviewOpened(mark, "the overview open for Escape")

    def RunOverviewMany(self, ready, windows):
        """Four windows, every transition held at 60 ms: the overview's fade
        stands halfway (neither the windows alone nor the final picture) and
        ends as the scene file's picture, with all eight listed."""
        self.stage = "the windows map and their opens are held"
        while True:
            mapped, after = self.Mapped(self.out, ready, windows)
            if self.failure is not None:
                return
            if mapped is not None and all(
                self.out.find(f"compositor: held {name}".encode(), after) >= 0
                for name in ("open", "working")
            ):
                break
            yield
        self.Move((SWITCH_NEUTRAL[0] - 40, SWITCH_NEUTRAL[1] - 40))
        self.Move(SWITCH_NEUTRAL)
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.Quiet(mark, "the opens ended")
        numbers = self.OverviewNumbers(scene)
        if len(numbers) != len(windows):
            self.failure = f"the scene has windows {numbers}"
            return
        self.Look("after the opens ended", self.last_pointer)
        if self.failure is not None:
            return
        bare = self.Capture("the windows")
        mark = len(self.out)
        self.SuperKey("o")
        yield from self.Held("overview", mark)
        held = self.Capture("the overview held")
        if bare is None or held is None:
            return
        panel = (0, RESERVE[0], self.width, self.height - RESERVE[0])
        if not self.Differs(bare, held, panel):
            self.failure = "nothing of the overview is shown held"
            return
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.OverviewOpened(
            mark, "the overview ended", len(windows)
        )
        if scene.overview["windows"] != numbers or scene.overview["scroll"]:
            self.failure = f"the overview is {scene.overview}, not {numbers}"
            return
        self.Look("with the overview of four windows", self.last_pointer)
        if self.failure is not None:
            return
        final = self.Capture("the overview, final")
        if final is None or not self.Differs(held, final, panel):
            self.failure = "the held picture is the final one"
            return
        mark = len(self.out)
        self.Tap("esc")
        yield from self.Held("overview", mark)
        mark = len(self.out)
        self.Tap("ctrl", "alt", "end")
        scene = yield from self.Until(
            mark, "the overview closed", lambda s: s.overview is None
        )
        self.Look("with the overview closed", self.last_pointer)
        self.PointerShapes(scene)

    def PointerShapes(self, scene):
        """Design 1.2, 'Pointer shapes': over the content of the window that
        asked for the text pointer the screen shows it (guirender's `text`),
        over its title bar and off every window the arrow."""
        index = next(
            (
                number
                for number, frame in enumerate(scene.frames)
                if frame["w"] - 2 * self.border == TEXT_SIZE[0]
                and frame["h"] - 32 - 2 * self.border == TEXT_SIZE[1]
            ),
            None,
        )
        if index is None:
            self.failure = "no window of the text pointer's size"
            return
        frame = scene.frames[index]
        above = [
            (f["x"], f["y"], f["w"], f["h"]) for f in scene.frames[index + 1 :]
        ]

        def Clear(x, y):
            return not any(
                ox <= x < ox + ow and oy <= y < oy + oh
                for ox, oy, ow, oh in above
            )

        content = next(
            (
                (x, y)
                for y in range(frame["y"] + 40, frame["y"] + frame["h"] - 4, 4)
                for x in range(frame["x"] + 4, frame["x"] + frame["w"] - 4, 4)
                if Clear(x, y)
            ),
            None,
        )
        title = self.TitlePoint(frame)
        if content is None or not Clear(*title):
            self.failure = "no clear point on the window of the text pointer"
            return
        self.Move(content)
        self.Look("with the text pointer over its window", content + ("text",))
        if self.failure is not None:
            return
        self.Move(title)
        self.Look("with the arrow over its title bar", title)
        if self.failure is not None:
            return
        self.Move(content)
        self.Move(SWITCH_NEUTRAL)
        self.Look("with the arrow off the windows", SWITCH_NEUTRAL)

    def RunForceQuit(self, ready, windows):
        border = self.border
        layout = self.layout
        found = yield from self.Windows(ready, windows)
        if self.failure is not None or found is None:
            return
        titles = [window["title"] for window in found[0]]
        hung = "hang"
        other = next(title for title in titles if title != hung)
        mark0 = ready.end()
        self.Move(NEUTRAL)
        scene = self.SceneOf(mark0)
        mark = len(self.out)
        self.Click(self.TitlePoint(self.Frame(scene, hung)))
        scene = yield from self.Until(
            mark, f"{hung} focused", lambda s: self.Focused(s, hung)
        )
        top = self.Frame(scene, hung)
        # The menu of a silent client shows Force Quit: wait for it to, not
        # for a time (design T10).
        shown = None
        started = time.monotonic()
        self.stage = "the menu of the hung window shows Force Quit"
        while time.monotonic() - started < FORCE_QUIT_SECONDS:
            mark = len(self.out)
            self.SuperKey("f5")
            scene = yield from self.Until(
                mark, "the menu open", lambda s: s.menu is not None
            )
            if scene.menu["force_quit"]:
                shown = scene
                break
            mark = len(self.out)
            self.Tap("esc")
            scene = yield from self.Until(
                mark, "the menu closed", lambda s: s.menu is None
            )
            time.sleep(1.0)
        if shown is None:
            self.failure = (
                f"the menu of {hung} never showed Force Quit in "
                f"{FORCE_QUIT_SECONDS} s"
            )
            return
        last = len(MenuRows(shown.menu["workspaces"], True)) - 1
        if shown.menu["selected"] != 0:
            self.failure = f"the menu opened by Super+F5 selected {shown.menu}"
            return
        self.Look("with Force Quit in the menu", self.last_pointer)
        mark = len(self.out)
        self.Tap("esc")
        scene = yield from self.Until(
            mark, "the menu closed", lambda s: s.menu is None
        )

        # Close on a client that is not answering leaves its window: the
        # request waits for the answer.
        mark = len(self.out)
        self.Click(Centre(ButtonBox(top, "close", layout, border)))
        # The compositor says the press asked for a close, which is the proof
        # that it happened; then the window is given two seconds to go, and
        # must not.
        wanted = f"compositor: window {top['number']} close requested".encode()
        self.stage = "the Close press on the hung window"
        while wanted not in self.out[mark:]:
            yield
        patience = time.monotonic() + 2.0
        while time.monotonic() < patience:
            yield
        scene = self.SceneOf(mark0)
        if sorted(f["title"] for f in scene.frames) != sorted(titles):
            self.failure = (
                f"after Close on {hung}: {[f['title'] for f in scene.frames]}"
            )
            return
        if UNMAPPED.search(self.out, mark) is not None:
            self.failure = f"the window of {hung} went with its Close pressed"
            return

        # Force Quit, by the menu button and its last row.
        mark = len(self.out)
        self.Click(Centre(ButtonBox(top, "menu", layout, border)))
        scene = yield from self.Until(
            mark,
            "the menu open by click",
            lambda s: s.menu is not None and s.menu["force_quit"],
        )
        mark = len(self.out)
        self.Click(RowCentre(scene.menu, last))
        self.stage = "the hung window ended"
        while True:
            gone = UNMAPPED.search(self.out, mark)
            killed = FORCE_QUIT_LINE.search(self.out, mark)
            ended = []
            if gone is not None and killed is not None:
                process = int(killed.group(1))
                ended = [
                    line
                    for line in PROCESS_ENDED.finditer(self.out, mark)
                    if int(line.group(1)) == process
                ]
            if ended:
                break
            yield
        if ended[0].group(2) != b"9":
            self.failure = (
                f"process {process} ended as {ended[0].group(0)!r}, not by "
                "signal 9"
            )
            return
        # It is the one process that ended: the other client was not touched.
        others = [
            line
            for line in PROCESS_ENDED.finditer(self.out, ready.end())
            if int(line.group(1)) != process
        ]
        if others:
            self.failure = f"another process ended: {others[0].group(0)!r}"
            return
        scene = yield from self.Until(
            gone.end(),
            f"{other} alone and focused",
            lambda s: (
                [f["title"] for f in s.frames] == [other]
                and "focused" in s.frames[0]["flags"]
                and s.menu is None
            ),
        )
        self.Look(f"after Force Quit of {hung}", self.last_pointer)
        reports = self.Reports(self.out, other, ready.end())
        if "close" in reports or any(
            report.startswith("disconnected") for report in reports
        ):
            self.failure = f"the other client heard {reports}"
            return
        self.stage = "the resources after Force Quit"
        while True:
            found = RESOURCES.search(self.out, gone.end())
            if found is not None and int(found.group(1)) == 1:
                break
            yield

    # Robustness (design 7, T23)

    def Shell(self, line):
        """Types one line into the shell the compositor started, once it
        shows a prompt that came after the last line typed. Another client's
        output can take a prompt off the start of its line, which is then not
        seen: an empty line, after a pause, asks for another."""
        self.stage = f"a prompt for '{line}'"
        waited = time.monotonic()
        while True:
            count = len(SHELL_PROMPT.findall(self.out, self.prompt_from))
            if count > self.typed:
                break
            if time.monotonic() - waited > PROMPT_NUDGE_SECONDS:
                self.Type(b"\n")
                waited = time.monotonic()
            yield
        self.Type(line.encode() + b"\n")
        self.typed = count

    def Said(self, mode, pattern, since):
        """The first line `hostile <mode>: <pattern>` after `since`."""
        return re.compile(
            rb"hostile " + mode.encode() + rb": " + pattern + rb"\r?\n"
        ).search(self.out, since)

    def Pump(self):
        """In the held run a window that maps is owed no Frame until its open
        ends, and the modes wait for one window after another: Ctrl+Alt+End
        every half second lets each of them on, after the compositor held its
        open and the client has run on in it."""
        if (
            self.pump
            and time.monotonic() - self.pumped > PUMP_SECONDS
            # The compositor reports a held transition once it has held it
            # for its 60 ms, and an end before that leaves no line.
            and (
                self.pump_after is None
                or self.out.find(b"compositor: held ", self.pump_after) >= 0
            )
        ):
            self.Tap("ctrl", "alt", "end")
            self.pumped = time.monotonic()

    def WaitSaid(self, mode, pattern, since, what):
        self.stage = what
        while True:
            found = self.Said(mode, pattern, since)
            if found is not None:
                return found
            self.Pump()
            yield

    def Resources(self, since):
        """The resources lines after `since`, as (clients, objects, fds,
        shared, gone)."""
        return [
            tuple(int(group) for group in found.groups())
            for found in ROBUST_RESOURCES.finditer(self.out, since)
        ]

    def BackToBase(self, since, what, gone=0):
        """Waits (a generator) for a resources line after `since` with the
        probe's clients alone and the objects, descriptors and Shared the
        run began with, once at least `gone` connections have ended."""
        self.stage = f"the resources after {what}"
        deadline = time.monotonic() + RESOURCES_SECONDS
        while True:
            seen = None
            for line in self.Resources(since):
                if line[0] == self.base_clients and line[4] >= gone:
                    seen = line
                    if line[1:4] == self.base:
                        return line
            if time.monotonic() > deadline:
                has = (
                    "no resources line of its own clients"
                    if seen is None
                    else f"objects, fds, shared {seen[1:4]}"
                )
                self.failure = (
                    f"after {what} the compositor has {has} where "
                    f"{self.base} were expected"
                )
                return None
            yield

    def RaiseProbe(self, title, ready):
        scene = self.SceneOf(ready.end())
        if self.Focused(scene, title):
            return scene
        mark = len(self.out)
        self.Click(self.TitlePoint(self.Frame(scene, title)))
        scene = yield from self.Until(
            mark, f"{title} raised", lambda s: self.Focused(s, title)
        )
        return scene

    def MoveAway(self, title, ready):
        """The probe goes far from the cascade, where the windows of the
        modes map: a window covered by another and not shown by a view is
        owed no Frame, and the modes wait for one."""
        scene = yield from self.RaiseProbe(title, ready)
        frame = self.Frame(scene, title)
        point = self.TitlePoint(frame)
        self.Hold(point)
        mark = len(self.out)
        self.Move((point[0] + DRAG_FAR[0], point[1] + DRAG_FAR[1]))
        yield from self.Until(
            mark,
            "the probe moved away",
            lambda s: self.Frame(s, title)["x"] == frame["x"] + DRAG_FAR[0],
        )
        self.Drop()
        yield from self.Wait(1.0, "the probe let go")

    def ModeCrash(self, how):
        mark = len(self.out)
        yield from self.Shell(
            "wintest --crash" + (" kill" if how == "kill" else "") + " &"
        )
        yield from self.WaitSaid(
            "crash", rb"window up, dying.*", mark, "the client to be mid-draw"
        )
        return 1

    def ModeLieSize(self):
        mark = len(self.out)
        yield from self.Shell("wintest --lie-size &")
        found = yield from self.WaitSaid(
            "lie-size", rb"(\d+) checks, (\d+) failed", mark, "lie-size"
        )
        if int(found.group(2)) != 0 or int(found.group(1)) < 6:
            self.failure = f"lie-size: {found.group(0).decode().strip()}"
            return 0
        return int(found.group(1)) - 1

    def ModeLieOpaque(self):
        mark = len(self.out)
        yield from self.Shell("wintest --lie-opaque &")
        yield from self.WaitSaid(
            "lie-opaque", rb"[a-z]+: presented.*", mark, "the lying window"
        )
        yield from self.Wait(1.0, "the lying window drawn")
        yield from self.Shell("echo go > /tmp/hostile-lie-opaque.go")
        yield from self.WaitSaid(
            "lie-opaque", rb"[a-z]+: leaving.*", mark, "the lying client"
        )
        return 1

    def ModeHang(self):
        mark = len(self.out)
        yield from self.Shell("wintest --hang &")
        yield from self.WaitSaid(
            "hang",
            rb"\d+ s without an answer",
            mark,
            "seven seconds without an answer",
        )
        yield from self.Shell("echo go > /tmp/hostile-hang.go")
        yield from self.WaitSaid(
            "hang",
            rb"motion after the answer: (?:yes|no)",
            mark,
            "the silent client to leave",
        )
        return 1

    def ModeBadMessage(self):
        mark = len(self.out)
        yield from self.Shell("wintest --bad-message all &")
        self.stage = "every kind of bad message"
        deadline = time.monotonic() + 120
        while True:
            found = self.Said(
                "bad-message", rb"(\d+) kinds, (\d+) failed", mark
            )
            if found is not None:
                break
            if time.monotonic() > deadline:
                self.failure = "bad-message: no summary within 120 s"
                return 0
            self.Pump()
            yield
        if int(found.group(2)) != 0 or int(found.group(1)) < 40:
            self.failure = f"bad-message: {found.group(0).decode().strip()}"
            return 0
        return int(found.group(1))

    def ModeMany(self):
        mark = len(self.out)
        yield from self.Shell(f"wintest --many {MANY_ROBUST} &")
        found = yield from self.WaitSaid(
            "many", rb"(\d+) accepted, (\d+) refused.*", mark, "the windows"
        )
        if int(found.group(1)) != MANY_ROBUST or int(found.group(2)) != 0:
            self.failure = f"many: {found.group(0).decode().strip()}"
            return 0
        yield from self.Shell("echo go > /tmp/hostile-many.go")
        yield from self.WaitSaid(
            "many", rb"\d+ of \d+ still connected.*", mark, "the release"
        )
        return MANY_ROBUST

    def Modes(self):
        """Name, the mode, and whether it maps a window (whose open the held
        run holds)."""
        return (
            ("crash by a fault", lambda: self.ModeCrash("fault"), True),
            ("crash by SIGKILL", lambda: self.ModeCrash("kill"), True),
            ("lie-size", self.ModeLieSize, True),
            ("lie-opaque", self.ModeLieOpaque, True),
            ("many", self.ModeMany, True),
            ("hang", self.ModeHang, True),
            ("bad-message", self.ModeBadMessage, False),
        )

    def StartActivity(self, activity, title, ready):
        """Begins the activity the modes run under; returns what
        ActivityAlive and EndActivity need."""
        scene = yield from self.RaiseProbe(title, ready)
        frame = self.Frame(scene, title)
        if activity == "drag":
            # Far from the cascade: a window that maps during a grab goes
            # below the focused one, and one that is covered is owed no frame.
            point = self.TitlePoint(frame)
            self.Hold(point)
            mark = len(self.out)
            self.Move((point[0] + DRAG_FAR[0], point[1] + DRAG_FAR[1]))
            yield from self.Until(
                mark,
                "the window dragged away",
                lambda s: (
                    self.Frame(s, title)["x"] == frame["x"] + DRAG_FAR[0]
                ),
            )
            return {"point": point, "x": frame["x"] + DRAG_FAR[0]}
        if activity == "switcher":
            mark = len(self.out)
            self.SuperHold()
            self.SwitchTab()
            yield from self.Opened(mark, "the switcher open")
            return {}
        if activity == "overview":
            mark = len(self.out)
            self.SuperKey("o")
            yield from self.Until(
                mark, "the overview open", lambda s: s.overview is not None
            )
            return {}
        return {}

    def ActivityAlive(self, activity, title, state, what):
        """The activity is still what it was after a mode ran under it."""
        if activity == "drag":
            point = state["point"]
            mark = len(self.out)
            self.Move((point[0] + DRAG_FAR[0] + 40, point[1] + DRAG_FAR[1]))
            yield from self.Until(
                mark,
                f"the drag still following the pointer after {what}",
                lambda s: self.Frame(s, title)["x"] == state["x"] + 40,
            )
        elif activity == "switcher":
            scene = self.SceneOf(0)
            if scene is None or scene.switcher is None:
                self.failure = f"the switcher ended with {what}"
        elif activity == "overview":
            scene = self.SceneOf(0)
            if scene is None or scene.overview is None:
                self.failure = f"the overview ended with {what}"
        elif state["maps"] and (
            self.out.find(b"compositor: held ", state["since"]) < 0
        ):
            self.failure = f"no transition was held during {what}"

    def EndActivity(self, activity, title, state):
        mark = len(self.out)
        if activity == "drag":
            self.Move(state["point"])
            self.Drop()
            yield from self.Quiet(mark, "the drag ended")
        elif activity == "switcher":
            self.Tap("esc")
            self.SuperRelease()
            yield from self.Until(
                mark, "the switcher closed", lambda s: s.switcher is None
            )
        elif activity == "overview":
            self.Tap("esc")
            yield from self.Until(
                mark, "the overview closed", lambda s: s.overview is None
            )
        else:
            # Nothing may be left to end (the pump ended it), so no frame
            # need follow.
            self.Tap("ctrl", "alt", "end")
            yield from self.Wait(1.5, "the held transitions ended")

    def KillsMidResize(self, ready):
        """Design T23: 50 clients killed while a size request waits for them
        (wintest --die-on-resize ends itself at the Configure that asks for a
        size, which Super+Up, the maximize, sends); what the compositor maps
        and holds returns to its values, up to eight at a time."""
        for batch, size in enumerate(KILL_SIZES):
            # The shell frees the slots of the jobs that ended when it runs
            # a command, not before.
            yield from self.Shell("echo reaped")
            mark = len(self.out)
            for _ in range(size):
                yield from self.Shell(
                    "wintest --die-on-resize --size 120x80 &"
                )
            self.stage = f"batch {batch + 1} of {len(KILL_SIZES)} mapped"
            while len(list(MAPPED_ANY.finditer(self.out, mark))) < size:
                yield
            yield from self.Wait(1.0, f"batch {batch + 1} drawn")
            for number in range(size):
                before = len(list(UNMAPPED_ANY.finditer(self.out, mark)))
                self.SuperKey("up")
                self.stage = f"client {number + 1} of batch {batch + 1} killed"
                deadline = time.monotonic() + 15
                while (
                    len(list(UNMAPPED_ANY.finditer(self.out, mark))) == before
                ):
                    if time.monotonic() > deadline:
                        self.failure = (
                            f"the client {number + 1} of batch {batch + 1} "
                            "did not end at its size request"
                        )
                        return
                    yield
                yield from self.Wait(0.3, "the focus moved on")
            self.gone += size
            line = yield from self.BackToBase(
                mark, f"{size} clients killed mid-resize", self.gone
            )
            if line is None:
                return
        self.kills = sum(KILL_SIZES)

    def HiddenDuring(self, what, ready, setup, after):
        """Alt+F2 during an activity: the console leaves the screen, Alt+F1
        brings the desktop back, and `after` sees what is left."""
        yield from setup()
        if self.failure is not None:
            return
        before = self.Capture(f"{what} before Alt+F2")
        self.Tap("alt", "f2")
        failure = self.Dump(
            lambda pixels: (
                None if pixels != before else "the desktop is still shown"
            ),
            SWITCH_SECONDS,
        )
        if failure is not None:
            self.failure = f"Alt+F2 during {what}: {failure}"
            return
        time.sleep(SETTLE_SECONDS)
        mark = len(self.out)
        self.Tap("alt", "f1")
        yield from self.Wait(1.5, f"the desktop back after {what}")
        yield from after(mark)

    def RunHidden(self, ready, title):
        """T4, T23: a grab, a switcher, a size request and a held transition
        end when the console goes; Alt+F1 brings back a desktop on which the
        pointer, the button still down, changes nothing."""
        scene = yield from self.RaiseProbe(title, ready)
        frame = self.Frame(scene, title)
        state = {}

        def Drag():
            point = self.TitlePoint(frame)
            state["point"] = point
            self.Hold(point)
            mark = len(self.out)
            self.Move((point[0] + 40, point[1] + 30))
            scene = yield from self.Until(
                mark,
                "the window dragged",
                lambda s: self.Frame(s, title)["x"] == frame["x"] + 40,
            )
            state["frame"] = self.Frame(scene, title)

        def DragAfter(mark):
            point = state["point"]
            self.Move((point[0] + 120, point[1] + 90))
            yield from self.Wait(2.0, "the pointer moved with the button down")
            scene = self.SceneOf(0)
            if self.Frame(scene, title) != state["frame"]:
                self.failure = (
                    "the window followed the pointer after Alt+F2 ended its "
                    f"drag: {self.Frame(scene, title)} after {state['frame']}"
                )
                return
            self.Drop()
            yield from self.Wait(1.0, "the button released")
            self.Look("after Alt+F2 during a drag", self.last_pointer)

        yield from self.HiddenDuring("a drag", ready, Drag, DragAfter)
        if self.failure is not None:
            return

        scene = yield from self.RaiseProbe(title, ready)
        frame = self.Frame(scene, title)

        def Resize():
            point = HandlePoint(frame, "se")
            state["point"] = point
            self.Hold(point)
            mark = len(self.out)
            self.Move((point[0] + 40, point[1] + 30))
            scene = yield from self.Until(
                mark,
                "the window resized",
                lambda s: self.Frame(s, title)["w"] > frame["w"],
            )
            state["frame"] = self.Frame(scene, title)

        def ResizeAfter(mark):
            point = state["point"]
            self.Move((point[0] + 120, point[1] + 90))
            yield from self.Wait(2.0, "the pointer moved with the button down")
            scene = self.SceneOf(0)
            if self.Frame(scene, title) != state["frame"]:
                self.failure = (
                    "the window followed the pointer after Alt+F2 ended its "
                    f"resize: {self.Frame(scene, title)} after "
                    f"{state['frame']}"
                )
                return
            self.Drop()
            yield from self.Wait(1.0, "the button released")
            self.Look("after Alt+F2 during a resize", self.last_pointer)

        yield from self.HiddenDuring("a resize", ready, Resize, ResizeAfter)
        if self.failure is not None:
            return

        def Switcher():
            self.Move(NEUTRAL)
            mark = len(self.out)
            self.SuperHold()
            self.SwitchTab()
            yield from self.Held("switcher", mark)
            self.Tap("ctrl", "alt", "end")
            yield from self.Opened(mark, "the switcher open")

        def SwitcherAfter(mark):
            self.SuperRelease()
            scene = yield from self.Until(
                mark, "the switcher cancelled", lambda s: s.switcher is None
            )
            if not self.Focused(scene, title):
                self.failure = "Hidden committed the switcher"
                return
            self.Look("after Alt+F2 during the switcher", self.last_pointer)

        yield from self.HiddenDuring(
            "the switcher", ready, Switcher, SwitcherAfter
        )
        if self.failure is not None:
            return

        scene = yield from self.RaiseProbe(title, ready)

        def Flight():
            mark = len(self.out)
            self.SuperKey("m")
            yield from self.Held("flight", mark)

        def FlightAfter(mark):
            yield from self.Wait(0.5, "the desktop after the flight")
            scene = self.SceneOf(0)
            if not self.IsMinimized(scene, title):
                self.failure = "the minimized window is not minimized"
                return
            self.Look("after Alt+F2 during a held flight", self.last_pointer)

        yield from self.HiddenDuring(
            "a held flight", ready, Flight, FlightAfter
        )

    def RunRobust(self, ready, windows):
        """Design 7 and T23: the compositor, with a probe window and a second
        one, runs wintest's robustness modes of M39 T14 (crash, lie-size,
        lie-opaque, many, bad-message) under a title drag, under the switcher,
        under the overview, and (the second run, with every transition held)
        in held transitions; after each the compositor has the probe's
        clients alone and the objects, descriptors and Shared it began with,
        and what the activity showed is still there. The first run kills 50
        clients while a size request waits for them. The second ends a drag,
        a resize, the switcher and a held flight by Alt+F2, and checks that
        the pointer, the button still down, changes nothing after Alt+F1."""
        held = windows[0] == HELD_PROBE
        probe = windows[0][0]
        self.prompt_from = ready.end()
        self.typed = 0
        self.gone = 0
        self.stage = "waiting for the windows to map"
        while True:
            mapped, after = self.Mapped(self.out, ready, windows[:2])
            if self.failure is not None:
                return
            if mapped is not None and (
                all(
                    self.out.find(f"compositor: held {name}".encode(), after)
                    >= 0
                    for name in ("open", "working")
                )
                if held
                else IDLE.search(self.out, after)
            ):
                break
            yield
        if held:
            mark = len(self.out)
            self.Tap("ctrl", "alt", "end")
            yield from self.Quiet(mark, "the opens ended")
        self.Move(NEUTRAL)
        self.stage = "the resources of the windows"
        while True:
            lines = self.Resources(ready.end())
            if lines and lines[-1][0] == 2 and lines[-1][1] >= 2:
                break
            yield
        yield from self.Wait(1.0, "the resources settled")
        lines = self.Resources(ready.end())
        self.base_clients = 2
        self.base = lines[-1][1:4]
        if held:
            # The Working pointer of the windows' opens is over after 500 ms.
            yield from self.Wait(1.5, "the Working pointer over")
        self.Look("with the probe", self.last_pointer)
        if self.failure is not None:
            return
        if not held:
            yield from self.KillsMidResize(ready)
            if self.failure is not None:
                return
            activities = ("drag", "switcher", "overview")
        else:
            activities = ("held",)
        for activity in activities:
            yield from self.RaiseProbe(probe, ready)
            if activity == "switcher":
                yield from self.MoveAway(probe, ready)
            for name, mode, maps in self.Modes():
                started = time.monotonic()
                mark = len(self.out)
                state = yield from self.StartActivity(activity, probe, ready)
                state["since"] = mark
                state["maps"] = maps
                if self.failure is not None:
                    return
                self.pump = activity == "held"
                # A tap at once ends an open before its hold starts.
                self.pumped = time.monotonic()
                self.pump_after = mark if self.pump and maps else None
                connections = yield from mode()
                self.pump = False
                self.pump_after = None
                if self.failure is not None:
                    return
                self.gone += connections
                if activity == "held":
                    yield from self.ActivityAlive(
                        activity, probe, state, f"{name} under the {activity}"
                    )
                    if self.failure is not None:
                        return
                    yield from self.EndActivity(activity, probe, state)
                    if self.failure is not None:
                        return
                    line = yield from self.BackToBase(
                        mark, f"{name} under the {activity}", self.gone
                    )
                else:
                    line = yield from self.BackToBase(
                        mark, f"{name} under the {activity}", self.gone
                    )
                    if line is None:
                        return
                    yield from self.ActivityAlive(
                        activity, probe, state, f"{name} under the {activity}"
                    )
                    if self.failure is not None:
                        return
                    yield from self.EndActivity(activity, probe, state)
                if self.failure is not None or line is None:
                    return
                self.timings.append(
                    f"{activity}/{name} {time.monotonic() - started:.0f} s"
                )
                print(f"wm: robust {self.timings[-1]}", flush=True)
            # The compositor still serves a client, and no window is left.
            mark = len(self.out)
            yield from self.Shell(
                "wintest --title ok --size 100x80 --frames 5 &"
            )
            self.stage = f"the new window after the {activity}"
            self.pump = activity == "held"
            # A tap at once ends an open before its hold starts.
            self.pumped = time.monotonic()
            while OK_DONE.search(self.out, mark) is None:
                self.Pump()
                yield
            if self.pump:
                self.Tap("ctrl", "alt", "end")
            self.pump = False
            self.gone += 1
            line = yield from self.BackToBase(
                mark, f"a new window after the {activity}", self.gone
            )
            if line is None:
                return
        if held:
            yield from self.RunHidden(ready, probe)
            if self.failure is not None:
                return
        yield from self.Shell("exit")

    def OnIdle(self, session, clean_output):
        # Not before the guest has printed anything: QMP is not up yet.
        if self.script is not None:
            self.OnOutput(session, clean_output)

    def OnOutput(self, session, clean_output):
        if self.finished:
            return
        self.session = session
        self.out = clean_output
        try:
            if not self.opened:
                self.OpenScreen()
                self.opened = True
            if self.script is None:
                self.script = self.Main()
            try:
                next(self.script)
            except StopIteration:
                self.finished = True
            elapsed = time.monotonic() - self.stage_since
            if self.failure is None and elapsed > self.stage_limit:
                self.failure = (
                    f"stage '{self.stage_name}' took {elapsed:.0f} s, more "
                    f"than its {self.stage_limit} s"
                )
        except (OSError, RuntimeError, ValueError, json.JSONDecodeError) as e:
            self.failure = f"screendump or QMP failed: {e}"
        if self.failure is not None or self.phase == len(self.runs):
            self.finished = True

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return (
                f"the session ended early while {self.stage} "
                f"({time.monotonic() - self.stage_since:.0f} s into it)"
                f"{result.limit_note}"
            )
        return None
