import json
import os
import re
import shutil
import time

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.cases.screen import ScreenCase

DESKTOP_TIMEOUT_SECONDS = 300
WINDOWS = 4
APPS = {b"elements", b"wintest-a", b"wintest-b", b"wintest-c"}
MAPPED = re.compile(rb"compositor: window (\d+) mapped")
IDLE = re.compile(rb"compositor: idle after (\d+) frames")
STARTED = re.compile(rb"desktop: started compositor (\d+)")
READY = re.compile(rb"compositor: ready (\d+)x(\d+)")
# The flags end the line: a line read in halves is not taken for a name.
GRANT = re.compile(
    rb"compositor: grant process \d+ roles 0 app (\S+) flags \d+"
)
DESKTOP_PROCESS = re.compile(
    rb"^ *(\d+) +\d+ +\d+ \S +\d+ +\S+ +desktop\r?$", re.M
)
LAUNCHED = b"launch: elements: already running"
SHELL_BANNER = b"FeatherOS shell."
# Enough to tell wallpaper, windows and text from one flat colour.
MIN_COLORS = 24
# The wallpaper alone, which a restarted compositor shows: the apps are not
# started again with it.
WALLPAPER_COLORS = 4
# The text console shares almost no pixel with the desktop.
SAME_AT_MOST = 0.5
SETTLE_SECONDS = 1.0
RESTART_SECONDS = 40
TTY1_REDIRECT = " > /dev/tty1"
KEY_NAMES = {
    " ": "spc",
    "\n": "ret",
    "/": "slash",
    ">": "shift-dot",
    "-": "minus",
}


def Sampled(pixels, step=997):
    return [bytes(pixels[i : i + 3]) for i in range(0, len(pixels), step * 3)]


def Colors(pixels):
    return len(set(Sampled(pixels)))


def Same(first, second):
    pairs = list(zip(Sampled(first), Sampled(second)))
    return sum(a == b for a, b in pairs) / len(pairs)


def KeyNames(text):
    return tuple(KEY_NAMES.get(character, character) for character in text)


