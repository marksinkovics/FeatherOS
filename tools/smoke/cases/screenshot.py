import re
import struct
import subprocess
import tempfile
import time
from pathlib import Path

from create_test_disk import FAT16_START, ROOT_START

from smoke.cases.shell_ui import STATUS, ShellUi
from smoke.disk_checks import Debugfs, FindE2fsprogs, PartitionBytes
from smoke.terminal import SHELL_PROMPT

# The shell logs a notice's title and body as one text, the line break as "?".
SAVED = b'"Screenshot saved?'
SHOTS = "/home/Screenshots"
PICTURES = "/home/Pictures"
RECT_FROM = (100, 200)
RECT_TO = (400, 350)
# The viewer's title is the file's name, " - " and the picture's size.
VIEWER_TITLE = (
    r"Screenshot \d{4}-\d\d-\d\d at \d\d\.\d\d\.\d\d(?: \(\d+\))?"
    r"\.png - \d+ x \d+"
)
# From a toast's box to the middle of its "Show" button, which is under the
# text beside the glyph: right of the left edge and above the bottom one.
SHOW_X = 59
SHOW_Y = 22
SETTLE_SECONDS = 4


class Screenshot(ShellUi):
    """The screenshot keys in a real session (M49 T20, T23b, T24, T25):
    Super+Shift+3 saves the screen and posts a toast whose "Show" opens the
    picture in the Viewer, Super+Shift+4 saves a dragged rectangle and, after
    Space, a clicked window, and Print saves the screen. Then the folder is
    set to Pictures in Settings' Desktop pane, and the next shot goes there.
    The files are read from the disk with debugfs."""

    def __init__(self, args):
        super().__init__(args)
        self.window = None

    @property
    def passed(self):
        return (
            "Super+Shift+3, a dragged rectangle, a picked window and Print "
            "saved their pictures, the toast's Show opened the Viewer, and "
            "after Settings chose Pictures the next shot went there"
        )

    def Command(self, run):
        # StartCompositor waits for the echo of what precedes --start, which
        # the terminal must not have wrapped.
        return (
            "desktop --user root --log --start calculator "
            f'--shell "deskshell --log {STATUS} --dock '
            '--settings /tmp/notify.conf" '
            '--compositor "--log --dev"\n'
        )

    def Wait(self, what, seconds=SETTLE_SECONDS):
        self.stage = what
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            yield

    def Saved(self, count):
        self.stage = f"screenshot {count} saved"
        while self.out.count(SAVED) < count:
            yield

    def Main(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        # A toast that stays: the move and click below take longer than the
        # default 5 s on a slow aarch64 guest.
        self.Type(b"echo notify.seconds=0 > /tmp/notify.conf\n")
        yield from self.Wait("the settings file", 2)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Told(mark, "shell: attached", "the shell attached")
        yield from self.Until(
            mark,
            "the calculator's window",
            lambda s: self.Frame(s, "Calculator") is not None,
        )
        yield from self.Wait("the session at rest")

        mark = len(self.out)
        self.SuperShiftKey("3")
        yield from self.Saved(1)

        def Toasts(scene):
            return [x for x in self.Layers(scene) if x[1] == "notice"]

        scene = yield from self.Until(mark, "the toast", Toasts)
        x, y, width, height = (int(n) for n in Toasts(scene)[0][6:10])
        mark = len(self.out)
        # The session's first tablet event does not reach the compositor on
        # aarch64, so the click needs a move before it.
        self.Move((x + SHOW_X, y + height - SHOW_Y))
        self.Click((x + SHOW_X, y + height - SHOW_Y))
        yield from self.Told(
            mark, "shell: dock launch viewer started", "Show to start Viewer"
        )

        def Viewer(scene):
            return [
                f
                for f in scene.frames
                if re.fullmatch(VIEWER_TITLE, f["title"])
            ]

        scene = yield from self.Until(mark, "the Viewer window", Viewer)
        yield from self.Wait("the picture drawn")
        self.window = Viewer(scene)[-1]

        mark = len(self.out)
        self.SuperShiftKey("4")
        yield from self.Told(
            mark, "shell: capture selection open", "the selection"
        )
        yield from self.Wait("the selection mapped", 2)
        self.Hold(RECT_FROM)
        self.Move(RECT_TO)
        self.Drop()
        yield from self.Saved(2)

        mark = len(self.out)
        self.SuperShiftKey("4")
        yield from self.Told(
            mark, "shell: capture selection open", "the second selection"
        )
        yield from self.Wait("the selection mapped", 2)
        self.Tap("spc")
        self.Click(
            (
                self.window["x"] + self.window["w"] // 2,
                self.window["y"] + self.window["h"] // 2,
            )
        )
        yield from self.Saved(3)

        self.Tap("print")
        yield from self.Saved(4)

        mark = len(self.out)
        self.SuperKey("comma")
        yield from self.Until(
            mark,
            "the Settings window",
            lambda s: self.Frame(s, "Settings") is not None,
        )
        yield from self.Wait("Settings drawn")
        # As in APPS_PART=settings: Tab focuses the search field, and
        # "desktop" then Return opens the Desktop pane; there the second Tab
        # reaches the folder's drop-down: Down opens it, Down and Return choose
        # Pictures.
        self.Tap("tab")
        time.sleep(0.5)
        for letter in "desktop":
            self.Tap(letter)
            time.sleep(0.3)
        self.Tap("ret")
        yield from self.Wait("the Desktop pane")
        for key in ("tab", "tab", "down", "down", "ret"):
            self.Tap(key)
            time.sleep(0.5)
        yield from self.Wait("the setting applied")
        self.Tap("print")
        yield from self.Saved(5)

        self.stage = "ending the session for the sync"
        mark = len(self.out)
        self.Type(b"\x03")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield
        self.stage = "the sync before the disk is read"
        mark = len(self.out)
        self.Type(b"sync\n")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield

    def Check(self, result):
        problem = super().Check(result)
        if problem is not None:
            return problem
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            # The guest was killed with the volume mounted: replay.
            subprocess.run(
                [e2fsck, "-fy", str(volume)], capture_output=True, check=False
            )
            shots = Sizes(debugfs, str(volume), SHOTS)
            pictures = Sizes(debugfs, str(volume), PICTURES)
        screen = (self.width, self.height)
        rect = (RECT_TO[0] - RECT_FROM[0], RECT_TO[1] - RECT_FROM[1])
        if pictures != [screen]:
            return f"{PICTURES} holds {pictures}, not one picture of {screen}"
        left = list(shots)
        for wanted in (screen, screen, rect):
            if wanted not in left:
                return f"{SHOTS} holds {shots}, without {wanted}"
            left.remove(wanted)
        # The window with its shadow.
        if len(left) != 1 or not (
            self.window["w"] <= left[0][0] < self.width
            and self.window["h"] <= left[0][1] <= self.height
        ):
            return f"{SHOTS} holds {shots}: no picture of {self.window}"
        return None


def Sizes(debugfs, volume, folder):
    """The pixel sizes in the IHDR of each screenshot of `folder`."""
    listing = Debugfs(debugfs, volume, f"ls -p {folder}").decode()
    sizes = []
    for name in re.findall(r"/(Screenshot [^/]*\.png)/", listing):
        head = Debugfs(debugfs, volume, f'cat "{folder}/{name}"')[:24]
        if head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
            sizes.append((0, 0))
            continue
        sizes.append(struct.unpack(">II", head[16:24]))
    return sizes
