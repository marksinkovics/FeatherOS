import json
import re
import subprocess
import time

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SkipCase
from smoke.cases.compositor import (
    CLICK_OFFSET,
    GUIRENDER,
    KEYBOARD_MARKER,
    NEUTRAL,
    READY,
    SETTLE_SECONDS,
    SUPER_KEY,
    TABLET_MARKER,
    UNIT_BUILD,
    Compositor,
    TabletFor,
)
from smoke.cases.screen import Difference
from smoke.cases.usb_keys import Button
from smoke.cases.usb_tablet import Position
from smoke.qemu import SendQmpCommand
from smoke.terminal import SHELL_PROMPT

STATS_TIMEOUT_SECONDS = 300
WAIT_SECONDS = 90.0
PICTURE_SECONDS = 5.0
# T15: the dragged window, and the one it passes over.
DRAGGED = ("a", 640, 480, False)
OTHER = ("b", 720, 540, False)
STEPS = 200
# The harness sends one step every 20 ms, the compositor's frame grid, by
# absolute deadlines so a late send does not move the later ones. The guest
# cannot inject pointer events itself (no uinput), so QMP paces the drag; a
# step that is sent late is counted in the PASS line.
STEP_SECONDS = 0.020
LATE_SECONDS = 0.005
# A drag out by up to this far, then back to part of the way.
REACH = (300, 200)
START = rb"(?:^|(?<=> ))"
STATS_HEAD = re.compile(
    START + rb"compositor: stats drag frames (\d+) slipped (\d+) "
    rb"skipped (\d+) inputs (\d+) stored (\d+)\r?\n",
    re.MULTILINE,
)
STATS_LINE = re.compile(
    START + rb"compositor: stats (\w+) n (\d+) median (\d+) p95 (\d+) "
    rb"max (\d+)\r?\n",
    re.MULTILINE,
)
METRICS = (
    "frame_us",
    "paint_us",
    "present_us",
    "late_us",
    "timeout_us",
    "input_us",
    "pixels",
)
LOCKHOLD = re.compile(START + rb"shmtest: lockhold (.*?)\r?\n", re.MULTILINE)
IDLE = re.compile(
    START + rb"compositor: idle after (\d+) frames\r?\n", re.MULTILINE
)


class Aborted(Exception):
    pass


def DragPath(start, window, screen):
    """The pointer's pixel at each of the STEPS steps and where the window
    ends, for a window at `window` (x, y, w, h) that is pressed at `start`:
    out by up to REACH inside the screen, then back to a third of the way in
    x and half in y."""
    x, y, w, h = window
    reach_x = max(min(REACH[0], screen[0] - w - x), 0)
    reach_y = max(min(REACH[1], screen[1] - h - y), 0)
    end_x = reach_x // 3
    end_y = reach_y // 2
    half = STEPS // 2
    points = []
    for step in range(1, STEPS + 1):
        if step <= half:
            dx = reach_x * step // half
            dy = reach_y * step // half
        else:
            back = step - half
            dx = reach_x - (reach_x - end_x) * back // half
            dy = reach_y - (reach_y - end_y) * back // half
        points.append((start[0] + dx, start[1] + dy))
    return points, (end_x, end_y)


def UncoveredPoint(window, other):
    """A point near a corner of `window` that `other` does not cover."""
    x, y, w, h = window
    ox, oy, ow, oh = other
    for px, py in (
        (x + CLICK_OFFSET, y + CLICK_OFFSET),
        (x + w - CLICK_OFFSET, y + CLICK_OFFSET),
        (x + CLICK_OFFSET, y + h - CLICK_OFFSET),
        (x + w - CLICK_OFFSET, y + h - CLICK_OFFSET),
    ):
        if not (ox <= px < ox + ow and oy <= py < oy + oh):
            return px, py
    return None


