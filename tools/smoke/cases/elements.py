import json
import re
import subprocess
import tempfile
import time
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case, SkipCase
from smoke.cases.compositor import (
    BORDER,
    CASCADE,
    CASCADE_STEP,
    COMPOSITOR_TIMEOUT_SECONDS,
    GUIRENDER,
    IDLE,
    KEYBOARD_MARKER,
    MAPPED,
    NEUTRAL,
    POPUP_MAPPED,
    READY,
    SETTLE_SECONDS,
    SWITCH_SECONDS,
    SYSTEM,
    TABLET_MARKER,
    TITLE_BAR,
    UNIT_BUILD,
    Command,
    LastScene,
    RenderScene,
    TabletFor,
)
from smoke.cases.screen import Difference, ReadPpm, ScreenCase
from smoke.cases.usb_keys import Button
from smoke.cases.usb_tablet import Position
from smoke.qemu import SendQmpCommand
from smoke.script import WaitFor, WaitUntil
from smoke.terminal import SHELL_PROMPT

ELEMENTS_TIMEOUT_SECONDS = COMPOSITOR_TIMEOUT_SECONDS
# The gallery's content area (ui/gallery.h) and the program it runs as.
CONTENT = (760, 508)
START = "elements --still --log"
# Started with no compositor to talk to, the program must say so and stop.
NO_COMPOSITOR = b"elements: cannot connect to the compositor"
# The compositor's themes, one run each, and the button the first run clicks.
THEMES = ("dusk", "hcl")
CLICKED = ("button", "Primary")
ACTIVATED = b"elements: activated Primary"

# The third run (T21) has `elements` as large as the cascade leaves room for on
# the screen: its content ends at the screen's bottom-right corner, so that a
# context menu there is clamped on both sides. A bystander window is mapped
# first and so is left a strip of the cascade (the second window starts 26 px
# right and 22 px down of the first, M40 D5) at its left, where a press is
# nobody's but the bystander's.
MENU_RUN = len(THEMES)
BYSTANDER = ("b", 150, 90)
BYSTANDER_START = "wintest --title b --size 150x90"
# The delay puts the bystander first in the cascade: both start at once.
MENU_START = "elements --still --log --delay 1500 --size {size}"
# The second window's frame at the cascade and what is left of the screen for
# its content: the frame less the border all round and the title bar.
SECOND = (CASCADE[0] + CASCADE_STEP[0], CASCADE[1] + CASCADE_STEP[1])
MENU_BUTTON = ("button", "Open menu")
OTHER_BUTTON = ("button", "Delete")
# What the menu of the gallery measures (design 1.6): its box, and the margin
# its `Menu` shadow (blur 22, 8 down, so 33 beyond the box and 25 above, 41
# below) needs around it in the popup's buffer, which the compositor logs as
# the popup's place.
MENU_BOX = (190, 139)
MENU_MARGIN = (33, 25, 33, 41)
MENU_GAP = 3
MENU_CLAMP = 6
MENU_OPENED = b"elements: menu opened"
CONTEXT_OPENED = b"elements: context menu opened"
CHOSE = b"elements: chose Rename"
UNWANTED = b"elements: activated Delete"
POINTER_ENTERED = b"wintest b: pointer enter"
# The Tab stops of the page before the menu button and the dialog button
# (ui gallery's Stops(), which a unit test walks); the run waits for the focus
# line of the stop it wants, so a count that drifted fails there.
TABS_TO_MENU = 20
TABS_TO_DIALOG = 22
FOCUS_MENU = b"elements: focus Button Open menu"
FOCUS_DIALOG = b"elements: focus Button Show dialog"
# The keys the run types, as Linux codes, which guirender --keys takes.
KEY_ESCAPE = 1
KEY_TAB = 15
KEY_ENTER = 28
KEY_DOWN = 108
KEYS_OPEN = (KEY_TAB,) * TABS_TO_MENU + (KEY_ENTER,)
KEYS_DOWN = (*KEYS_OPEN, KEY_DOWN)
KEYS_CHOSEN = (*KEYS_DOWN, KEY_ENTER)
CLICK_SETTLE_SECONDS = 1.0
# How far inside the screen's corner the context menu's press lands: in the
# window's content (it ends 1 px from the corner), clear of the frame's resize
# handles (4 px) and of the page's scroll bar (about 16 px), which takes a
# right press without a menu, and below the menu once it is clamped 6 px inside
# the screen (a pointer over a row would light it, which guirender does not).
FAR_INSET = (24, 5)
TAB_SECONDS = 0.15
# A press on the page's padding, which no control takes, gives the window the
# keyboard.
PAGE_POINT = (4, 4)

