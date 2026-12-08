import json
import os
import re
import subprocess
import tempfile
import time
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case, SkipCase
from smoke.cases.screen import Difference, ReadPpm, ScreenCase
from smoke.cases.usb_keys import Button
from smoke.cases.usb_tablet import Position
from smoke.qemu import SendQmpCommand
from smoke.script import WaitFor, WaitUntil
from smoke.terminal import SHELL_PROMPT

COMPOSITOR_TIMEOUT_SECONDS = 300
ROOT = Path(__file__).resolve().parents[3]
UNIT_BUILD = ROOT / "build" / "unit-tests-ninja"
GUIRENDER = UNIT_BUILD / "guirender"
SYSTEM = ROOT / "initramfs"
# The wintest clients of the fourth run: title, size, ARGB, extra options. The
# sizes tell them apart in the compositor's log. All die at a click; three
# first leaves a second buffer attached and half a commit behind.
CLIENTS = (
    ("a", 320, 200, False, ""),
    ("b", 240, 160, True, ""),
    ("c", 200, 120, False, " --mid-frame"),
)
KILL_ORDER = ("c", "b", "a")
# The windows of the fifth run (T12, T13), which stay open: title, size, ARGB.
EVENT_CLIENTS = (("p", 320, 200, False), ("q", 240, 160, True))
# The sixth run's window (T25), as large as the screen so that it reaches past
# the output's bottom-right corner, and the popup wintest --popup opens: its
# buffer, and the box inside it that is placed (M41 1.8.1, D14).
POPUP_START = "wintest --title w --size {size} --popup"
POPUP_BUFFER = (160, 100)
POPUP_MARGIN = 8
POPUP_CLAMP = 6
# A click at this offset into a window is on the window itself: the windows
# are placed in a cascade, so a later one starts further right and down.
CLICK_OFFSET = 12


# A second compositor, started by the first: the name is taken, so it must say
# so and exit without touching the screen.
SECOND_COMPOSITOR = "compositor"
SECOND_COMPOSITOR_LINE = b"compositor: another compositor is running"


def StartCommand(title, width, height, argb, extra):
    return (
        f"wintest --title {title} --size {width}x{height}"
        + (" --argb" if argb else "")
        + " --die-on-click"
        + extra
    )


# The theme, whether the run passes --dev, whether it names its theme and the
# programs it starts: the third run has no --dev and no theme, so
# Ctrl+Alt+Backspace must not end it and the theme is the default; the fourth
# and fifth open windows.
WINDOWS_RUN = 3
EVENTS_RUN = 4
POPUP_RUN = 5
RUNS = (
    ("dusk", True, True, ()),
    ("hcl", True, True, ()),
    ("dusk", False, False, ()),
    (
        "dusk",
        True,
        False,
        (SECOND_COMPOSITOR, *(StartCommand(*client) for client in CLIENTS)),
    ),
    (
        "dusk",
        True,
        False,
        tuple(
            f"wintest --title {title} --size {width}x{height}"
            + (" --argb" if argb else "")
            for title, width, height, argb in EVENT_CLIENTS
        ),
    ),
    ("dusk", True, False, (POPUP_START,)),
)
THEMES = tuple(theme for theme, _, _, _ in RUNS)
KEYBOARD_MARKER = "hid-keyboard"
TABLET_MARKER = '"QEMU USB Tablet" hid'
READY = re.compile(rb"^compositor: ready (\d+)x(\d+)\r?\n", re.MULTILINE)
IDLE = re.compile(rb"^compositor: idle after (\d+) frames\r?$", re.MULTILINE)
MAPPED = re.compile(
    rb"^compositor: window (\d+) mapped (-?\d+) (-?\d+) (\d+) (\d+)\r?\n",
    re.MULTILINE,
)
POPUP_MAPPED = re.compile(
    rb"^compositor: popup (\d+) mapped (-?\d+) (-?\d+) (\d+) (\d+)\r?\n",
    re.MULTILINE,
)
UNMAPPED = re.compile(rb"^compositor: window (\d+) unmapped\r?$", re.MULTILINE)
RESOURCES = re.compile(
    rb"^compositor: resources clients (\d+) objects (\d+) fds (\d+) "
    rb"shared (\d+)(?: gone \d+)?\r?\n",
    re.MULTILINE,
)
# What another program printed without its newline may precede a line the
# compositor wrote whole: the scene's lines are found after such text too.
THEME_LINE = re.compile(rb"theme (?:[a-z]+)(?: [a-z]+)?\r?$", re.MULTILINE)
IDLE_ANYWHERE = re.compile(
    rb"compositor: idle after (\d+) frames\r?$", re.MULTILINE
)
SCENE_LINE = re.compile(
    rb"(?:buttons (?:left|right)"
    rb"|reserve \d+,\d+,\d+,\d+"
    rb"|workspace \d+"
    rb"|pointer -?\d+,-?\d+(?:,\w+)?"
    rb"|frame \d+ -?\d+,-?\d+,\d+,\d+ \S+ \d+ \S+ [^\r\n]*"
    rb"|menu \d+ -?\d+,-?\d+ -?\d+ \d+ \d+ (?:-|forcequit)"
    rb"|switcher \d+ \d+ \d+(?:,\d+)*"
    rb"|overview \d+ \d+ \d+ (?:-|\d+(?:,\d+)*)(?: (?:hover|focus|drag)=\S+)*"
    rb"|preview -?\d+,-?\d+,\d+,\d+"
    rb"|layer \d+ \w+ -?\d+,-?\d+,\d+,\d+ -?\d+,-?\d+,\d+,\d+ \S+)\r?$",
    re.MULTILINE,
)
FRAME_LINE = re.compile(
    r"^frame (\d+) (-?\d+),(-?\d+),(\d+),(\d+) (\S+) (\d+) (\S+) (\S+)"
    r"(?: (.*))?$"
)
# The window management's pinned numbers (design M40 1.2, 1.3, D5) at the
# default theme with the buttons on the left and nothing reserved: a window's
# frame is its content grown by 1 px all round and a 32 px title bar, and the
# n-th window of the cascade is at (24 + 26 n, 12 + 22 n).
#
# COMPOSITOR_SCALE (thousandths, default 1000) starts the compositor with
# --scale and takes every one of these through the compositor's own rounding
# (M45 D35: half up, at least 1); buffers and the clicks below stay device
# pixels.
SCALE = int(os.environ.get("COMPOSITOR_SCALE", "1000") or "1000")