class CompositorStats(Compositor):
    """T15, the proof run of M39 step D1: the compositor with --stats shows
    one 640x480 window over a 720x540 one, and 200 steps of a Super drag move
    the 640x480 window while the harness paces them at 20 ms by QMP. F9 and
    F10 mark the stretch the compositor times. The case checks the picture
    before and after against guirender desktop, that the stats lines are
    there and add up (frames drawn, the steps the compositor saw), and
    prints them. It sets no limit on any time. Before the compositor it runs
    `shmtest lockhold` for the cost of mmap and munmap of 8192 and 16384
    pages."""

    timeout = STATS_TIMEOUT_SECONDS

    def __init__(self, args):
        super().__init__(args)
        self.output = b""
        self.steps = None
        self.typed = 0
        self.waiting = "the start"
        self.part = "start"
        self.report = ""
        self.head = None
        self.metrics = {}
        self.lockhold = []
        self.late_steps = 0
        self.worst_late = 0.0
        self.windows = []

    @property
    def passed(self):
        build = "Release" if "release" in str(self.args.build_dir) else "Debug"
        return (
            f"{STEPS} Super-drag steps of a 640x480 window over another at "
            f"{self.width}x{self.height}, {build}, left the picture "
            f"guirender desktop draws and gave stats the checks accept "
            f"(frames, slipped, skipped, inputs {self.report}; {self.pacing})"
        ) + (" lockhold: " + "; ".join(self.lockhold) if self.lockhold else "")

    @property
    def pacing(self):
        return (
            f"{self.late_steps} steps sent more than "
            f"{LATE_SECONDS * 1000:.0f} ms late, the worst "
            f"{self.worst_late * 1000:.1f} ms"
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
        return []

    def Fail(self, message):
        if self.failure is None:
            self.failure = f"{self.part}: {message}"
        raise Aborted

    def Await(self, what, ready, seconds=WAIT_SECONDS):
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

    def Type(self, line):
        yield from self.Await(
            f"a prompt for '{line}'", lambda: self.Prompts() > self.typed
        )
        self.session.process.stdin.write(line.encode() + b"\n")
        self.session.process.stdin.flush()
        self.typed += 1

    def Press(self, down):
        SendQmpCommand(
            self.channel,
            self.command_id + 1,
            "input-send-event",
            {"events": [Button("left", down)]},
        )
        self.command_id += 1

    def Picture(self, name, windows, pointer):
        expected = self.RenderWindows(windows, pointer)
        self.Step(
            name,
            lambda pixels: Difference(pixels, expected, self.width),
            PICTURE_SECONDS,
        )
        if self.failure is not None:
            self.failure = f"{self.part}: {self.failure}"
            raise Aborted

    def Drag(self, points):
        """Sends a step at each 20 ms deadline without waiting for QMP's
        reply, which can take several ms on a loaded host and would delay the
        next step; the replies are read once the drag is over."""
        origin = time.monotonic()
        ids = set()
        for step, (px, py) in enumerate(points, 1):
            deadline = origin + step * STEP_SECONDS
            wait = deadline - time.monotonic()
            if wait > 0.002:
                time.sleep(wait - 0.0015)
            while time.monotonic() < deadline:
                pass
            late = time.monotonic() - deadline
            if late > LATE_SECONDS:
                self.late_steps += 1
            self.worst_late = max(self.worst_late, late)
            self.command_id += 1
            ids.add(self.command_id)
            request = {
                "execute": "input-send-event",
                "id": self.command_id,
                "arguments": {
                    "events": list(
                        Position(
                            TabletFor(px, self.width),
                            TabletFor(py, self.height),
                        )
                    )
                },
            }
            self.channel.write(json.dumps(request).encode() + b"\r\n")
            self.channel.flush()
        while ids:
            response = json.loads(self.channel.readline())
            if "error" in response:
                raise RuntimeError(response["error"].get("desc", "QMP error"))
            ids.discard(response.get("id"))

    def Lockhold(self):
        self.part = "lockhold"
        yield from self.Type("shmtest lockhold")
        yield from self.Await(
            "shmtest lockhold",
            lambda: (
                b"shmtest: lockhold ok" in self.output
                or b"shmtest: lockhold:" in self.output
            ),
        )
        if b"shmtest: lockhold:" in self.output:
            self.Fail("shmtest lockhold failed")
        self.lockhold = [
            found.group(1).decode().replace(" pages", "p")
            for found in LOCKHOLD.finditer(self.output)
            if found.group(1) != b"ok"
        ]

    def Plan(self):
        yield from self.Await(
            "the keyboard and the tablet",
            lambda: (
                KEYBOARD_MARKER.encode() in self.output
                and TABLET_MARKER.encode() in self.output
            ),
        )
        yield from self.Lockhold()
        self.part = "start"
        clients = (OTHER, DRAGGED)
        yield from self.Type(
            "compositor --log --dev --stats"
            + "".join(
                f' --start "wintest --title {title} --size {w}x{h}"'
                for title, w, h, _ in clients
            )
        )
        ready = yield from self.Await(
            "the compositor",
            lambda: list(READY.finditer(self.output))[-1:] or None,
        )
        ready = ready[0]
        if (int(ready.group(1)), int(ready.group(2))) != (
            self.width,
            self.height,
        ):
            self.Fail(
                f"the screen is {ready.group(1).decode()}x"
                f"{ready.group(2).decode()}, expected "
                f"{self.width}x{self.height}"
            )
        windows, mark = yield from self.Await(
            "both windows",
            lambda: (lambda found: found if found[0] else None)(
                self.Mapped(self.output, ready, clients)
            ),
        )
        yield from self.Await(
            "the first frames", lambda: IDLE.search(self.output, mark)
        )
        by_title = {window["title"]: window for window in windows}
        dragged = by_title[DRAGGED[0]]
        other = by_title[OTHER[0]]
        self.Picture("two windows", windows, None)
        self.part = "drag"
        geometry = tuple(dragged[key] for key in ("x", "y", "w", "h"))
        # The window mapped last is on top, and a press raises the one it
        # lands on; under the other, only a point the other leaves free is
        # on the dragged one.
        if windows.index(dragged) > windows.index(other):
            press = (geometry[0] + CLICK_OFFSET, geometry[1] + CLICK_OFFSET)
        else:
            press = UncoveredPoint(
                geometry, tuple(other[key] for key in ("x", "y", "w", "h"))
            )
        if press is None:
            self.Fail("no point of the dragged window is uncovered")
        points, end = DragPath(press, geometry, (self.width, self.height))
        # The tablet is where the last run left it; go elsewhere first so
        # the move to the press point is reported.
        self.Absolute(
            TabletFor(NEUTRAL[0], self.width),
            TabletFor(NEUTRAL[1], self.height),
        )
        time.sleep(SETTLE_SECONDS)
        self.Absolute(
            TabletFor(press[0], self.width), TabletFor(press[1], self.height)
        )
        time.sleep(SETTLE_SECONDS)
        mark = len(self.output)
        self.Tap("f9")
        time.sleep(SETTLE_SECONDS)
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        self.Press(True)
        time.sleep(SETTLE_SECONDS)
        self.Drag(points)
        time.sleep(SETTLE_SECONDS)
        self.Press(False)
        self.Chord((SUPER_KEY, False))
        time.sleep(SETTLE_SECONDS)
        self.Tap("f10")
        head = yield from self.Await(
            "the stats", lambda: STATS_HEAD.search(self.output, mark)
        )
        yield from self.Await(
            "all stats lines",
            lambda: (
                len(list(STATS_LINE.finditer(self.output, head.end())))
                >= len(METRICS)
            ),
        )
        self.CheckStats(head, head.end())
        moved = dict(dragged)
        moved["x"] += end[0]
        moved["y"] += end[1]
        yield from self.Await(
            "the last frame", lambda: IDLE.search(self.output, head.end())
        )
        self.Picture("after the drag", [other, moved], points[-1])
        self.part = "end"
        before = len(self.output)
        self.Tap("ctrl", "alt", "backspace")
        yield from self.Await(
            "the prompt", lambda: SHELL_PROMPT.search(self.output, before)
        )

    def CheckStats(self, head, end):
        frames, slipped, skipped, inputs, stored = (
            int(g) for g in head.groups()
        )
        if frames == 0 or stored == 0:
            self.Fail(f"stats counted {frames} frames")
        if slipped > frames:
            self.Fail(f"{slipped} slipped frames of {frames}")
        # The tablet's driver may fold two reports sent within one poll into
        # one, so a few steps can go unseen; none can be seen twice.
        if not STEPS * 9 // 10 <= inputs <= STEPS:
            self.Fail(f"stats saw {inputs} drag steps, {STEPS} were sent")
        for found in STATS_LINE.finditer(self.output, end):
            name = found.group(1).decode()
            count, median, p95, worst = (int(g) for g in found.groups()[1:])
            if name not in METRICS:
                continue
            if not (median <= p95 <= worst):
                self.Fail(f"{name}: median, p95 and max are out of order")
            if name == "timeout_us":
                if count > stored:
                    self.Fail(f"{name}: {count} samples of {stored}")
            elif name != "input_us" and count != stored:
                self.Fail(f"{name}: {count} samples of {stored}")
            if name == "pixels" and worst == 0:
                self.Fail("no pixels were painted")
            self.metrics[name] = (median, p95, worst)
        if set(self.metrics) != set(METRICS):
            self.Fail(f"stats lines for {sorted(self.metrics)} only")
        self.report = f"{frames} {slipped} {skipped} {inputs}; " + "; ".join(
            f"{name} {'/'.join(str(v) for v in self.metrics[name])}"
            for name in METRICS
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
        if not self.finished:
            return (
                f"the session ended early while waiting for {self.waiting} "
                f"in part '{self.part}'{result.limit_note}"
            )
        return None
