import json
import re
import subprocess
import tempfile
import time

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case, SkipCase
from smoke.cases.compositor import (
    GUIRENDER,
    KEYBOARD_MARKER,
    NEUTRAL,
    TABLET_MARKER,
    UNIT_BUILD,
    CascadeFrame,
    Frame,
    LastScene,
    RenderScene,
    SceneFrames,
    TabletFor,
)
from smoke.cases.screen import Difference, ScreenCase
from smoke.cases.usb_keys import Button
from smoke.cases.usb_tablet import Position
from smoke.qemu import SendQmpCommand
from smoke.terminal import SHELL_PROMPT

HOSTILE_TIMEOUT_SECONDS = 300
# The compositor's log lines are limited to a burst of 256 and then ten a
# second (M39 design 3, `compositor --help`).
LOG_BURST = 256
LOG_PER_SECOND = 10
PICTURE_SECONDS = 5.0
WAIT_SECONDS = 60.0
# A frame asked for while another client floods must come within these limits,
# in microseconds (I5). A client's commits cost the loop what 16 KiB of them
# cost per pass: about 100 ms of a Debug build under QEMU's emulation, so
# frames come a few passes late, a few hundred ms and now and then 1 to 2 s;
# without the 16 KiB limit the loop would never leave the flooder and no frame
# would come.
# Requests that commit nothing cost almost nothing, and are held to 500 ms.
FLOOD_FRAME_LIMIT_US = {
    "seen": 8_000_000,
    "small": 8_000_000,
    "maps": 8_000_000,
    "unseen": 500_000,
}
FLOOD_MEDIAN_LIMIT_US = {
    "seen": 2_000_000,
    "small": 2_000_000,
    "maps": 2_000_000,
    "unseen": 250_000,
}
# With 123 windows that owe a frame, another window's frames still come: the
# median and the maximum, in microseconds, against 40 to 100 ms measured. The
# cascade puts every window on one of eight places, so a pass over the scene is
# cheap here whatever their number; the host test counts the passes.
STACK_MEDIAN_LIMIT_US = 500_000
STACK_FRAME_LIMIT_US = 1_500_000
# What MemFree may differ by after 100 clients were killed (KiB): heap the
# compositor kept and caches, far below one leaked buffer pair per client.
MEMFREE_SLACK_KIB = 2048
PROBE = {"x": 0, "y": 0, "w": 240, "h": 160, "title": "probe", "argb": False}
PROBE_STOP = "/tmp/probe.stop"
GATE = "/tmp/hostile-{}.go"
MANY = 33
# One process has at most 8 connections, and three of the 32 places are kept
# for processes that hold a role (M43 1.10): clients with no role fill 29,
# which takes four processes; the shell of --start-role takes the other three.
MAX_PER_PROCESS = 8
MAX_CLIENTS = 29
KEPT_FOR_ROLES = 3
GROUP = ((0, 8), (8, 8), (16, 8), (24, 8))
# The stack of windows (a very small one owes a frame): 23 clients of five
# windows each in four processes, then the covers in a fifth, 24 connections.
# Of the 160 buffers 32 are kept for the shell (M42 1.3), so the others' 123
# windows and the window that measures beside them fit the 128 left.
STACK_TINY = (6, 6, 6, 5)
STACK_WINDOWS = 123
STACK_CONNECTIONS = 24
# The pointer stays here but for the parts that move it: clear of every window.
POINTER = NEUTRAL

# What a background job or the compositor prints while the shell waits for a
# line follows its prompt: "/home> hostile crash: ...". Every pattern ends at
# the newline, so that a line the guest has only begun is never taken for a
# whole one.
START = rb"(?:^|(?<=> ))"
READY = re.compile(
    START + rb"compositor: ready (\d+)x(\d+)\r?\n", re.MULTILINE
)
MAPPED = re.compile(
    START
    + rb"compositor: window (\d+) mapped (-?\d+) (-?\d+) (\d+) (\d+)\r?\n",
    re.MULTILINE,
)
RESOURCES = re.compile(
    START + rb"compositor: resources clients (\d+) objects (\d+) fds (\d+) "
    rb"shared (\d+) gone (\d+)\r?\n",
    re.MULTILINE,
)
DROPPED = re.compile(
    START + rb"compositor: (\d+) log lines dropped\r?\n", re.MULTILINE
)
POPUP_MAPPED = re.compile(
    START
    + rb"compositor: popup (\d+) mapped (-?\d+) (-?\d+) (\d+) (\d+)\r?\n",
    re.MULTILINE,
)
COMPOSITOR_LINE = re.compile(START + rb"compositor: .*\r?\n", re.MULTILINE)
CRASH_NOTICE = re.compile(rb"^\[\d+\] [^\r\n]*compositor --log", re.MULTILINE)


class Aborted(Exception):
    pass


