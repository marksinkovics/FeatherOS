import os
import re
import subprocess
from pathlib import Path

from smoke.cases.compositor import (
    GUIRENDER,
    READY,
    SUPER_KEY,
    SYSTEM,
    RenderScene,
)
from smoke.cases.screen import Difference, ReadPpm
from smoke.cases.session import CLOCKS, SAME_AT_MOST, SessionLock
from smoke.cases.shell_ui import (
    BAR_HEIGHT,
    DOCK_GAP,
    DOCK_ITEM,
    STATUS,
    WINDOW,
    ShellUi,
)

PARTS = ("states", "scale")
SCALE = int(os.environ.get("SCALE") or "200") * 10
SCALED_BAR = BAR_HEIGHT * SCALE // 1000
BUFFER = re.compile(r"buffer=(\d+)x(\d+)")
# The apps the scale part pins, in the dock's order. guirender's registry has
# only their names, so these have no icon or colour either.
APPS = (
    ("gallery", "Gallery", "/system/elements --still --log"),
    ("terminal", "Terminal", "/system/terminal"),
)
# What `clear` leaves of a shell in /, as the keys that get it there.
TERMINAL_KEYS = (
    "c",
    "d",
    "spc",
    "slash",
    "ret",
    "c",
    "l",
    "e",
    "a",
    "r",
    "ret",
)
TERMINAL_FEED = b"\x1b[H\x1b[2J/> "
# The data volume of the test disk (4 MiB of ext4) over /home, the HOME a root
# session keeps from init's shell, so that a few copies of a program fill it.
HOME = "/home"
SETUP = (
    f"mount -t ext4 vda5 {HOME}",
    f"mkdir {HOME}/.trash",
    f"mkdir {HOME}/.trash/files",
    f"mkdir {HOME}/.trash/info",
    f"echo gone > {HOME}/.trash/files/old.txt",
    f"cat /system/compositor > {HOME}/fill1",
    f"cat /system/deskshell > {HOME}/fill2",
    f"cat /system/files > {HOME}/fill3",
    f"df {HOME}",
    "mkdir /tmp/apps",
    "echo name=Win > /tmp/apps/win.app",
    f"echo command=/system/wintest --title {WINDOW[0]} --size "
    f"{WINDOW[1]}x{WINDOW[2]} --die-on-click >> /tmp/apps/win.app",
    "cat /system/apps/files.app > /tmp/apps/files.app",
)
# The toast's text column from the box's left edge (border 1, padding 9, a
# glyph of 20, a gap of 9) and a little into its button, whose middle is this
# far above the box's lower edge.
BUTTON_X = 39 + 20
BUTTON_UP = 24
QUIT_APP = re.compile(rb"shell: dock quit app (\d+)\r\n")


