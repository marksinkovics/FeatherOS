import json
import re
import subprocess
import tempfile
import time
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case, SkipCase
from smoke.cases.fonts import CELL_HEIGHT, CELL_WIDTH, Reference
from smoke.cases.screen import Difference, ReadPpm, ScreenCase
from smoke.cases.screen_size import GridSize, ScreenSize
from smoke.qemu import SendQmpCommand
from smoke.script import WaitUntil
from smoke.terminal import SHELL_PROMPT

SPLASH_TIMEOUT_SECONDS = 240
ROOT = Path(__file__).resolve().parents[3]
UNIT_BUILD = ROOT / "build" / "unit-tests-ninja"
GUIRENDER = UNIT_BUILD / "guirender"
BOOT_FILE = ROOT / "initramfs" / "gui" / "boot.ffbp"
PARTS = (
    "frames",
    "keys",
    "panic",
    "panic_early",
    "panic_late",
    "panic_tty2",
    "panic_fb",
    "panic_modes",
    "panic_two",
    "stall",
    "damaged",
    "handover",
    "handover_free",
    "handover_early",
    "handover_switch",
    "handover_blank",
)

HOLDING = re.compile(
    rb"^KERN/SPLASH: holding (\d+) (\d+) (\d+)\r?\n", re.MULTILINE
)
HOLDS_DONE = b"KERN/SPLASH: holds done"
END_LINE = re.compile(
    r"KERN/I: Splash: (\w+), (\d+) frames drawn, (\d+) skipped, "
    r"longest (\d+) us"
)
TIMING_LINE = re.compile(
    r"KERN/SPLASH: ended (\w+) after (\d+) ms, text wanted at (\d+) ms, "
    r"held (\d+) ms"
)
# The kernel's hold list covers at least these (design 1.10, T7).
REQUIRED_SAMPLES = {0, 8, 17, 28, 45, 52, 57, 58, 75, 95, 104, 110, 115}
REQUIRED_BARS = {26, 84, 141, 194, 220}
REQUIRED_STAGES = {0, 1, 2, 3}
# The animation's length: 115 samples of 20 ms. The bar then reaches 100% 260
# ms after the text was wanted; the tick that notices the end is at most a few
# ticks later, and the kernel makes 15 of the draws in 800..1100 ms miss their
# lock, which a clock that counted the draws it made would not catch up with.
LAST_SAMPLE_MS = 2300
BAR_MS = 260
SLACK_MS = 150
MINIMUM_SKIPPED = 10
# Rows of the log checked above the line that reports the end.
LOG_ROWS_CHECKED = 24
# After the end is reported, so no later line is still being written.
SETTLE_SECONDS = 1.0


BACKGROUND = bytes((0x10, 0x15, 0x1F))
LOG_COLOR = 0x8E99A9
BACKGROUND_COLOR = 0x10151F
PRESENT_COLOR = bytes((0x33, 0x66, 0x99))
# The boot task's ordinary lines before the hold: the last "KERN/" one is what
# Esc's log shows in its last row.
HOLDING_KEYS = b"KERN/SPLASH: holding keys"
KEYS_DONE = b"KERN/SPLASH: keys done"
# design 1.1 and layout.cpp: the column is 197 px high and centred, the log
# starts 16 px below it, runs to 44 px above the bottom and takes at most 44%
# of the height, in rows of 16 px.
COLUMN_HEIGHT = 197
LOG_GAP = 16
LOG_LEFT = 16
LOG_BOTTOM = 44
LOG_PERCENT = 44
PANIC_REASONS = {
    "panic": "Splash panic test",
    "panic_early": "Early panic test",
    "panic_late": "Late panic test",
    "panic_tty2": "Late panic test",
    "panic_fb": "Late panic test",
    "panic_modes": "Late panic test",
    # Two CPUs panic at once: either may be the one that shows its reason.
    "panic_two": ("Late panic test", "Second panic test"),
}
# What two interleaved panic lines still leave whole, nearly always.
PANIC_PARTS = (b"N/PANIC", b"panic test")
# The serial byte that makes the late panic hook panic, by part.
LATE_BYTES = {"panic_modes": 0x11, "panic_two": 0x12}
# A panic's screen must be there within a second of the serial line, and
# still, with nothing drawn over it, three seconds later.
PANIC_FIRST_SECONDS = 1.0
PANIC_LATER_SECONDS = 3.0
STALL_MARKER = b"KERN/I: Stall test: the boot task spins"
STALL_MINIMUM_SECONDS = 2.0
STALL_LIMIT_SECONDS = 12.0
CONSOLE_KEY = 0x10
CPU_COUNT = 4
# What QEMU's "info registers -a" prints per CPU, and when it means interrupts
# are enabled: x86-64's RFLAGS has IF (bit 9) set, AArch64's PSTATE has I
# (bit 7) clear.
INTERRUPT_STATE = {
    "x86_64": (
        re.compile(r"RFL=([0-9a-f]+)"),
        lambda state: state & 0x200 != 0,
    ),
    "aarch64": (
        re.compile(r"PSTATE=([0-9a-f]+)"),
        lambda state: state & 0x80 == 0,
    ),
}
QUEUED = re.compile(r"KERN/SPLASH: tty1 queued (\d+)")
CLEAN_LINE = re.compile(rb"^cleanline\r?$", re.MULTILINE)
CLEAN_LINE_SECONDS = 15.0
# T12. fbtest --handover's square, and where it and the early one are
# (fbtest.cpp: KeepX, KeepY, KeepSquare and KeepColor).
SQUARE_X = 200
SQUARE_Y = 300
SQUARE_SIZE = 64
SQUARE_COLOR = bytes((0xFF, 0x00, 0x00))
EARLY_COLOR = bytes((0x00, 0xFF, 0x00))
# The splash's last picture: the full bar of a 220 px track, stage Desktop.
FINAL_SAMPLE = 115
FINAL_BAR = 220
FINAL_STAGE = 3
KEY_A = 30
# The kernel's test sink opens the gate on this serial byte.
GATE_BYTE = b"\x15"
HANDOVER_BOOT_SECONDS = 150.0
HANDOVER_STEP_SECONDS = 20.0
# From the later of the animation's end and the owner's arrival to Shown:
# the bar's 260 ms, and the tick and the status task's latency.
HANDOVER_SLACK_MS = 250
EVENT_LINE = re.compile(r"fbtest: event (\w+) (\d+) (\d+)")
OWNER_TIMING = re.compile(
    r"KERN/SPLASH: owner arrived at (none|-?\d+) ms, desktop stage at "
    r"(none|-?\d+) ms, shown at (-?\d+) ms"
)
# fbtest --handover asks FB_GET_INFO, sleeps 200 ms, then acquires.
STAGE_BEFORE_OWNER_MS = 100
# Times in the line are from the animation's first tick; more than this is
# not a time (an unsigned subtraction that wrapped, for one).
IMPLAUSIBLE_MS = 10 * 60 * 1000