def Px(design):
    return max((design * SCALE + 500) // 1000, 1) if design > 0 else 0


BORDER = Px(1)
TITLE_BAR = Px(32)
CASCADE = (Px(24), Px(12))
CASCADE_STEP = (Px(26), Px(22))


def Frame(content_width, content_height, index):
    """The frame the n-th window gets: x, y, width, height."""
    return (
        CASCADE[0] + CASCADE_STEP[0] * index,
        CASCADE[1] + CASCADE_STEP[1] * index,
        content_width + 2 * BORDER,
        content_height + TITLE_BAR + 2 * BORDER,
    )


MINIMUM_FRAME = (Px(138) + 2 * BORDER, Px(33) + 2 * BORDER)


def CascadeFrame(content_width, content_height, index, output):
    """The frame the n-th window gets when the cascade has to be cut to the
    work area (Place, then ClampToArea, with nothing reserved): the frame is
    never smaller than the four buttons, at most the output less 16 and 12,
    and moved in when it would end beyond it."""
    width = max(content_width + 2 * BORDER, MINIMUM_FRAME[0])
    height = max(content_height + TITLE_BAR + 2 * BORDER, MINIMUM_FRAME[1])
    width = min(width, output[0] - Px(16))
    height = min(height, output[1] - Px(12))
    x = CASCADE[0] + CASCADE_STEP[0] * index
    y = CASCADE[1] + CASCADE_STEP[1] * index
    return (
        max(0, min(x, output[0] - width)),
        max(0, min(y, output[1] - height)),
        width,
        height,
    )


def LastScene(clean_output, start=0):
    """The scene file the compositor printed last since `start`: the text from
    the last `theme` line that an `idle` line follows, with the lines that
    belong to a scene (docs/development.md, 'Window management') and nothing
    else, so a line another program printed between them does not matter."""
    for theme in reversed(list(THEME_LINE.finditer(clean_output, start))):
        idle = IDLE_ANYWHERE.search(clean_output, theme.end())
        if idle is None:
            continue
        lines = [theme.group(0)] + [
            found.group(0)
            for found in SCENE_LINE.finditer(
                clean_output, theme.end(), idle.start()
            )
        ]
        return b"\n".join(line.rstrip(b"\r") for line in lines) + b"\n"
    return None


def SceneFrames(scene):
    """The `frame` lines of a scene file, bottom to top, as dictionaries."""
    frames = []
    for line in scene.decode(errors="replace").splitlines():
        found = FRAME_LINE.match(line)
        if found is None:
            continue
        number, x, y, w, h, zone, workspace, flags, app, title = found.groups()
        frames.append(
            {
                "number": int(number),
                "x": int(x),
                "y": int(y),
                "w": int(w),
                "h": int(h),
                "zone": zone,
                "workspace": int(workspace),
                "flags": flags,
                "app": app,
                "title": title or "",
            }
        )
    return frames


def RenderScene(
    directory,
    width,
    height,
    scene,
    pointer,
    popups=(),
    contents=(),
    images=(),
    frame=None,
    scale=SCALE,
):
    """guirender desktop's picture of a scene file the compositor printed, its
    windows drawn with wintest's patterns of their titles (or, for a window
    number in `contents`, with the PPM given as (number, path), which the
    frame cuts to its content rectangle), the pointer at a pixel of the
    harness's own (or none), popups (x, y, w, h, title) above the windows and
    images (x, y, path) of popups above those; `frame` is the drawing of a
    spinner pointer."""
    lines = [
        line
        for line in scene.decode().splitlines()
        if not line.startswith("pointer ")
    ]
    scene_path = Path(directory) / "scene.txt"
    scene_path.write_text("\n".join(lines) + "\n")
    path = Path(directory) / "windows.ppm"
    command = [
        str(GUIRENDER),
        "desktop",
        "--size",
        f"{width}x{height}",
        "--scene",
        str(scene_path),
        "--patterns",
        "--system",
        str(SYSTEM),
        "--out",
        str(path),
    ]
    if scale != 1000:
        command += ["--scale", str(scale)]
    for x, y, w, h, title in popups:
        command += ["--pattern", f"{x},{y},{w},{h},{title},argb"]
    for number, image in contents:
        command += ["--content", f"{number},{image}"]
    for x, y, image in images:
        command += ["--image", f"{x},{y},{image}"]
    if pointer is not None:
        # A shape's name may follow the pixel (the resize pointers).
        command += ["--pointer", ",".join(str(value) for value in pointer)]
    if frame is not None:
        # The spinner's drawing, for the Working pointer.
        command += ["--frame", str(frame)]
    subprocess.run(command, check=True)
    return ReadPpm(path, (width, height))


ABSOLUTE_RANGE = 32767
SWITCH_SECONDS = 5.0
# A key typed in the fifth run (Linux KEY_A) and the Super key's QEMU name.
KEY_A = 30
KEY_LEAVE = "key leave"
# A pixel clear of every window of the fifth run.
NEUTRAL = (800, 600)
SUPER_KEY = "meta_l"
LEFT_BUTTON = 272
# The Super drag moves the pointer this far, in pixels.
DRAG = (100, 60)
SETTLE_SECONDS = 0.5

# Where the tablet is put, in its 0..32767: the middle, two corners (the
# pointer clipped at the edges) and two places inside. The first is not a
# corner because the tablet starts there and a move to where it is reports
# nothing.
PLACES = ((16383, 16383), (0, 0), (32767, 32767), (9000, 22000), (24000, 5000))
# Where the tablet goes while the console is not shown: the pointer is there
# when it comes back, though it did not move meanwhile.
AWAY = (32767, 0)
AWAY_PLACE = len(PLACES)

WALLPAPER = "wallpaper"
MOVE = "move"
AWAY_STEP = "away"
QUIT = "quit"
IGNORED = "ignored"
INTERRUPT = "interrupt"
PLAN = (
    (WALLPAPER, None),
    (MOVE, 0),
    (MOVE, 1),
    (AWAY_STEP, AWAY_PLACE),
    (MOVE, 2),
    (MOVE, 3),
    (MOVE, 4),
    (QUIT, None),
)
PLAN_WITHOUT_DEV = ((WALLPAPER, None), (IGNORED, None), (INTERRUPT, None))
PLAN_AFTER_WINDOWS = ((QUIT, None),)


def Pixel(value, side):
    """The pixel the seat puts a tablet value at (M39 design 3.1)."""
    return (value * (side - 1) + 16383) // ABSOLUTE_RANGE


def Robust(value, side):
    """The value nearest to `value` whose neighbours land on the same pixel:
    the tablet's value is within one unit of what QEMU was sent."""
    for shift in range(0, 40):
        for candidate in (value + shift, value - shift):
            if not 0 <= candidate <= ABSOLUTE_RANGE:
                continue
            around = {
                Pixel(max(candidate - 1, 0), side),
                Pixel(candidate, side),
                Pixel(min(candidate + 1, ABSOLUTE_RANGE), side),
            }
            if len(around) == 1:
                return candidate
    raise ValueError(f"no stable tablet value near {value} for {side} pixels")


def TabletFor(pixel, side):
    """A tablet value whose neighbours land on the same pixel."""
    base = round(pixel * ABSOLUTE_RANGE / (side - 1))
    for shift in range(0, 60):
        for candidate in (base + shift, base - shift):
            around = {
                Pixel(min(max(value, 0), ABSOLUTE_RANGE), side)
                for value in (candidate - 1, candidate, candidate + 1)
            }
            if 0 <= candidate <= ABSOLUTE_RANGE and around == {pixel}:
                return candidate
    raise ValueError(f"no tablet value for pixel {pixel} of {side}")


def Command(theme, dev, named, starts=()):
    # The serial console takes a line of about 250 characters at most.
    return (
        "compositor --log"
        + (f" --scale {SCALE}" if SCALE != 1000 else "")
        + (" --dev" if dev else "")
        + (f" --theme {theme}" if named else "")
        + "".join(
            f' --start "{start}"' if " " in start else f" --start {start}"
            for start in starts
        )
        + "\n"
    )


class Compositor(ScreenCase, Case):
    """Runs the compositor in dusk and in the light high-contrast theme on a
    USB keyboard and tablet and compares QEMU's screendump byte for byte with
    what guirender desktop, the host build of the same drawing code, writes:
    the wallpaper alone (the pointer stays hidden until the tablet reports),
    then the pointer at five places moved by QMP absolute events, each taken
    after the compositor's `idle` line. Alt+F2 hides the compositor: the
    tablet moves and keys are typed on the other console, none of them stops
    it, and Alt+F1 repaints with the pointer where the tablet is. Ctrl+Alt
    +Backspace ends it and the prompt comes back. A fourth run starts a
    second compositor (the name is taken, so it must say so and leave the
    screen alone) and three wintest clients (--start): their overlapping
    windows, one of them ARGB, must equal guirender desktop's picture of the
    same patterns; a click on a window ends its client (SIGKILL, one of them
    with a second buffer and half a commit pending) and the window must go and
    the screen repaint, the others still drawing; and once every client is
    gone the compositor's mapped objects, open descriptors and Shared must be
    back at their values from before the first. A fifth run keeps two windows
    open (one ARGB): the picture must be guirender's, a click on the lower one
    raises it and only its client hears the pointer, in the window's own
    coordinates, and then the keys, and Super with the left button moves it
    while neither client hears the press or the motion. A sixth run opens
    popups from a window as large as the screen: at its corner and at the
    output's bottom-right corner they must be guirender's picture at the
    place the compositor logs, which must be the one the placement rule
    gives; a press outside ends one and the window never hears it, and Alt+F2
    ends one too."""

    any_screen = True
    serial_input = True
    virtio_keyboard = False
    timeout = COMPOSITOR_TIMEOUT_SECONDS

    def __init__(self, args):
        super().__init__(args)
        self.InitScreen()
        self.references = tempfile.TemporaryDirectory(prefix="fr-")
        self.expected = {}
        self.places = tuple(
            (Robust(x, self.width), Robust(y, self.height))
            for x, y in (*PLACES, AWAY)
        )
        self.session = None
        self.phase = 0
        self.index = 0
        self.sent = False
        self.last_frames = 0
        self.current = None
        self.prompt_from = 0
        self.finished = False
        self.opened = False
        self.win_stage = 0
        self.win_mark = 0
        self.win_sent = False
        self.win_kill = 0
        self.run_done = False
        self.ev_stage = 0
        self.ev_mark = 0
        self.ev_start = None
        self.ev_frames = {}
        self.win_frames = {}
        self.ev_pair = ()
        self.ev_pointer = None
        self.pop_stage = 0
        self.pop_mark = 0
        self.pop_window = None
        self.windows = []
        self.baseline = None
        self.pointer = None

    @property
    def passed(self):
        return (
            f"the compositor's wallpaper and its pointer at five places "
            f"matched guirender desktop byte for byte at "
            f"{self.width}x{self.height} in dusk and the light "
            "high-contrast theme, Alt+F1 repainted with the pointer where the "
            "tablet had been put on the other console, keys there did not "
            "stop it, Ctrl+Alt+Backspace ended it with --dev and not "
            "without, Ctrl+C gave the prompt back, a second compositor found "
            "the name taken, three wintest windows "
            "(one ARGB) overlapped as guirender desktop draws them, each "
            "went with its killed client (one mid-frame) and the screen "
            "repainted right, the compositor's objects, descriptors and "
            "Shared were back at their first values, and in a fifth run a "
            "click raised the lower of two windows, its client alone heard "
            "the pointer in its own coordinates and the keys, and a Super "
            "drag moved it without either client hearing the drag, and in a "
            "sixth run a popup opened at a window's corner and at the "
            "output's bottom-right corner was drawn at the place the "
            "placement rule gives and as guirender draws it, a press "
            "outside ended it without reaching the window, and so did Alt+F2"
        )

    def QemuArguments(self):
        arguments = [
            "-device",
            "qemu-xhci,id=xhci",
            "-device",
            "usb-kbd,bus=xhci.0,id=kbd1",
            "-device",
            "usb-tablet,bus=xhci.0,id=tablet1",
        ]
        if self.args.arch == "x86_64":
            arguments = ["-machine", "pc,i8042=off", *arguments]
        return arguments

    def Render(self, theme, place):
        path = Path(self.references.name) / f"{theme}-{place}.ppm"
        command = [
            str(GUIRENDER),
            "desktop",
            "--size",
            f"{self.width}x{self.height}",
            "--theme",
            theme,
            "--system",
            str(SYSTEM),
            "--out",
            str(path),
        ]
        if SCALE != 1000:
            command += ["--scale", str(SCALE)]
        if place is not None:
            x, y = self.places[place]
            command += [
                "--pointer",
                f"{Pixel(x, self.width)},{Pixel(y, self.height)}",
            ]
        subprocess.run(command, check=True)
        self.expected[(theme, place)] = ReadPpm(
            path, (self.width, self.height)
        )

    def Picture(self, name, clean_output, pointer, popups=(), seconds=2.0):
        """The screen against guirender desktop's picture of the scene the
        compositor last printed, with the pointer where the harness put it and
        popups above the windows."""
        scene = LastScene(clean_output)
        if scene is None:
            self.failure = f"{name}: the compositor printed no scene"
            return None
        expected = RenderScene(
            self.references.name,
            self.width,
            self.height,
            scene,
            pointer,
            popups,
        )
        self.Step(
            name,
            lambda pixels, wanted=expected: Difference(
                pixels, wanted, self.width
            ),
            seconds,
        )
        self.current = expected
        return scene

    def Frames(self, clean_output, titles, start=0):
        """The frames of the scene the compositor last printed when it lists
        exactly these window titles, else None: the state the harness waits
        for before it looks at the screen."""
        scene = LastScene(clean_output, start)
        if scene is None:
            return None
        frames = SceneFrames(scene)
        if [frame["title"] for frame in frames] != list(titles):
            return None
        return frames

    def Pinned(self, name, frames, expected):
        """The frames are the policy's pinned numbers (design 1.3, D5)."""
        wanted = [dict(zip(("x", "y", "w", "h"), item)) for item in expected]
        found = [
            {k: frame[k] for k in ("x", "y", "w", "h")} for frame in frames
        ]
        if found != wanted:
            self.failure = (
                f"{name}: the frames are {found}, the policy's numbers are "
                f"{wanted}"
            )
            return False
        return True

    def BuildGuirender(self):
        if not (UNIT_BUILD / "build.ninja").exists():
            raise RuntimeError(
                "guirender is not built: run ./build.sh unit-test first"
            )
        built = subprocess.run(
            ["cmake", "--build", str(UNIT_BUILD), "--target", "guirender"],
            capture_output=True,
            text=True,
            check=False,
        )
        if built.returncode != 0 or not GUIRENDER.exists():
            raise SkipCase(
                "guirender did not build: "
                + built.stdout[-400:]
                + built.stderr
            )

    def Start(self):
        self.BuildGuirender()
        for theme in dict.fromkeys(THEMES):
            for place in (None, *range(len(self.places))):
                self.Render(theme, place)

    def Script(self, session):
        script = [WaitFor(KEYBOARD_MARKER), WaitFor(TABLET_MARKER)]
        for number, (theme, dev, named, starts) in enumerate(RUNS):
            starts = tuple(
                start.format(size=f"{self.width}x{self.height}")
                for start in starts
            )
            script.append(Command(theme, dev, named, starts).encode())
            script.append(
                WaitUntil(
                    lambda number=number: self.phase > number or self.finished
                )
            )
        return script

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return self.finished

    def MoveTo(self, place):
        x, y = self.places[place]
        self.Absolute(x, y)

    def Absolute(self, x, y):
        SendQmpCommand(
            self.channel,
            self.command_id + 1,
            "input-send-event",
            {"events": list(Position(x, y))},
        )
        self.command_id += 1

    def Away(self):
        """Switches to the second console and back: what happens there must
        not reach the compositor, which is told it is hidden and discards the
        pointer."""
        before = self.current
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
        self.Absolute(*self.places[AWAY_PLACE])
        self.Tap("a")
        self.Tap("b")
        self.Tap("ctrl", "alt", "backspace")
        time.sleep(SETTLE_SECONDS)
        self.Tap("alt", "f1")

    def Click(self, window):
        """Moves the tablet to a point on the window and presses the left
        button there."""
        pixel = (window["x"] + CLICK_OFFSET, window["y"] + CLICK_OFFSET)
        self.Absolute(
            TabletFor(pixel[0], self.width), TabletFor(pixel[1], self.height)
        )
        time.sleep(SETTLE_SECONDS)
        for down in (True, False):
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button("left", down)]},
            )
            self.command_id += 1
        return pixel

    def Mapped(self, clean_output, ready, clients, by_size=True):
        """The windows the compositor reported, in mapping order, named by
        their size (or by their order when by_size is off), and where the last
        mapped line ends. A window's place is its content rectangle's."""
        mapped = list(MAPPED.finditer(clean_output, ready.end()))
        if len(mapped) < len(clients):
            return None, 0
        # A client narrower than the frame's minimum is mapped at the minimum
        # (at 200% that is 276), so the log names it by the clamped width.
        minimum = MINIMUM_FRAME[0] - 2 * BORDER
        sizes = {
            (max(w, minimum), h): (title, argb)
            for title, w, h, argb in clients
        }
        windows = []
        for index, found in enumerate(mapped[: len(clients)]):
            number, x, y, w, h = (int(group) for group in found.groups())
            if by_size:
                if (w, h) not in sizes:
                    self.failure = f"a window of {w}x{h} was mapped"
                    return None, 0
                title, argb = sizes[(w, h)]
            else:
                title, _, _, argb = clients[index]
            windows.append(
                {
                    "number": number,
                    "x": x,
                    "y": y,
                    "w": w,
                    "h": h,
                    "title": title,
                    "argb": argb,
                }
            )
        return windows, mapped[len(clients) - 1].end()

    def ResourcesAfter(self, clean_output, start, clients):
        for found in RESOURCES.finditer(clean_output, start):
            if int(found.group(1)) == clients:
                return tuple(int(group) for group in found.groups()[1:])
        return None

    def AdvanceWindows(self, clean_output, ready):
        """The fourth run: three windows, then each one's client killed by a
        click. True when the run is over and the compositor is to be ended."""
        if self.baseline is None:
            first = RESOURCES.search(clean_output, ready.end())
            if first is None or int(first.group(1)) != 0:
                return False
            self.baseline = tuple(int(group) for group in first.groups()[1:])
        if self.win_stage == 0:
            windows, self.win_mark = self.Mapped(
                clean_output, ready, tuple(client[:4] for client in CLIENTS)
            )
            if windows is None:
                return False
            self.windows = windows
            self.win_stage = 1
        if self.win_stage == 1:
            if IDLE.search(clean_output, self.win_mark) is None:
                return False
            titles = [window["title"] for window in self.windows]
            frames = self.Frames(clean_output, titles, ready.end())
            if frames is None:
                return False
            # The first, second and third window of the cascade, in the order
            # they were mapped, each the one before's neighbour.
            # The clients map in whichever order they start: the n-th to map
            # is the n-th of the cascade.
            self.win_frames = {
                window["title"]: Frame(window["w"], window["h"], index)
                for index, window in enumerate(self.windows)
            }
            if not self.Pinned(
                "three windows",
                frames,
                [self.win_frames[window["title"]] for window in self.windows],
            ):
                return False
            self.Picture("three windows", clean_output, None)
            self.win_stage = 2
        while self.win_stage == 2 and self.failure is None:
            if self.win_kill == len(KILL_ORDER):
                self.win_stage = 3
                break
            title = KILL_ORDER[self.win_kill]
            victim = next(w for w in self.windows if w["title"] == title)
            if not self.win_sent:
                self.win_mark = len(clean_output)
                self.pointer = self.Click(victim)
                self.win_sent = True
                return False
            gone = None
            for found in UNMAPPED.finditer(clean_output, self.win_mark):
                if int(found.group(1)) == victim["number"]:
                    gone = found
            if gone is None:
                return False
            remaining = [w for w in self.windows if w is not victim]
            wanted_objects = self.baseline[0] + len(remaining)
            if IDLE.search(clean_output, gone.end()) is None:
                return False
            resources = self.ResourcesAfter(
                clean_output, gone.end(), len(remaining)
            )
            if resources is None:
                return False
            frames = self.Frames(
                clean_output, [w["title"] for w in remaining], gone.end()
            )
            if frames is None:
                return False
            # The windows that stay are where they were: a kill moves nothing.
            if not self.Pinned(
                f"after {title} was killed",
                frames,
                [self.win_frames[w["title"]] for w in remaining],
            ):
                return False
            self.Picture(
                f"after {title} was killed", clean_output, self.pointer
            )
            objects, fds, shared = resources
            if objects != wanted_objects:
                self.failure = (
                    f"after {title} was killed the compositor maps {objects} "
                    f"objects, expected {wanted_objects}"
                )
            elif fds != self.baseline[1] + len(remaining):
                self.failure = (
                    f"after {title} was killed the compositor has {fds} "
                    f"descriptors, expected "
                    f"{self.baseline[1] + len(remaining)}"
                )
            self.windows = remaining
            self.win_kill += 1
            self.win_sent = False
        if self.win_stage == 3 and self.failure is None:
            final = self.ResourcesAfter(clean_output, self.win_mark, 0)
            if final is None:
                return False
            if SECOND_COMPOSITOR_LINE not in clean_output[ready.end() :]:
                self.failure = (
                    "a second compositor did not report that the name is taken"
                )
                return False
            if final != self.baseline:
                self.failure = (
                    f"with no clients the compositor has (objects, fds, "
                    f"shared) {final}, it started with {self.baseline}"
                )
                return False
            return True
        return False

    def Reports(self, clean_output, title, start):
        """What the wintest client of that title printed since `start`. The
        last line counts without its newline: nothing may follow it, and the
        checks compare whole lines."""
        pattern = re.compile(
            rb"^wintest "
            + re.escape(title.encode())
            + rb": (.*?)(?:\r?\n|\Z)",
            re.MULTILINE,
        )
        return [
            found.group(1).decode(errors="replace")
            for found in pattern.finditer(clean_output, start)
        ]

    def Silent(self, clean_output, titles, start, kinds, allowed=()):
        """Fails when one of the clients got an event of those kinds, but for
        the reports listed in `allowed`."""
        for title in titles:
            for report in self.Reports(clean_output, title, start):
                if report.startswith(kinds) and report not in allowed:
                    self.failure = (
                        f"client {title} was sent '{report}', which was not "
                        "meant for it"
                    )
                    return False
        return True

    def AdvanceEvents(self, clean_output, ready):
        """The fifth run (T12, T13): two windows that stay open. The picture
        must be guirender's of the scene the compositor printed, at the
        policy's pinned frames; a click on the lower one raises and focuses it
        and its client alone hears the pointer in its own coordinates and gets
        the keys; a press on a title is nobody's but the compositor's; Super
        and the left button move a window by what the pointer went, and the
        clients hear nothing of it. True when the run is over and the
        compositor is to be ended."""
        if self.ev_stage == 0:
            windows, mark = self.Mapped(clean_output, ready, EVENT_CLIENTS)
            if windows is None or IDLE.search(clean_output, mark) is None:
                return False
            frames = self.Frames(
                clean_output,
                [window["title"] for window in windows],
                ready.end(),
            )
            if frames is None:
                return False
            self.ev_pair = tuple(windows)
            self.ev_frames = {
                window["title"]: Frame(window["w"], window["h"], index)
                for index, window in enumerate(windows)
            }
            if not self.Pinned(
                "two windows",
                frames,
                [self.ev_frames[window["title"]] for window in windows],
            ):
                return False
            self.Picture("two windows", clean_output, None)
            self.ev_stage = 1
        lower, upper = self.ev_pair
        title = lower["title"]
        other = upper["title"]
        if self.ev_stage == 1:
            # The tablet is where the fourth run's last click left it, which
            # is where this one aims: a move to where it is reports nothing
            # and the pointer would never be seen. Go elsewhere first.
            self.Absolute(
                TabletFor(NEUTRAL[0], self.width),
                TabletFor(NEUTRAL[1], self.height),
            )
            time.sleep(SETTLE_SECONDS)
            self.ev_mark = len(clean_output)
            self.ev_pointer = self.Click(lower)
            self.ev_stage = 2
            return False
        if self.ev_stage == 2:
            local = f"{CLICK_OFFSET} {CLICK_OFFSET}"
            wanted = (
                f"pointer enter {local}",
                f"pointer button {LEFT_BUTTON} press at {local}",
                f"pointer button {LEFT_BUTTON} release at {local}",
                "key enter",
            )
            reports = self.Reports(clean_output, title, self.ev_mark)
            if any(line not in reports for line in wanted):
                return False
            # Nothing has the keyboard focus before the first click (a window
            # takes it at a press, not when it is mapped), so the other
            # client hears nothing; a `key leave` would be right too if the
            # focus had been there, and its timing against the clicked
            # window's lines is not ordered, so it is allowed here and below.
            if not self.Silent(
                clean_output,
                (other,),
                self.ev_mark,
                ("pointer", "key"),
                (KEY_LEAVE,),
            ):
                return False
            # The press raised and focused the lower window: it is the top
            # of the stack and the one that is focused.
            frames = self.Frames(clean_output, [other, title], self.ev_mark)
            if frames is None or "focused" not in frames[-1]["flags"]:
                return False
            # Raising moves nothing: the same frames, the other order.
            if not self.Pinned(
                f"after a click on {title}",
                frames,
                [self.ev_frames[other], self.ev_frames[title]],
            ):
                return False
            self.Picture(
                f"after a click on {title}", clean_output, self.ev_pointer
            )
            self.ev_stage = 3
        if self.ev_stage == 3:
            self.ev_mark = len(clean_output)
            self.Tap("a")
            self.ev_stage = 4
            return False
        if self.ev_stage == 4:
            reports = self.Reports(clean_output, title, self.ev_mark)
            if not all(
                f"key {KEY_A} {kind}" in reports
                for kind in ("press", "release")
            ):
                return False
            if not self.Silent(
                clean_output, (other,), self.ev_mark, ("key",), (KEY_LEAVE,)
            ):
                return False
            self.ev_stage = 5
        if self.ev_stage == 5:
            self.ev_mark = len(clean_output)
            frames = self.Frames(clean_output, [other, title], 0)
            if frames is None:
                return False
            self.ev_start = frames[-1]
            x, y = self.ev_pointer
            target = (x + DRAG[0], y + DRAG[1])
            self.Chord((SUPER_KEY, True))
            # The keyboard and the tablet are polled apart: the key must be
            # seen before the press, as it is when a person does it.
            time.sleep(SETTLE_SECONDS)
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button("left", True)]},
            )
            self.command_id += 1
            time.sleep(SETTLE_SECONDS)
            self.Absolute(
                TabletFor(target[0], self.width),
                TabletFor(target[1], self.height),
            )
            time.sleep(SETTLE_SECONDS)
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button("left", False)]},
            )
            self.command_id += 1
            self.Chord((SUPER_KEY, False))
            self.ev_pointer = target
            self.ev_stage = 6
            return False
        if self.ev_stage == 6:
            # The window went by what the pointer went, and is still on top.
            frames = self.Frames(clean_output, [other, title], self.ev_mark)
            if frames is None:
                return False
            moved = frames[-1]
            first = self.ev_frames[title]
            expected = (
                first[0] + DRAG[0],
                first[1] + DRAG[1],
                first[2],
                first[3],
            )
            if (moved["x"], moved["y"]) != expected[:2]:
                return False
            # By the pointer's own movement, from where the case pinned it,
            # with the other window and the size where they were.
            if not self.Pinned(
                f"after {title} was dragged with Super",
                frames,
                [self.ev_frames[other], expected],
            ):
                return False
            # The clients may hear the pointer arrive again after the drag
            # (an enter), but not its press, motion or release. The Super key
            # itself is an ordinary key to the focused window (the seat passes
            # it on; the desk's shortcuts are for other keys), so `key` lines
            # are not refused.
            self.Picture(
                f"after {title} was dragged with Super",
                clean_output,
                self.ev_pointer,
                seconds=SWITCH_SECONDS,
            )
            self.Silent(
                clean_output,
                (title, other),
                self.ev_mark,
                ("pointer button", "pointer motion"),
            )
            self.ev_stage = 7
        return self.ev_stage == 7 and self.failure is None

    def Press(self, pixel, button):
        """Moves the tablet to the pixel and clicks `button` there."""
        self.Absolute(
            TabletFor(pixel[0], self.width), TabletFor(pixel[1], self.height)
        )
        time.sleep(SETTLE_SECONDS)
        for down in (True, False):
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button(button, down)]},
            )
            self.command_id += 1

    def PopupPlace(self, pixel):
        """Where D14 puts a popup of POPUP_BUFFER with a margin all round,
        side 3 (at the anchor's corner), opened by a press at the pixel:
        the box 6 px inside the output, the buffer a margin outside it."""
        width = POPUP_BUFFER[0] - 2 * POPUP_MARGIN
        height = POPUP_BUFFER[1] - 2 * POPUP_MARGIN
        x = max(min(pixel[0], self.width - POPUP_CLAMP - width), POPUP_CLAMP)
        y = max(min(pixel[1], self.height - POPUP_CLAMP - height), POPUP_CLAMP)
        return x - POPUP_MARGIN, y - POPUP_MARGIN

    def PopPress(self, clean_output, pixel, button):
        self.pop_mark = len(clean_output)
        self.Press(pixel, button)

    def PopupSettled(self, clean_output, pixel):
        """The popup the compositor logged after the press at the pixel: its
        place must be D14's, its size the buffer's. Returns the popup to draw
        (x, y, w, h, title), or None while it is not there yet."""
        found = POPUP_MAPPED.search(clean_output, self.pop_mark)
        reports = self.Reports(clean_output, "w", self.pop_mark)
        opened = [r for r in reports if r.startswith("popup open")]
        # The press's own release comes to the window late, maybe after the
        # popup is mapped: it must not be taken for the next press's.
        released = [r for r in reports if r.startswith("pointer button")]
        if found is None or not opened or len(released) < 2:
            return None
        if IDLE.search(clean_output, found.end()) is None:
            return None
        x, y, w, h = (int(group) for group in found.groups()[1:])
        wanted = self.PopupPlace(pixel)
        if (x, y) != wanted or (w, h) != POPUP_BUFFER:
            self.failure = (
                f"the popup was placed at {x} {y} and is {w}x{h}, expected "
                f"{wanted[0]} {wanted[1]} and {POPUP_BUFFER[0]}x"
                f"{POPUP_BUFFER[1]} for a press at {pixel}"
            )
            return None
        return (x, y, w, h, "w popup")

    def AdvancePopup(self, clean_output, ready):
        """The sixth run (T25): a window as large as the screen (so the
        policy cuts it to the work area) with wintest --popup. A right press
        opens a popup at the pointer, at the window's corner and at the
        output's bottom-right corner, where it is clamped; its picture must be
        guirender's at the place the compositor logs, which must be the one
        D14 gives. A press outside, on the title bar, ends it ('popup done')
        and no window gets that press; Alt+F2 ends it too. True when the run
        is over and the compositor is to be ended."""
        if self.pop_stage == 0:
            windows, mark = self.Mapped(
                clean_output,
                ready,
                (("w", self.width, self.height, False),),
                by_size=False,
            )
            if windows is None or IDLE.search(clean_output, mark) is None:
                return False
            frames = self.Frames(clean_output, ["w"], ready.end())
            if frames is None:
                return False
            frame = frames[0]
            if (
                frame["x"] < 0
                or frame["y"] < 0
                or frame["x"] + frame["w"] > self.width
                or frame["y"] + frame["h"] > self.height
            ):
                self.failure = (
                    f"the window of {self.width}x{self.height} was not cut "
                    f"to the screen: its frame is {frame}"
                )
                return False
            self.pop_window = windows[0]
            self.Picture("the large window", clean_output, None)
            self.pop_stage = 1
        window = self.pop_window
        corner = (window["x"] + CLICK_OFFSET, window["y"] + CLICK_OFFSET)
        # Not (w - 3, h - 3): the south-east corner's handle is a 10 x 10 box
        # that starts a pixel outside the frame (and the edges' bands reach 4
        # px in), so the content's own last pixels are the handle's. Eight
        # pixels in is the nearest that is the content's, and still within a
        # popup's reach of the output's corner.
        far = (
            window["x"] + window["w"] - Px(8),
            window["y"] + window["h"] - Px(8),
        )
        outside = (20, 20)
        if self.pop_stage == 1:
            self.PopPress(clean_output, corner, "right")
            self.pop_stage = 2
            return False
        if self.pop_stage == 2:
            popup = self.PopupSettled(clean_output, corner)
            if popup is None:
                return False
            self.Picture(
                "the popup at the window's corner",
                clean_output,
                corner,
                (popup,),
            )
            self.pop_stage = 3
        if self.pop_stage == 3:
            self.PopPress(clean_output, far, "right")
            self.pop_stage = 4
            return False
        if self.pop_stage == 4:
            popup = self.PopupSettled(clean_output, far)
            if popup is None:
                return False
            self.Picture(
                "the popup at the output's bottom-right corner",
                clean_output,
                far,
                (popup,),
            )
            self.pop_stage = 5
        if self.pop_stage == 5:
            self.PopPress(clean_output, outside, "left")
            self.pop_stage = 6
            return False
        if self.pop_stage == 6:
            if "popup done" not in self.Reports(
                clean_output, "w", self.pop_mark
            ):
                return False
            if IDLE.search(clean_output, self.pop_mark) is None:
                return False
            time.sleep(SETTLE_SECONDS)
            self.Picture("after a press outside", clean_output, outside)
            # The press and its release went nowhere: the window heard no
            # button at all.
            heard = [
                report
                for report in self.Reports(clean_output, "w", self.pop_mark)
                if report.startswith("pointer button")
            ]
            if heard:
                self.failure = (
                    f"the window was sent '{heard[0]}', the press that "
                    "dismissed the popup"
                )
                return False
            self.pop_stage = 7
        if self.pop_stage == 7:
            self.PopPress(clean_output, corner, "right")
            self.pop_stage = 8
            return False
        if self.pop_stage == 8:
            if self.PopupSettled(clean_output, corner) is None:
                return False
            self.pop_mark = len(clean_output)
            self.Tap("alt", "f2")
            self.pop_stage = 9
            return False
        if self.pop_stage == 9:
            if "popup done" not in self.Reports(
                clean_output, "w", self.pop_mark
            ):
                return False
            time.sleep(SETTLE_SECONDS)
            self.Tap("alt", "f1")
            time.sleep(SETTLE_SECONDS)
            self.Picture(
                "after Alt+F2 and Alt+F1",
                clean_output,
                corner,
                seconds=SWITCH_SECONDS,
            )
            self.pop_stage = 10
        return self.pop_stage == 10 and self.failure is None

    def Send(self, kind, place):
        if kind == MOVE:
            self.MoveTo(place)
        elif kind == AWAY_STEP:
            self.Away()

    def Advance(self, clean_output):
        while self.phase < len(THEMES) and self.failure is None:
            readies = list(READY.finditer(clean_output))
            if len(readies) <= self.phase:
                return
            ready = readies[self.phase]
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
            if self.phase in (WINDOWS_RUN, EVENTS_RUN, POPUP_RUN):
                if not self.run_done:
                    advance = (
                        self.AdvanceWindows,
                        self.AdvanceEvents,
                        self.AdvancePopup,
                    )[self.phase - WINDOWS_RUN]
                    self.run_done = advance(clean_output, ready)
                    if not self.run_done:
                        return
                plan = PLAN_AFTER_WINDOWS
            else:
                plan = PLAN if RUNS[self.phase][1] else PLAN_WITHOUT_DEV
            kind, place = plan[self.index]
            if kind in (QUIT, INTERRUPT):
                if not self.sent:
                    self.prompt_from = len(clean_output)
                    if kind == QUIT:
                        self.Tap("ctrl", "alt", "backspace")
                    else:
                        self.session.process.stdin.write(b"\x03")
                        self.session.process.stdin.flush()
                    self.sent = True
                    return
                if SHELL_PROMPT.search(clean_output, self.prompt_from) is None:
                    return
                self.phase += 1
                self.run_done = False
                self.index = 0
                self.sent = False
                self.last_frames = 0
                continue
            if kind == IGNORED:
                self.Tap("ctrl", "alt", "backspace")
                time.sleep(SETTLE_SECONDS)
                self.Step(
                    "Ctrl+Alt+Backspace without --dev",
                    lambda pixels, wanted=self.current: Difference(
                        pixels, wanted, self.width
                    ),
                )
                self.index += 1
                continue
            if not self.sent:
                self.Send(kind, place)
                self.sent = True
                if self.failure is not None:
                    return
            frames = [
                int(idle.group(1))
                for idle in IDLE.finditer(clean_output, ready.end())
            ]
            fresh = [count for count in frames if count > self.last_frames]
            if not fresh:
                return
            self.last_frames = max(fresh)
            theme = THEMES[self.phase]
            shown = place if kind in (MOVE, AWAY_STEP) else None
            expected = self.expected[(theme, shown)]
            self.Step(
                f"{theme} {kind} {'' if shown is None else shown}".strip(),
                lambda pixels, wanted=expected: Difference(
                    pixels, wanted, self.width
                ),
            )
            self.current = expected
            self.index += 1
            self.sent = False

    def OnOutput(self, session, clean_output):
        if self.finished:
            return
        self.session = session
        try:
            if not self.opened:
                self.OpenScreen()
                self.opened = True
            self.Advance(clean_output)
        except (OSError, RuntimeError, ValueError, json.JSONDecodeError) as e:
            self.failure = f"screendump or QMP failed: {e}"
        if self.failure is not None or self.phase == len(THEMES):
            self.finished = True

    def Stop(self):
        self.CloseScreen()
        self.references.cleanup()

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return f"the session ended early{result.limit_note}"
        return None