class Polish(ShellUi):
    """The two notices of M45 N2 (T42), POLISH_PART=states: with the home's
    volume full and something in the trash the shell says the disk is almost
    full and its button opens the trash in Files; a window's program that is
    killed (SIGKILL at a click) gives "quit unexpectedly" with Reopen, which
    starts it again, and the third end within 60 s says it keeps quitting.
    Files, then quit by Super+Q (the dock's key), gives no notice."""

    def __init__(self, args):
        part = os.environ.get("POLISH_PART", "") or "states"
        if part not in PARTS:
            raise RuntimeError(f"POLISH_PART={part} is not states or scale")
        super().__init__(args)
        self.part, self.dock, self.robust = part, False, False

    @property
    def passed(self):
        return (
            "a full home volume gave the almost-full notice, whose button "
            "opened the trash; a killed app gave the quit notice, Reopen "
            "started it again, and the third end said it keeps quitting; "
            "Files quit by Super+Q gave no notice"
        )

    def Start(self):
        self.BuildGuirender()

    def Command(self, run):
        return (
            "desktop --user root --log --apps /tmp/apps --start win "
            f'--shell "deskshell --log {STATUS} --dock --apps /tmp/apps" '
            '--compositor "--log --dev"\n'
        )

    def Toast(self, scene):
        for layer in self.Layers(scene):
            if layer[1] == "notice":
                return tuple(int(n) for n in layer[6:10])
        return None

    def PressAction(self, mark, what):
        """Clicks the button of the newest toast, which is the lowest."""
        yield from self.Until(mark, what, lambda s: self.Toast(s) is not None)
        # Past the toast's motion and ToastPressGuardMs.
        yield from self.Wait(1.5, what)
        x, y, _, height = self.Toast(self.SceneOf(0))
        self.Click((x + BUTTON_X, y + height - BUTTON_UP))

    def Kill(self, mark):
        """Clicks the window's content: its program ends by SIGKILL."""
        yield from self.Until(
            mark,
            "the app's window",
            lambda s: self.Frame(s, WINDOW[0]) is not None,
        )
        yield from self.Wait(1.0, "the window to settle")
        frame = self.Frame(self.SceneOf(0), WINDOW[0])
        # Left of the Files window, which covers the rest of the first one.
        self.Click((frame["x"] + 12, frame["y"] + 100))

    def QuitByUser(self):
        """Super+Q on Files, which has the focus once the window is gone."""
        yield from self.Wait(1.0, "Files to take the focus")
        quit_from = len(self.out)
        self.Chord((SUPER_KEY, True))
        self.Tap("q")
        self.Chord((SUPER_KEY, False))
        self.stage = "Super+Q quitting the focused app"
        while (found := QUIT_APP.search(self.out, quit_from)) is None:
            yield
        yield from self.Told(
            quit_from, f"shell: app {int(found[1])} gone", "Files gone"
        )
        yield from self.Wait(1.0, "a notice that must not come")
        for line in (b"shell: hint 3", b"shell: quit notice"):
            if line in self.out[quit_from:]:
                self.failure = "an app the user quit gave a quit notice"

    def Main(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.theme, self.layout = "dusk", "left"
        self.shell_from = 0
        for line in SETUP:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Told(
            mark,
            f"shell: bar mapped {self.width}x{BAR_HEIGHT}",
            "the shell's bar mapped",
        )
        yield from self.Told(
            mark,
            'shell: disk notice "The disk is almost full. ',
            "the almost-full notice",
        )
        yield from self.PressAction(mark, "the disk's toast")
        yield from self.Told(
            mark, "shell: notice action Open Trash", "Open Trash was pressed"
        )
        yield from self.Told(
            mark, "shell: dock launch files started", "Files was started"
        )
        yield from self.Until(
            mark,
            "the trash's window",
            lambda s: self.Toast(s) is None and len(s.frames) > 1,
        )
        # `shown` is a point after which the scene with the window was printed.
        shown = mark
        for end in (1, 2):
            ended = len(self.out)
            yield from self.Kill(shown)
            yield from self.Told(
                ended,
                'shell: quit notice "Win quit unexpectedly" reopen',
                f"the quit notice of end {end}",
            )
            shown = len(self.out)
            yield from self.PressAction(ended, f"the quit toast of end {end}")
            yield from self.Told(
                shown,
                "shell: dock launch win started",
                f"Reopen after end {end}",
            )
        third = len(self.out)
        yield from self.Kill(shown)
        yield from self.Told(
            third,
            'shell: quit notice "Win keeps quitting"\r\n',
            "the third end's notice",
        )
        yield from self.QuitByUser()


class PolishScale(ShellUi):
    """The desktop at 125, 150 or 200% (M45 Q4, T46), POLISH_PART=scale with
    SCALE at 1920x1080: `desktop` reads the scale from /etc/session, and the
    screen is compared byte for byte with guirender: the empty desktop
    with the bar and the dock, the gallery's and a Terminal's window opened
    from the dock (the frame down to where the dock's layer starts), and then
    the login screen of a `desktop` started with no --user, outside the
    clock, with its Shut Down dialog opened, repainted and cancelled."""

    def __init__(self, args):
        super().__init__(args)
        self.part, self.dock, self.robust = "scale", True, False
        if os.environ.get("SCALE") not in ("125", "150", "200"):
            raise RuntimeError("POLISH_PART=scale needs SCALE=125, 150 or 200")

    @property
    def passed(self):
        return (
            f"at {SCALE // 10}% the desktop, the gallery, a Terminal window "
            f"and the login screen matched guirender --scale {SCALE}; its "
            "Shut Down dialog drew, repainted and closed"
        )

    def Render(self, *arguments):
        subprocess.run(
            [str(GUIRENDER), *arguments, "--system", str(SYSTEM)], check=True
        )

    def Reference(self, name):
        return Path(self.references.name) / name

    def Start(self):
        self.BuildGuirender()
        self.Render(
            "shell",
            "--size",
            str(self.width),
            "--theme",
            "dusk",
            "--also",
            ",".join(f"{app}:{name}" for app, name, _ in APPS),
            "--pins",
            ",".join(app for app, _, _ in APPS),
            "--clock",
            "2026-11-30 09:41",
            "--scale",
            str(SCALE),
            "--dock-out",
            str(self.Reference("dock.pam")),
            "--out",
            str(self.Reference("bar.ppm")),
        )
        self.Reference("feed").write_bytes(TERMINAL_FEED)
        renders = []
        for clock in CLOCKS:
            path = self.Reference("login.ppm")
            self.Render(
                "session",
                "--size",
                f"{self.width}x{self.height}",
                "--name",
                "login",
                "--clock",
                clock,
                "--scale",
                str(SCALE),
                "--out",
                str(path),
            )
            renders.append(ReadPpm(path, (self.width, self.height)))
        self.login = renders[0]
        self.mask = self.ClockBox(renders)

    def ClockBox(self, renders):
        """The box (left, top, right, bottom) of every pixel the clocks of the
        renders differ in."""
        row = 3 * self.width
        xs, ys = [], []
        for other in renders[1:]:
            for y in range(self.height):
                a = renders[0][y * row : (y + 1) * row]
                b = other[y * row : (y + 1) * row]
                if a != b:
                    wrong = [i // 3 for i in range(row) if a[i] != b[i]]
                    xs += (wrong[0], wrong[-1])
                    ys.append(y)
        if not ys:
            raise RuntimeError("the clock does not show on the login screen")
        return (min(xs), min(ys), max(xs), max(ys))

    def Layer(self, scene, name, box=False):
        """The buffer's rectangle of the layer, or its box's."""
        first = 6 if box else 2
        for layer in self.Layers(scene):
            if layer[1] == name:
                return tuple(int(n) for n in layer[first : first + 4])
        return None

    def Empty(self, scene):
        return (
            not scene.frames
            and self.Layer(scene, "bar") is not None
            and self.Layer(scene, "dock") is not None
        )

    def CheckDesktop(self, mark):
        scene = yield from self.Until(mark, "the bar and the dock", self.Empty)
        self.Move((self.width // 2, self.height // 2))
        yield from self.Wait(2.0, "the desktop to settle")
        scene = self.SceneOf(mark)
        expected = RenderScene(
            self.references.name,
            self.width,
            self.height,
            scene.text,
            (self.width // 2, self.height // 2),
            images=(
                (*self.Layer(scene, "bar")[:2], self.Reference("bar.ppm")),
                (*self.Layer(scene, "dock")[:2], self.Reference("dock.pam")),
            ),
            scale=SCALE,
        )
        self.Step(
            "the desktop",
            lambda pixels: Difference(pixels, expected, self.width),
        )

    def Launch(self, index):
        """Clicks the dock's item of APPS[index] and returns its window."""
        left, top, _, height = self.Layer(self.SceneOf(0), "dock", box=True)
        step = (DOCK_ITEM + DOCK_GAP) * SCALE // 1000
        mark = len(self.out)
        self.Click((left + height // 2 + index * step, top + height // 2))
        app = APPS[index][0]
        yield from self.Told(
            mark, f"shell: dock launch {app} started", f"{app} was started"
        )
        yield from self.Until(
            mark,
            f"the window of {app}",
            lambda s: (
                len(s.frames) == 1 and BUFFER.search(s.frames[0]["flags"])
            ),
        )
        self.Move((self.width - 8, self.height // 2))
        yield from self.Wait(3.0, f"{app} to settle")
        return mark

    def CheckWindow(self, mark, name, render):
        """The screen in the window's frame, above the dock's layer, against
        guirender desktop's picture with `render`'s content in it."""
        scene = self.SceneOf(mark)
        frame = scene.frames[0]
        size = tuple(int(n) for n in BUFFER.search(frame["flags"]).groups())
        content = self.Reference(f"{name}.ppm")
        render(size, content)
        expected = RenderScene(
            self.references.name,
            self.width,
            self.height,
            scene.text,
            (self.width - 8, self.height // 2),
            contents=((frame["number"], content),),
            scale=SCALE,
        )
        left, top = max(frame["x"], 0), max(frame["y"], SCALED_BAR)
        right = min(frame["x"] + frame["w"], self.width)
        bottom = min(
            frame["y"] + frame["h"], self.Layer(scene, "dock")[1], self.height
        )
        print(
            f"polish: {name} buffer {size[0]}x{size[1]}, compared "
            f"{left},{top} to {right},{bottom}",
            flush=True,
        )

        def Crop(pixels):
            return b"".join(
                pixels[
                    3 * (y * self.width + left) : 3 * (y * self.width + right)
                ]
                for y in range(top, bottom)
            )

        wanted = Crop(expected)
        self.Step(
            f"the {name}'s window",
            lambda pixels: Difference(Crop(pixels), wanted, right - left),
        )

    def Gallery(self, size, path):
        self.Render(
            "elements",
            "--size",
            f"{size[0]}x{size[1]}",
            "--theme",
            "dusk",
            "--scale",
            str(SCALE),
            "--out",
            str(path),
        )

    def Terminal(self, size, path):
        # guirender takes this one's size in design pixels.
        self.Render(
            "apps",
            "terminal",
            "--size",
            f"{size[0] * 1000 // SCALE}x{size[1] * 1000 // SCALE}",
            "--theme",
            "dusk",
            "--scale",
            str(SCALE),
            "--feed",
            str(self.Reference("feed")),
            "--out",
            str(path),
        )

    def CheckLogin(self):
        # SessionLock's count of the pixels that differ outside self.mask.
        limit = int(self.width * self.height * SAME_AT_MOST)

        def Check(pixels):
            own = SessionLock.Different(self, pixels, self.login)
            if own > limit:
                return f"{own} pixels differ"
            return None

        self.Step("the login screen", Check, 20.0)

    def CheckPowerDialog(self):
        """The login screen's Shut Down dialog draws, repaints as Tab goes
        round its two buttons, and Escape closes it. Nothing here may
        press a button: Enter would shut the guest down."""

        def Middle(pixels):
            row = 3 * self.width
            return b"".join(
                pixels[y * row + row // 3 : y * row + 2 * row // 3]
                for y in range(self.height // 3, 2 * self.height // 3)
            )

        seen = []

        def Keep(pixels):
            seen.append(Middle(pixels))

        def Changed(pixels):
            if Middle(pixels) == seen[-1]:
                return "the middle of the screen did not change"
            return None

        def Shows(index):
            def Check(pixels):
                if Middle(pixels) != seen[index]:
                    return "the middle of the screen is not as it was"
                return None

            return Check

        self.Step("before the dialog", Keep)
        # FootView's rightmost button.
        margin_x, margin_y = (
            (12 + 16) * SCALE // 1000,
            (10 + 14) * SCALE // 1000,
        )
        self.Click((self.width - margin_x, self.height - margin_y))
        self.Move((self.width // 8, self.height // 2))
        yield from self.Wait(2.0, "the Shut Down dialog")
        self.Step("the Shut Down dialog", Changed)
        self.Step("the dialog", Keep)
        self.Tap("tab")
        yield from self.Wait(1.0, "the dialog's first repaint")
        self.Step("the dialog after Tab", Changed)
        # The opening focus has no ring, so the pictures that come round are
        # the keyboard's.
        self.Step("the dialog after Tab", Keep)
        self.Tap("tab")
        yield from self.Wait(1.0, "the dialog's second repaint")
        self.Step("the dialog after two Tabs", Changed)
        self.Tap("tab")
        yield from self.Wait(1.0, "the dialog's third repaint")
        self.Step("the dialog after three Tabs", Shows(2))
        self.Tap("esc")
        yield from self.Wait(1.0, "the dialog to close")
        self.Step("the login screen after Escape", Shows(0))

    def Main(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.theme, self.layout = "dusk", "left"
        self.shell_from = 0
        yield from self.Shell("mkdir /tmp/apps")
        for app, name, command in APPS:
            yield from self.Shell(f"echo name={name} > /tmp/apps/{app}.app")
            yield from self.Shell(
                f"echo command={command} >> /tmp/apps/{app}.app"
            )
        mark = len(self.out)
        pins = ",".join(app for app, _, _ in APPS)
        yield from self.Shell(
            "desktop --user root --log --apps /tmp/apps "
            f'--shell "deskshell --log {STATUS} --dock --apps /tmp/apps '
            f'--pin {pins}" --compositor "--log --dev"'
        )
        yield from self.Told(
            mark,
            f"shell: bar mapped {self.width}x{SCALED_BAR}",
            f"the shell's bar mapped at {SCALE // 10}%",
        )
        yield from self.CheckDesktop(mark)
        if self.failure is not None:
            return
        for index, (name, render) in enumerate(
            (("gallery", self.Gallery), ("terminal", self.Terminal))
        ):
            started = yield from self.Launch(index)
            if name == "terminal":
                for key in TERMINAL_KEYS:
                    self.Tap(key)
                    yield from self.Wait(0.3, "typing into the Terminal")
                yield from self.Wait(2.0, "the Terminal to clear")
            self.CheckWindow(started, name, render)
            if self.failure is not None:
                return
            if name == "gallery":
                closing = len(self.out)
                self.Chord((SUPER_KEY, True))
                self.Tap("q")
                self.Chord((SUPER_KEY, False))
                yield from self.Until(closing, "the gallery gone", self.Empty)
        mark = len(self.out)
        self.Type(b"\x03")
        yield from self.Shell('desktop --log --compositor "--log --dev"')
        yield from self.Told(
            mark, "desktop: started greeter", "the greeter started"
        )
        self.stage = "the login screen's compositor"
        while READY.search(self.out, mark) is None:
            yield
        yield from self.Wait(4.0, "the login screen to settle")
        self.CheckLogin()
        if self.failure is None:
            yield from self.CheckPowerDialog()


def PolishCase():
    part = os.environ.get("POLISH_PART", "") or "states"
    return PolishScale if part == "scale" else Polish