class CompositorHostile(ScreenCase, Case):
    """T14, the compositor against clients that misbehave on purpose. The
    compositor runs on the console with --log and starts a second shell, so
    wintest's robustness modes can be started from it; the
    harness reads the lines they print and the compositor's own, moves the
    pointer and types through QMP, and compares screendumps with
    guirender desktop. After each mode the compositor must still serve a
    new window, show exactly the picture of the windows that remain, and
    have the mapped objects, open descriptors and Shared it had before:
    a crash by a fault and by SIGKILL in the middle of drawing; objects
    smaller than their buffers, unsized, shrunk or let go after the server
    mapped them; ARGB windows claiming opaque areas they lack, with
    sizes that overflow 32 bits; every kind of bad message (wrong sizes,
    unknown opcodes, bad strings, descriptors where none belong, several,
    files, pipes, the terminal, limits); a flood of requests, with another
    window's frames timed alone, flooded and after (I5), and the log
    staying within its budget; a client that never reads, with the pointer
    over it, and one that is cut off when its queue is full; a client that
    stops answering Ping, with a popup open (it must end); 8 clients of
    one process at once and the rest refused; and 100 clients killed in the
    middle of drawing, four at a time."""

    any_screen = True
    serial_input = True
    virtio_keyboard = False
    timeout = HOSTILE_TIMEOUT_SECONDS

    def __init__(self, args):
        super().__init__(args)
        self.InitScreen()
        self.references = tempfile.TemporaryDirectory(prefix="fh-")
        self.output = b""
        self.session = None
        self.steps = None
        self.opened = False
        self.finished = False
        self.typed = 0
        self.waiting = "the start"
        self.part = "start"
        self.pointer = POINTER
        self.probe = dict(PROBE)
        self.base0 = None
        self.base1 = None
        self.gone = 0
        self.started = time.monotonic()
        self.timings = []
        self.measurements = []

    @property
    def passed(self):
        return (
            "the compositor kept running and its picture stayed right "
            "through a crash and a kill mid-draw, lying about object sizes "
            "and opacity, every kind of bad message, a flood (other "
            "windows' frames within bounds, the log within its budget), "
            "clients that never read or never answer Ping (one with a popup "
            "open loses it), 8 clients of one process at "
            "once with the rest refused and 100 killed mid-draw; after each "
            "its mapped objects, descriptors and Shared were what they "
            "were before. " + "; ".join(self.measurements)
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

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return self.finished

    def Stop(self):
        self.CloseScreen()
        self.references.cleanup()

    # Waiting ------------------------------------------------------------

    def Fail(self, message):
        if self.failure is None:
            self.failure = f"{self.part}: {message}"
        raise Aborted

    def Await(self, what, ready, seconds=WAIT_SECONDS):
        """Yields until ready() gives something true, which it returns. The
        limit is checked whenever the guest prints something."""
        self.waiting = what
        deadline = time.monotonic() + seconds
        while True:
            value = ready()
            if value:
                return value
            if time.monotonic() > deadline:
                self.Fail(f"timed out waiting for {what}")
            yield

    def Prompts(self):
        return len(SHELL_PROMPT.findall(self.output))

    def Command(self, line):
        """Types one shell line once the shell shows a prompt for it."""
        yield from self.Await(
            f"a prompt for '{line}'", lambda: self.Prompts() > self.typed
        )
        self.session.process.stdin.write(line.encode() + b"\n")
        self.session.process.stdin.flush()
        self.typed += 1

    def Said(self, mode, pattern, since):
        """The first line `hostile <mode>: <pattern>` after `since`."""
        return re.compile(
            START
            + rb"hostile "
            + mode.encode()
            + rb": "
            + pattern
            + rb"\r?\n",
            re.MULTILINE,
        ).search(self.output, since)

    def Wintest(self, title, pattern, since):
        return re.compile(
            START
            + rb"wintest "
            + title.encode()
            + rb": "
            + pattern
            + rb"\r?\n",
            re.MULTILINE,
        ).search(self.output, since)

    def Failures(self, mode, since):
        """The `FAIL` lines a hostile client printed."""
        found = re.compile(
            START
            + rb"hostile "
            + mode.encode()
            + rb": [^\r\n]*FAIL[^\r\n]*\r?\n",
            re.MULTILINE,
        ).findall(self.output, since)
        return [line.decode(errors="replace") for line in found]

    def Resources(self, clients, gone, since, with_buffers=False):
        for found in RESOURCES.finditer(self.output, since):
            values = tuple(int(group) for group in found.groups())
            if values[0] == clients and values[4] >= gone:
                if with_buffers and values[1] == 0:
                    continue
                return found, values[1:4]
        return None

    def Expect(self, what, clients, gone, expected, since):
        """Waits for a resources line of `clients` clients after at least
        `gone` connections ended whose first values (objects, descriptors,
        Shared) are `expected`, and returns it. Until then the wait says what
        the last such line showed, which is what a failure reports."""
        self.waiting = what
        deadline = time.monotonic() + WAIT_SECONDS
        while True:
            seen = None
            for found in RESOURCES.finditer(self.output, since):
                values = tuple(int(group) for group in found.groups())
                if values[0] == clients and values[4] >= gone:
                    seen = values[1 : 1 + len(expected)]
                    if seen == expected:
                        return found
            if seen is not None:
                self.waiting = (
                    f"{what} (the compositor has objects, fds, shared "
                    f"{seen} where {expected} were expected)"
                )
            if time.monotonic() > deadline:
                self.Fail(f"timed out waiting for {self.waiting}")
            yield

    def Mapped(self, since, width, height, count=1):
        windows = []
        for found in MAPPED.finditer(self.output, since):
            number, x, y, w, h = (int(group) for group in found.groups())
            if (w, h) == (width, height):
                windows.append({"number": number, "x": x, "y": y})
                if len(windows) == count:
                    return windows
        return None

    # The screen --------------------------------------------------------------

    def Absolute(self, x, y):
        SendQmpCommand(
            self.channel,
            self.command_id + 1,
            "input-send-event",
            {"events": list(Position(x, y))},
        )
        self.command_id += 1

    def Pointer(self, pixel):
        """Puts the pointer at the pixel; the next picture checks it."""
        self.Absolute(
            TabletFor(pixel[0], self.width), TabletFor(pixel[1], self.height)
        )
        self.pointer = pixel

    def Click(self):
        for down in (True, False):
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button("left", down)]},
            )
            self.command_id += 1

    def Expected(self, scene, popups, hollow):
        """guirender desktop's picture of the scene the compositor printed.
        `hollow` is the frame number of the window of a client that lies
        about its pixels, when it is in the scene: its buffer is transparent
        (what the client drew), where its pattern would be."""
        lines = scene.decode().splitlines()
        if hollow is not None:
            for index, line in enumerate(lines):
                fields = line.split(" ", 6)
                if fields[0] == "frame" and int(fields[1]) == hollow:
                    flags = [] if fields[5] == "-" else fields[5].split(",")
                    flags += ["fill=000000"]
                    if "argb" not in flags:
                        flags.append("argb")
                    fields[5] = ",".join(flags)
                    lines[index] = " ".join(fields)
        return bytearray(
            RenderScene(
                self.references.name,
                self.width,
                self.height,
                ("\n".join(lines) + "\n").encode(),
                self.pointer,
                popups,
            )
        )

    def Picture(self, name, windows, edit=None, hollow=False):
        """The screen against the picture of the scene the compositor last
        printed, once that scene lists exactly the windows given (a popup is
        no window: it goes above them), with the pointer where the harness put
        it. `hollow` lets one window more be listed, whose content is
        transparent (a lie about its pixels). A scene that does not give the
        picture is looked at again when the compositor prints another; the
        same scene again is a failure."""
        titles = sorted(w["title"] for w in windows if not w.get("popup"))
        popups = [
            (w["x"], w["y"], w["w"], w["h"], w["title"])
            for w in windows
            if w.get("popup")
        ]
        self.waiting = f"the scene for {name}"
        deadline = time.monotonic() + WAIT_SECONDS
        failed = None
        while True:
            scene = LastScene(self.output)
            if failed is not None and scene == failed[0]:
                self.Fail(f"{name}: {failed[1]}")
            frames = SceneFrames(scene) if scene is not None else []
            listed = sorted(frame["title"] for frame in frames)
            extra = [frame for frame in frames if frame["title"] not in titles]
            fits = (
                scene is not None
                and all(title in listed for title in titles)
                and len(extra) == (1 if hollow else 0)
                and len(listed) == len(titles) + (1 if hollow else 0)
            )
            if fits:
                lie = extra[0]["number"] if hollow else None
                # The one window more is the lying client's, which sets no
                # title: not whatever else a part left behind.
                if hollow and (
                    extra[0]["app"] != hollow or extra[0]["title"] != ""
                ):
                    self.Fail(
                        f"{name}: the window more in the scene is "
                        f"{extra[0]['app']} '{extra[0]['title']}', not "
                        f"{hollow}"
                    )
                expected = self.Expected(scene, popups, lie)
                if edit is not None:
                    expected = edit(expected)
                wanted = bytes(expected)
                failure = self.Dump(
                    lambda pixels, wanted=wanted: Difference(
                        pixels, wanted, self.width
                    ),
                    PICTURE_SECONDS,
                )
                if failure is None:
                    return
                failed = (scene, failure)
                self.waiting = f"a picture for {name} ({failure})"
            if time.monotonic() > deadline:
                self.Fail(f"timed out waiting for {self.waiting}")
            yield

    def Pin(self, name, expected):
        """The frames of the scene the compositor last printed are the
        policy's numbers (design 1.3), bottom to top."""
        scene = LastScene(self.output)
        frames = SceneFrames(scene) if scene is not None else []
        found = [(f["x"], f["y"], f["w"], f["h"]) for f in frames]
        if found != list(expected):
            self.Fail(
                f"{name}: the frames are {found}, the policy's numbers are "
                f"{list(expected)}"
            )

    def Black(self, x, y, width, height):
        """An edit that paints the rectangle (clipped) black."""

        def Paint(pixels):
            for row in range(max(y, 0), min(y + height, self.height)):
                start = 3 * (row * self.width + max(x, 0))
                end = 3 * (row * self.width + min(x + width, self.width))
                pixels[start:end] = bytes(end - start)
            return pixels

        return Paint

    def KeepCorners(self, edit, x, y, width, height, radius=5):
        """The edit, but for the two bottom corner squares of the content
        rectangle (the content's rounded corners, dusk's 6 px less its 1 px
        border), which the frame paints and a claim does not reach."""

        def Paint(pixels):
            squares = [
                (cx, row)
                for cx in (x, x + width - radius)
                for row in range(y + height - radius, y + height)
            ]
            kept = {
                (cx, row): bytes(
                    pixels[
                        3 * (row * self.width + cx) : 3
                        * (row * self.width + cx + radius)
                    ]
                )
                for cx, row in squares
            }
            edit(pixels)
            for (cx, row), saved in kept.items():
                start = 3 * (row * self.width + cx)
                pixels[start : start + len(saved)] = saved
            return pixels

        return Paint

    # Parts -------------------------------------------------------------------

    def Release(self, mode):
        yield from self.Command(f"echo go > {GATE.format(mode)}")

    def Settled(self, connections, what):
        """The compositor has dropped the `connections` connections of the
        part and one more that proves it still serves a client (a window that
        asks for frames), and its mapped objects, descriptors and Shared are
        what they were."""
        self.gone += connections + 1
        mark = len(self.output)
        yield from self.Command(
            "wintest --title ok --size 100x80 --frames 5 &"
        )
        yield from self.Await(
            "a new window to be presented",
            lambda: self.Wintest("ok", rb"presented", mark),
        )
        yield from self.Await(
            "the new window's five frames",
            lambda: self.Wintest("ok", rb"done", mark),
        )
        yield from self.Expect(
            f"the compositor to drop its {connections} + 1 clients after "
            f"{what} and have what it had",
            1,
            self.gone,
            self.base1,
            mark,
        )
        yield from self.Picture(f"after {what}", [self.probe])

    def Crash(self):
        for how in ("fault", "kill"):
            self.part = f"crash by {how}"
            mark = len(self.output)
            yield from self.Command(
                "wintest --crash" + (" kill" if how == "kill" else "") + " &"
            )
            yield from self.Await(
                "the client to be mid-draw",
                lambda mark=mark: self.Said(
                    "crash", rb"window up, dying.*", mark
                ),
            )
            yield from self.Settled(1, self.part)

    def LieSize(self):
        self.part = "lie-size"
        mark = len(self.output)
        yield from self.Command("wintest --lie-size &")
        found = yield from self.Await(
            "the report",
            lambda: self.Said(
                "lie-size", rb"(\d+) checks, (\d+) failed", mark
            ),
        )
        if int(found.group(2)) != 0 or int(found.group(1)) < 6:
            self.Fail(
                f"{found.group(0).decode()}: "
                + "; ".join(self.Failures("lie-size", mark))
            )
        yield from self.Settled(int(found.group(1)) - 1, self.part)

    def LieOpaque(self):
        # The window claims opaque areas it lacks with transparent pixels, so
        # what the compositor believes shows as black; outside the claim, and
        # outside the window, the picture is the probe's. (variant, the
        # claim's part of the 200x120 window: x, y, width, height)
        for variant, clip in (
            ("all", (0, 0, 200, 120)),
            ("part", (0, 0, 100, 60)),
            ("outside", (100, 60, 100, 60)),
        ):
            self.part = f"lie-opaque {variant}"
            mark = len(self.output)
            yield from self.Command(
                "wintest --lie-opaque"
                + ("" if variant == "all" else f" {variant}")
                + " &"
            )
            yield from self.Await(
                "the window",
                lambda mark=mark: self.Said(
                    "lie-opaque", rb"[a-z]+: presented.*", mark
                ),
            )
            window = yield from self.Await(
                "its mapped line",
                lambda mark=mark: self.Mapped(mark, 200, 120),
            )
            at = window[0]
            yield from self.Picture(
                f"transparent window claiming {variant}",
                [self.probe],
                self.KeepCorners(
                    self.Black(
                        at["x"] + clip[0], at["y"] + clip[1], clip[2], clip[3]
                    ),
                    at["x"],
                    at["y"],
                    200,
                    120,
                ),
                hollow="hostile-lie-opaque",
            )
            yield from self.Release("lie-opaque")
            yield from self.Await(
                "the client to leave",
                lambda mark=mark: self.Said(
                    "lie-opaque", rb"[a-z]+: leaving.*", mark
                ),
            )
            yield from self.Settled(1, self.part)

    def BadMessage(self):
        self.part = "bad-message"
        mark = len(self.output)
        yield from self.Command("wintest --bad-message all &")
        found = yield from self.Await(
            "every kind to have been sent",
            lambda: self.Said(
                "bad-message", rb"(\d+) kinds, (\d+) failed", mark
            ),
            120.0,
        )
        kinds, failed = int(found.group(1)), int(found.group(2))
        if failed != 0 or kinds < 40:
            self.Fail(
                f"{found.group(0).decode()}: "
                + "; ".join(self.Failures("bad-message", mark))
            )
        self.measurements.append(f"{kinds} kinds of bad message")
        yield from self.Settled(kinds, self.part)

    def NoRead(self):
        self.part = "no-read"
        mark = len(self.output)
        yield from self.Command("wintest --no-read &")
        yield from self.Await(
            "the window", lambda: self.Said("no-read", rb"window up.*", mark)
        )
        window = (
            yield from self.Await(
                "its mapped line", lambda: self.Mapped(mark, 248, 168)
            )
        )[0]
        noread = {
            "x": window["x"],
            "y": window["y"],
            "w": 248,
            "h": 168,
            "title": "noread",
            "argb": False,
        }
        windows = [self.probe, noread]
        yield from self.Picture("the window that does not read", windows)
        # The pointer enters and moves over it and clicks: all queued for a
        # client that never reads.
        for dx, dy in ((30, 30), (80, 60)):
            self.Pointer((noread["x"] + dx, noread["y"] + dy))
            yield from self.Picture("pointer over it", windows)
        self.Click()
        yield from self.Await(
            "seven seconds without reading",
            lambda: self.Said("no-read", rb"\d+ s without reading", mark),
        )
        # Past five seconds the compositor holds it unresponsive: motion is
        # dropped, and a click and the pointer leaving still work.
        for dx, dy in ((100, 90), (60, 40)):
            self.Pointer((noread["x"] + dx, noread["y"] + dy))
            yield from self.Picture("pointer over it, later", windows)
        self.Pointer(POINTER)
        yield from self.Picture("pointer away", windows)
        # Another client is served meanwhile.
        yield from self.Ok("beside a client that does not read")
        yield from self.Release("no-read")
        found = yield from self.Await(
            "what it read at last",
            lambda: self.Said(
                "no-read",
                rb"read now: enter (\d+) motion (\d+) button (\d+) key (\d+); "
                rb"connection (\w+)",
                mark,
            ),
        )
        enter, button = int(found.group(1)), int(found.group(3))
        if found.group(5) != b"alive" or enter < 1 or button != 2:
            self.Fail(f"it read: {found.group(0).decode()}")
        yield from self.Settled(1, self.part)

    def Ok(self, what):
        """A new window is presented while the other clients are as they are;
        it is one connection more for the count."""
        mark = len(self.output)
        self.gone += 1
        yield from self.Command(
            "wintest --title ok --size 100x80 --frames 5 &"
        )
        yield from self.Await(
            f"a window to be presented {what}",
            lambda: self.Wintest("ok", rb"done", mark),
        )

    def NoReadFill(self):
        self.part = "no-read fill"
        mark = len(self.output)
        yield from self.Command("wintest --no-read fill &")
        found = yield from self.Await(
            "the client to be cut off",
            lambda: self.Said("no-read", rb"fill: sent .*", mark),
        )
        if b"cut the connection" not in found.group(0):
            self.Fail(found.group(0).decode())
        self.measurements.append(
            "a client that stopped reading was cut off: "
            + found.group(0).decode().split("fill: ")[1].split(";")[0]
        )
        yield from self.Settled(1, self.part)

    def Clipboard(self):
        self.part = "clipboard"
        mark = len(self.output)
        yield from self.Command("wintest --clipboard &")
        found = yield from self.Await(
            "the clipboard checks",
            lambda: self.Said(
                "clipboard", rb"(?:done|FAILED|cannot .*)", mark
            ),
        )
        if found.group(0).split(b": ", 1)[1].strip() != b"done":
            self.Fail(self.output[mark:].decode(errors="replace"))
        self.measurements.append(
            "the clipboard kept 64 KiB, refused bad text and the wrong serial"
        )
        yield from self.Settled(1, self.part)

    def Hang(self):
        self.part = "hang"
        mark = len(self.output)
        yield from self.Command("wintest --hang &")
        yield from self.Await(
            "the window", lambda: self.Said("hang", rb"window up.*", mark)
        )
        window = (
            yield from self.Await(
                "its mapped line", lambda: self.Mapped(mark, 256, 176)
            )
        )[0]
        hang = {
            "x": window["x"],
            "y": window["y"],
            "w": 256,
            "h": 176,
            "title": "hang",
            "argb": False,
        }
        windows = [self.probe, hang]
        yield from self.Picture("the window that does not answer", windows)
        yield from self.Await(
            "its first Ping",
            lambda: self.Said("hang", rb"ping \d+ seen, not answering", mark),
        )
        yield from self.Await(
            "seven seconds without an answer",
            lambda: self.Said("hang", rb"\d+ s without an answer", mark),
        )
        # Unresponsive since five seconds: its window is still drawn and the
        # pointer entering it is told, but motion is not sent.
        for dx, dy in ((30, 30), (70, 50)):
            self.Pointer((hang["x"] + dx, hang["y"] + dy))
            yield from self.Picture("pointer over the window", windows)
        yield from self.Ok("beside a client that does not answer")
        yield from self.Release("hang")
        found = yield from self.Await(
            "what it heard while silent",
            lambda: self.Said(
                "hang", rb"heard while silent: enter (\d+) motion (\d+)", mark
            ),
        )
        if int(found.group(1)) < 1 or int(found.group(2)) != 0:
            self.Fail(f"it heard: {found.group(0).decode()}")
        yield from self.Await(
            "its answer", lambda: self.Said("hang", rb"answered", mark)
        )
        # Answered: motion is sent again. The pointer moves until it is heard.
        places = (
            (hang["x"] + 40, hang["y"] + 40),
            (hang["x"] + 90, hang["y"] + 70),
        )
        moves = 0
        while not self.Said(
            "hang", rb"motion after the answer: (?:yes|no)", mark
        ):
            self.Pointer(places[moves % 2])
            moves += 1
            time.sleep(0.2)
            yield
        verdict = self.Said(
            "hang", rb"motion after the answer: (?:yes|no)", mark
        )
        if b"yes" not in verdict.group(0):
            self.Fail(f"{verdict.group(0).decode()} after {moves} moves")
        self.Pointer(POINTER)
        yield from self.Settled(1, self.part)

    def HangPopup(self):
        self.part = "hang-popup"
        mark = len(self.output)
        yield from self.Command("wintest --hang-popup &")
        yield from self.Await(
            "the window",
            lambda: self.Said("hang-popup", rb"window up.*", mark),
        )
        window = (
            yield from self.Await(
                "its mapped line", lambda: self.Mapped(mark, 256, 176)
            )
        )[0]
        hang = {
            "x": window["x"],
            "y": window["y"],
            "w": 256,
            "h": 176,
            "title": "hangpopup",
            "argb": False,
        }
        windows = [self.probe, hang]
        # A press gives the window the focus, which the popup needs.
        self.Pointer((hang["x"] + 30, hang["y"] + 30))
        time.sleep(0.5)
        self.Click()
        found = yield from self.Await(
            "its popup", lambda: POPUP_MAPPED.search(self.output, mark)
        )
        x, y, w, h = (int(group) for group in found.groups()[1:])
        popup = {
            "x": x,
            "y": y,
            "w": w,
            "h": h,
            "title": "hangpopup popup",
            "argb": True,
            "popup": True,
        }
        yield from self.Await(
            "the client to stop answering",
            lambda: self.Said("hang-popup", rb"popup open.*", mark),
        )
        yield from self.Picture(
            "the popup of a client that still answers", [*windows, popup]
        )
        yield from self.Await(
            "nine seconds without an answer",
            lambda: self.Said("hang-popup", rb"\d+ s without an answer", mark),
        )
        # Unresponsive: the compositor ended the popup, the window stays.
        yield from self.Picture("after the client stopped answering", windows)
        yield from self.Release("hang-popup")
        found = yield from self.Await(
            "what it heard",
            lambda: self.Said(
                "hang-popup",
                rb"heard: popup done (\d+); connection (\w+)",
                mark,
            ),
        )
        if found.group(1) != b"1" or found.group(2) != b"alive":
            self.Fail(f"it heard: {found.group(0).decode()}")
        self.Pointer(POINTER)
        yield from self.Settled(1, self.part)

    def Many(self):
        self.part = "many"
        # Everything the probe holds goes, so that 32 clients fit.
        yield from self.StopProbe()
        yield from self.Expect(
            "no clients and what the compositor started with",
            0,
            self.gone,
            self.base0,
            0,
        )
        # One process asks for 33 connections and gets 8.
        mark = len(self.output)
        yield from self.Command(f"wintest --many {MANY} --tag p &")
        found = yield from self.Await(
            "8 windows and the refusals of one process",
            lambda: self.Said(
                "many-p",
                rb"(\d+) accepted, (\d+) refused "
                rb"\(error (\d+) \"([^\"]*)\"\), (\d+) presented",
                mark,
            ),
        )
        accepted, refused, code, text, presented = (
            found.group(i).decode() for i in (1, 2, 3, 4, 5)
        )
        if (accepted, refused, code, text, presented) != (
            str(MAX_PER_PROCESS),
            str(MANY - MAX_PER_PROCESS),
            "7",
            "too many connections of this program",
            str(MAX_PER_PROCESS),
        ):
            self.Fail(found.group(0).decode())
        self.gone += MANY - MAX_PER_PROCESS
        windows = self.Mapped(mark, 138, 64, MAX_PER_PROCESS)
        if windows is None:
            self.Fail("not all 8 windows were reported mapped")
        yield from self.Expect(
            "8 clients, one object and one descriptor each",
            MAX_PER_PROCESS,
            self.gone,
            (self.base0[0] + MAX_PER_PROCESS, self.base0[1] + MAX_PER_PROCESS),
            mark,
        )
        yield from self.Release("many-p")
        yield from self.Await(
            "the 8 to leave",
            lambda: self.Said(
                "many-p", rb"\d+ of \d+ still connected.*", mark
            ),
        )
        self.gone += MAX_PER_PROCESS
        yield from self.Expect(
            "no clients again and what the compositor started with",
            0,
            self.gone,
            self.base0,
            mark,
        )

        # Four processes of 8 ask for 32 places: 29 windows, the last three
        # refused with "too many clients", those kept for a role untouched.
        mark = len(self.output)
        for index, (offset, count) in enumerate(GROUP):
            tag = "abcd"[index]
            window_count = min(count, MAX_CLIENTS - offset)
            yield from self.Command(
                f"wintest --many {count} --offset {offset} --tag {tag} &"
            )
            found = yield from self.Await(
                f"the windows of process {tag}",
                lambda tag=tag: self.Said(
                    f"many-{tag}",
                    rb"(\d+) accepted, (\d+) refused "
                    rb"\(error (\d+) \"([^\"]*)\"\), (\d+) presented",
                    mark,
                ),
            )
            accepted, refused, code, text, presented = (
                found.group(i).decode() for i in (1, 2, 3, 4, 5)
            )
            expected = (
                str(window_count),
                str(count - window_count),
                "7" if window_count < count else "0",
                "too many clients" if window_count < count else "",
                str(window_count),
            )
            if (accepted, refused, code, text, presented) != expected:
                self.Fail(f"{tag}: {found.group(0).decode()}")
        # A frame is never narrower than the four buttons: 140, so the
        # content rectangle of a 96 px buffer is 138 wide.
        windows = self.Mapped(mark, 138, 64, MAX_CLIENTS)
        if windows is None:
            self.Fail(f"not all {MAX_CLIENTS} windows were reported mapped")
        patterns = [
            {
                "x": window["x"],
                "y": window["y"],
                "w": 96,
                "h": 64,
                "title": f"many {index + 1}",
                "argb": False,
            }
            for index, window in enumerate(windows)
        ]
        yield from self.Picture("29 windows", patterns)
        # The 29 windows of 96x64 are 140x98 frames in the cascade, the last
        # ones moved up into the work area (the output ends at 768 or more).
        self.Pin(
            "29 windows",
            [
                CascadeFrame(96, 64, index, (self.width, self.height))
                for index in range(MAX_CLIENTS)
            ],
        )
        self.gone += KEPT_FOR_ROLES  # the three turned away
        # One mapped object and one descriptor each, and the refused ones'
        # descriptors closed.
        found = yield from self.Expect(
            "29 clients, one object and one descriptor each",
            MAX_CLIENTS,
            self.gone,
            (self.base0[0] + MAX_CLIENTS, self.base0[1] + MAX_CLIENTS),
            mark,
        )
        if int(found.group(4)) <= self.base0[2]:
            self.Fail("29 windows added no Shared")
        # The 29 are taken: a program with no role is turned away, and the
        # shell the compositor started with --start-role still connects, in
        # the three places kept for it.
        said = (
            rb"(\d+) accepted, (\d+) refused "
            rb"\(error (\d+) \"([^\"]*)\"\), (\d+) presented"
        )
        yield from self.Command("wintest --many 1 --offset 40 --tag z &")
        found = yield from self.Await(
            "the refusal of a program with no role",
            lambda: self.Said("many-z", said, mark),
        )
        if tuple(found.group(i) for i in (1, 2, 3, 4, 5)) != (
            b"0",
            b"1",
            b"7",
            b"too many clients",
            b"0",
        ):
            self.Fail(found.group(0).decode())
        self.gone += 1
        yield from self.Release("role-many-r")
        found = yield from self.Await(
            "the three windows of the role holder",
            lambda: self.Said("role-many-r", said, mark),
        )
        if tuple(found.group(i) for i in (1, 2, 3, 4, 5)) != (
            b"3",
            b"0",
            b"0",
            b"",
            b"3",
        ):
            self.Fail(found.group(0).decode())
        yield from self.Expect(
            "32 clients, the kept places taken by the role holder",
            MAX_CLIENTS + KEPT_FOR_ROLES,
            self.gone,
            (
                self.base0[0] + MAX_CLIENTS + KEPT_FOR_ROLES,
                self.base0[1] + MAX_CLIENTS + KEPT_FOR_ROLES,
            ),
            mark,
        )
        # One at a time: the shell's echo of the next command would cut the
        # line a process that leaves prints.
        for name in (
            "many-z",
            "role-many-r",
            "many-a",
            "many-b",
            "many-c",
            "many-d",
        ):
            yield from self.Release(name)
            yield from self.Await(
                f"{name} to leave",
                lambda name=name: self.Said(
                    name, rb"\d+ of \d+ still connected.*", mark
                ),
            )
        self.gone += MAX_CLIENTS + KEPT_FOR_ROLES
        yield from self.Expect(
            "no clients again and what the compositor started with",
            0,
            self.gone,
            self.base0,
            mark,
        )
        self.measurements.append(
            "8 of 33 from one process; 29 from four with the rest refused, "
            "and the role holder's 3 in the places kept for it"
        )
        yield from self.StartProbe()

    def StopProbe(self):
        yield from self.Command(f"echo go > {PROBE_STOP}")
        self.gone += 1

    def StartProbe(self):
        mark = len(self.output)
        yield from self.Command(
            f"wintest --title probe --size 240x160 --stop-file {PROBE_STOP} &"
        )
        window = (
            yield from self.Await(
                "the probe's window", lambda: self.Mapped(mark, 240, 160)
            )
        )[0]
        self.probe = dict(PROBE, x=window["x"], y=window["y"])
        yield from self.Await(
            "the probe to be presented",
            lambda: self.Wintest("probe", rb"presented", mark),
        )
        if self.base1 is not None:
            yield from self.Expect(
                "the probe again and what the compositor had with it",
                1,
                self.gone,
                self.base1,
                mark,
            )
        else:
            # The first line with the probe's buffer in it, not the one a
            # moment before its window had one.
            found = yield from self.Await(
                "the resources with the probe",
                lambda: self.Resources(1, self.gone, mark, True),
            )
            self.base1 = found[1]
        yield from self.Picture("the probe", [self.probe])
        self.Pin("the probe", [Frame(240, 160, 0)])

    def Timed(self, what):
        """A new window asks for 30 frames alone, and says how long each took
        (a median in microseconds, and the maximum)."""
        mark = len(self.output)
        self.gone += 1
        yield from self.Command("wintest --under-flood 30 none &")
        found = yield from self.Await(
            f"the timings {what}",
            lambda: self.Said(
                "under-flood",
                rb"(?:alone: frames (\d+) median (\d+) us p95 (\d+) us "
                rb"max (\d+) us|cannot show the window)",
                mark,
            ),
            120.0,
        )
        if found.group(1) is None:
            self.Fail(f"the new window could not be shown {what}")
        frames, median, _, worst = (int(found.group(i)) for i in (1, 2, 3, 4))
        if frames != 30:
            self.Fail(f"only {frames} frames {what}")
        return median, worst

    def Stack(self):
        """115 small windows that owe a frame, eight big ones above them, from
        five processes (one has at most 8 connections): the compositor must
        find which are covered once for all of them, so a new window's frames
        still come (I5)."""
        self.part = "stack"
        alone, _ = yield from self.Timed("without the stack")
        mark = len(self.output)
        windows = connections = 0
        steps = [(f"s{i}", str(count)) for i, count in enumerate(STACK_TINY)]
        steps.append(("c", "cover"))
        for tag, argument in steps:
            yield from self.Command(
                f"wintest --stack {argument} --tag {tag} &"
            )
            found = yield from self.Await(
                f"the windows of process {tag}",
                lambda tag=tag: self.Said(
                    f"stack-{tag}",
                    rb"(\d+) windows up on (\d+) connections",
                    mark,
                ),
                120.0,
            )
            windows += int(found.group(1))
            connections += int(found.group(2))
        if (windows, connections) != (STACK_WINDOWS, STACK_CONNECTIONS):
            self.Fail(f"{windows} windows on {connections} connections")
        median, worst = yield from self.Timed("beside the stack")
        self.measurements.append(
            f"{STACK_WINDOWS} windows owing frames: median "
            f"{median / 1000:.0f} ms, max {worst / 1000:.0f} ms, alone "
            f"{alone / 1000:.0f} ms"
        )
        if median > STACK_MEDIAN_LIMIT_US or worst > STACK_FRAME_LIMIT_US:
            self.Fail(
                f"frames took {median} us (at most {worst} us) beside "
                f"{STACK_WINDOWS} windows owing one, {alone} us without them"
            )
        # One at a time: the shell's echo of the next command would cut the
        # line a process that leaves prints.
        for tag, _ in steps:
            yield from self.Release(f"stack-{tag}")
            yield from self.Await(
                f"the clients of process {tag} to leave",
                lambda tag=tag: self.Said(f"stack-{tag}", rb"leaving", mark),
            )
        yield from self.Settled(STACK_CONNECTIONS, self.part)

    def Flood(self):
        self.part = "flood"
        mark = len(self.output)
        yield from self.Command("wintest --flood 3000 &")
        found = yield from self.Await(
            "the flood to end",
            lambda: self.Said("flood", rb"\d+ requests, .*", mark),
        )
        flood = found.group(0).decode().split("flood: ")[1]
        if "kept it" not in flood:
            self.Fail(f"the server did not keep a flooding client: {flood}")
        self.measurements.append(f"flood: {flood.split(';')[0]}")
        yield from self.Settled(1, "a flood")

        # The probe's frames while another client floods (I5).
        for kind in ("small", "seen", "maps", "unseen"):
            yield from self.UnderFlood(kind)

    def UnderFlood(self, kind):
        """A window asks for 30 frames alone, then while another client
        floods (`seen`: commits that damage the flooder's window, `small`:
        commits that damage one pixel, `maps`: a 32 MiB buffer made and
        destroyed over and over, `unseen`: requests that change nothing on the
        screen), then after."""
        self.part = f"frames under a flood of {kind} requests"
        mark = len(self.output)
        began = time.monotonic()
        yield from self.Command(
            "wintest --under-flood 30"
            + ("" if kind == "seen" else f" {kind}")
            + " &"
        )
        pattern = (
            rb"%s: frames (\d+) median (\d+) us p95 (\d+) us max (\d+) us"
        )
        numbers = {}
        for name in ("alone", "flooded", "after"):
            found = yield from self.Await(
                f"the {name} timings",
                lambda name=name: self.Said(
                    "under-flood", pattern % name.encode(), mark
                ),
                120.0,
            )
            numbers[name] = tuple(int(found.group(i)) for i in (1, 2, 3, 4))
        flooder = yield from self.Await(
            "the flooding client's report",
            lambda: self.Said("flood", rb"\d+ requests, .*", mark),
        )
        elapsed = time.monotonic() - began
        self.measurements.append(
            f"{kind} flood: "
            + ", ".join(
                f"{name} median {median / 1000:.0f} ms "
                f"p95 {p95 / 1000:.0f} ms max {worst / 1000:.0f} ms"
                for name, (_, median, p95, worst) in numbers.items()
            )
        )
        if numbers["flooded"][0] != 30:
            self.Fail(f"only {numbers['flooded'][0]} frames while flooded")
        if (
            numbers["flooded"][3] > FLOOD_FRAME_LIMIT_US[kind]
            or numbers["flooded"][1] > FLOOD_MEDIAN_LIMIT_US[kind]
        ):
            self.Fail(
                f"frames took too long while another client flooded: {numbers}"
            )
        report = flooder.group(0).decode().split("flood: ")[1]
        self.measurements.append("flooder: " + report.split(";")[0])
        # A frame that waits for the whole flood has been starved by it: the
        # read limit makes the loop leave the flooder after 16 KiB, so the
        # worst frame is a few passes, far from the flood's length.
        flood_ms = int(re.search(r" in (\d+) ms", report).group(1))
        if numbers["flooded"][3] > flood_ms * 500:
            self.Fail(
                f"a frame waited {numbers['flooded'][3]} us of a flood that "
                f"lasted {flood_ms} ms"
            )
        # The log stays within its budget however fast windows map and unmap.
        lines = len(COMPOSITOR_LINE.findall(self.output, mark))
        dropped = DROPPED.findall(self.output, mark)
        # Two budgets (window lines, and idle and resources lines), and a
        # notice for dropped window lines before each window line that
        # follows some.
        allowed = 3 * (LOG_BURST + int(elapsed * LOG_PER_SECOND)) + 8
        if lines > allowed:
            self.Fail(
                f"the compositor printed {lines} lines while a client "
                f"flooded, the budget allows about {allowed}"
            )
        self.measurements.append(
            f"{lines} compositor lines during the {kind} flood, "
            f"{sum(int(n) for n in dropped)} dropped"
        )
        yield from self.Settled(2, f"a flood of {kind} requests")

    def Churn(self):
        self.part = "churn"
        mark = len(self.output)
        yield from self.Command("wintest --churn 100 &")
        found = yield from self.Await(
            "100 clients killed",
            lambda: self.Said(
                "churn",
                rb"(\d+) clients killed mid-draw, (\d+) ended otherwise; "
                rb"MemFree before (\d+) after (\d+) KiB; "
                rb"Shared before (\d+) after (\d+) KiB",
                mark,
            ),
            180.0,
        )
        killed, other, free_before, free_after, shared_before, shared_after = (
            int(found.group(i)) for i in range(1, 7)
        )
        if killed != 100 or other != 0:
            self.Fail(found.group(0).decode())
        if shared_after != shared_before:
            self.Fail(
                f"Shared went from {shared_before} to {shared_after} KiB"
            )
        if free_before - free_after > MEMFREE_SLACK_KIB:
            self.Fail(
                f"MemFree fell from {free_before} to {free_after} KiB after "
                "100 clients were killed mid-draw"
            )
        self.measurements.append(
            f"100 killed mid-draw: MemFree {free_before} to {free_after} KiB, "
            f"Shared {shared_before} to {shared_after} KiB"
        )
        yield from self.Settled(100, self.part)

    # The run ---------------------------------------------------------------

    def ScreenTaken(self):
        """Another program owns the console's screen: a compositor started
        now says so and ends, and frees its name, so the real one can
        start."""
        self.part = "the screen owned by another program"
        mark = len(self.output)
        yield from self.Command("wintest --hold-screen &")
        yield from self.Await(
            "the other program to hold the screen",
            lambda: self.Said("hold-screen", rb"holding the screen", mark),
        )
        yield from self.Command("compositor --log")
        yield from self.Await(
            "the refusal",
            lambda: re.search(
                START + rb"compositor: another program has this console's "
                rb"screen\r?\n",
                self.output[mark:],
                re.MULTILINE,
            ),
        )
        yield from self.Release("hold-screen")
        yield from self.Await(
            "the screen to be given back",
            lambda: self.Said("hold-screen", rb"released the screen", mark),
        )

    def Plan(self):
        yield from self.Await(
            "the keyboard and the tablet",
            lambda: (
                KEYBOARD_MARKER.encode() in self.output
                and TABLET_MARKER.encode() in self.output
            ),
        )
        yield from self.ScreenTaken()
        self.part = "start"
        # The compositor holds the console: it runs in the foreground and
        # starts a second shell, which the harness types the clients into.
        yield from self.Command(
            "compositor --log --dev --start shell "
            '--start-role shell "wintest --role-many --offset 30 --tag r"'
        )
        ready = yield from self.Await(
            "the compositor", lambda: READY.search(self.output)
        )
        if (int(ready.group(1)), int(ready.group(2))) != (
            self.width,
            self.height,
        ):
            self.Fail(
                f"the screen is {ready.group(1).decode()}x"
                f"{ready.group(2).decode()}, expected "
                f"{self.width}x{self.height}"
            )
        found = yield from self.Await(
            "its first resources line",
            lambda: self.Resources(0, 0, ready.end()),
        )
        self.base0 = found[1]
        self.Pointer(POINTER)
        yield from self.StartProbe()
        for part in (
            self.Crash,
            self.LieSize,
            self.LieOpaque,
            self.BadMessage,
            self.NoRead,
            self.NoReadFill,
            self.Clipboard,
            self.Hang,
            self.HangPopup,
            self.Many,
            self.Stack,
            self.Flood,
            self.Churn,
        ):
            self.timings.append((part.__name__, time.monotonic()))
            yield from part()
        self.timings.append(("end", time.monotonic()))
        self.measurements.append(
            "parts: "
            + ", ".join(
                f"{name} {end - start:.0f} s"
                for (name, start), (_, end) in zip(
                    self.timings, self.timings[1:]
                )
            )
        )

    def OnOutput(self, session, clean_output):
        if self.finished:
            return
        self.session = session
        self.output = clean_output
        try:
            if not self.opened:
                self.OpenScreen()
                self.opened = True
            if self.steps is None:
                self.steps = self.Plan()
            next(self.steps)
        except StopIteration:
            self.finished = True
        except Aborted:
            self.finished = True
        except (OSError, RuntimeError, ValueError, json.JSONDecodeError) as e:
            self.failure = f"screendump or QMP failed: {e}"
            self.finished = True
        if self.failure is not None:
            self.finished = True

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        crashed = CRASH_NOTICE.search(result.output.encode())
        if crashed is not None:
            return f"the compositor ended: {crashed.group(0).decode()}"
        if not self.finished:
            return (
                f"the session ended early while waiting for {self.waiting} "
                f"in part '{self.part}'{result.limit_note}"
            )
        return None
