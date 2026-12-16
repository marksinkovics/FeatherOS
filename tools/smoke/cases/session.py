import datetime
import json
import os
import re
import subprocess
import tempfile
import threading
import time
from pathlib import Path

import create_usb_disks as usb_disks
from create_test_disk import FAT16_START, ROOT_START
from zoneinfo import ZoneInfo

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case, SkipCase
from smoke.cases.compositor import GUIRENDER, SYSTEM
from smoke.cases.screen import ScreenCase
from smoke.cases.usb_keys import Button
from smoke.cases.usb_tablet import Position
from smoke.disk_checks import (
    E2fsck,
    IsMarkedClean,
    NeedsRecovery,
    PartitionBytes,
)
from smoke.qemu import SendQmpCommand

SESSION_TIMEOUT_SECONDS = 300
SUPER_KEY = "meta_l"
SETTLE_SECONDS = 1.0
PICTURE_SECONDS = 20.0
RESTART_SECONDS = 45
# lock.idle=1 is 60 s; a key at 35 s moves the lock to 95 s at the earliest.
IDLE_KEY_SECONDS = 35
IDLE_AFTER_KEY_SECONDS = 50
IDLE_LOCK_SECONDS = 90
ABSOLUTE_RANGE = 32767
GREETER_KILLS = 3
WRONG_GUESS = "zebra7"
PASSWORD = "feather"
# Clocks whose renders differ at every pixel the greeter's clock can ink.
CLOCKS = (
    "2026-01-01 00:00",
    "2026-12-28 23:59",
    "2026-05-17 11:11",
    "2026-09-30 08:08",
    "2026-02-22 22:22",
    "2026-07-13 15:45",
)
# Pixels that may differ from the render outside the clock: the caret blinks.
SAME_AT_MOST = 0.003
GREEN = (0x22, 0xAA, 0x22)
RED = (0xCC, 0x22, 0x22)
WINDOW_PIXELS = 30000
# The zone of create_test_disk's zone part: 5:45 from UTC.
ZONE = "Asia/Kathmandu"
READY = re.compile(rb"^compositor: ready (\d+)x(\d+)\r?$", re.MULTILINE)
STARTED = re.compile(
    rb"^desktop: started (compositor|greeter|app) (\d+)\r?$", re.MULTILINE
)
MAPPED = re.compile(rb"^compositor: window (\d+) mapped", re.MULTILINE)
SESSIONTEST_READY = b"sessiontest: ready"
PICTURES = ("login", "login-wrong", "lock", "lock-wait")
HANDOVER_SECONDS = 90
LAST_SAMPLE = 115
VEIL_FIRST = re.compile(
    rb"^compositor: veil first frame differs in (\d+) pixels", re.MULTILINE
)
VEIL_GONE = b"compositor: veil gone"


def Count(pixels, color):
    pattern = bytes(color)
    total = 0
    at = pixels.find(pattern)
    while at >= 0:
        if at % 3 == 0:
            total += 1
        at = pixels.find(pattern, at + 1)
    return total


def Tablet(pixel, side):
    return round(pixel * ABSOLUTE_RANGE / (side - 1))