class DesktopPreview(ScreenCase, Case):
    """Boots build.sh's desktop preview image (DESKTOP_TEST=ON gives it
    --log): elements and three wintest windows must map, the screen must
    show them, Alt+F2 must reach tty2's shell, where launch must answer for
    the running elements, a killed compositor must be started again by
    desktop, a killed desktop by init (with the same four apps), and a log
    out (Ctrl+Alt+Backspace) must leave a text shell on tty1 whose exit
    brings the desktop back. DESKTOP_DUMP_DIR names a folder that keeps each
    screendump."""

    timeout = DESKTOP_TIMEOUT_SECONDS
    reboots = False
    passed = (
        "the desktop preview mapped elements and three wintest windows on a "
        "picture of the desktop, tty2's shell reached launch, a killed "
        "compositor and a killed desktop were started again, and a log out "
        "left a text shell that survived Ctrl+Z"
    )

    def __init__(self, args):
        super().__init__(args)
        self.InitScreen()
        self.opened = False
        self.finished = False
        self.step = 0
        self.keys_sent = False
        self.deadline = 0.0
        self.compositor = None
        self.console_picture = None
        self.what = ""
        self.starts = 0
        self.grants = 0
        self.banners = 0
        self.desktop_picture = None
        self.dumps = os.environ.get("DESKTOP_DUMP_DIR")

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

    def Keep(self, name):
        if self.dumps:
            os.makedirs(self.dumps, exist_ok=True)
            shutil.copy(self.dump_path, os.path.join(self.dumps, name))

    def Fail(self, why):
        if self.failure is None:
            self.failure = why
        self.finished = True

    def Shown(self, pixels, colors=MIN_COLORS):
        return None if Colors(pixels) >= colors else "a plain screen"

    def Type(self, text):
        self.Keys(KeyNames(text))

    def Wait(self, what):
        self.deadline = time.monotonic() + RESTART_SECONDS
        self.what = what

    def Late(self):
        if time.monotonic() > self.deadline:
            self.Fail(f"{self.what} did not happen")
        return False

    def Grants(self, output):
        return [m.group(1) for m in GRANT.finditer(output)]

    def Advance(self, output):
        if self.step == 0:
            ids = {m.group(1) for m in MAPPED.finditer(output)}
            idles = [m.start() for m in IDLE.finditer(output)]
            mapped = [m.start() for m in MAPPED.finditer(output)]
            if len(ids) < WINDOWS or not idles or idles[-1] < mapped[-1]:
                return
            time.sleep(SETTLE_SECONDS)
            failure = self.Dump(self.Shown)
            if failure is not None:
                self.Fail(f"the desktop picture: {failure}")
                return
            self.Keep("desktop.ppm")
            self.desktop_picture = self.ReadDump()
            self.Tap("alt", "f2")
            self.step = 1
        elif self.step == 1:
            failure = self.Dump(
                lambda pixels: (
                    "the desktop is still on the screen"
                    if Same(pixels, self.desktop_picture) > SAME_AT_MOST
                    else None
                )
            )
            if failure is not None:
                self.Fail(f"Alt+F2: {failure}")
                return
            self.Keep("tty2.ppm")
            self.console_picture = self.ReadDump()
            self.Type(f"launch elements{TTY1_REDIRECT}\n")
            self.step = 2
        elif self.step == 2:
            if LAUNCHED not in output:
                return
            self.compositor = int(STARTED.findall(output)[-1])
            self.Type(f"kill {self.compositor}\n")
            self.Wait("the compositor's restart")
            self.step = 3
        elif self.step == 3:
            started = STARTED.findall(output)
            if (
                int(started[-1]) == self.compositor
                or len(READY.findall(output)) < 2
            ):
                self.Late()
                return
            self.Tap("alt", "f1")
            failure = self.Dump(
                lambda pixels: (
                    "the console is still on the screen"
                    if Same(pixels, self.console_picture) > SAME_AT_MOST
                    else self.Shown(pixels, WALLPAPER_COLORS)
                )
            )
            self.Keep("restarted.ppm")
            if failure is not None:
                self.Fail(f"after the compositor's restart: {failure}")
                return
            self.Tap("alt", "f2")
            time.sleep(SETTLE_SECONDS)
            self.Type(f"ps{TTY1_REDIRECT}\n")
            self.Wait("ps")
            self.step = 4
        elif self.step == 4:
            found = DESKTOP_PROCESS.findall(output)
            if not found:
                self.Late()
                return
            self.starts = len(STARTED.findall(output))
            self.grants = len(self.Grants(output))
            self.Type(f"kill -9 {int(found[-1])}\n")
            self.Wait("desktop's restart")
            self.step = 5
        elif self.step == 5:
            grants = self.Grants(output)
            if len(STARTED.findall(output)) <= self.starts or len(
                grants
            ) < self.grants + len(APPS):
                self.Late()
                return
            latest = grants[-len(APPS) :]
            if set(latest) != APPS:
                self.Fail(f"init started desktop again with the apps {latest}")
                return
            self.Tap("alt", "f1")
            time.sleep(SETTLE_SECONDS)
            self.Dump(lambda pixels: None)
            self.Keep("desktop-again.ppm")
            self.banners = output.count(SHELL_BANNER)
            self.Tap("ctrl", "alt", "backspace")
            self.Wait("the text shell on tty1")
            self.step = 6
        elif self.step == 6:
            if output.count(SHELL_BANNER) <= self.banners:
                self.Late()
                return
            # Ctrl+Z at the prompt stops a shell that is not its console's
            # leader; desktop continues it, and the next line still runs.
            self.Tap("ctrl", "z")
            time.sleep(SETTLE_SECONDS)
            self.Type("echo ctrl-z\n")
            self.Wait("the text shell after Ctrl+Z")
            self.step = 61
        elif self.step == 61:
            if b"\nctrl-z" not in output[output.rindex(SHELL_BANNER) :]:
                self.Late()
                return
            self.starts = len(STARTED.findall(output))
            self.Type("exit\n")
            self.Wait("the desktop after the text shell")
            self.step = 7
        elif self.step == 7:
            if len(STARTED.findall(output)) <= self.starts:
                self.Late()
                return
            self.finished = True

    def OnOutput(self, session, clean_output):
        if self.finished:
            return
        try:
            if not self.opened:
                self.OpenScreen()
                self.opened = True
            self.Advance(clean_output)
        except (OSError, RuntimeError, ValueError, json.JSONDecodeError) as e:
            self.Fail(f"screendump or QMP failed: {e}")

    def Stop(self):
        self.CloseScreen()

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