# The fourth run (T22) is the gallery at its own size.
DIALOG_RUN = MENU_RUN + 1
KEYS_DIALOG = (KEY_TAB,) * TABS_TO_DIALOG + (KEY_ENTER,)
KEYS_DIALOG_CANCELLED = (*KEYS_DIALOG, KEY_ESCAPE)
# The dialog opened again and its primary button chosen leaves the page as the
# Escape did; then the alert's and the toast's buttons are the next two stops.
KEYS_TOAST = (
    *KEYS_DIALOG_CANCELLED,
    KEY_ENTER,
    KEY_ENTER,
    KEY_TAB,
    KEY_TAB,
    KEY_ENTER,
)
# A toast leaves 4.5 s after it came; guirender's clock goes there.
TOAST_MS = 4500
DIALOG_OPENED = b"elements: dialog opened"
DIALOG_CANCELLED = b"elements: dialog cancelled"
DIALOG_REPLACED = b"elements: dialog chose Replace"
TOAST_SHOWN = b"elements: toast shown"
# The toast is on screen for 4.5 s: its picture must be seen within this, the
# window after it within the time that and the screendumps take.
TOAST_SEEN_SECONDS = 3.0
TOAST_GONE_SECONDS = 12.0
# The sixth run drags `dragtest`'s text within its window, so over the
# compositor's path: once into the target, once ended by Escape.
DRAG_RUN_START = "dragtest"
DRAG_CONTENT = (400, 200)
DRAG_FROM = (100, 100)
DRAG_TO = (300, 100)
DRAG_STARTED = b"dragtest: drag started"
DRAG_OVER = b"dragtest: over"
DRAG_LEFT = b"dragtest: left"
DRAG_DROPPED = b"dragtest: dropped text dragged words"

# The fifth run (T24) walks the page with the Tab key and operates every
# control with the key that works it. Each stop is the line its focus prints,
# then what is typed there and the line that must follow ("" for none). The
# order and the lines are those of ui gallery's Stops(), which a unit test
# walks; the notification's button is operated last, because a toast is a
# layer with a Tab stop of its own.
WALK_RUN = DIALOG_RUN + 1
WALK_STOPS = (
    ("Button Primary", (("spc", "activated Primary"),)),
    ("Button Default", (("spc", "activated Default"),)),
    ("Button Quiet", (("spc", "activated Quiet"),)),
    ("Button Delete", (("spc", "activated Delete"),)),
    ("TextField Search files", (("ret", "entered Search files"),)),
    ("TextField Folder name", (("ret", "entered Folder name"),)),
    ("TextField Rename to", (("ret", "entered Rename to"),)),
    (
        "CheckBox Show hidden files",
        (("spc", "toggled Show hidden files off"),),
    ),
    ("CheckBox Use 24-hour clock", (("spc", "toggled Use 24-hour clock on"),)),
    ("RadioButton Sleep", (("down", "selected Shut down"),)),
    ("Switch Wi-Fi", (("spc", "toggled Wi-Fi off"),)),
    ("Switch Do Not Disturb", (("spc", "toggled Do Not Disturb on"),)),
    ("SegmentedControl Range", (("right", "selected Week"),)),
    (
        "Button Sort order",
        (("down", ""), ("down", ""), ("ret", "chose Date modified")),
    ),
    ("Slider Sample slider", (("right", "changed Slider 63"),)),
    ("TabList Sample tabs", (("right", "selected tab Sharing"),)),
    ("SegmentedControl Tab position", (("right", "tab position 1"),)),
    ("TabList View tabs", (("right", "selected page Sharing"),)),
    ("List Sample list", (("down", "selected system"),)),
    ("Button Open menu", (("ret", "menu opened"), ("esc", ""))),
    ("Button Hover for tip", (("spc", ""),)),
    (
        "Button Show dialog",
        (("ret", "dialog opened"), ("esc", "dialog cancelled")),
    ),
    (
        "Button Show alert",
        (("ret", "alert opened"), ("ret", "alert chose OK")),
    ),
    ("Button Show notification", ()),
    ("SegmentedControl Alert type", (("right", "selected Error"),)),
    ("ScrollView Scroll bar sample", (("down", ""),)),
    (
        "Button Open file",
        (("ret", "open dialog opened"), ("esc", "open cancelled")),
    ),
    (
        "Button Save file",
        (("ret", "save dialog opened"), ("esc", "save cancelled")),
    ),
    ("Table Sample table", (("down", "selected wickdeep"),)),
    ("IconGrid Sample icons", (("right", "selected Files"),)),
    ("TextArea Sample text", (("x", "edited Sample text"),)),
)
WALK_TOAST = "Button Show notification"
WALK_BACK = 7
# Where the press that closes a menu lands on the bystander, from its content's
# top-left: inside its strip, clear of the frame that covers the rest and of
# the shadow's edge around it.
BYSTANDER_PRESS = (6, 40)
DRAG_RUN = WALK_RUN + 1


def Crop(pixels, width, x, y, w, h):
    """The w x h rectangle at x, y of a screen of `width` pixels in the
    screendump's 3-byte format."""
    return b"".join(
        pixels[3 * ((y + row) * width + x) : 3 * ((y + row) * width + x + w)]
        for row in range(h)
    )