class SplashScreen(ScreenCase, Case):
    """What every splash case shares: the screen, the grid's cells and the
    console's reference rendering."""

    serial_input = True
    timeout = SPLASH_TIMEOUT_SECONDS
    any_screen = True

    CellRows = ScreenSize.CellRows
    CellIs = ScreenSize.CellIs
    TextRowDifference = ScreenSize.TextRowDifference
    FindRow = ScreenSize.FindRow
    ExpectStatusBar = ScreenSize.ExpectStatusBar
    ExpectPadding = ScreenSize.ExpectPadding

    def __init__(self, args):
        super().__init__(args)
        self.InitScreen()
        self.reference = Reference()
        self.columns, self.rows = GridSize(self.width, self.height)
        self.finished = False
        self.opened = False

    def Markers(self):
        return ()

    def Finished(self, clean_output):
        return self.finished

    def Stop(self):
        self.CloseScreen()

    def OpenOnce(self):
        if not self.opened:
            self.OpenScreen()
            self.opened = True

    def Fail(self, message):
        if self.failure is None:
            self.failure = message
        self.finished = True

    def Absent(self, pixels, color):
        return pixels.find(color) < 0

    def ExpectGone(self, pixels, what):
        """The splash's background, the only thing here that has its colour,
        is nowhere on the screen: the console repainted the whole of it."""
        if not self.Absent(pixels, BACKGROUND):
            return f"{what}: the splash's background is still on the screen"
        return None

    def Check(self, result):
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return f"the session ended early{result.limit_note}"
        return self.CheckEnd(result)

    def CheckEnd(self, result):
        return None