class SessionLock(ScreenCase, Case):
    """M43 B7, T21 and T24's three kills, on a disk whose account has a
    password: the login picture, a wrong guess and the right password, the
    desktop with a window that turns red at its first key or press, Super+L,
    keys and a click that must not reach that window, the greeter killed
    three times, the compositor killed while locked and desktop killed while
    locked. Pictures are guirender session's, compared outside the clock."""

    any_screen = True
    # The boot has the splash, whose handover is checked (T23).
    handover = True
    serial_input = True
    virtio_keyboard = False
    timeout = SESSION_TIMEOUT_SECONDS
    passed = (
        "the login and lock pictures matched guirender session, a wrong "
        "password was refused, the right one opened the desktop, nothing "
        "typed or clicked under the lock reached the window, and the "
        "greeter, the compositor and desktop killed while locked were "
        "started again"
    )

    def __init__(self, args):
        super().__init__(args)
        self.InitScreen()
        self.references = tempfile.TemporaryDirectory(prefix="fs-")
        self.pictures = {}
        self.mask = None
        self.session = None
        self.opened = False
        self.finished = False
        self.step = 0
        self.deadline = 0.0
        self.what = ""
        self.kills = 0
        self.greeters = 0
        self.compositors = 0
        self.desktops = 0
        self.dumps = []
        self.sampler = None
        self.sampling = True
        self.splash = None
        self.band = (0, 0)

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

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return self.finished

    def Render(self, name, clock):
        path = (
            Path(self.references.name)
            / f"{name}-{clock[5:10]}-{clock[11:13]}.ppm"
        )
        command = [
            str(GUIRENDER),
            "session",
            "--size",
            f"{self.width}x{self.height}",
            "--system",
            str(SYSTEM),
            "--name",
            name,
            "--clock",
            clock,
            "--out",
            str(path),
        ]
        done = subprocess.run(command, capture_output=True, check=False)
        if done.returncode != 0:
            raise RuntimeError(
                f"guirender session {name}: {done.stderr.decode()[:200]}"
            )
        return Path(path).read_bytes().split(b"\n", 3)[3]

    def Start(self):
        if not GUIRENDER.exists():
            raise RuntimeError(
                "guirender is not built: run ./build.sh unit-test first"
            )
        row = 3 * self.width
        for name in PICTURES:
            renders = [self.Render(name, clock) for clock in CLOCKS]
            self.pictures[name] = renders[0]
            top, bottom = self.height, -1
            left, right = self.width, -1
            for other in renders[1:]:
                for y in range(self.height):
                    a = renders[0][y * row : (y + 1) * row]
                    b = other[y * row : (y + 1) * row]
                    if a == b:
                        continue
                    for x in range(self.width):
                        if a[3 * x : 3 * x + 3] != b[3 * x : 3 * x + 3]:
                            top, bottom = min(top, y), max(bottom, y)
                            left, right = min(left, x), max(right, x)
            if bottom < 0:
                raise RuntimeError(f"the clock does not show in {name}")
            self.mask = (
                self.Widen(self.mask, (left, top, right, bottom))
                if self.mask is not None
                else (left, top, right, bottom)
            )
        if self.handover:
            self.PrepareHandover()

    def Boot(self, bar, stage):
        path = Path(self.references.name) / f"boot-{bar}-{stage}.ppm"
        command = [
            str(GUIRENDER),
            "boot",
            "--size",
            f"{self.width}x{self.height}",
            "--sample",
            str(LAST_SAMPLE),
            "--bar",
            str(bar),
            "--stage",
            str(stage),
            "--file",
            str(SYSTEM / "gui" / "boot.ffbp"),
            "--out",
            str(path),
        ]
        subprocess.run(command, capture_output=True, check=True)
        return path.read_bytes().split(b"\n", 3)[3]

    def PrepareHandover(self):
        self.splash = self.Render("handover", CLOCKS[0])
        # The rows the progress bar and the stage line change.
        empty = self.Boot(0, 0)
        row = 3 * self.width
        rows = [
            y
            for y in range(self.height)
            if empty[y * row : (y + 1) * row]
            != self.splash[y * row : (y + 1) * row]
        ]
        self.band = (min(rows), max(rows))

    def Sample(self):
        """Every distinct screen from the start of QEMU to the login screen."""
        deadline = time.monotonic() + HANDOVER_SECONDS
        login = self.Is("login")
        while self.sampling and time.monotonic() < deadline:
            try:
                self.command_id += 1
                SendQmpCommand(
                    self.channel,
                    self.command_id,
                    "screendump",
                    {"filename": self.dump_path},
                )
                pixels = self.ReadDump()
            except (OSError, RuntimeError, ValueError):
                time.sleep(0.05)
                continue
            if not self.dumps or pixels != self.dumps[-1]:
                self.dumps.append(pixels)
                if login(pixels) is None:
                    return
            time.sleep(0.01)

    def OutsideBand(self, pixels, expected):
        row = 3 * self.width
        top, bottom = self.band
        return (
            pixels[: top * row] == expected[: top * row]
            and pixels[(bottom + 1) * row :] == expected[(bottom + 1) * row :]
        )

    def Outside(self, pixels):
        """The pixels not between the splash's last picture and the login."""
        splash, login = self.splash, self.pictures["login"]
        left, top, right, bottom = self.mask
        row = 3 * self.width
        total = 0
        for y in range(self.height):
            span = slice(y * row, (y + 1) * row)
            a, s, t = pixels[span], splash[span], login[span]
            if a in (s, t):
                continue
            for index in range(row):
                low, high = s[index], t[index]
                if low > high:
                    low, high = high, low
                if low <= a[index] <= high:
                    continue
                if not (top <= y <= bottom and left <= index // 3 <= right):
                    total += 1
        return total

    def CheckHandover(self):
        start = next(
            (
                index
                for index, pixels in enumerate(self.dumps)
                if self.OutsideBand(pixels, self.splash)
            ),
            None,
        )
        if start is None:
            return "the splash's last picture was never seen"
        limit = int(self.width * self.height * SAME_AT_MOST)
        between = 0
        for number, pixels in enumerate(self.dumps[start:]):
            if self.OutsideBand(pixels, self.splash):
                continue
            outside = self.Outside(pixels)
            if outside > limit:
                return (
                    f"handover screen {number}: {outside} values are neither "
                    "the splash's, the login's nor between them"
                )
            between += self.Is("login")(pixels) is not None
        if self.Is("login")(self.dumps[-1]) is not None:
            return "the handover did not end at the login screen"
        print(
            f"handover: {len(self.dumps) - start} screens checked, "
            f"{between} between"
        )
        return None

    @staticmethod
    def Widen(first, second):
        return (
            min(first[0], second[0]),
            min(first[1], second[1]),
            max(first[2], second[2]),
            max(first[3], second[3]),
        )

    def Different(self, pixels, expected):
        """The pixels that differ outside the clock's box."""
        left, top, right, bottom = self.mask
        row = 3 * self.width
        total = 0
        for y in range(self.height):
            a = pixels[y * row : (y + 1) * row]
            b = expected[y * row : (y + 1) * row]
            if a == b:
                continue
            for x in range(self.width):
                if (top <= y <= bottom and left <= x <= right) or a[
                    3 * x : 3 * x + 3
                ] == b[3 * x : 3 * x + 3]:
                    continue
                total += 1
        return total

    def Is(self, name):
        limit = int(self.width * self.height * SAME_AT_MOST)

        def Check(pixels):
            own = self.Different(pixels, self.pictures[name])
            if own > limit:
                return f"{own} pixels differ from the {name} picture"
            return None

        return Check

    def NoWindow(self, pixels):
        if Count(pixels, GREEN) + Count(pixels, RED) >= WINDOW_PIXELS // 10:
            return "the window is on the screen"
        return None

    def Window(self, pixels):
        if Count(pixels, RED) > 0:
            return "the window turned red"
        if Count(pixels, GREEN) < WINDOW_PIXELS:
            return "the window is not on the screen"
        return None

    def Fail(self, why):
        if self.failure is None:
            self.failure = why
        self.finished = True

    def Look(self, what, check, seconds=PICTURE_SECONDS):
        failure = self.Dump(check, seconds)
        if failure is not None:
            self.Fail(f"{what}: {failure}")
            return False
        return True

    def Wait(self, what):
        self.deadline = time.monotonic() + RESTART_SECONDS
        self.what = what

    def Late(self):
        if time.monotonic() > self.deadline:
            self.Fail(f"{self.what} did not happen")
        return False

    def Say(self, text):
        self.session.process.stdin.write(text.encode() + b"\n")
        self.session.process.stdin.flush()

    def Type(self, text):
        names = {" ": "spc", "\n": "ret"}
        self.Keys(tuple(names.get(character, character) for character in text))

    def SuperKey(self, key):
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        self.Tap(key)
        self.Chord((SUPER_KEY, False))

    def Click(self, x, y):
        events = list(Position(Tablet(x, self.width), Tablet(y, self.height)))
        for batch in (events, [Button("left", True)], [Button("left", False)]):
            self.command_id += 1
            SendQmpCommand(
                self.channel,
                self.command_id,
                "input-send-event",
                {"events": batch},
            )
            time.sleep(0.2)

    def WindowCentre(self, pixels):
        row = 3 * self.width
        xs, ys = [], []
        for y in range(self.height):
            line = pixels[y * row : (y + 1) * row]
            if bytes(GREEN) not in line:
                continue
            for x in range(self.width):
                if line[3 * x : 3 * x + 3] == bytes(GREEN):
                    xs.append(x)
                    ys.append(y)
        return (min(xs) + max(xs)) // 2, (min(ys) + max(ys)) // 2

    def Count(self, output, pattern):
        return len(pattern.findall(output))

    def Advance(self, output):
        if self.step == 0:
            if (
                SESSIONTEST_READY not in output
                or not READY.search(output)
                or b"desktop: started greeter" not in output
            ):
                return
            if self.sampler is not None:
                self.sampler.join()
            time.sleep(2 * SETTLE_SECONDS)
            if self.handover:
                failure = self.CheckHandover()
                if failure is not None:
                    self.Fail(failure)
                    return
                self.dumps = []
            if not self.Look("the login picture", self.Is("login")):
                return
            self.Type(WRONG_GUESS + "\n")
            self.step = 1
        elif self.step == 1:
            if not self.Look("the wrong picture", self.Is("login-wrong")):
                return
            # The first wrong guess costs a one second wait, in which the
            # field takes nothing.
            time.sleep(4 * SETTLE_SECONDS)
            self.Type(PASSWORD + "\n")
            self.step = 2
        elif self.step == 2:
            if not self.Look("the desktop", self.Window, RESTART_SECONDS):
                return
            self.centre = self.WindowCentre(self.ReadDump())
            self.SuperKey("l")
            self.step = 3
        elif self.step == 3:
            if not self.Look("the lock picture", self.Is("lock")):
                return
            self.Type("qw")
            self.Tap("backspace")
            self.Tap("backspace")
            for key in ("q", "w", "spc", "tab"):
                self.SuperKey(key)
            self.Click(*self.centre)
            self.Click(self.centre[0], max(self.centre[1] - 150, 5))
            time.sleep(SETTLE_SECONDS)
            if not self.Look(
                "the lock picture after the keys", self.Is("lock")
            ):
                return
            self.kills = 0
            self.step = 4
        elif self.step == 4:
            if self.kills >= GREETER_KILLS:
                self.step = 6
                return
            self.greeters = output.count(b"desktop: started greeter")
            self.Say("kill greeter")
            self.Wait("the greeter's death")
            self.step = 5
        elif self.step == 5:
            if output.count(b"sessiontest: killed greeter") <= self.kills:
                self.Late()
                return
            if output.count(b"desktop: started greeter") <= self.greeters:
                self.Late()
                return
            self.kills += 1
            if not self.Look(
                "the screen after the greeter's death", self.NoWindow, 2
            ):
                return
            if not self.Look("the lock picture again", self.Is("lock")):
                return
            self.step = 4
        elif self.step == 6:
            self.Type(PASSWORD + "\n")
            self.step = 61
        elif self.step == 61:
            if not self.Look("the desktop after the unlock", self.Window, 30):
                return
            self.SuperKey("l")
            self.step = 7
        elif self.step == 7:
            if not self.Look("the lock picture again", self.Is("lock")):
                return
            self.compositors = self.Count(output, STARTED)
            self.Say("kill compositor")
            self.Wait("the compositor's death")
            self.step = 8
        elif self.step == 8:
            if (
                b"sessiontest: killed compositor" not in output
                or self.Count(output, STARTED) <= self.compositors
            ):
                self.Late()
                return
            if not self.Look(
                "the screen after the compositor's death", self.Is("lock"), 30
            ):
                return
            self.desktops = self.Count(output, STARTED)
            self.Say("kill desktop")
            self.Wait("desktop's death")
            self.step = 9
        elif self.step == 9:
            if (
                b"sessiontest: killed desktop" not in output
                or self.Count(output, STARTED) <= self.desktops
            ):
                self.Late()
                return
            if not self.Look(
                "the login picture of the new desktop", self.Is("login"), 30
            ):
                return
            self.Say("ps")
            self.Wait("the process list")
            self.step = 10
        elif self.step == 10:
            if b"sessiontest: ps done" not in output:
                self.Late()
                return
            self.finished = True

    def OnOutput(self, session, clean_output):
        if self.finished:
            return
        self.session = session
        try:
            if not self.opened:
                self.OpenScreen()
                self.opened = True
                if self.handover:
                    self.sampler = threading.Thread(target=self.Sample)
                    self.sampler.start()
            self.Advance(clean_output)
        except (OSError, RuntimeError, ValueError, json.JSONDecodeError) as e:
            self.Fail(f"screendump or QMP failed: {e}")

    def Stop(self):
        self.sampling = False
        if self.sampler is not None:
            self.sampler.join()
        self.CloseScreen()
        self.references.cleanup()

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        output = result.captured
        if WRONG_GUESS.encode() in output:
            return "the wrong password is in the session's serial log"
        if self.handover:
            found = VEIL_FIRST.search(output)
            if found is None or found.group(1) != b"0":
                return f"the veil's first frame changed pixels: {found}"
            if VEIL_GONE not in output:
                return "the veil never went"
        return None


SHELL_STARTED = re.compile(rb"^desktop: started shell \d+\r?$", re.MULTILINE)
GREETER_STARTED = re.compile(
    rb"^desktop: started greeter \d+\r?$", re.MULTILINE
)
PS_DONE = re.compile(rb"^sessiontest: ps done \d+\r?$", re.MULTILINE)
PROCESS = re.compile(
    rb"^sessiontest: process \d+ (\S+) uid (-?\d+)\r?$", re.MULTILINE
)
PROCESS_ID = re.compile(
    rb"^sessiontest: process (\d+) wintest uid 1000\r?$", re.MULTILINE
)
NOTES_ID = re.compile(
    rb"^sessiontest: process (\d+) notes uid 1000\r?$", re.MULTILINE
)
# ~/Library is hidden from a confined app but for its own folder, "RW-".
LIBRARY_VIEW = (
    r"r-x /system\r?\nRW- /home/[^\n]+/Library/{}\r?\n"
    r"h-- /home/[^\n]+/Library\r?\n"
)
NOTES_VIEW = re.compile(LIBRARY_VIEW.format("notes") + r"rw- /dev/null\r?\n")
CONFINED_VIEW = re.compile(LIBRARY_VIEW.format("hang") + r"r-- /etc\r?\n")
PERSON = b"1000"
BOOTED = b"Limine transferred control to the kernel"
# 5 s of grace, 2 s to SIGKILL, and room for emulation.
LOG_OUT_SECONDS = 15
SHELL_SECONDS = 5.0


class SessionEnd(SessionLock):
    """M43 B8, T22 without the refusal, on a disk whose account has no
    password: the desktop at once; log out by Quill's command with a hung
    window, after which nothing of uid 1000 runs and the greeter shows no
    window; Enter starts a session without the old windows; restart boots
    again and signs in again; shut down ends QEMU with a closed journal."""

    handover = False
    reboots = True
    shuts_down = True
    passed = (
        "a person without a password was logged in, logged out with a hung "
        "window, logged in again, restarted and shut down"
    )

    def __init__(self, args):
        super().__init__(args)
        self.listed = 0
        self.asked = 0.0

    def Command(self, words):
        """Runs a command that asks first: Quill, its name, then the dialog's
        second button."""
        time.sleep(SHELL_SECONDS)
        self.SuperKey("spc")
        time.sleep(SHELL_SECONDS)
        self.Type(words)
        time.sleep(SETTLE_SECONDS)
        self.Tap("ret")
        time.sleep(SHELL_SECONDS)
        self.Tap("tab")
        time.sleep(SETTLE_SECONDS)
        self.Tap("spc")

    def Launch(self, words):
        """Starts an app by name from Quill, after the first window was
        checked: a Notes window at start would cover it."""
        self.SuperKey("spc")
        time.sleep(SHELL_SECONDS)
        self.Type(words)
        time.sleep(SETTLE_SECONDS)
        self.Tap("ret")
        time.sleep(SHELL_SECONDS)

    def Shown(self, pixels):
        # The hung window can map on top, its shadow over most of this one.
        if Count(pixels, RED) > 0:
            return "the window turned red"
        if Count(pixels, GREEN) < WINDOW_PIXELS // 10:
            return "the window is not on the screen"
        return None

    def AskProcesses(self, output):
        self.listed = len(PS_DONE.findall(output))
        self.Say("ps")

    def Processes(self, output):
        """The (name, uid) of the listing asked for last, or None."""
        ends = list(PS_DONE.finditer(output))
        if len(ends) <= self.listed:
            return None
        end = ends[self.listed]
        begin = ends[self.listed - 1].end() if self.listed > 0 else 0
        return PROCESS.findall(output[begin : end.start()])

    def Next(self, what):
        self.step += 1
        self.Wait(what)

    def Advance(self, output):
        shells = self.Count(output, SHELL_STARTED)
        greeters = self.Count(output, GREETER_STARTED)
        if self.step == 0:
            if SESSIONTEST_READY not in output or shells < 1:
                return
            time.sleep(SHELL_SECONDS)
            if greeters != 0:
                self.Fail("a person without a password was shown a greeter")
            elif self.Look("the first session's window", self.Shown):
                self.Launch("Notes")
                self.AskProcesses(output)
                self.Next("the first listing")
        elif self.step == 1:
            found = self.Processes(output)
            if found is None:
                self.Late()
                return
            names = {name for name, uid in found if uid == PERSON}
            if not {b"deskshell", b"wintest"} <= names:
                self.Fail(f"the session does not run as uid 1000: {found}")
                return
            # S8-0: the Hang entry has a view, so one wintest holds it.
            for pid in PROCESS_ID.findall(output) + NOTES_ID.findall(output):
                self.Say(f"cat /proc/{pid.decode()}/view")
            time.sleep(SETTLE_SECONDS)
            self.Command("log out")
            self.asked = time.monotonic()
            self.Next("the greeter after log out")
        elif self.step == 2:
            if greeters < 1:
                self.Late()
                return
            if time.monotonic() - self.asked > LOG_OUT_SECONDS:
                self.Fail("log out with a hung window was too slow")
                return
            time.sleep(SHELL_SECONDS)
            if self.Look("the screen after log out", self.NoWindow):
                self.AskProcesses(output)
                self.Next("the listing after log out")
        elif self.step == 3:
            found = self.Processes(output)
            if found is None:
                self.Late()
                return
            left = [name for name, uid in found if uid == PERSON]
            if left or shells != 1:
                self.Fail(f"the session's processes are left: {left}")
                return
            self.Tap("ret")
            self.Next("the second session")
        elif self.step == 4:
            if shells < 2:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            if self.Look("the second session's screen", self.NoWindow):
                self.Command("restart")
                self.Next("the restart")
        elif self.step == 5:
            if self.Count(output, READY) < 2 or shells < 3:
                self.Late()
                return
            if output.count(SESSIONTEST_READY) < 2:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            # The ending screen of the old boot was a greeter; the new one
            # has none.
            second = output.rsplit(BOOTED, 1)[-1]
            if GREETER_STARTED.search(second):
                self.Fail("the new boot did not log in by itself")
            elif self.Look("the window after the restart", self.Shown):
                self.Command("shut down")
                self.Next("the shutdown")
        elif self.step == 6:
            self.Late()

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not CONFINED_VIEW.search(result.output):
            return "no wintest of the session shows the Hang entry's view"
        if not NOTES_VIEW.search(result.output):
            return "Notes does not show its confined view"
        if self.step != 6 or not result.exited_by_itself:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            if NeedsRecovery(volume):
                return "the root's journal was not closed"
            if not IsMarkedClean(volume):
                return "the root was not marked clean by the shutdown"
            return E2fsck(str(volume))


# Past the 5 s an app has and the 2 s after it.
REFUSED_SECONDS = 9


class SessionRefuse(SessionEnd):
    """An app with unsaved work (docs/design/M43.md 1.7a): Notes cancels a log
    out, the second question's "Anyway" ends it all the same, and in the next
    session an unchanged Notes lets a plain log out through."""

    reboots = False
    passed = (
        "an unsaved Notes cancelled a log out, Log Out Anyway logged out, and "
        "a log out with an unchanged Notes went through"
    )

    def LogOut(self, what):
        self.Command("log out")
        self.asked = time.monotonic()
        self.Next(what)

    def AtGreeter(self, greeters, wanted):
        """True once greeter `wanted` is up over no window."""
        if greeters < wanted:
            self.Late()
            return False
        if time.monotonic() - self.asked > LOG_OUT_SECONDS:
            self.Fail("the log out was too slow")
            return False
        time.sleep(SHELL_SECONDS)
        return self.Look("the screen after log out", self.NoWindow)

    def Advance(self, output):
        shells = self.Count(output, SHELL_STARTED)
        greeters = self.Count(output, GREETER_STARTED)
        if self.step == 0:
            if SESSIONTEST_READY not in output or shells < 1:
                return
            time.sleep(SHELL_SECONDS)
            self.Launch("Notes")
            self.Type("unsaved")
            time.sleep(SETTLE_SECONDS)
            self.Command("log out")
            time.sleep(REFUSED_SECONDS)
            self.AskProcesses(output)
            self.Next("the listing after the cancelled log out")
        elif self.step == 1:
            found = self.Processes(output)
            if found is None:
                self.Late()
                return
            names = {name for name, uid in found if uid == PERSON}
            if greeters != 0 or not {b"deskshell", b"notes"} <= names:
                self.Fail(
                    f"an unsaved Notes did not cancel the log out: {found}"
                )
                return
            # Log Out has the focus; Log Out Anyway is after it.
            self.LogOut("the greeter after Log Out Anyway")
        elif self.step == 2:
            if self.AtGreeter(greeters, 1):
                self.Tap("ret")
                self.Next("the second session")
        elif self.step == 3:
            if shells < 2:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            self.Launch("Notes")
            self.LogOut("the greeter after a plain log out")
        elif self.step == 4:
            if self.AtGreeter(greeters, 2):
                self.Tap("ret")
                self.Next("the third session")
        elif self.step == 5:
            if shells < 3:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            self.Command("shut down")
            self.Next("the shutdown")
        elif self.step == 6:
            self.Late()

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if self.step != 6 or not result.exited_by_itself:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        return None


class SessionIdle(SessionLock):
    """M44 D29 on a disk whose account has no password and whose settings
    file says lock.idle=1: the desktop is not locked early, a key (Super+Space
    and Escape) postpones the lock by a whole period, then the idle desktop
    shows the greeter over no window, and Enter opens it again."""

    handover = False
    passed = (
        "the desktop locked itself a minute after the last key and Enter "
        "opened it again"
    )

    def __init__(self, args):
        super().__init__(args)
        self.began = 0.0
        self.keyed = 0.0

    def Advance(self, output):
        shells = self.Count(output, SHELL_STARTED)
        greeters = self.Count(output, GREETER_STARTED)
        if self.step == 0:
            if SESSIONTEST_READY not in output or shells < 1:
                return
            time.sleep(SHELL_SECONDS)
            if greeters != 0:
                self.Fail("the desktop locked before any idle time")
            elif self.Look("the window", self.Window):
                self.began = time.monotonic()
                self.step = 1
        elif self.step == 1:
            if greeters != 0:
                self.Fail("the desktop locked before the idle time")
            elif time.monotonic() - self.began >= IDLE_KEY_SECONDS:
                self.SuperKey("spc")
                time.sleep(SHELL_SECONDS)
                self.Tap("esc")
                self.keyed = time.monotonic()
                self.step = 2
                self.Wait("the idle lock")
                self.deadline += IDLE_LOCK_SECONDS
        elif self.step == 2:
            if greeters < 1:
                self.Late()
            elif time.monotonic() - self.keyed < IDLE_AFTER_KEY_SECONDS:
                self.Fail("a key did not postpone the idle lock")
            else:
                time.sleep(SHELL_SECONDS)
                if self.Look("the locked screen", self.NoWindow):
                    self.Tap("ret")
                    self.step = 3
                    self.Wait("the unlock")
        elif self.step == 3:
            time.sleep(SHELL_SECONDS)
            if self.Look("the screen after the unlock", self.Window):
                self.finished = True

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        return None


POWER_SECONDS = 20
POWER_CHANGED_PIXELS = 20000


class SessionPower(SessionLock):
    """ACPI power button through QMP on a desktop with the shell: the press
    draws the Shut Down confirmation over the screen, and a second press
    while it is open changes nothing. The shell's output is not on the
    console under desktop, so the dialog is seen in the picture."""

    handover = False
    passed = (
        "the power button drew the Shut Down dialog, and a second press left "
        "the screen as it was"
    )

    def __init__(self, args):
        super().__init__(args)
        self.before = None
        self.dialog = None

    def Start(self):
        if self.args.arch != "x86_64":
            raise SkipCase("the ACPI power button is x86-64 only")
        super().Start()

    def Press(self):
        self.command_id += 1
        SendQmpCommand(self.channel, self.command_id, "system_powerdown")

    def Moved(self, pixels):
        own = self.Different(pixels, self.before)
        if own < POWER_CHANGED_PIXELS:
            return f"only {own} pixels changed"
        return None

    def Same(self, pixels):
        own = self.Different(pixels, self.dialog)
        if own > POWER_CHANGED_PIXELS // 20:
            return f"{own} pixels changed"
        return None

    def Advance(self, output):
        if self.step == 0:
            if (
                SESSIONTEST_READY not in output
                or self.Count(output, SHELL_STARTED) < 1
            ):
                return
            time.sleep(SHELL_SECONDS)
            if self.Look("the window", self.Window):
                self.before = self.ReadDump()
                self.Press()
                self.step = 1
        elif self.step == 1:
            if self.Look("the Shut Down dialog", self.Moved, POWER_SECONDS):
                time.sleep(SHELL_SECONDS)
                self.Dump(lambda pixels: None)
                self.dialog = self.ReadDump()
                self.Press()
                self.step = 2
                self.Wait("the second press")
        elif self.step == 2:
            time.sleep(2 * SHELL_SECONDS)
            if self.Look("the screen after a second press", self.Same):
                self.finished = True

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        return None


AUTOMATIC_LOGIN = b"desktop: automatic login of feather"
NO_SHELL_SECONDS = 10


class SessionAutologin(SessionEnd):
    """C4 on a disk whose account has a password and whose settings file says
    autologin=feather: the first desktop of the boot logs in by itself and
    starts no greeter; the lock asks for the password; after log out the
    greeter shows and no shell starts; a desktop that restarts after a crash
    shows the greeter and logs nobody in (I2); the second boot logs in by
    itself again."""

    def __init__(self, args):
        super().__init__(args)
        self.shells = 0
        self.greeter_count = 0
        self.began = 0.0

    passed = (
        "the first desktop logged in by itself, the lock and the login "
        "screen asked for the password, a restarted desktop logged nobody "
        "in and the second boot logged in by itself again"
    )

    def Advance(self, output):
        shells = self.Count(output, SHELL_STARTED)
        greeters = self.Count(output, GREETER_STARTED)
        if self.step == 0:
            if SESSIONTEST_READY not in output or shells < 1:
                return
            time.sleep(SHELL_SECONDS)
            if greeters != 0:
                self.Fail("a greeter started although autologin=feather")
            elif AUTOMATIC_LOGIN not in output:
                self.Fail("the log has no automatic login line")
            elif self.Look("the first window", self.Window):
                self.SuperKey("l")
                self.Next("the lock")
        elif self.step == 1:
            if greeters < 1:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            if not self.Look("the lock", self.NoWindow):
                return
            self.Type(WRONG_GUESS + "\n")
            time.sleep(4 * SETTLE_SECONDS)
            if not self.Look("the screen after a wrong guess", self.NoWindow):
                return
            self.Type(PASSWORD + "\n")
            self.Next("the unlock")
        elif self.step == 2:
            time.sleep(SHELL_SECONDS)
            if not self.Look("the window after the unlock", self.Window):
                return
            self.greeter_count = greeters
            self.Command("log out")
            self.asked = time.monotonic()
            self.Next("the greeter after log out")
        elif self.step == 3:
            if greeters <= self.greeter_count:
                self.Late()
                return
            if time.monotonic() - self.asked > LOG_OUT_SECONDS:
                self.Fail("log out was too slow")
                return
            time.sleep(SHELL_SECONDS)
            if not self.Look("the screen after log out", self.NoWindow):
                return
            self.shells = shells
            self.began = time.monotonic()
            time.sleep(NO_SHELL_SECONDS)
            self.Next("the check that no shell starts")
        elif self.step == 4:
            if shells != self.shells:
                self.Fail("a shell started after log out without a login")
                return
            self.Type(PASSWORD + "\n")
            self.Next("the login")
        elif self.step == 5:
            if shells <= self.shells:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            # --start runs the test window for the boot's first session only.
            if not self.Look("the screen after the login", self.NoWindow):
                return
            self.greeter_count = greeters
            self.desktops = self.Count(output, STARTED)
            self.Say("kill desktop")
            self.Next("desktop's death")
        elif self.step == 6:
            if (
                b"sessiontest: killed desktop" not in output
                or greeters <= self.greeter_count
            ):
                self.Late()
                return
            if output.count(AUTOMATIC_LOGIN) != 1:
                self.Fail("the restarted desktop logged in by itself")
                return
            time.sleep(SHELL_SECONDS)
            if not self.Look("the screen of the new desktop", self.NoWindow):
                return
            self.shells = shells
            self.Type(PASSWORD + "\n")
            self.Next("the login after the restart")
        elif self.step == 7:
            if shells <= self.shells:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            # A new desktop process starts the test window again.
            if self.Look("the window after the second login", self.Window):
                self.Command("restart")
                self.Next("the restart")
        elif self.step == 8:
            if output.count(BOOTED) < 2 or output.count(SESSIONTEST_READY) < 2:
                self.Late()
                return
            second = output.rsplit(BOOTED, 1)[-1]
            if AUTOMATIC_LOGIN not in second:
                self.Late()
                return
            time.sleep(SHELL_SECONDS)
            if GREETER_STARTED.search(second):
                self.Fail("the second boot started a greeter")
            elif self.Look("the window after the restart", self.Shown):
                self.finished = True

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        if WRONG_GUESS.encode() in result.captured:
            return "the wrong password is in the session's serial log"
        return None


def LocalMinutes():
    """The minutes the guest's clock may show, the latest first."""
    now = datetime.datetime.now(ZoneInfo(ZONE))
    return [now - datetime.timedelta(minutes=back) for back in (0, 1, 2)]


class SessionZone(SessionLock):
    """With /etc/timezone set, the login and lock screens' clock is compared
    with guirender session at the host's local time."""

    handover = False
    passed = f"the login and lock screens showed the time of {ZONE}"

    def LocalClock(self, name):
        def Check(pixels):
            failure = self.Is(name)(pixels)
            if failure is not None:
                return failure
            left, top, right, bottom = self.mask
            row = 3 * self.width

            def Wrong(when):
                expected = self.Render(name, f"{when:%Y-%m-%d %H:%M}")
                spans = (
                    (y * row + 3 * left, y * row + 3 * (right + 1))
                    for y in range(top, bottom + 1)
                )
                return sum(pixels[a:b] != expected[a:b] for a, b in spans)

            rows = min(Wrong(when) for when in LocalMinutes())
            if rows == 0:
                return None
            utc = datetime.datetime.now(datetime.timezone.utc)
            return (
                f"the clock is not {LocalMinutes()[0]:%H:%M}, {ZONE}'s "
                f"time: {rows} rows differ, {Wrong(utc)} from UTC's"
            )

        return Check

    def Advance(self, output):
        if self.step == 0:
            if (
                SESSIONTEST_READY not in output
                or not READY.search(output)
                or b"desktop: started greeter" not in output
            ):
                return
            time.sleep(2 * SETTLE_SECONDS)
            if not self.Look("the login clock", self.LocalClock("login")):
                return
            self.Type(PASSWORD + "\n")
            self.step = 1
        elif self.step == 1:
            if not self.Look("the desktop", self.Window, RESTART_SECONDS):
                return
            self.SuperKey("l")
            self.step = 2
        elif self.step == 2:
            if not self.Look("the lock clock", self.LocalClock("lock"), 30):
                return
            self.finished = True

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        return None


COMPOSITOR_STARTED = re.compile(
    rb"^desktop: started compositor \d+\r?$", re.MULTILINE
)
DIGITS = "1234"


class SessionRestart(SessionLock):
    """Apps survive a compositor restart: the Calculator with digits typed
    is on the screen again, pixel for pixel, after the compositor is killed;
    killed again while locked, the lock picture stays, and the right password
    shows the same window, which took none of the keys typed under the
    lock."""

    handover = False
    passed = (
        "the Calculator came back with its digits after the compositor was "
        "killed, and stayed under the lock while it was killed there"
    )

    def __init__(self, args):
        super().__init__(args)
        self.empty = None
        self.typed = None

    def Same(self, expected):
        def Check(pixels):
            if pixels != expected:
                return "the window is not as it was"
            return None

        return Check

    def Stable(self):
        """The screen once two looks a settle time apart agree."""
        previous = None
        deadline = time.monotonic() + PICTURE_SECONDS
        while time.monotonic() < deadline:
            self.Dump(lambda _: None, 1)
            pixels = self.ReadDump()
            if pixels == previous:
                return pixels
            previous = pixels
            time.sleep(2 * SETTLE_SECONDS)
        return previous

    def KillCompositor(self, output):
        self.compositors = self.Count(output, COMPOSITOR_STARTED)
        self.kills = output.count(b"sessiontest: killed compositor")
        self.Say("kill compositor")
        self.Wait("the compositor's death")

    def Restarted(self, output):
        if (
            output.count(b"sessiontest: killed compositor") <= self.kills
            or self.Count(output, COMPOSITOR_STARTED) <= self.compositors
        ):
            return self.Late()
        return True

    def Advance(self, output):
        if self.step == 0:
            if (
                SESSIONTEST_READY not in output
                or not READY.search(output)
                or b"desktop: started greeter" not in output
            ):
                return
            time.sleep(2 * SETTLE_SECONDS)
            if not self.Look("the login picture", self.Is("login")):
                return
            self.Type(PASSWORD + "\n")
            self.Wait("the Calculator's window")
            self.step = 1
        elif self.step == 1:
            if not MAPPED.search(output):
                self.Late()
                return
            time.sleep(4 * SETTLE_SECONDS)
            self.empty = self.Stable()
            self.Type(DIGITS)
            time.sleep(4 * SETTLE_SECONDS)
            self.typed = self.Stable()
            if self.typed == self.empty:
                self.Fail("the digits did not show")
                return
            self.KillCompositor(output)
            self.step = 2
        elif self.step == 2:
            if not self.Restarted(output):
                return
            if not self.Look(
                "the window after the restart", self.Same(self.typed), 30
            ):
                return
            self.SuperKey("l")
            self.step = 3
        elif self.step == 3:
            if not self.Look("the lock picture", self.Is("lock")):
                return
            self.KillCompositor(output)
            self.step = 4
        elif self.step == 4:
            if not self.Restarted(output):
                return
            if not self.Look(
                "the screen after a restart while locked", self.Is("lock"), 30
            ):
                return
            # Long enough for the app to have found the new compositor.
            time.sleep(3)
            # Digits the Calculator would show; Escape empties the field.
            self.Type("56")
            time.sleep(SETTLE_SECONDS)
            self.Tap("esc")
            time.sleep(SETTLE_SECONDS)
            if not self.Look("the lock picture still", self.Is("lock")):
                return
            self.Type(PASSWORD + "\n")
            self.step = 5
        elif self.step == 5:
            if not self.Look(
                "the window after the unlock", self.Same(self.typed), 30
            ):
                return
            self.finished = True


MOUNTTEST_PASSED = b"mounttest: passed"
MOUNTTEST_FAILED = re.compile(rb"^mounttest: FAIL .*$", re.MULTILINE)
MOUNTTEST_SECONDS = 120


class SessionMount(SessionEnd):
    """Security T26 and T30's removable cases (docs/design/removable-mount.md):
    an ext4 stick labelled ../etc, plugged at boot, is mounted through
    desktop by a uid 1000 child with Power at /media/sda1 with every node the
    person's, no program run, no device and no link followed; no Power,
    another uid and a set-id start are refused; unmount, mount and eject
    work. mounttest runs it from the serial shell as uid 0."""

    reboots = False
    shuts_down = False
    passed = (
        "the ../etc stick mounted at /media/sda1 through desktop with no "
        "program, device or link of it honoured, refused callers were "
        "refused, and unmount, mount and eject worked"
    )

    def QemuArguments(self):
        image = Path(self.args.disk).parent / "hostile-usb.img"
        program = Path(self.args.disk).parent / "initramfs" / "system" / "echo"
        usb_disks.BuildHostile(
            image,
            program.read_bytes() if program.exists() else b"\x7fELF hostile",
        )
        return [
            *super().QemuArguments(),
            "-drive",
            f"if=none,id=hostile,format=raw,file={image}",
            "-device",
            "usb-storage,bus=xhci.0,drive=hostile,removable=on",
        ]

    def Advance(self, output):
        if self.step == 0:
            if SESSIONTEST_READY not in output:
                return
            time.sleep(SHELL_SECONDS)
            self.Say("mounttest")
            self.step = 1
            self.Wait("mounttest's result")
            self.deadline += MOUNTTEST_SECONDS
        elif self.step == 1:
            failed = MOUNTTEST_FAILED.search(output)
            if failed is not None:
                self.Fail(failed.group(0).decode(errors="replace").strip())
            elif MOUNTTEST_PASSED in output:
                self.finished = True
            else:
                self.Late()

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        if not self.finished:
            return (
                f"the session ended early at step {self.step}"
                f"{result.limit_note}"
            )
        return None


def SessionCase():
    part = os.environ.get("SESSION_PART") or "lock"
    return {
        "lock": SessionLock,
        "session": SessionEnd,
        "refuse": SessionRefuse,
        "idle": SessionIdle,
        "power": SessionPower,
        "autologin": SessionAutologin,
        "zone": SessionZone,
        "restart": SessionRestart,
        "mount": SessionMount,
    }[part]
