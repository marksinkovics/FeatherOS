import json
import os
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
from smoke.cases.usb_keys import Button
from smoke.cases.usb_tablet import Position
from smoke.cases.wm import Border
from smoke.qemu import SendQmpCommand
from smoke.terminal import SHELL_PROMPT

STATS_TIMEOUT_SECONDS = 300
WAIT_SECONDS = 90.0
PICTURE_SECONDS = 5.0
# T15: the dragged window, and the one it passes over.
DRAGGED = ("a", 640, 480, False)
OTHER = ("b", 720, 540, False)
ACTIVITIES = ("drag", "resize", "transition", "switcher", "overview")
# The panels' runs: eight windows from one `wintest --many`, the size P4 asks
# for.
MANY = ("many", 320, 200, False)
MANY_COUNT = 8
# The transition run: workspace switches, each a fade of 120 ms.
SWITCHES = 10
SWITCH_PAUSE_SECONDS = 0.45
TAB_PAUSE_SECONDS = 0.1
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
    START + rb"compositor: stats (\w+) frames (\d+) slipped (\d+) "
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
ACTIVITY_FRAMES = re.compile(
    START + rb"compositor: stats activity (\w+) frames (\d+)\r?\n",
    re.MULTILINE,
)
ACTIVITY_LINE = re.compile(
    START + rb"compositor: stats activity (\w+) (frame_us|input_us) n (\d+) "
    rb"median (\d+) p95 (\d+) max (\d+)\r?\n",
    re.MULTILINE,
)
RESIZE_LINE = re.compile(
    START + rb"compositor: stats resize answers (\d+) n (\d+) median (\d+) "
    rb"p95 (\d+) max (\d+)\r?\n",
    re.MULTILINE,
)
BUDGET_LINE = re.compile(
    START + rb"compositor: stats budget ended (\d+)\r?\n", re.MULTILINE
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
    pages. COMPOSITOR_STATS_ACTIVITY (design M40 8) picks what the stretch
    holds: drag (the default), resize (200 steps of the south-east handle),
    transition (ten pairs of workspace switches), switcher and overview
    (Super+Tab or Super+O over eight 320x200 windows and 200 pointer steps
    over the panel); the lines of the activity must show frames and, for the
    resize, answered size requests."""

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
        self.by_activity = {}
        self.resizes = ()
        self.budget = 0
        self.label = ""
        self.activity = (
            os.environ.get("COMPOSITOR_STATS_ACTIVITY", "") or "drag"
        )
        if self.activity not in ACTIVITIES:
            raise RuntimeError(
                f"COMPOSITOR_STATS_ACTIVITY={self.activity} is not one of "
                + ", ".join(ACTIVITIES)
            )
        self.lockhold = []
        self.late_steps = 0
        self.worst_late = 0.0
        self.windows = []

    @property
    def passed(self):
        build = "Release" if "release" in str(self.args.build_dir) else "Debug"
        what = {
            "drag": f"{STEPS} Super-drag steps of a 640x480 window over "
            "another, which left the picture guirender desktop draws",
            "resize": f"{STEPS} steps of the south-east handle of a 640x480 "
            "window over another",
            "transition": f"{2 * SWITCHES} workspace switches of two windows",
            "switcher": f"the switcher over {MANY_COUNT} windows, {STEPS} "
            "pointer steps",
            "overview": f"the overview over {MANY_COUNT} windows, {STEPS} "
            "pointer steps",
        }[self.activity]
        return (
            f"{what}, at {self.width}x{self.height}, {build}, gave stats the "
            f"checks accept (frames, slipped, skipped, inputs {self.report}; "
            f"{self.pacing})"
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

    def Picture(self, name, pointer):
        """The screen against guirender desktop's picture of the scene the
        compositor last printed: the decorated windows where it put them."""
        super().Picture(name, self.output, pointer, seconds=PICTURE_SECONDS)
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

    def Sweep(self):
        """STEPS pointer positions that go to and fro along the middle of the
        screen, over whatever a panel shows there."""
        left, right = self.width // 4, 3 * self.width // 4
        half = STEPS // 2
        points = []
        for step in range(1, STEPS + 1):
            span = step if step <= half else STEPS - step
            points.append(
                (left + (right - left) * span // half, self.height // 2)
            )
        return points

    def SuperKey(self, key):
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        self.Tap(key)
        self.Chord((SUPER_KEY, False))

    def GoTo(self, pixel):
        """Moves the tablet to the pixel, going elsewhere first so that the
        move is reported."""
        self.Absolute(
            TabletFor(NEUTRAL[0], self.width),
            TabletFor(NEUTRAL[1], self.height),
        )
        time.sleep(SETTLE_SECONDS)
        self.Absolute(
            TabletFor(pixel[0], self.width), TabletFor(pixel[1], self.height)
        )
        time.sleep(SETTLE_SECONDS)

    def Stretch(self, geometry, press, others):
        """What the stretch between F9 and F10 does, once the pointer is
        where the activity starts; returns the pointer's last pixel."""
        if self.activity == "drag":
            points, _ = DragPath(press, geometry, (self.width, self.height))
            self.Chord((SUPER_KEY, True))
            time.sleep(SETTLE_SECONDS)
            self.Press(True)
            time.sleep(SETTLE_SECONDS)
            self.Drag(points)
            time.sleep(SETTLE_SECONDS)
            self.Press(False)
            self.Chord((SUPER_KEY, False))
            return points[-1]
        if self.activity == "resize":
            # The south-east handle's corner pixel of the frame.
            points, _ = DragPath(press, geometry, (self.width, self.height))
            self.Press(True)
            time.sleep(SETTLE_SECONDS)
            self.Drag(points)
            time.sleep(SETTLE_SECONDS)
            self.Press(False)
            return points[-1]
        if self.activity == "transition":
            for _ in range(SWITCHES):
                self.SuperKey("2")
                time.sleep(SWITCH_PAUSE_SECONDS)
                self.SuperKey("1")
                time.sleep(SWITCH_PAUSE_SECONDS)
            return press
        points = self.Sweep()
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        if self.activity == "switcher":
            self.Tap("tab")
            time.sleep(SETTLE_SECONDS)
            for _ in range(MANY_COUNT):
                self.Tap("tab")
                time.sleep(TAB_PAUSE_SECONDS)
            self.Drag(points)
            time.sleep(SETTLE_SECONDS)
            self.Tap("esc")
            self.Chord((SUPER_KEY, False))
        else:
            self.Tap("o")
            self.Chord((SUPER_KEY, False))
            time.sleep(SETTLE_SECONDS)
            self.Drag(points)
            time.sleep(SETTLE_SECONDS)
            self.Tap("esc")
        return points[-1]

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
        panel = self.activity in ("switcher", "overview")
        clients = (MANY,) * MANY_COUNT if panel else (OTHER, DRAGGED)
        starts = (
            [f"wintest --many {MANY_COUNT} --size {MANY[1]}x{MANY[2]}"]
            if panel
            else [
                f"wintest --title {title} --size {w}x{h}"
                for title, w, h, _ in clients
            ]
        )
        yield from self.Type(
            "compositor --log --dev --stats"
            + "".join(f' --start "{start}"' for start in starts)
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
            "the windows",
            lambda: (lambda found: found if found[0] else None)(
                self.Mapped(self.output, ready, clients, by_size=not panel)
            ),
        )
        yield from self.Await(
            "the first frames", lambda: IDLE.search(self.output, mark)
        )
        geometry = press = other = None
        if not panel:
            by_title = {window["title"]: window for window in windows}
            dragged = by_title[DRAGGED[0]]
            other = by_title[OTHER[0]]
            self.Picture("two windows", None)
            geometry = tuple(dragged[key] for key in ("x", "y", "w", "h"))
        self.part = self.activity
        if self.activity == "drag":
            # The window mapped last is on top, and a press raises the one it
            # lands on; under the other, only a point the other leaves free
            # is on the dragged one.
            if windows.index(dragged) > windows.index(other):
                press = (
                    geometry[0] + CLICK_OFFSET,
                    geometry[1] + CLICK_OFFSET,
                )
            else:
                press = UncoveredPoint(
                    geometry, tuple(other[key] for key in ("x", "y", "w", "h"))
                )
            if press is None:
                self.Fail("no point of the dragged window is uncovered")
        elif self.activity == "resize":
            # The window mapped last is the top one, whichever of the two
            # clients that is; the border and the title bar of its frame
            # (32 px) surround its content.
            top = windows[-1]
            geometry = tuple(top[key] for key in ("x", "y", "w", "h"))
            border = Border("dusk")
            frame = (
                geometry[0] - border,
                geometry[1] - 32 - border,
                geometry[2] + 2 * border,
                geometry[3] + 32 + 2 * border,
            )
            press = (frame[0] + frame[2] - 1, frame[1] + frame[3] - 1)
            geometry = frame
        else:
            press = (self.width // 4, self.height // 2)
        # The tablet is where the last run left it; go elsewhere first so
        # the move to the press point is reported.
        self.GoTo(press)
        mark = len(self.output)
        self.Tap("f9")
        time.sleep(SETTLE_SECONDS)
        last = self.Stretch(geometry, press, other)
        time.sleep(SETTLE_SECONDS)
        self.Tap("f10")
        head = yield from self.Await(
            "the stats", lambda: STATS_HEAD.search(self.output, mark)
        )
        yield from self.Await(
            "all stats lines",
            lambda: BUDGET_LINE.search(self.output, head.end()),
        )
        self.CheckStats(head, head.end())
        yield from self.Await(
            "the last frame", lambda: IDLE.search(self.output, head.end())
        )
        if self.activity == "drag":
            self.Picture("after the drag", last)
        self.part = "end"
        before = len(self.output)
        self.Tap("ctrl", "alt", "backspace")
        yield from self.Await(
            "the prompt", lambda: SHELL_PROMPT.search(self.output, before)
        )

    def CheckStats(self, head, end):
        label = head.group(1).decode()
        frames, slipped, skipped, inputs, stored = (
            int(g) for g in head.groups()[1:]
        )
        if frames == 0 or stored == 0:
            self.Fail(f"stats counted {frames} frames")
        if slipped > frames:
            self.Fail(f"{slipped} slipped frames of {frames}")
        # The tablet's driver may fold two reports sent within one poll into
        # one, so a few steps can go unseen; none can be seen twice.
        if self.activity != "transition" and not (
            STEPS * 9 // 10 <= inputs <= STEPS
        ):
            self.Fail(f"stats saw {inputs} pointer steps, {STEPS} were sent")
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
        counts = {
            found.group(1).decode(): int(found.group(2))
            for found in ACTIVITY_FRAMES.finditer(self.output, end)
        }
        if set(counts) != {"none", *ACTIVITIES}:
            self.Fail(f"stats counted the activities {sorted(counts)} only")
        if sum(counts.values()) != frames:
            self.Fail(f"{sum(counts.values())} frames by activity of {frames}")
        if counts[self.activity] == 0:
            self.Fail(f"no frame of the {self.activity} activity was timed")
        for found in ACTIVITY_LINE.finditer(self.output, end):
            name, metric = found.group(1).decode(), found.group(2).decode()
            count, median, p95, worst = (int(g) for g in found.groups()[2:])
            if not (median <= p95 <= worst):
                self.Fail(f"{name} {metric}: median, p95, max out of order")
            if count > counts[name]:
                self.Fail(f"{name} {metric}: {count} of {counts[name]} frames")
            if metric == "frame_us":
                self.by_activity[name] = (counts[name], median, p95, worst)
        resizes = RESIZE_LINE.search(self.output, end)
        budget = BUDGET_LINE.search(self.output, end)
        if resizes is None or budget is None:
            self.Fail("no resize or budget line")
        answers = int(resizes.group(1))
        if self.activity == "resize" and answers == 0:
            self.Fail("no answered size request was timed")
        if self.activity != "resize" and answers != 0:
            self.Fail(f"{answers} size requests answered outside a resize")
        if int(resizes.group(2)) > answers:
            self.Fail("more resize samples than answers")
        self.resizes = tuple(int(g) for g in resizes.groups())
        self.budget = int(budget.group(1))
        self.label = label
        self.report = f"{frames} {slipped} {skipped} {inputs}; " + "; ".join(
            f"{name} {'/'.join(str(v) for v in self.metrics[name])}"
            for name in METRICS
        )
        self.report += (
            f"; {label} busiest, "
            + ", ".join(
                f"{name} {values[0]} frames {values[1]}/{values[2]}/"
                f"{values[3]}"
                for name, values in self.by_activity.items()
                if values[0]
            )
            + f"; resize answers {self.resizes[0]} "
            f"{'/'.join(str(v) for v in self.resizes[2:])}; "
            f"budget ended {self.budget}"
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