class Splash(SplashScreen):
    """Boots with boot=splash and the kernel's hook, which paints one picture
    after another and holds each (T7): the screen is compared byte for byte
    with guirender boot's picture of the same sample, bar and stage, and with
    that of another state, which must differ. Then the boot goes on and the
    splash ends in the text console (T8): its status bar and the log's last
    lines are on the screen as the serial output says, the end is reported,
    and the splash lasted as long as its clock says, whatever the draws did."""

    def __init__(self, args):
        super().__init__(args)
        self.references = tempfile.TemporaryDirectory(prefix="fs-")
        self.holds = []
        self.ended_at = None
        self.console_checked = False
        self.prompt = ""

    @property
    def passed(self):
        return (
            f"{len(self.holds)} splash pictures at {self.width}x{self.height} "
            "matched guirender boot byte for byte and differed from another "
            "state's, the splash lasted as long as its clock says through "
            "skipped draws, and it ended in the console with its status bar "
            "and log on the screen"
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

    def Script(self, session):
        return [WaitUntil(self.SettleOver)]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return self.finished

    def SettleOver(self):
        return self.failure is not None or (
            self.ended_at is not None
            and time.monotonic() - self.ended_at >= SETTLE_SECONDS
        )

    def Render(self, sample, bar, stage):
        path = Path(self.references.name) / "boot.ppm"
        subprocess.run(
            [
                str(GUIRENDER),
                "boot",
                "--size",
                f"{self.width}x{self.height}",
                "--sample",
                str(sample),
                "--bar",
                str(bar),
                "--stage",
                str(stage),
                "--file",
                str(BOOT_FILE),
                "--out",
                str(path),
            ],
            check=True,
        )
        return ReadPpm(path, (self.width, self.height))

    def CheckHold(self, session, sample, bar, stage):
        expected = self.Render(sample, bar, stage)
        other = self.Render(
            (sample + 57) % 116, (bar + 100) % 221, (stage + 1) % 4
        )
        if other == expected:
            self.failure = (
                f"the pictures of {(sample, bar, stage)} and of another "
                "state are the same, so the comparison shows nothing"
            )
            return
        self.Step(
            f"sample {sample}, bar {bar}, stage {stage}",
            lambda pixels: Difference(pixels, expected, self.width),
        )
        if self.failure is None:
            self.holds.append((sample, bar, stage))
            session.process.stdin.write(b"x")
            session.process.stdin.flush()

    def ScreenLines(self, text):
        """The console's lines as serial shows them; the hook's own lines
        are for serial only."""
        lines = [
            line.rstrip("\r").split("\r")[-1] for line in text.split("\n")
        ]
        return [line for line in lines if not line.startswith("KERN/SPLASH:")]

    def CheckConsole(self, text):
        lines = self.ScreenLines(text)
        index = max(
            (i for i, line in enumerate(lines) if END_LINE.search(line)),
            default=None,
        )
        if index is None:
            return "the end of the splash is not in the output"
        prompts = list(SHELL_PROMPT.finditer(text.encode()))
        if not prompts:
            return "the shell showed no prompt"
        prompt = prompts[-1].group().decode()

        def Check(pixels):
            failure = self.ExpectStatusBar(pixels)
            if failure is not None:
                return failure
            end = lines[index]
            row = self.FindRow(pixels, end)
            if row is None:
                return f"the line {end!r} is nowhere on the screen"
            # Some kernel lines are for serial only (secondary CPUs, ACPI,
            # the keyboard), and a user program's early output (the "A" or
            # "U" before one) is too, so a line with "KERN/" in it that is
            # not on the screen is skipped, and one with a prefix may be
            # on it without; any other line must be.
            source = index - 1
            above = row - 1
            matched = 0
            while above >= 1 and source >= 0 and matched < LOG_ROWS_CHECKED:
                line = lines[source]
                start = line.find("KERN/")
                shown = [line] + ([line[start:]] if start > 0 else [])
                if any(
                    len(text) < self.columns
                    and self.TextRowDifference(pixels, above, text) is None
                    for text in shown
                ):
                    matched += 1
                    above -= 1
                elif start < 0:
                    return f"row {above} differs from the log line {line!r}"
                source -= 1
            if matched < min(LOG_ROWS_CHECKED, row - 1):
                return (
                    f"only {matched} rows above the end line are lines of "
                    "the log"
                )
            if row + 1 >= self.rows:
                return "the prompt is below the console"
            column = self.TextRowDifference(
                pixels, row + 1, prompt, skip=(len(prompt),)
            )
            if column is not None:
                return (
                    f"row {row + 1} differs from the prompt {prompt!r} at "
                    f"column {column}"
                )
            return None

        self.Step("the console after the splash", Check)
        return self.failure

    def OnOutput(self, session, clean_output):
        if self.finished:
            return
        try:
            if not self.opened and HOLDING.search(clean_output):
                self.OpenScreen()
                self.opened = True
            if self.opened and self.failure is None:
                found = HOLDING.findall(clean_output)
                if len(found) > len(self.holds):
                    self.CheckHold(
                        session,
                        *(int(value) for value in found[len(self.holds)]),
                    )
            text = clean_output.decode("utf-8", errors="replace")
            if (
                self.failure is None
                and self.ended_at is None
                and TIMING_LINE.search(text)
                and SHELL_PROMPT.search(clean_output)
            ):
                self.ended_at = time.monotonic()
            elif (
                self.failure is None
                and self.ended_at is not None
                and not self.console_checked
                and time.monotonic() - self.ended_at >= SETTLE_SECONDS
            ):
                self.console_checked = True
                self.CheckConsole(text)
                self.finished = True
        except (
            OSError,
            RuntimeError,
            ValueError,
            subprocess.CalledProcessError,
            json.JSONDecodeError,
        ) as e:
            self.failure = f"screendump failed: {e}"
        if self.failure is not None:
            self.finished = True

    def Stop(self):
        self.CloseScreen()
        self.references.cleanup()

    def CheckTiming(self, output):
        timing = TIMING_LINE.search(output)
        end = END_LINE.search(output)
        if timing is None or end is None:
            return "the splash did not report its end"
        how, length, text, held = (
            timing.group(1),
            *(int(value) for value in timing.groups()[1:]),
        )
        skipped = int(end.group(3))
        if how != "console" or end.group(1) != "console":
            return f"the splash ended by {end.group(1)}, not the console"
        if held == 0:
            return "the hook held the splash for no time"
        if skipped < MINIMUM_SKIPPED:
            return (
                f"only {skipped} ticks skipped, so the draws that missed "
                "their lock did not test the clock"
            )
        if length < LAST_SAMPLE_MS:
            return f"the splash lasted {length} ms, under {LAST_SAMPLE_MS}"
        wanted = max(LAST_SAMPLE_MS, text + BAR_MS)
        if length > wanted + SLACK_MS:
            return (
                f"the splash lasted {length} ms; its clock allows "
                f"{wanted} ms and {SLACK_MS} of slack (text wanted at "
                f"{text} ms)"
            )
        return None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return f"the session ended early{result.limit_note}"
        if HOLDS_DONE.decode() not in result.output:
            return "the kernel did not finish its holds"
        samples = {hold[0] for hold in self.holds}
        bars = {hold[1] for hold in self.holds}
        stages = {hold[2] for hold in self.holds}
        if not REQUIRED_SAMPLES <= samples:
            return (
                f"samples {sorted(REQUIRED_SAMPLES - samples)} were not held"
            )
        if not REQUIRED_BARS <= bars:
            return f"bars {sorted(REQUIRED_BARS - bars)} were not held"
        if stages != REQUIRED_STAGES:
            return f"stages {sorted(REQUIRED_STAGES - stages)} were not held"
        return self.CheckTiming(result.output)


def LogGeometry(width, height):
    """Where the kernel's Esc log is (layout.cpp, design 1.6.4): its first
    pixel row, its rows, and its columns of 8 px from x 16."""
    top = (height - COLUMN_HEIGHT) >> 1
    log_top = top + COLUMN_HEIGHT + LOG_GAP
    room = height - LOG_BOTTOM - log_top
    limit = height * LOG_PERCENT // 100
    rows = max(0, min(room, limit)) // CELL_HEIGHT
    return log_top, rows, (width - 2 * LOG_LEFT) // CELL_WIDTH


class SplashKeys(Splash):
    """T9 and T11: with the finished picture held and the keyboard up, Esc
    opens the kernel's log under it, whose last row is the last log line;
    Esc again restores the picture byte for byte; Alt+F2 shows tty2 and ends
    the splash, Alt+F1 shows the console, with no feather left; and no key
    reached the shell, whose first command line is clean."""

    def __init__(self, args):
        super().__init__(args)
        self.picture = None
        self.keys_checked = False
        self.shell_checked = False
        self.released = False
        self.typed_at = None

    def SettleOver(self):
        if (
            self.typed_at is not None
            and not self.finished
            and time.monotonic() - self.typed_at > CLEAN_LINE_SECONDS
        ):
            self.Fail(
                "the shell's first command line did not run: a key reached it"
            )
        return self.finished or self.failure is not None

    @property
    def passed(self):
        return (
            "Esc opened the log under the held picture with the last log "
            "line in its last row and closed it to the same picture, Alt+F2 "
            "and Alt+F1 switched consoles with no splash left, and no key "
            "reached the shell"
        )

    def LastLogLine(self, text):
        lines = [
            line.rstrip("\r").split("\r")[-1] for line in text.split("\n")
        ]
        found = None
        for line in lines:
            start = line.find("KERN/")
            if start >= 0 and not line[start:].startswith("KERN/SPLASH:"):
                found = line[start:]
        return found

    def LogRowImage(self, text):
        columns = LogGeometry(self.width, self.height)[2]
        cells = [ord(character) for character in text[:columns]]
        cells += [0x20] * (columns - len(cells))
        return [
            b"".join(self.LogCell(cell)[line] for cell in cells)
            for line in range(CELL_HEIGHT)
        ]

    def LogCell(self, code_point):
        key = ("log", code_point)
        cells = self.reference.cells
        if key in cells:
            return cells[key]
        reference = self.reference
        glyph = reference.glyphs.get(code_point, reference.glyphs[0])
        pixels = [[BACKGROUND_COLOR] * CELL_WIDTH for _ in range(CELL_HEIGHT)]
        if code_point > 0x20:
            for y, row in enumerate(glyph.rows):
                py = reference.font.ascent - glyph.top + y
                for x, coverage in enumerate(row):
                    px = glyph.left + x
                    if (
                        coverage
                        and 0 <= px < CELL_WIDTH
                        and 0 <= py < CELL_HEIGHT
                    ):
                        pixels[py][px] = reference.ffnt.blend(
                            BACKGROUND_COLOR, LOG_COLOR, coverage
                        )
        cells[key] = [
            b"".join(bytes((c >> 16, (c >> 8) & 255, c & 255)) for c in row)
            for row in pixels
        ]
        return cells[key]

    def OutsideLogDifference(self, pixels, expected):
        """The first difference from the picture anywhere but inside the
        log's own rectangle."""
        log_top, rows, columns = LogGeometry(self.width, self.height)
        first = 3 * self.width * log_top
        last = 3 * self.width * (log_top + rows * CELL_HEIGHT)
        left = 3 * LOG_LEFT
        right = 3 * (LOG_LEFT + columns * CELL_WIDTH)
        if pixels[:first] != expected[:first]:
            return Difference(pixels[:first], expected[:first], self.width)
        if pixels[last:] != expected[last:]:
            return Difference(pixels[last:], expected[last:], self.width)
        stride = 3 * self.width
        for line in range(rows * CELL_HEIGHT):
            start = first + line * stride
            for begin, end in ((0, left), (right, stride)):
                if (
                    pixels[start + begin : start + end]
                    != expected[start + begin : start + end]
                ):
                    return f"log row {line}, bytes {begin} to {end}"
        return None

    def CheckLog(self, text):
        log_top, rows, columns = LogGeometry(self.width, self.height)
        last = self.LastLogLine(text)
        if rows < 3 or last is None:
            return lambda pixels: "no room for a log, or no log line"
        wanted = self.LogRowImage(last)

        def Check(pixels):
            failure = self.OutsideLogDifference(pixels, self.picture)
            if failure is not None:
                return f"the picture around the log changed: {failure}"
            y = log_top + (rows - 1) * CELL_HEIGHT
            for line in range(CELL_HEIGHT):
                start = 3 * ((y + line) * self.width + LOG_LEFT)
                if (
                    pixels[start : start + 3 * columns * CELL_WIDTH]
                    != wanted[line]
                ):
                    return (
                        f"the log's last row is not {last!r} (pixel row "
                        f"{line} differs)"
                    )
            return None

        return Check

    def RunKeys(self, session, text):
        picture = self.Render(115, 220, 3)
        self.picture = picture
        self.Step(
            "the held picture",
            lambda pixels: Difference(pixels, picture, self.width),
        )
        if self.failure is not None:
            return
        self.Tap("esc")
        self.Step("Esc opens the log", self.CheckLog(text))
        if self.failure is not None:
            return
        self.Tap("esc")
        self.Step(
            "Esc closes the log",
            lambda pixels: Difference(pixels, picture, self.width),
        )
        if self.failure is not None:
            return
        self.Tap("alt", "esc")
        self.Tap("ctrl", "esc")
        time.sleep(0.5)
        self.Step(
            "Alt+Esc and Ctrl+Esc",
            lambda pixels: Difference(pixels, picture, self.width),
        )
        if self.failure is not None:
            return
        self.Tap("alt", "f2")
        self.Step("Alt+F2", self.ExpectConsole("tty2"))
        if self.failure is not None:
            return
        self.Tap("alt", "f1")
        self.Step("Alt+F1", self.ExpectConsole("tty1"))

    def ExpectConsole(self, name):
        def Check(pixels):
            for index, character in enumerate(name):
                if not self.CellIs(pixels, 1 + index, 0, character, True):
                    return f"the status bar does not say {name!r}"
            return self.ExpectGone(pixels, name)

        return Check

    def OnOutput(self, session, clean_output):
        if self.finished:
            return
        try:
            if not self.keys_checked and HOLDING_KEYS in clean_output:
                self.OpenOnce()
                self.keys_checked = True
                self.RunKeys(
                    session, clean_output.decode("utf-8", errors="replace")
                )
                if self.failure is None:
                    session.process.stdin.write(b"x")
                    session.process.stdin.flush()
                    self.released = True
            elif self.released and KEYS_DONE in clean_output:
                tail = clean_output[clean_output.find(KEYS_DONE) :]
                if not self.shell_checked and SHELL_PROMPT.search(tail):
                    self.shell_checked = True
                    self.typed_at = time.monotonic()
                    session.process.stdin.write(b"echo cleanline\n")
                    session.process.stdin.flush()
                elif self.shell_checked and CLEAN_LINE.search(tail):
                    self.finished = True
        except (
            OSError,
            RuntimeError,
            ValueError,
            subprocess.CalledProcessError,
        ) as e:
            self.Fail(f"screendump failed: {e}")
        if self.failure is not None:
            self.finished = True

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return f"the session ended early{result.limit_note}"
        queued = QUEUED.search(result.output)
        if queued is None:
            return "the kernel did not report tty1's queue"
        if int(queued.group(1)) != 0:
            return f"tty1 has {queued.group(1)} bytes queued: Esc reached it"
        if "KERN/I: Splash: switch," not in result.output:
            return "the splash did not end by the console switch"
        return None


class SplashPanic(SplashScreen):
    """T10: a panic after the display is up shows the console with the
    reason, whatever had the screen, within a second of the serial line and
    unchanged three seconds later: with the splash up (panic), before the
    console starts (panic_early), and from the timer tick with the text
    console (panic_late), tty2 (panic_tty2) or a program presenting the whole
    screen on tty1 (panic_fb) shown."""

    def __init__(self, args):
        super().__init__(args)
        self.part = args.expect_splash
        reasons = PANIC_REASONS[self.part]
        self.reasons = (reasons,) if isinstance(reasons, str) else reasons
        self.reason = " or ".join(self.reasons)
        self.output = b""
        self.session = None
        self.step = "boot"
        self.marker_at = None
        self.sent_at = None
        self.waiting_since = None

    @property
    def passed(self):
        return (
            f"the panic ({self.reason!r}) was on the screen, once, within "
            f"{PANIC_FIRST_SECONDS:g} s of the serial line and still "
            f"{PANIC_LATER_SECONDS:g} s later, the other CPUs stopped"
        )

    def Script(self, session):
        return [WaitUntil(self.Poll)]

    def OnOutput(self, session, clean_output):
        self.session = session
        self.output = clean_output

    def Send(self, keys):
        self.session.process.stdin.write(keys)
        self.session.process.stdin.flush()

    def ReasonRow(self, pixels):
        found = [
            row
            for reason in self.reasons
            for row in range(1, self.rows)
            if self.TextRowDifference(pixels, row, f"KERN/PANIC: {reason}")
            is None
        ]
        if not found:
            return f"no row {self.reason!r} is on the screen"
        if len(found) > 1:
            return f"{len(found)} panic rows are on the screen, not one"
        failure = self.ExpectGone(pixels, "after the panic")
        if failure is None and self.part == "panic_fb":
            if not self.Absent(pixels, PRESENT_COLOR):
                return "the presenting program's colour is on the screen"
        return failure

    def ExpectParked(self):
        """Every CPU is stopped for good: interrupts masked on all of them,
        which a CPU waiting in an interrupt handler for the next one is
        not."""
        self.command_id += 1
        response = SendQmpCommand(
            self.channel,
            self.command_id,
            "human-monitor-command",
            {"command-line": "info registers -a"},
        )
        pattern, enabled = INTERRUPT_STATE[self.args.arch]
        states = [
            int(value, 16) for value in pattern.findall(response["return"])
        ]
        if len(states) != CPU_COUNT:
            return f"{len(states)} CPUs' interrupt state read, not {CPU_COUNT}"
        running = [cpu for cpu, state in enumerate(states) if enabled(state)]
        if running:
            return f"CPUs {running} still take interrupts"
        return None

    def Late(self):
        """One step of a late panic's setup, ending with the byte that makes
        the sink panic."""
        if self.part == "panic_tty2":
            if self.step == "boot":
                if SHELL_PROMPT.search(self.output):
                    self.OpenOnce()
                    self.Tap("alt", "f2")
                    self.step = "tty2"
                return
            if self.Dump(self.ExpectConsole("tty2"), 0.1) is not None:
                return
        elif self.part == "panic_fb":
            if self.step == "boot":
                if SHELL_PROMPT.search(self.output):
                    self.Send(b"fbtest --present\n")
                    self.step = "present"
                return
            if b"fbtest: presenting" not in self.output:
                return
            if self.sent_at is None:
                self.sent_at = time.monotonic()
            if time.monotonic() - self.sent_at < 0.5:
                return
        elif not SHELL_PROMPT.search(self.output):
            return
        self.Send(bytes((LATE_BYTES.get(self.part, CONSOLE_KEY),)))
        self.step = "sent"

    def ExpectConsole(self, name):
        def Check(pixels):
            for index, character in enumerate(name):
                if not self.CellIs(pixels, 1 + index, 0, character, True):
                    return f"the status bar does not say {name!r}"
            return None

        return Check

    def Poll(self):
        try:
            self.Advance()
        except (OSError, RuntimeError, ValueError) as e:
            self.Fail(f"screendump failed: {e}")
        return self.finished

    def Advance(self):
        if self.finished or self.session is None:
            return
        # Two CPUs writing their reasons at once may interleave, so for two
        # reasons any part of a panic line counts; the screen is the check.
        markers = (
            PANIC_PARTS
            if len(self.reasons) > 1
            else (f"KERN/PANIC: {self.reason}".encode(),)
        )
        if self.step in ("boot", "tty2", "present"):
            if self.part not in ("panic", "panic_early"):
                self.Late()
        if self.step in ("boot", "tty2", "present", "sent"):
            sent = self.step == "sent" or len(self.reasons) == 1
            if sent and any(m in self.output for m in markers):
                self.step = "panicked"
        if self.step == "panicked":
            self.OpenOnce()
            self.marker_at = time.monotonic()
            self.Step("the panic screen", self.ReasonRow, PANIC_FIRST_SECONDS)
            if self.failure is not None:
                self.finished = True
                return
            self.step = "later"
        elif self.step == "later" and (
            time.monotonic() - self.marker_at >= PANIC_LATER_SECONDS
        ):
            self.Step("the panic screen later", self.ReasonRow, 0.2)
            failure = self.ExpectParked()
            if failure is not None and self.failure is None:
                self.failure = f"after the panic: {failure}"
            self.finished = True

    def CheckEnd(self, result):
        for line in result.output.splitlines():
            if "KERN/PANICTEST:" in line:
                self.report = line
        seen = (
            [part.decode() for part in PANIC_PARTS]
            if len(self.reasons) > 1
            else self.reasons
        )
        if not any(text in result.output for text in seen):
            return "the panic was not reported on serial"
        return None


class SplashStall(SplashScreen):
    """T10, stall: the boot task spins with interrupts on, before the status
    task exists; after the 3 s stall the tick shows the console by itself,
    with the log so far, and the boot goes on."""

    def __init__(self, args):
        super().__init__(args)
        self.marker_at = None
        self.first_checked = False
        self.shown_at = None
        self.output = b""
        self.session = None

    @property
    def passed(self):
        return (
            "the splash was up when the boot task began to spin and the "
            "stall showed the console, with the log so far, from the tick "
            "alone, after the boot had stood still for its 3 s"
        )

    def Script(self, session):
        return [WaitUntil(self.Poll)]

    def OnOutput(self, session, clean_output):
        self.session = session
        self.output = clean_output

    def Poll(self):
        try:
            self.Advance()
        except (OSError, RuntimeError, ValueError) as e:
            self.Fail(f"screendump failed: {e}")
        return self.finished

    def Splashed(self, pixels):
        if self.Absent(pixels, BACKGROUND):
            return "the splash is not on the screen at the start of the spin"
        return None

    def Consoled(self, pixels):
        row = self.FindRow(pixels, STALL_MARKER.decode(), first=1)
        if row is None:
            return "the console does not show the boot task's line"
        return self.ExpectGone(pixels, "after the stall")

    def Advance(self):
        if self.finished or self.session is None:
            return
        if self.marker_at is None:
            if STALL_MARKER not in self.output:
                return
            self.OpenOnce()
            self.marker_at = time.monotonic()
        if not self.first_checked:
            self.first_checked = True
            self.Step("the splash while spinning", self.Splashed, 0.1)
            if self.failure is not None:
                self.finished = True
            return
        if self.shown_at is None:
            failure = self.Dump(self.Consoled, 0)
            if failure is None:
                self.shown_at = time.monotonic()
            elif time.monotonic() - self.marker_at > STALL_LIMIT_SECONDS:
                self.Fail(
                    f"the console did not come back from the stall: {failure}"
                )
            return
        if b"KERN/I: Splash: stall," in self.output:
            elapsed = self.shown_at - self.marker_at
            if elapsed < STALL_MINIMUM_SECONDS:
                self.Fail(f"the stall ended after {elapsed:.1f} s")
            self.finished = True

    def CheckEnd(self, result):
        if "KERN/I: Splash: stall," not in result.output:
            return "the splash did not report a stall"
        return None


class SplashDamaged(SplashScreen):
    """T10, damaged: the kernel parses boot.ffbp from its second byte and
    refuses it; the boot goes on as text with the warning on the screen."""

    def __init__(self, args):
        super().__init__(args)
        self.output = b""
        self.settled_at = None

    @property
    def passed(self):
        return (
            "the damaged file was refused with a warning, and the boot went "
            "on in the console, which shows the warning, the status bar and "
            "the prompt"
        )

    def Script(self, session):
        return [WaitUntil(self.Poll)]

    def OnOutput(self, session, clean_output):
        self.output = clean_output

    def Poll(self):
        try:
            self.Advance()
        except (OSError, RuntimeError, ValueError) as e:
            self.Fail(f"screendump failed: {e}")
        return self.finished

    def Warning(self):
        text = self.output.decode("utf-8", errors="replace")
        for line in text.splitlines():
            start = line.find("KERN/W: Splash: ")
            if start >= 0:
                return line[start:].rstrip("\r")
        return None

    def Advance(self):
        if self.finished or not SHELL_PROMPT.search(self.output):
            return
        if self.settled_at is None:
            self.settled_at = time.monotonic()
            return
        if time.monotonic() - self.settled_at < 1.0:
            return
        warning = self.Warning()
        if warning is None:
            self.Fail("the kernel did not warn about the file")
            return
        self.OpenOnce()

        def Check(pixels):
            failure = self.ExpectStatusBar(pixels)
            if failure is not None:
                return failure
            if self.FindRow(pixels, warning) is None:
                return f"the warning {warning!r} is nowhere on the screen"
            return self.ExpectGone(pixels, "the console")

        self.Step("the console after a damaged file", Check)
        self.finished = True

    def CheckEnd(self, result):
        if "boot.ffbp is damaged" not in result.output:
            return "the file was not reported damaged"
        return None


class SplashHandover(Splash):
    """T12, over two boots on one disk: the first writes a service that runs
    fbtest --handover on tty1 and reboots; in the second the program acquires
    the screen while the splash plays. Its first event is hidden; a present
    changes nothing; with the gate (handover, handover_early) the splash waits
    for the owner at its last picture, Esc opens the log under it, and Ctrl+C
    and a letter typed meanwhile reach neither the program nor the terminal
    (I10); then at shown the screen is the splash's last picture byte for
    byte, the log gone, and a square the program presents is there; after its
    release the console is repainted. handover_free has no gate and checks the
    time of Shown (not before 2.3 s, within the bar's 260 ms of the later of
    that and the owner's arrival); handover_early has the program leave at its
    first event, which leaves the splash up."""

    reboots = True

    def __init__(self, args):
        super().__init__(args)
        self.part = args.expect_splash
        self.gated = self.part != "handover_free"
        self.early = self.part == "handover_early"
        self.switch = self.part == "handover_switch"
        self.blank = self.part == "handover_blank"
        self.output = b""
        self.session = None
        self.step = "boot1"
        self.deadline = None
        self.final = None

    @property
    def passed(self):
        if self.early:
            return (
                "a program that left before Shown left the splash up, and "
                "the splash ended by itself"
            )
        if self.switch:
            waiting = (
                "Alt+F2 showed tty2 and told it nothing, Alt+F1 gave it one "
                "Shown on a blank screen"
            )
        elif self.blank:
            waiting = (
                "an owner that did not ask to keep the screen found it "
                "blank at Shown"
            )
        elif self.gated:
            waiting = (
                "its present and the keys typed meanwhile changed nothing "
                "and reached nothing, and the log Esc opened was gone at "
                "Shown"
            )
        else:
            waiting = "Shown came not before 2.3 s and within the bar's 260 ms"
        picture = (
            "black"
            if self.switch or self.blank
            else "the splash's last picture byte for byte"
        )
        return (
            f"the owner's first event was hidden, {waiting}, the screen was "
            f"{picture} at Shown, FB_GET_INFO moved the stage before the "
            "acquire, its square was on the screen, and the release "
            "repainted the console"
        )

    def Script(self, session):
        return [
            b"mkdir /etc/init.d\n",
            b"write /etc/init.d/splash console /dev/tty1 fbtest --handover"
            + (b" --exit-early" if self.early else b"")
            + (b" --no-keep" if self.blank else b"")
            + b"\n",
            b"sync\n",
            b"reboot\n",
            WaitUntil(self.Poll),
        ]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def OnOutput(self, session, clean_output):
        self.session = session
        self.output = clean_output

    def Send(self, data):
        self.session.process.stdin.write(data)
        self.session.process.stdin.flush()

    def Poll(self):
        try:
            self.Advance()
        except (
            OSError,
            RuntimeError,
            ValueError,
            subprocess.CalledProcessError,
        ) as e:
            self.Fail(f"screendump failed: {e}")
        return self.finished

    def Enter(self, step, seconds):
        self.step = step
        self.deadline = time.monotonic() + seconds

    def Final(self):
        return self.Render(FINAL_SAMPLE, FINAL_BAR, FINAL_STAGE)

    def SecondBoot(self, text):
        """What the guest printed from its reboot on."""
        start = text.rfind("KERN/I: Restarting")
        return text if start < 0 else text[start:]

    def WithSquare(self, picture, color):
        rows = bytearray(picture)
        row = color * SQUARE_SIZE
        for y in range(SQUARE_Y, SQUARE_Y + SQUARE_SIZE):
            start = 3 * (y * self.width + SQUARE_X)
            rows[start : start + len(row)] = row
        return bytes(rows)

    def AtShown(self):
        """What the screen holds when the owner is shown: the splash's last
        picture, or black when the program did not ask to keep the screen
        and after a console switch."""
        if self.switch or self.blank:
            return bytes(3 * self.width * self.height)
        return self.Final()

    def Events(self, out):
        return [match.group(1) for match in EVENT_LINE.finditer(out)]

    def ExpectConsole(self, name):
        def Check(pixels):
            for index, character in enumerate(name):
                if not self.CellIs(pixels, 1 + index, 0, character, True):
                    return f"the status bar does not say {name!r}"
            return self.ExpectGone(pixels, name)

        return Check

    def Equals(self, expected):
        return lambda pixels: Difference(pixels, expected, self.width)

    def Advance(self):
        if self.finished or self.session is None:
            return
        out = self.output.decode("utf-8", errors="replace")
        if PANIC_MARKER in out:
            self.Fail("the kernel panicked")
            return
        if "fbtest: handover acquire failed" in out:
            self.Fail("fbtest could not acquire the screen")
            return
        if self.deadline is not None and time.monotonic() > self.deadline:
            self.Fail(f"{self.step}: the step did not finish in time")
            return
        if self.step != "boot1":
            out = self.SecondBoot(out)
        getattr(self, "Step_" + self.step)(out)
        if self.failure is not None:
            self.finished = True

    def Step_boot1(self, out):
        if "KERN/I: Restarting" in out:
            self.Enter("hidden", HANDOVER_BOOT_SECONDS)

    def Step_hidden(self, out):
        first = re.search(r"fbtest: event (\w+) \d+ \d+\r?\n", out)
        if first is None:
            return
        if first.group(1) != "hidden":
            self.Fail(
                f"the owner's first event was {first.group(1)}, not hidden"
            )
            return
        self.OpenOnce()
        if self.early:
            self.Enter("early_exits", HANDOVER_STEP_SECONDS)
        elif self.gated:
            self.Enter("early_present", HANDOVER_STEP_SECONDS)
        else:
            self.Enter("shown", HANDOVER_STEP_SECONDS)

    def Step_early_exits(self, out):
        # init restarts the program, which leaves again, until it gives up.
        if out.count("fbtest: exiting early") < 2:
            return
        self.Step(
            "the splash after the owner left",
            lambda pixels: (
                None
                if not self.Absent(pixels, BACKGROUND)
                else "the splash is gone from the screen"
            ),
            0.2,
        )
        if self.failure is None and END_LINE.search(out):
            self.Fail("the splash ended while no owner waited")
        self.Enter("early_end", 40.0)

    def Step_early_end(self, out):
        end = END_LINE.search(out)
        if end is None:
            return
        if end.group(1) not in ("stall", "console"):
            self.Fail(f"the splash ended by {end.group(1)}")
            return
        self.Step(
            "the console after the splash",
            lambda pixels: self.ExpectGone(pixels, "the console"),
        )
        self.finished = True

    def Step_early_present(self, out):
        if "fbtest: early present 0" not in out:
            return
        final = self.Final()
        self.final = final
        self.Step(
            "a waiting owner: the splash and its present",
            self.Equals(final),
            HANDOVER_STEP_SECONDS,
        )
        if self.failure is not None:
            return
        if self.switch:
            self.Switch()
            return
        self.Tap("esc")
        self.Step(
            "Esc opens the log under a waiting owner",
            lambda pixels: (
                None if pixels != final else "the screen did not change"
            ),
            5.0,
        )
        if self.failure is not None:
            return
        time.sleep(0.5)
        self.Tap("ctrl", "c")
        self.Tap("z")
        time.sleep(0.5)
        if out.count("fbtest: event") != 1 or "fbtest: no signal" in out:
            self.Fail("the program saw something before Shown")
            return
        self.Send(GATE_BYTE)
        self.Enter("shown", HANDOVER_STEP_SECONDS)

    def Switch(self):
        """Alt+F2 while the owner waits: the splash ends, tty2 is shown and
        the owner is told nothing; Alt+F1 gives it exactly one Shown."""
        self.Tap("alt", "f2")
        self.Step("Alt+F2", self.ExpectConsole("tty2"))
        if self.failure is not None:
            return
        events = self.Events(
            self.SecondBoot(self.output.decode("utf-8", "replace"))
        )
        if events != ["hidden"]:
            self.Fail(f"the owner's events on tty2 were {events}")
            return
        self.Tap("alt", "f1")
        self.Enter("shown", HANDOVER_STEP_SECONDS)

    def Step_shown(self, out):
        # The whole line: the output arrives in pieces.
        if not re.search(r"fbtest: event shown \d+ \d+\r?\n", out):
            return
        events = self.Events(out)
        if events != ["hidden", "shown"]:
            self.Fail(f"the owner's events were {events}, not hidden, shown")
            return
        final = self.AtShown()
        self.final = final
        self.Step("the screen at Shown", self.Equals(final), 3.0)
        if self.failure is not None:
            return
        self.Tap("a")
        time.sleep(0.3)
        self.Send(b"\n")
        self.Enter("presented", HANDOVER_STEP_SECONDS)

    def Step_presented(self, out):
        if "fbtest: presented" not in out:
            return
        if "fbtest: signal ran" in out or "fbtest: no signal" not in out:
            self.Fail("Ctrl+C reached the owner's group before Shown")
            return
        line = re.search(r"fbtest: line (-?\d+) bytes", out)
        if line is None or int(line.group(1)) != 0:
            self.Fail(
                "the first line read was not empty: "
                + (line.group(0) if line else "no line")
            )
            return
        self.Step(
            "the owner's square",
            self.Equals(self.WithSquare(self.final, SQUARE_COLOR)),
            3.0,
        )
        if self.failure is not None:
            return
        self.Send(b"\n")
        self.Enter("done", HANDOVER_STEP_SECONDS)

    def Step_done(self, out):
        if "fbtest: handover done" not in out:
            return
        if self.Events(out).count("shown") != 1:
            self.Fail("the owner was shown more than once")
            return
        after = out[out.find("fbtest: presented") :]
        for kind in ("press", "release"):
            if f"fbtest: event {kind} {KEY_A} " not in after:
                self.Fail(f"the key typed after Shown never came: {kind}")
                return

        def Check(pixels):
            # The bar names the foreground program, fbtest, not the shell.
            for index, character in enumerate("tty1  fbtest"):
                if not self.CellIs(pixels, 1 + index, 0, character, True):
                    return "the status bar does not say 'tty1  fbtest'"
            if self.FindRow(pixels, "fbtest: handover done") is None:
                return "the line after the release is not on the screen"
            return self.ExpectGone(pixels, "the console")

        self.Step("the console after the release", Check)
        self.finished = True

    def CheckTiming(self, output):
        end = END_LINE.search(output)
        if self.switch:
            if end is None or end.group(1) != "switch":
                return "the splash did not end by the console switch"
            return None
        timing = OWNER_TIMING.search(output)
        if timing is None or end is None:
            return "the splash did not report the owner's handover"
        if "none" in timing.groups():
            which = ("owner", "desktop stage")[timing.group(1) != "none"]
            return f"the splash saw no {which}: {timing.group(0)}"
        owner, desktop, shown = (int(value) for value in timing.groups())
        if any(
            abs(value) > IMPLAUSIBLE_MS for value in (owner, desktop, shown)
        ):
            return f"a time of the handover is not one: {timing.group(0)}"
        if end.group(1) != "owner":
            return f"the splash ended by {end.group(1)}, not the owner"
        # FB_GET_INFO, which moves the stage to Desktop, comes before the
        # acquire: removing the kernel's call leaves no stage time at all.
        if owner - desktop < STAGE_BEFORE_OWNER_MS:
            return (
                f"the stage moved to Desktop at {desktop} ms, the owner "
                f"arrived at {owner} ms"
            )
        if shown < LAST_SAMPLE_MS:
            return f"Shown came at {shown} ms, before the animation's end"
        if self.gated:
            return None
        wanted = max(LAST_SAMPLE_MS, owner) + BAR_MS + HANDOVER_SLACK_MS
        if shown > wanted:
            return (
                f"Shown came at {shown} ms; the owner arrived at {owner} ms "
                f"and {wanted} ms was the latest"
            )
        return None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return f"the session ended early{result.limit_note}"
        if self.early:
            return None
        return self.CheckTiming(self.SecondBoot(result.output))


CASES = {
    "frames": Splash,
    "keys": SplashKeys,
    "stall": SplashStall,
    "damaged": SplashDamaged,
    "handover": SplashHandover,
    "handover_free": SplashHandover,
    "handover_early": SplashHandover,
    "handover_switch": SplashHandover,
    "handover_blank": SplashHandover,
}


def CaseFor(part):
    return CASES.get(part, SplashPanic)
