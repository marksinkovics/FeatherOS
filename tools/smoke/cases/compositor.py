import json
import re
import subprocess
import tempfile
import time
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case, SkipCase
from smoke.cases.screen import Difference, ReadPpm, ScreenCase
from smoke.cases.usb_tablet import Position
from smoke.qemu import SendQmpCommand
from smoke.script import WaitFor, WaitUntil
from smoke.terminal import SHELL_PROMPT

COMPOSITOR_TIMEOUT_SECONDS = 300
ROOT = Path(__file__).resolve().parents[3]
UNIT_BUILD = ROOT / "build" / "unit-tests-ninja"
GUIRENDER = UNIT_BUILD / "guirender"
SYSTEM = ROOT / "initramfs"
# The theme, whether the run passes --dev and whether it names its theme: the
# last run has neither, so Ctrl+Alt+Backspace must not end it and the theme is
# the default.
RUNS = (("dusk", True, True), ("hcl", True, True), ("dusk", False, False))
THEMES = tuple(theme for theme, _, _ in RUNS)
KEYBOARD_MARKER = "hid-keyboard"
TABLET_MARKER = '"QEMU USB Tablet" hid'
READY = re.compile(rb"^compositor: ready (\d+)x(\d+)\r?\n", re.MULTILINE)
IDLE = re.compile(rb"^compositor: idle after (\d+) frames\r?$", re.MULTILINE)
ABSOLUTE_RANGE = 32767
SWITCH_SECONDS = 5.0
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


def Command(theme, dev, named):
    return (
        "compositor --log"
        + (" --dev" if dev else "")
        + (f" --theme {theme}" if named else "")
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
    +Backspace ends it and the prompt comes back."""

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

    @property
    def passed(self):
        return (
            f"the compositor's wallpaper and its pointer at five places "
            f"matched guirender desktop byte for byte at "
            f"{self.width}x{self.height} in dusk and the light "
            "high-contrast theme, Alt+F1 repainted with the pointer where the "
            "tablet had been put on the other console, keys there did not "
            "stop it, Ctrl+Alt+Backspace ended it with --dev and not "
            "without, and Ctrl+C gave the prompt back"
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

    def Start(self):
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
        for theme in dict.fromkeys(THEMES):
            for place in (None, *range(len(self.places))):
                self.Render(theme, place)

    def Script(self, session):
        script = [WaitFor(KEYBOARD_MARKER), WaitFor(TABLET_MARKER)]
        for number, (theme, dev, named) in enumerate(RUNS):
            script.append(Command(theme, dev, named).encode())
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