def Masked(pixels, width, height, radius):
    """The 3-byte pixels of a width x height content rectangle with the two
    bottom corner squares of `radius` blanked: the frame's rounded corners are
    drawn over them (M40, decoration.h ContentRadius), and the frame's
    own picture is pinned by the decoration tests and the WM smoke test."""
    rows = bytearray(pixels)
    for row in range(height - radius, height):
        for start in (0, width - radius):
            offset = 3 * (row * width + start)
            rows[offset : offset + 3 * radius] = bytes(3 * radius)
    return bytes(rows)


def ContentRadius(theme):
    """The radius of the content's bottom corners: the medium radius (6) less
    the border (2 px in the high-contrast themes, else 1)."""
    return 6 - (2 if theme in ("hcd", "hcl") else BORDER)


class Elements(ScreenCase, Case):
    """Runs the compositor in dusk and in the light high-contrast theme with
    `elements --still --log` started by it, and compares the window's content
    rectangle, at the place the compositor logs, byte for byte with
    `guirender elements`, the host build of the same toolkit: the first frame,
    with no pointer on the screen. In the first run a click on the Primary
    button must print `elements: activated Primary` and, with the pointer
    away again, leave the window as it was. Before any of that, `elements`
    without a compositor must say so and stop. The compositor's windows have
    windows have title bars (M40) and the window's frame is the compositor's
    to draw; a resize is checked by the unit tests only.

    A third run (T21) starts a bystander window and `elements` with the
    largest content the cascade leaves on the screen, and compares the whole
    screen with `guirender desktop --scene` over the scene the compositor
    printed, which draws the decorated windows and lays the gallery's picture
    (`guirender elements --keys`) in its window (`--content`), the
    bystander's pattern and the popup's picture (`--popup-out`) at the places
    the compositor logs: the menu opened by a Tab and an Enter on the first
    control (placed 3 px below it and checked against the pinned numbers), the
    Down key's row, the choice made by Enter, a context menu at the screen's
    bottom-right corner (clamped 6 px inside it on both sides), a press on a
    control of the window while it is open (it closes the menu and the control
    hears nothing), and a press on the bystander while it is open again (it
    closes the menu and the bystander hears nothing; a press that closes a
    popup does not raise a window, so the scene is the same).

    A fourth run (T22) starts `elements` at its own size and compares its
    window with `guirender elements` after each step of a keyboard session:
    the dialog opened by Tab, Tab, Tab and Enter (its primary button has the
    focus), Escape (the dialog is gone and the focus is back on the button
    that opened it), the dialog opened again and its primary button chosen,
    the alert's and the toast's buttons passed, and the toast shown; the
    toast is seen within 3 s and the window is the same as before it once its
    4.5 s are over (`guirender --advance`).

    A fifth run (T24) walks the page with the Tab key: the focus line of each
    of the 28 stops is printed in order and the key that works the control
    (Space, Enter, an arrow, a letter) prints its line (WALK_STOPS), the
    notification's button last.

    A sixth run starts `dragtest` and drags with the tablet: the target is
    entered and receives the text, and a second drag is ended by Escape."""

    any_screen = True
    serial_input = True
    virtio_keyboard = False
    timeout = ELEMENTS_TIMEOUT_SECONDS

    def __init__(self, args):
        super().__init__(args)
        self.InitScreen()
        self.references = tempfile.TemporaryDirectory(prefix="fe-")
        self.expected = {}
        self.target = None
        self.session = None
        self.opened = False
        self.finished = False
        self.alone = False
        self.run = 0
        self.step = 0
        self.mark = 0
        self.window = None
        self.sent = False
        self.prompt_from = 0
        self.menu_stage = 0
        self.started = time.monotonic()
        self.run_ends = []
        self.menu_windows = None
        self.menu_scene = None
        self.menu_pointer = None
        self.menu_popup = None
        self.menu_buttons = {}
        self.dialog_stage = 0
        self.dialog_images = {}
        self.unwanted_from = 0
        self.walk_started = False
        self.walk_stop = 0
        self.walk_step = 0
        self.walk_pending = False
        self.walk_sent = False
        self.drag_stage = 0

    @property
    def passed(self):
        return (
            "elements without a compositor said so, and with one its first "
            f"frame matched guirender elements byte for byte at "
            f"{CONTENT[0]}x{CONTENT[1]} in dusk and the light high-contrast "
            "theme, a click on Primary printed its line, and the window was "
            "the same once the pointer had left; a menu opened and moved by "
            "key, chosen, a context menu at the screen's corner, and two "
            "presses that closed it were each the picture guirender desktop "
            "composes, and neither press reached what it was on; a dialog "
            "opened and closed by key with the focus back on its button, "
            "and a toast that came and left, were each guirender's picture; "
            "and a Tab walk of the 28 stops printed each focus line and, "
            "for each control, the line of its key; and a drag dropped its "
            "text on the target, and Escape ended another"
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

    def Render(self, theme):
        path = Path(self.references.name) / f"{theme}.ppm"
        command = [
            str(GUIRENDER),
            "elements",
            "--size",
            f"{CONTENT[0]}x{CONTENT[1]}",
            "--theme",
            theme,
            "--system",
            str(SYSTEM),
            "--out",
            str(path),
            "--find",
            ":".join(CLICKED),
        ]
        found = subprocess.run(
            command, check=True, capture_output=True, text=True
        )
        self.expected[theme] = ReadPpm(path, CONTENT)
        if self.target is None:
            x, y, w, h = (int(value) for value in found.stdout.split())
            self.target = (x + w // 2, y + h // 2)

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
        for theme in THEMES:
            self.Render(theme)
        self.RenderMenuReferences()
        self.RenderDialogReferences()

    def Guirender(
        self,
        name,
        keys=(),
        context=None,
        popup=False,
        find=None,
        size=None,
        advance=0,
    ):
        """guirender elements at the screen's size with the keys typed and a
        right press at the context point: the window's picture, the popup's
        picture when `popup`, and the window-relative X Y W H of the widget
        `find` names (role, label)."""
        directory = Path(self.references.name)
        window = directory / f"{name}.ppm"
        popup_path = directory / f"{name}.pam"
        command = [
            str(GUIRENDER),
            "elements",
            "--size",
            f"{size[0]}x{size[1]}" if size else f"{self.width}x{self.height}",
            "--theme",
            "dusk",
            "--system",
            str(SYSTEM),
            "--out",
            str(window),
        ]
        if advance:
            command += ["--advance", str(advance)]
        if find:
            command += ["--find", ":".join(find)]
        if keys:
            command += ["--keys", ",".join(str(key) for key in keys)]
        if context:
            command += ["--context", f"{context[0]},{context[1]}"]
        if popup:
            command += ["--popup-out", str(popup_path)]
        result = subprocess.run(
            command, check=True, capture_output=True, text=True
        )
        where = tuple(int(value) for value in result.stdout.split())
        return window, (popup_path if popup else None), where

    def MenuSize(self):
        """The content `elements` is given in the third run: what the second
        window's frame at the cascade leaves of the screen, less its border
        and title bar."""
        return (
            self.width - SECOND[0] - 2 * BORDER,
            self.height - SECOND[1] - TITLE_BAR - 2 * BORDER,
        )

    def RenderMenuReferences(self):
        size = self.MenuSize()
        first, _, menu = self.Guirender("first", find=MENU_BUTTON, size=size)
        _, _, other = self.Guirender("other", find=OTHER_BUTTON, size=size)
        self.menu_buttons = {"menu": menu, "other": other}
        self.menu_images = {
            "first": (first, None),
            "open": self.Guirender("open", KEYS_OPEN, popup=True, size=size)[
                :2
            ],
            "down": self.Guirender("down", KEYS_DOWN, popup=True, size=size)[
                :2
            ],
            "chosen": self.Guirender("chosen", KEYS_CHOSEN, size=size)[:2],
        }
        # The window after the right press is the chosen one; the menu at the
        # pointer is the same drawing wherever in the window the press is.
        popup = self.Guirender(
            "context", KEYS_CHOSEN, (100, 100), popup=True, size=size
        )[1]
        self.menu_images["context"] = (self.menu_images["chosen"][0], popup)

    def RenderDialogReferences(self):
        def window(name, keys, advance=0):
            path = self.Guirender(name, keys, size=CONTENT, advance=advance)[0]
            return ReadPpm(path, CONTENT)

        self.dialog_images = {
            "opened": window("dialog-opened", KEYS_DIALOG),
            "cancelled": window("dialog-cancelled", KEYS_DIALOG_CANCELLED),
            "toast": window("toast", KEYS_TOAST),
            "gone": window("toast-gone", KEYS_TOAST, TOAST_MS),
        }

    def Script(self, session):
        script = [
            WaitFor(KEYBOARD_MARKER),
            WaitFor(TABLET_MARKER),
            b"elements\n",
        ]
        runs = [(theme, (START,)) for theme in THEMES]
        runs.append(
            (
                "dusk",
                (
                    BYSTANDER_START,
                    MENU_START.format(
                        size="x".join(str(side) for side in self.MenuSize())
                    ),
                ),
            )
        )
        runs.append(("dusk", (START,)))
        runs.append(("dusk", (START,)))
        runs.append(("dusk", (DRAG_RUN_START,)))
        for number, (theme, starts) in enumerate(runs):
            script.append(WaitUntil(lambda: self.alone))
            script.append(Command(theme, True, True, starts).encode())
            script.append(
                WaitUntil(
                    lambda number=number: self.run > number or self.finished
                )
            )
        return script

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return self.finished

    def Absolute(self, pixel):
        SendQmpCommand(
            self.channel,
            self.command_id + 1,
            "input-send-event",
            {
                "events": list(
                    Position(
                        TabletFor(pixel[0], self.width),
                        TabletFor(pixel[1], self.height),
                    )
                )
            },
        )
        self.command_id += 1

    def Tabs(self, count):
        for _ in range(count):
            self.Tap("tab")
            time.sleep(TAB_SECONDS)

    def Click(self, pixel):
        self.Absolute(pixel)
        time.sleep(SETTLE_SECONDS)
        for down in (True, False):
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button("left", down)]},
            )
            self.command_id += 1

    def Picture(self, name):
        theme = THEMES[self.run]
        window = self.window
        wanted = self.expected[theme]

        def check(pixels):
            shown = Crop(
                pixels,
                self.width,
                window["x"],
                window["y"],
                window["w"],
                window["h"],
            )
            radius = ContentRadius(theme)
            return Difference(
                Masked(shown, window["w"], window["h"], radius),
                Masked(wanted, window["w"], window["h"], radius),
                window["w"],
            )

        self.Step(f"{theme} {name}", check, SWITCH_SECONDS)

    def Press(self, pixel, button):
        """Moves the tablet to the pixel and clicks `button` there."""
        self.Absolute(pixel)
        time.sleep(SETTLE_SECONDS)
        for down in (True, False):
            SendQmpCommand(
                self.channel,
                self.command_id + 1,
                "input-send-event",
                {"events": [Button(button, down)]},
            )
            self.command_id += 1

    def ComposeMenu(self, window_image, popup_image, pointer, scene):
        """guirender desktop's picture of the scene the compositor printed,
        with the gallery's picture in its window and the popup's above, at
        the place the compositor logged."""
        elements = self.menu_windows["elements"]
        images = []
        if popup_image is not None:
            popup = self.menu_popup
            images.append((popup["x"], popup["y"], popup_image))
        return RenderScene(
            self.references.name,
            self.width,
            self.height,
            scene,
            pointer,
            contents=((elements["number"], window_image),),
            images=images,
        )

    def MenuPicture(self, name, state, with_popup, pointer, scene=None):
        window_image, popup_image = self.menu_images[state]
        expected = self.ComposeMenu(
            window_image,
            popup_image if with_popup else None,
            pointer,
            scene or self.menu_scene,
        )
        self.Step(
            f"menu run, {name}",
            lambda pixels, wanted=expected: Difference(
                pixels, wanted, self.width
            ),
            SWITCH_SECONDS,
        )

    def MenuPlace(self, wanted_x, wanted_y):
        """The popup's buffer for a menu box whose top-left is wished at
        (wanted_x, wanted_y): the box held MENU_CLAMP px inside the screen
        (M41 D14), the buffer a margin outside it."""
        x = max(
            min(wanted_x, self.width - MENU_CLAMP - MENU_BOX[0]), MENU_CLAMP
        )
        y = max(
            min(wanted_y, self.height - MENU_CLAMP - MENU_BOX[1]), MENU_CLAMP
        )
        return x - MENU_MARGIN[0], y - MENU_MARGIN[1]

    def PopupAfter(self, clean_output, start, wanted, what):
        """The popup the compositor logged after `start`, checked against the
        place D14 gives and the buffer's size; None while it is not there."""
        found = POPUP_MAPPED.search(clean_output, start)
        if found is None:
            return None
        x, y, w, h = (int(group) for group in found.groups()[1:])
        size = (
            MENU_BOX[0] + MENU_MARGIN[0] + MENU_MARGIN[2],
            MENU_BOX[1] + MENU_MARGIN[1] + MENU_MARGIN[3],
        )
        if (x, y) != wanted or (w, h) != size:
            self.failure = (
                f"the {what} was placed at {x} {y} and is {w}x{h}, expected "
                f"{wanted[0]} {wanted[1]} and {size[0]}x{size[1]}"
            )
            return None
        return {"x": x, "y": y, "w": w, "h": h}

    def MenuMapped(self, clean_output, ready):
        mapped = list(MAPPED.finditer(clean_output, ready.end()))
        if len(mapped) < 2:
            return False
        windows = {}
        order = []
        for found in mapped[:2]:
            number, x, y, w, h = (int(group) for group in found.groups())
            kind = (
                "bystander"
                if (w, h) == BYSTANDER[1:]
                else "elements"
                if (w, h) == self.MenuSize()
                else None
            )
            if kind is None or kind in windows:
                self.failure = f"a window of {w}x{h} was mapped"
                return False
            windows[kind] = {"number": number, "x": x, "y": y, "w": w, "h": h}
            order.append(kind)
        elements = windows["elements"]
        bystander = windows["bystander"]
        if (
            order != ["bystander", "elements"]
            or elements["x"] != bystander["x"] + CASCADE_STEP[0]
            or elements["y"] != bystander["y"] + CASCADE_STEP[1]
            or (elements["x"] + elements["w"], elements["y"] + elements["h"])
            != (self.width - BORDER, self.height - BORDER)
        ):
            self.failure = (
                "the bystander was not mapped before the gallery, or not "
                "in the cascade: its strip would be covered, or the gallery "
                "does not end at the screen's corner"
            )
            return False
        if IDLE.search(clean_output, mapped[1].end()) is None:
            return False
        self.menu_windows = windows
        return True

    def AdvanceMenu(self, clean_output, ready):
        """The third run (T21), see the class's description. Sets step 4 when
        it is over."""
        if self.menu_stage == 0:
            if not self.MenuMapped(clean_output, ready):
                return
            self.menu_scene = LastScene(clean_output)
            if self.menu_scene is None:
                self.failure = "the compositor printed no scene"
                return
            self.MenuPicture("first frame", "first", False, None)
            self.menu_stage = 1
        elements = self.menu_windows["elements"]
        bystander = self.menu_windows["bystander"]
        far = (self.width - FAR_INSET[0], self.height - FAR_INSET[1])
        if self.menu_stage == 1:
            # A click on a part of the page no control takes gives the window
            # the keyboard: a window takes it at a press.
            self.menu_pointer = (
                elements["x"] + PAGE_POINT[0],
                elements["y"] + PAGE_POINT[1],
            )
            self.Click(self.menu_pointer)
            time.sleep(CLICK_SETTLE_SECONDS)
            self.mark = len(clean_output)
            self.Tabs(TABS_TO_MENU)
            self.menu_stage = 2
            return
        if self.menu_stage == 2:
            if FOCUS_MENU not in clean_output[self.mark :]:
                return
            self.mark = len(clean_output)
            self.Tap("ret")
            self.menu_stage = 3
            return
        if self.menu_stage == 3:
            if MENU_OPENED not in clean_output[self.mark :]:
                return
            bx, by, bw, bh = self.menu_buttons["menu"]
            wanted = self.MenuPlace(
                elements["x"] + bx, elements["y"] + by + bh + MENU_GAP
            )
            popup = self.PopupAfter(clean_output, self.mark, wanted, "menu")
            if popup is None:
                return
            self.menu_popup = popup
            self.MenuPicture("menu opened", "open", True, self.menu_pointer)
            self.Tap("down")
            self.MenuPicture("second row", "down", True, self.menu_pointer)
            self.mark = len(clean_output)
            self.Tap("ret")
            self.menu_stage = 4
            return
        if self.menu_stage == 4:
            if CHOSE not in clean_output[self.mark :]:
                return
            self.MenuPicture("menu chosen", "chosen", False, self.menu_pointer)
            self.mark = len(clean_output)
            self.Press(far, "right")
            self.menu_stage = 5
            return
        if self.menu_stage == 5:
            if CONTEXT_OPENED not in clean_output[self.mark :]:
                return
            popup = self.PopupAfter(
                clean_output,
                self.mark,
                self.MenuPlace(far[0], far[1]),
                "context menu",
            )
            if popup is None:
                return
            self.menu_popup = popup
            self.MenuPicture(
                "context menu at the corner", "context", True, far
            )
            # A press on a control of the window closes the menu and the
            # control does not hear it.
            self.unwanted_from = len(clean_output)
            ox, oy, ow, oh = self.menu_buttons["other"]
            self.Click(
                (elements["x"] + ox + ow // 2, elements["y"] + oy + oh // 2)
            )
            time.sleep(CLICK_SETTLE_SECONDS)
            self.Absolute(self.menu_pointer)
            time.sleep(SETTLE_SECONDS)
            self.MenuPicture(
                "after a press on a control",
                "chosen",
                False,
                self.menu_pointer,
            )
            self.mark = len(clean_output)
            self.Press(far, "right")
            self.menu_stage = 6
            return
        if self.menu_stage == 6:
            if CONTEXT_OPENED not in clean_output[self.mark :]:
                return
            popup = self.PopupAfter(
                clean_output,
                self.mark,
                self.MenuPlace(far[0], far[1]),
                "context menu",
            )
            if popup is None:
                return
            self.menu_popup = popup
            self.MenuPicture("the context menu again", "context", True, far)
            # A press on the bystander closes it and the bystander does not
            # hear it either.
            outside = (
                bystander["x"] + BYSTANDER_PRESS[0],
                bystander["y"] + BYSTANDER_PRESS[1],
            )
            self.mark = len(clean_output)
            self.Press(outside, "left")
            time.sleep(CLICK_SETTLE_SECONDS)
            self.menu_stage = 7
            return
        if self.menu_stage == 7:
            # The press that closes a popup goes nowhere and does not raise
            # the window (M40 Desk::Press): the scene is as it was. The
            # pointer entering the bystander is the sign it was processed.
            if POINTER_ENTERED not in clean_output[self.mark :]:
                return
            outside = (
                bystander["x"] + BYSTANDER_PRESS[0],
                bystander["y"] + BYSTANDER_PRESS[1],
            )
            self.MenuPicture(
                "after a press on the bystander", "chosen", False, outside
            )
            # The cursor tiles' pointers are checked by the unit tests; the
            # compositor shows a client's SetPointer (WM_PART=overview).
            if UNWANTED in clean_output[self.unwanted_from :]:
                self.failure = (
                    "a press on Delete reached the button while a menu was "
                    "open"
                )
            self.step = 4

    def DialogPicture(self, name, image, seconds=SWITCH_SECONDS):
        window = self.window

        def check(pixels):
            shown = Crop(
                pixels,
                self.width,
                window["x"],
                window["y"],
                window["w"],
                window["h"],
            )
            radius = ContentRadius("dusk")
            return Difference(
                Masked(shown, window["w"], window["h"], radius),
                Masked(
                    self.dialog_images[image], window["w"], window["h"], radius
                ),
                window["w"],
            )

        self.Step(f"dialog run, {name}", check, seconds)

    def AdvanceDialog(self, clean_output, ready):
        """The fourth run (T22), see the class's description. Sets step 4
        when it is over."""
        if self.dialog_stage == 0:
            window, end = self.Mapped(clean_output, ready)
            if window is None or IDLE.search(clean_output, end) is None:
                return
            self.window = window
            # A press on a part of the page no control takes gives the window
            # the keyboard; the pointer then leaves, as in the first runs.
            self.Click(
                (window["x"] + PAGE_POINT[0], window["y"] + PAGE_POINT[1])
            )
            self.Absolute(NEUTRAL)
            time.sleep(CLICK_SETTLE_SECONDS)
            self.mark = len(clean_output)
            self.Tabs(TABS_TO_DIALOG)
            self.dialog_stage = 1
            return
        if self.dialog_stage == 1:
            if FOCUS_DIALOG not in clean_output[self.mark :]:
                return
            self.mark = len(clean_output)
            self.Tap("ret")
            self.dialog_stage = 2
            return
        waits = {
            2: DIALOG_OPENED,
            3: DIALOG_CANCELLED,
            4: DIALOG_OPENED,
            5: DIALOG_REPLACED,
            6: TOAST_SHOWN,
        }
        if self.dialog_stage in waits:
            if waits[self.dialog_stage] not in clean_output[self.mark :]:
                return
            self.mark = len(clean_output)
        if self.dialog_stage == 2:
            self.DialogPicture("the dialog by keyboard", "opened")
            self.Tap("esc")
        elif self.dialog_stage == 3:
            self.DialogPicture("Escape, the focus on the button", "cancelled")
            self.Tap("ret")
        elif self.dialog_stage == 4:
            self.DialogPicture("opened again", "opened")
            self.Tap("ret")
        elif self.dialog_stage == 5:
            self.DialogPicture("the primary button chosen", "cancelled")
            self.Tap("tab")
            time.sleep(SETTLE_SECONDS)
            self.Tap("tab")
            time.sleep(SETTLE_SECONDS)
            self.Tap("ret")
        elif self.dialog_stage == 6:
            self.DialogPicture("the toast", "toast", TOAST_SEEN_SECONDS)
            self.DialogPicture("the toast gone", "gone", TOAST_GONE_SECONDS)
            self.step = 4
        self.dialog_stage += 1

    def WalkSaid(self, clean_output, line):
        """Whether `line` was printed since the last mark."""
        return f"elements: {line}".encode() in clean_output[self.mark :]

    def AdvanceWalk(self, clean_output, ready):
        """The fifth run (T24), see WALK_STOPS. Sets step 4 when it is over."""
        if not self.walk_started:
            window, end = self.Mapped(clean_output, ready)
            if window is None or IDLE.search(clean_output, end) is None:
                return
            self.Click(
                (window["x"] + PAGE_POINT[0], window["y"] + PAGE_POINT[1])
            )
            self.Absolute(NEUTRAL)
            time.sleep(CLICK_SETTLE_SECONDS)
            self.walk_started = True
        stops = WALK_STOPS
        if self.walk_stop < len(stops):
            focus, steps = stops[self.walk_stop]
            if not self.walk_pending:
                self.mark = len(clean_output)
                self.Tap("tab")
                self.walk_pending = True
                self.walk_step = -1
                return
            if self.walk_step == -1:
                if not self.WalkSaid(clean_output, f"focus {focus}"):
                    return
                self.walk_step = 0
            while self.walk_step < len(steps):
                key, said = steps[self.walk_step]
                if not self.walk_sent:
                    self.mark = len(clean_output)
                    self.Tap(key)
                    self.walk_sent = True
                    return
                if said and not self.WalkSaid(clean_output, said):
                    return
                if not said:
                    time.sleep(SETTLE_SECONDS)
                self.walk_sent = False
                self.walk_step += 1
            time.sleep(SETTLE_SECONDS)
            self.walk_stop += 1
            self.walk_pending = False
            return
        # Back from the last stop to the notification's button, then Enter.
        if self.walk_stop == len(stops):
            self.mark = len(clean_output)
            for _ in range(WALK_BACK):
                self.Tap("shift", "tab")
                time.sleep(TAB_SECONDS)
            self.walk_stop += 1
            return
        if self.walk_stop == len(stops) + 1:
            if not self.WalkSaid(clean_output, f"focus {WALK_TOAST}"):
                return
            self.mark = len(clean_output)
            self.Tap("ret")
            self.walk_stop += 1
            return
        if not self.WalkSaid(clean_output, "toast shown"):
            return
        self.step = 4

    def Held(self, down):
        SendQmpCommand(
            self.channel,
            self.command_id + 1,
            "input-send-event",
            {"events": [Button("left", down)]},
        )
        self.command_id += 1
        time.sleep(SETTLE_SECONDS)

    def Drag(self, at):
        """Presses on the source and moves in two steps to the target."""
        x, y = self.window["x"], self.window["y"]
        self.Absolute((x + DRAG_FROM[0], y + DRAG_FROM[1]))
        time.sleep(SETTLE_SECONDS)
        self.Held(True)
        self.Absolute((x + DRAG_FROM[0] + 20, y + DRAG_FROM[1]))
        time.sleep(SETTLE_SECONDS)
        self.Absolute((x + at[0], y + at[1]))
        time.sleep(SETTLE_SECONDS)

    def AdvanceDrag(self, clean_output, ready):
        if self.drag_stage == 0:
            found = MAPPED.search(clean_output, ready.end())
            if found is None or IDLE.search(clean_output, found.end()) is None:
                return
            number, x, y, w, h = (int(group) for group in found.groups())
            if (w, h) != DRAG_CONTENT:
                self.failure = f"dragtest mapped a window of {w}x{h}"
                return
            self.window = {"number": number, "x": x, "y": y, "w": w, "h": h}
            self.mark = len(clean_output)
            self.Drag(DRAG_TO)
            self.drag_stage = 1
        elif self.drag_stage == 1:
            if DRAG_OVER not in clean_output[self.mark :]:
                return
            self.Held(False)
            self.drag_stage = 2
        elif self.drag_stage == 2:
            if DRAG_DROPPED not in clean_output[self.mark :]:
                return
            self.mark = len(clean_output)
            self.Drag((DRAG_TO[0], DRAG_TO[1] + 10))
            self.drag_stage = 3
        elif self.drag_stage == 3:
            if DRAG_OVER not in clean_output[self.mark :]:
                return
            self.mark = len(clean_output)
            self.Tap("esc")
            self.drag_stage = 4
        elif self.drag_stage == 4:
            if DRAG_LEFT not in clean_output[self.mark :]:
                return
            self.Held(False)
            if DRAG_DROPPED in clean_output[self.mark :]:
                self.failure = "a drag ended by Escape dropped"
                return
            self.step = 4

    def Mapped(self, clean_output, ready):
        for found in MAPPED.finditer(clean_output, ready.end()):
            number, x, y, w, h = (int(group) for group in found.groups())
            if (w, h) != CONTENT:
                self.failure = (
                    f"a window of {w}x{h} was mapped, not "
                    f"{CONTENT[0]}x{CONTENT[1]}"
                )
                return None, 0
            return {
                "number": number,
                "x": x,
                "y": y,
                "w": w,
                "h": h,
            }, found.end()
        return None, 0

    def Advance(self, clean_output):
        if not self.alone:
            if NO_COMPOSITOR not in clean_output:
                return
            self.alone = True
        while self.run <= DRAG_RUN and self.failure is None:
            readies = list(READY.finditer(clean_output))
            if len(readies) <= self.run:
                return
            ready = readies[self.run]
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
            if self.run == MENU_RUN and self.step != 4:
                self.AdvanceMenu(clean_output, ready)
                if self.step != 4 or self.failure is not None:
                    return
                continue
            if self.run == DIALOG_RUN and self.step != 4:
                self.AdvanceDialog(clean_output, ready)
                if self.step != 4 or self.failure is not None:
                    return
                continue
            if self.run == WALK_RUN and self.step != 4:
                self.AdvanceWalk(clean_output, ready)
                if self.step != 4 or self.failure is not None:
                    return
                continue
            if self.run == DRAG_RUN and self.step != 4:
                self.AdvanceDrag(clean_output, ready)
                if self.step != 4 or self.failure is not None:
                    return
                continue
            if self.step == 0:
                window, end = self.Mapped(clean_output, ready)
                if window is None or IDLE.search(clean_output, end) is None:
                    return
                self.window = window
                self.Picture("first frame")
                self.step = 1 if self.run == 0 else 4
                continue
            if self.step == 1:
                self.mark = len(clean_output)
                self.Click(
                    (
                        self.window["x"] + self.target[0],
                        self.window["y"] + self.target[1],
                    )
                )
                self.step = 2
                return
            if self.step == 2:
                if ACTIVATED not in clean_output[self.mark :]:
                    return
                self.Absolute(NEUTRAL)
                time.sleep(SETTLE_SECONDS)
                self.step = 3
                continue
            if self.step == 3:
                self.Picture("after the click")
                self.step = 4
                continue
            if not self.sent:
                self.prompt_from = len(clean_output)
                self.Tap("ctrl", "alt", "backspace")
                self.sent = True
                return
            if SHELL_PROMPT.search(clean_output, self.prompt_from) is None:
                return
            self.run_ends.append(round(time.monotonic() - self.started))
            self.run += 1
            self.step = 0
            self.sent = False
            self.window = None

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
        if self.failure is not None or self.run > DRAG_RUN:
            self.finished = True

    def Stop(self):
        self.CloseScreen()
        self.references.cleanup()

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if self.failure is not None:
            return self.failure
        heard = re.search(r"wintest b: pointer button[^\r\n]*", result.output)
        if heard is not None:
            return (
                f"the bystander was sent '{heard.group(0)}': a press that "
                "closed the menu reached it"
            )
        if not self.finished:
            return (
                f"the session ended early{result.limit_note}, in run "
                f"{self.run} at step {self.step}, menu stage "
                f"{self.menu_stage}, runs ended after {self.run_ends} s"
            )
        return None
