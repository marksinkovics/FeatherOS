import os
import re
import subprocess
import time
from pathlib import Path

from smoke.cases.compositor import (
    GUIRENDER,
    READY,
    SYSTEM,
    LastScene,
    RenderScene,
)
from smoke.cases.screen import Difference, ReadPpm
from smoke.cases.wm import (
    LAYER_BAR,
    LAYER_LINE,
    SETTLE_SECONDS,
    SUPER_KEY,
    Border,
    Geometry,
    Wm,
    ZoneRect,
)

SHELL_UI_TIMEOUT_SECONDS = 400
WINDOW = ("win", 320, 200)
BAR_HEIGHT = 28
# From a toast's right edge to the middle of its close button.
TOAST_CLOSE_X = 23
# The dock of M42 1.7: items of 44, a box with a border of 1 and padding of
# 5 (thickness 56), 6 above the edge, a shadow inset of 18 (6 below), and an
# exclusive zone of the size and 18.
DOCK_ITEM = 44
DOCK_BOX_PAD = 6
DOCK_GAP = 4
# The Trash item sits after a separator (1 wide, 2 margin on each side).
DOCK_SEPARATOR = 5
DOCK_MARGIN = 6
DOCK_INSET = (18, 18, 18, 6)
DOCK_EXCLUSIVE = DOCK_ITEM + 18
ICONS_MARGIN = 14
ICONS_TOP = 40
ICONS_WIDTH = 76
ICONS_PITCH = 84
PINNED = ("win", "rogue")
PINNED_COUNT = len(PINNED)
# Two apps of the registry: a window, and one that asks for a layer, which
# only the shell may have.
# Something in the trash, so that the desk's icon starts full.
TRASHED = ("echo x > /home/desk-trash", "trash put /home/desk-trash")
REGISTRY = (
    "mkdir /tmp/apps",
    "echo name=Win > /tmp/apps/win.app",
    f"echo command=/system/wintest --title {WINDOW[0]} --size "
    f"{WINDOW[1]}x{WINDOW[2]} --die-on-click >> /tmp/apps/win.app",
    "echo name=Rogue > /tmp/apps/rogue.app",
    f"echo command=/system/wintest --layer {LAYER_BAR} >> /tmp/apps/rogue.app",
)
STATUS = "--clock 2026-11-30T09:41 --cpu 18 --net 10.0.2.15"
SETTINGS = "/tmp/desktop.conf"
PARTS = (
    "bar",
    "dock",
    "robust",
    "screen",
    "customize",
    "feather",
    "icons",
    "autohide",
    "drag",
    "battery",
)
# SHELL_UI_PART=drag: what `dragtest` offers, one file a drag.
DRAG_FILES = ("/home/drag-a.txt", "/home/drag-b.txt", "/home/drag-c.txt")
DRAG_REGISTRY = (
    "mkdir /tmp/apps",
    "cat /system/apps/notes.app > /tmp/apps/notes.app",
    "echo name=Drag > /tmp/apps/drag.app",
    f"echo command=/system/dragtest {' '.join(DRAG_FILES)}"
    " >> /tmp/apps/drag.app",
    *(f"echo words > {name}" for name in DRAG_FILES),
)
STARTED_COMPOSITOR = re.compile(
    rb"^desktop: started compositor (\d+)\r?$", re.MULTILINE
)
# Seconds from a hung shell (stopped by Super+F9) to its layers ending (a ping
# at most 2 s after the last answer, 5 s unanswered) and to `desktop` ending it
# (10 s unanswered, the second ping included), with slack for the guest. The
# layers' end is read from the scene report, which the log budget delays, so
# its upper bound is only the shell's own end. Under TCG (AArch64) that report
# arrives about 5 s after the end, so the bound is 20 s.
LAYERS_END_SECONDS = (4.0, 20.0)
STUCK_END_SECONDS = (9.0, 18.0)
# Super+Shift+Alt+Esc must end the shell well before the watchdog could.
KEY_END_SECONDS = 6.0
DESKTOP_BACK_SECONDS = 10.0
# Bits of syscall_abi.h: elevate 1, signal 2, net-client 5, net-server 6,
# power 8, ipc 11, sound 12.
APP_RIGHTS = (
    (1 << 1)
    | (1 << 2)
    | (1 << 5)
    | (1 << 6)
    | (1 << 8)
    | (1 << 11)
    | (1 << 12)
)
STARTED_SHELL = re.compile(rb"^desktop: started shell (\d+)\r?$", re.MULTILINE)


def BarDifference(pixels, expected, width):
    """Every pixel of the bar that differs: how many, the largest step of a
    channel, and the first few as (x,y) got/expected."""
    if pixels == expected:
        return None
    wrong = [
        index
        for index in range(0, len(expected), 3)
        if pixels[index : index + 3] != expected[index : index + 3]
    ]
    step = max(
        abs(pixels[index + channel] - expected[index + channel])
        for index in wrong
        for channel in range(3)
    )
    shown = ", ".join(
        f"({index // 3 % width},{index // 3 // width}) "
        f"{pixels[index : index + 3].hex()}/"
        f"{expected[index : index + 3].hex()}"
        for index in wrong[:12]
    )
    return f"{len(wrong)} pixels differ, by up to {step}: {shown}"


def Granted(app):
    return re.compile(
        rb"^compositor: grant process (\d+) roles 0 app " + app + rb" ",
        re.MULTILINE,
    )


class ShellUi(Wm):
    """The shell process under `desktop` (M42 A1f, T22): `desktop` starts the
    compositor, `deskshell --log` and two apps of a registry made here, and
    the case waits for the shell's log lines (the apps of a session have no
    standard output). SHELL_UI_PART=bar: the bar maps and reserves the top of
    the work area, a window maximizes into what is left, the app that asks
    for a layer without the Shell role ends and leaves no layer, and a killed
    shell (a press on its bar, `--die-on-press`) is started again by
    `desktop`: the window keeps its place, a press goes to it meanwhile (its
    client, which dies at a click, ends), and a new bar appears.
    SHELL_UI_PART=dock (T25, A3b): the bar and the dock reserve both, the
    dock's box equals what its items give, and by pointer and keys: a click
    on the focused window's item minimizes it and another restores it, a
    right press opens its menu, Super+F3 and the arrows move over the items,
    Shift+F10 and Enter remove an item from the dock (the layer shrinks),
    Super+Q quits the focused app and a click on its item launches it again;
    the removal is written to the settings file (`--settings`), and a shell
    started again maps a dock of one item (T30's kill; A6a, M42 1.12).
    Once the window is maximized and focused, the bar's rows of the screen
    equal `guirender shell` with the window's app (T24, A2a; dusk only, the
    unit sheets have the high-contrast theme).
    The dock part goes on with T32 (A10): the shell started with --test-keys
    and killed by Super+F11 with Quill open, stopped by Super+F9 with Quill
    open and ended by `desktop` after the compositor's watchdog (timed),
    stopped again and ended by Super+Shift+Alt+Esc, and the compositor killed
    by Super+F10: a new compositor, shell and bar within 10 s, and the old
    compositor, shell and window (a program without reconnect) ended.
    SHELL_UI_PART=robust runs those rounds alone (bar only), for a part that
    would pass the time limit.
    SHELL_UI_PART=drag (drag and drop D7): the desk's Home into `dragtest`,
    its files to the dock's and the desk's Trash and to Notes in the dock.
    SHELL_UI_PART=screen (T33) is the dock part's start alone: with both
    layers mapped and the window maximized, the whole screen equals
    `guirender desktop` with `guirender shell`'s bar and dock placed on the
    scene (the dock part and the bar part's first step do the same at
    1024x768; this part is for another size)."""

    timeout = SHELL_UI_TIMEOUT_SECONDS

    def __init__(self, args):
        super().__init__(args)
        self.part = os.environ.get("SHELL_UI_PART", "") or "bar"
        if self.part not in PARTS:
            raise RuntimeError(
                f"SHELL_UI_PART={self.part} is not bar, dock, robust, screen "
                "or icons"
            )
        self.dock = self.part in (
            "dock",
            "screen",
            "customize",
            "feather",
            "autohide",
        )
        self.robust = self.part in ("dock", "robust")
        self.runs = (("dusk", "left", (WINDOW + (False,),), "shell_ui"),)

    @property
    def passed(self):
        if self.part == "drag":
            return (
                "the desk's Home was dragged into a window, files were "
                "dragged to the dock's Trash and the desk's Trash, and a file "
                "dropped on Notes in the dock started it"
            )
        if self.part == "battery":
            return (
                "a bar that lists the battery shows the item with a fixed "
                "battery, between CPU and network, wider than CPU "
                "by the cue room"
            )
        if self.part == "icons":
            return (
                "the desk's three icons mapped at the right, a right press on "
                "the desk opened the root menu with its rows, Escape closed "
                "it, and a double click on an icon opened it"
            )
        text = (
            "desktop started the compositor, the shell and a window; the "
            "shell attached and its bar mapped and reserved the top of the "
            "work area, a window maximized into what was left, and an app "
            "that asked for a layer without the Shell role ended and left "
            "no layer"
        )
        robust = (
            "; a shell killed or hung with Quill open, ended by the "
            "watchdog and by Super+Shift+Alt+Esc, and a killed compositor "
            "were all replaced, and no window was lost to the shell"
        )
        if self.part == "customize":
            return text + (
                "; Customize Panels removed the clock by its cross, moved "
                "Quill by a drag and unpinned a dock item by its cross, "
                "Escape left the mode, and a new shell read the lists back"
            )
        if self.part == "autohide":
            return (
                "a dock that hides itself reserved nothing, the pointer at "
                "the bottom edge showed it, it stayed under the pointer and "
                "hid again once the pointer had left"
            )
        if self.part == "feather":
            return text + (
                "; the network item's popover opened and closed; the Feather "
                "item opened its popover and Escape closed it, "
                "Right left it for the next menu, "
                "Super+Shift+Space opened it again, and a search for an app "
                "started it with Enter"
            )
        if self.dock:
            return (
                text
                + (
                    "; the dock reserved the bottom too, and what was removed "
                    "from it was written to the settings file and read back "
                    "by a shell that was started again"
                )
                + robust
            )
        if self.robust:
            return text + robust
        return text + (
            "; a killed shell was started again, the window kept its place, "
            "a press in between went to it, and a new bar appeared"
        )

    def Start(self):
        self.BuildGuirender()
        path = Path(self.references.name) / "bar.ppm"
        self.dock_path = Path(self.references.name) / "dock.pam"
        subprocess.run(
            [
                str(GUIRENDER),
                "shell",
                "--size",
                str(self.width),
                "--theme",
                "dusk",
                "--app",
                f"{WINDOW[0]}:Win",
                "--also",
                "rogue:Rogue",
                "--dock-out",
                str(self.dock_path),
                "--clock",
                "2026-11-30 09:41",
                "--system",
                str(SYSTEM),
                "--out",
                str(path),
            ],
            check=True,
        )
        self.bar_path = path
        self.bar = ReadPpm(path, (self.width, BAR_HEIGHT))

    def Command(self, run):
        if self.part == "drag":
            return (
                "desktop --user root --log --apps /tmp/apps --start drag "
                '--shell "deskshell --log --dock --icons --apps /tmp/apps '
                f'--pin notes --settings {SETTINGS}" '
                '--compositor "--log --dev"\n'
            )
        if self.part == "battery":
            return (
                "desktop --user root --log --apps /tmp/apps --start win "
                f'--shell "deskshell --log {STATUS} --battery 87:charging '
                f'--settings {SETTINGS}" --compositor "--log --dev"\n'
            )
        if self.part == "icons":
            return (
                "desktop --user root --log --apps /tmp/apps --start win "
                f'--shell "deskshell --log {STATUS} --icons --apps /tmp/apps '
                '--die-on-press" --compositor "--log --dev"\n'
            )
        # desktop splits a command into at most 16 words: --test-keys implies
        # --die-on-press to stay within them.
        hook = "--test-keys" if self.robust else "--die-on-press"
        if self.part == "feather":
            hook = ""
        if self.part == "autohide":
            hook = "--autohide"
        shell = f"deskshell --log {STATUS}" + (
            f" --dock --apps /tmp/apps --pin {','.join(PINNED)}"
            f" --settings {SETTINGS} {hook}"
            if self.dock
            else f" --apps /tmp/apps {hook}"
        )
        return (
            "desktop --user root --log --apps /tmp/apps --start win,rogue "
            f'--shell "{shell}" --compositor "--log --dev"\n'
        )

    def Area(self):
        hides = self.part == "autohide"
        bottom = DOCK_EXCLUSIVE if self.dock and not hides else 0
        return (0, BAR_HEIGHT, self.width, self.height - BAR_HEIGHT - bottom)

    def DockBox(self, items):
        """The box of a dock of `items` apps and the Trash item."""
        slots = items + 1 + (1 if items else 0)
        width = (
            2 * DOCK_BOX_PAD
            + (items + 1) * DOCK_ITEM
            + (DOCK_SEPARATOR if items else 0)
            + (slots - 1) * DOCK_GAP
        )
        height = DOCK_ITEM + 2 * DOCK_BOX_PAD
        return (
            (self.width - width) // 2,
            self.height - DOCK_MARGIN - height,
            width,
            height,
        )

    def DockBuffer(self, items):
        x, y, width, height = self.DockBox(items)
        left, top, right, bottom = DOCK_INSET
        return (x - left, y - top, width + left + right, height + top + bottom)

    def Layers(self, scene):
        return [
            found.groups()
            for found in LAYER_LINE.finditer(scene.text.decode())
        ]

    def LayerProblem(self, scene, dock_items=PINNED_COUNT):
        """What is wrong with the layers of the scene, or None."""
        layers = self.Layers(scene)
        wanted = {
            "bar": (
                (0, 0, self.width, BAR_HEIGHT),
                (0, 0, self.width, BAR_HEIGHT),
                BAR_HEIGHT,
            )
        }
        hides = self.part == "autohide"
        reserved = DOCK_EXCLUSIVE if self.dock and not hides else 0
        if self.dock:
            box = self.DockBox(dock_items)
            if hides:
                # Hidden, it takes the pointer on a strip at the edge only.
                box = (box[0], self.height - 4, box[2], 4)
            wanted["dock"] = (self.DockBuffer(dock_items), box, reserved)
        kinds = sorted(layer[1] for layer in layers)
        if kinds != sorted(wanted):
            return f"the scene lists the layers {kinds}"
        for layer in layers:
            buffer, box, exclusive = wanted[layer[1]]
            for what, found, rect in (
                ("buffer", layer[2:6], buffer),
                ("box", layer[6:10], box),
            ):
                if tuple(int(n) for n in found) != rect:
                    return f"the {layer[1]}'s {what} is {found}, not {rect}"
            flags = layer[10].split(",")
            if exclusive and f"exclusive={exclusive}" not in flags:
                return f"the {layer[1]} has the flags {layer[10]}"
        reserve = f"reserve {BAR_HEIGHT},0,{reserved},0"
        if reserve not in scene.text.decode():
            return f"the scene does not say {reserve}"
        return None

    def Mapped(self, scene):
        return (
            self.Frame(scene, WINDOW[0]) is not None
            and self.LayerProblem(scene) is None
        )

    def BatteryMain(self):
        """The battery item of a bar that lists it, wider than CPU by the cue's
        room and left of the network item, with the fixed 87% (--battery)."""
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Told(mark, "shell: attached", "the shell attached")
        yield from self.Told(
            mark, "shell: bar item battery at ", "the bar listed the battery"
        )
        yield from self.Told(
            mark, "shell: bar item notifications at ", "the whole bar"
        )
        battery = self.BarItemAt(b"battery")
        cpu = self.BarItemAt(b"cpu")
        network = self.BarItemAt(b"network")
        if battery is None or cpu is None or network is None:
            self.failure = "the bar logged no battery, CPU or network item"
        elif battery[2] <= cpu[2] or battery[1] != cpu[1]:
            self.failure = f"the battery item is {battery}, the CPU item {cpu}"
        elif not cpu[0] < battery[0] < network[0]:
            self.failure = "the battery item is not between CPU and network"

    def IconsMain(self):
        """T19 and T29 as far as the desk goes: the icons, the root menu by a
        right press where no window is, and a double click."""
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Told(mark, "shell: attached", "the shell attached")
        yield from self.Told(
            mark, "shell: desk trash full 1", "the trash icon shows as full"
        )
        left = self.width - ICONS_MARGIN - ICONS_WIDTH
        yield from self.Told(
            mark,
            f"shell: desk icons 3 box {left},{ICONS_TOP} {ICONS_WIDTH}x"
            f"{3 * ICONS_PITCH}",
            "the desk's icons mapped",
        )
        mark = len(self.out)
        self.Press((self.width // 8, self.height * 3 // 4), "right")
        yield from self.Told(
            mark, "shell: root menu rows 8", "a right press opened the menu"
        )
        mark = len(self.out)
        self.Tap("esc")
        time.sleep(1.0)
        trash = (
            left + ICONS_WIDTH // 2,
            ICONS_TOP + 2 * ICONS_PITCH + ICONS_PITCH // 2,
        )
        self.DoubleClick(trash)
        yield from self.Told(
            mark, "shell: desk icon Trash opened", "a double click opened it"
        )
        # Long enough that the next press is no double click.
        time.sleep(1.0)
        mark = len(self.out)
        self.Press(trash, "left")
        yield from self.Told(
            mark, "shell: desk icon Trash selected", "a click selected it"
        )
        mark = len(self.out)
        self.Tap("up")
        yield from self.Told(
            mark, "shell: desk icon System selected", "up moved the selection"
        )
        mark = len(self.out)
        self.Tap("ret")
        yield from self.Told(
            mark, "shell: desk icon System opened", "Enter opened the icon"
        )
        yield from self.Told(
            mark, "shell: desk focus left", "the keys went back"
        )

    def DockPlace(self, name):
        """The middle of the dock item `name`, where it was last logged."""
        found = re.findall(
            rb"^shell: dock item " + name.encode() + rb" at (\d+),(\d+) ",
            self.out,
            re.MULTILINE,
        )
        x, y = (int(value) for value in found[-1])
        return (x + DOCK_ITEM // 2, y + DOCK_ITEM // 2)

    def Titled(self, mark, title, what):
        """Waits for `dragtest`'s window to take this title."""
        yield from self.Until(
            mark,
            what,
            lambda scene: self.Frame(scene, f"Drag test: {title}") is not None,
        )

    def DragTo(self, source, target, path=None):
        """Presses on the source, waits for the drag to be asked for and
        releases on the target. `path` is the file `dragtest` must offer;
        without one the source is the desk's Home."""
        mark = len(self.out)
        self.Hold(source)
        self.Move((source[0] - 24, source[1]))
        if path is None:
            yield from self.Told(mark, "shell: desk drag Home", "a drag")
        else:
            yield from self.Titled(mark, f"drag started {path}", "a drag")
        self.Move((target[0] + 2, target[1]))
        self.Move(target)
        time.sleep(SETTLE_SECONDS)
        self.Drop()

    def DragMain(self):
        """D7: the desk's icons and the dock as sources and targets."""
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Told(mark, "shell: attached", "the shell attached")
        scene = yield from self.Until(
            mark,
            "the drag window in the scene",
            lambda scene: self.Frame(scene, "Drag test") is not None,
        )
        for name in ("notes", "trash"):
            yield from self.Told(
                mark, f"shell: dock item {name} at", f"the dock's {name}"
            )
        # The dock moves its items when the window's app joins it.
        yield from self.Told(
            mark, "shell: dock item drag at", "the window's app in the dock"
        )
        time.sleep(1.0)
        frame = self.Frame(scene, "Drag test")
        middle = frame["y"] + frame["h"] // 2
        source = (frame["x"] + frame["w"] // 4, middle)
        board = (frame["x"] + 3 * frame["w"] // 4, middle)
        left = self.width - ICONS_MARGIN - ICONS_WIDTH + ICONS_WIDTH // 2
        home = (left, ICONS_TOP + ICONS_PITCH // 2)
        trash = (left, ICONS_TOP + 2 * ICONS_PITCH + ICONS_PITCH // 2)

        mark = len(self.out)
        yield from self.DragTo(home, board)
        yield from self.Titled(
            mark, "dropped 1 files, 1 still there", "the window received Home"
        )
        for index, target in enumerate(("dock", "desk")):
            mark = len(self.out)
            yield from self.DragTo(
                source,
                self.DockPlace("trash") if target == "dock" else trash,
                DRAG_FILES[index],
            )
            yield from self.Told(
                mark,
                "shell: drop trash 1 of 1",
                f"the {target}'s Trash took the file",
            )
            time.sleep(1.0)
        mark = len(self.out)
        yield from self.DragTo(source, self.DockPlace("notes"), DRAG_FILES[2])
        yield from self.Told(
            mark,
            "shell: drop app notes documents 1 result 0",
            "Notes in the dock took the file",
        )
        yield from self.Told(
            mark, "shell: dock launch notes started", "Notes was started"
        )

    def Main(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        if self.part == "drag":
            self.theme, self.layout, self.border = (
                "dusk",
                "left",
                Border("dusk"),
            )
            self.shell_from = 0
            for line in DRAG_REGISTRY:
                yield from self.Shell(line)
            yield from self.DragMain()
            return
        if self.part == "battery":
            self.theme, self.layout, self.border = (
                "dusk",
                "left",
                Border("dusk"),
            )
            self.shell_from = 0
            for line in (
                *REGISTRY,
                f"echo bar.items=quill,workspaces,cpu,battery,network,volume,"
                f"notifications,clock > {SETTINGS}",
            ):
                yield from self.Shell(line)
            yield from self.BatteryMain()
            return
        if self.part == "icons":
            self.theme, self.layout, self.border = (
                "dusk",
                "left",
                Border("dusk"),
            )
            self.shell_from = 0
            for line in (*REGISTRY, *TRASHED):
                yield from self.Shell(line)
            yield from self.IconsMain()
            return
        self.theme, self.layout, self.border = "dusk", "left", Border("dusk")
        self.shell_from = 0
        for line in REGISTRY:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Told(
            mark, "shell: attached", "the shell attached to the compositor"
        )
        yield from self.Told(
            mark,
            f"shell: bar mapped {self.width}x{BAR_HEIGHT} exclusive "
            f"{BAR_HEIGHT} top",
            "the shell's bar mapped",
        )
        if self.dock:
            buffer = self.DockBuffer(len(PINNED))
            yield from self.Told(
                mark,
                f"shell: dock mapped {buffer[2]}x{buffer[3]} exclusive "
                f"{0 if self.part == 'autohide' else DOCK_EXCLUSIVE} bottom",
                "the shell's dock mapped",
            )
        ready = READY.search(self.out, mark)
        if (int(ready.group(1)), int(ready.group(2))) != (
            self.width,
            self.height,
        ):
            self.failure = f"the compositor's screen is {ready.group(0)!r}"
            return
        yield from self.Until(
            mark, "the layers and the window in the scene", self.Mapped
        )
        # The shell holds Service and the app `desktop` launched does not
        # (security S1b-2): the compositor logs what the kernel said of each
        # connection's peer.
        shell = int(STARTED_SHELL.search(self.out, mark).group(1))
        win = int(Granted(b"win").search(self.out, mark).group(1))
        yield from self.Told(
            mark,
            f"compositor: accepted process {shell} service 1",
            "the shell connected with Service",
        )
        yield from self.Told(
            mark,
            f"compositor: accepted process {win} service 0 rights 0x",
            "the launched app connected without Service",
        )
        # An unconfined app (security 5.10, Q7): signal, elevate, net-client,
        # net-server, power and ipc, nothing else.
        granted = re.search(
            rb"accepted process %d service 0 rights (0x[0-9a-f]+)" % win,
            self.out[mark:],
        )
        if int(granted.group(1), 16) != APP_RIGHTS:
            self.failure = (
                f"the launched app holds rights {granted.group(1).decode()},"
                f" not {APP_RIGHTS:#x}"
            )
            return
        # The refused app ended, and the scene shows no layer but the shell's
        # (Mapped counts them).
        rogue = int(Granted(b"rogue").search(self.out, mark).group(1))
        yield from self.Told(
            mark,
            f"desktop: process {rogue} ended with",
            "the app that asked for a layer without the role ended",
        )
        maximized = ZoneRect("max", self.Area())
        started = mark
        mark = len(self.out)
        self.SuperKey("up")
        yield from self.Until(
            mark,
            "the window maximized between the layers",
            self.Where(WINDOW[0], "max", maximized),
        )
        yield from self.Told(
            started,
            'shell: bar item app "Win" at ',
            "the bar named the focused app",
        )
        self.Move((self.width // 2, self.height // 2))
        rows = self.width * BAR_HEIGHT * 3
        self.Step(
            "the bar",
            lambda pixels: BarDifference(pixels[:rows], self.bar, self.width),
        )
        if self.failure is not None:
            return
        if self.part == "autohide":
            yield from self.AutoHide()
            return
        if self.dock:
            # The refused app's end can reach the shell as a hint, whose
            # toast stays until closed; the default screen has none.
            closed = set()

            def ToastOver(s):
                for layer in self.Layers(s):
                    if layer[1] == "notice" and layer[0] not in closed:
                        x, y, width = (int(n) for n in layer[6:9])
                        closed.add(layer[0])
                        time.sleep(SETTLE_SECONDS)
                        self.Click((x + width - TOAST_CLOSE_X, y + 22))
                text = self.out[started:]
                shown = text.rfind(b"toasts 1")
                return shown <= text.rfind(b"toasts 0") and all(
                    layer[1] != "notice" for layer in self.Layers(s)
                )

            yield from self.Until(mark, "no toast", ToastOver)
            scene = LastScene(self.out, started)
            dock_x, dock_y = self.DockBuffer(len(PINNED))[:2]
            expected = RenderScene(
                self.references.name,
                self.width,
                self.height,
                scene,
                (self.width // 2, self.height // 2),
                images=(
                    (0, 0, self.bar_path),
                    (dock_x, dock_y, self.dock_path),
                ),
            )
            self.Step(
                "the screen",
                lambda pixels: Difference(pixels, expected, self.width),
            )
            if self.failure is not None or self.part == "screen":
                return
            if self.part == "feather":
                yield from self.Feather()
                return
        if self.part == "customize":
            yield from self.Customize()
        elif self.dock:
            yield from self.Dock(mark)
            if self.failure is None:
                yield from self.Robust(1)
        elif self.robust:
            yield from self.Robust(0)
        else:
            yield from self.Restart(maximized)

    def AutoHide(self):
        """The dock of `dock.autohide` (M42 1.7): the pointer at the edge
        shows it, it stays while the pointer is on it, and hides after."""
        middle = self.width // 2
        mark = len(self.out)
        self.Move((middle, self.height - 2))
        yield from self.Told(
            mark,
            "shell: dock shown",
            "the pointer at the edge showed the dock",
        )
        mark = len(self.out)
        self.Move((middle, self.height - DOCK_MARGIN - DOCK_BOX_PAD - 4))
        for _ in range(3):
            time.sleep(SETTLE_SECONDS)
            yield
        if b"shell: dock hidden" in self.out[mark:]:
            self.failure = "the dock hid under the pointer"
            return
        self.Move((middle, self.height // 2))
        yield from self.Told(
            mark, "shell: dock hidden", "the dock hid once the pointer left"
        )
        mark = len(self.out)
        self.Move((middle, self.height - 2))
        yield from self.Told(
            mark, "shell: dock shown", "the hidden dock came back"
        )

    def ItemWhere(self, mark, name, dot):
        """Waits for the log's line of the dock item `name` with this dot
        and returns the middle of its place."""
        found = re.compile(
            rb"^shell: dock item "
            + name.encode()
            + rb" at (\d+),(\d+) "
            + str(DOCK_ITEM).encode()
            + rb"x"
            + str(DOCK_ITEM).encode()
            + rb" dot "
            + dot.encode()
            + rb"\b",
            re.MULTILINE,
        )
        self.stage = f"the dock item {name} with the dot {dot}"
        while True:
            match = found.search(self.out, mark)
            if match is not None:
                return (
                    int(match.group(1)) + DOCK_ITEM // 2,
                    int(match.group(2)) + DOCK_ITEM // 2,
                )
            yield

    def Dock(self, mark):
        """T25: the items by pointer and keys."""
        mark = len(self.out)
        win = yield from self.ItemWhere(0, "win", "focused")
        yield from self.ItemWhere(0, "rogue", "none")
        self.Click(win)
        yield from self.Told(
            mark, "shell: dock minimize window", "a click minimizes"
        )
        yield from self.ItemWhere(mark, "win", "minimized")
        mark = len(self.out)
        self.Click(win)
        yield from self.Told(
            mark, "shell: dock activate window", "a click restores"
        )
        yield from self.ItemWhere(mark, "win", "focused")
        mark = len(self.out)
        self.Press(win, "right")
        yield from self.Told(
            mark, "shell: dock menu item 0 rows 7", "the menu of the item"
        )
        # A press outside the shell's surfaces and the menu (which rises over
        # the dock) dismisses it; an open menu would take the keys below.
        self.Click((self.width // 2, self.height // 4))
        time.sleep(1.0)
        mark = len(self.out)
        self.SuperKey("f3")
        yield from self.Told(
            mark, "shell: dock focus item 0", "Super+F3 focuses the dock"
        )
        mark = len(self.out)
        self.Tap("right")
        yield from self.Told(
            mark, "shell: dock focus item 1", "Right moves to the next item"
        )
        mark = len(self.out)
        self.Tap("shift", "f10")
        yield from self.Told(
            mark, "shell: dock menu item 1 rows 5", "Shift+F10 opens the menu"
        )
        mark = len(self.out)
        # A menu opened from the keyboard starts on its first row (Open).
        self.Tap("down")
        self.Tap("ret")
        yield from self.Told(mark, "shell: dock pins win", "Remove from Dock")
        removed = mark
        yield from self.Until(
            mark,
            "the dock shrunk to one item",
            lambda scene: self.LayerProblem(scene, 1) is None,
        )
        mark = len(self.out)
        self.Tap("esc")
        yield from self.Told(
            mark, "shell: dock focus left", "Esc leaves the dock"
        )
        mark = len(self.out)
        self.SuperKey("q")
        yield from self.Told(
            mark, "shell: dock quit app", "Super+Q quits the focused app"
        )
        win = yield from self.ItemWhere(mark, "win", "none")
        mark = len(self.out)
        self.Click(win)
        yield from self.Told(
            mark, "shell: dock launch win started", "a click launches"
        )
        yield from self.ItemWhere(mark, "win", "running")
        yield from self.Kept(removed)

    def BarItemAt(self, name):
        """The latest logged place of a bar item, as (x, y, width, height)."""
        found = re.compile(
            rb"^shell: bar item "
            + name
            + rb"\b[^\r\n]* at (\d+),(\d+) (\d+)x(\d+)",
            re.MULTILINE,
        ).findall(self.out)
        return tuple(int(value) for value in found[-1]) if found else None

    def Customize(self):
        """T20 and T30 as far as A8b goes: Customize Panels from Quill; the
        clock's cross removes it from the bar, a drag moves Quill to the
        right, the cross of a dock item unpins it, Escape leaves; the lists
        are written to the settings file and read back by a new shell."""
        yield from self.OpenQuill()
        mark = len(self.out)
        for character in "edit plugins":
            self.Keys(("spc" if character == " " else character,))
            time.sleep(0.15)
        time.sleep(1.0)
        self.Tap("ret")
        yield from self.Told(
            mark, "shell: customize on", "Customize Panels ran"
        )
        clock = self.BarItemAt(b"clock")
        if clock is None:
            self.failure = "the bar logged no clock item"
            return
        mark = len(self.out)
        self.Click((clock[0] + clock[2] - 5, clock[1] + 5))
        yield from self.Told(
            mark,
            "shell: bar items setting quill,workspaces,cpu,"
            "battery,network,volume,notifications",
            "the cross removed the clock",
        )
        yield from self.Told(
            mark, "shell: bar item notifications", "the bar without the clock"
        )
        quill = self.BarItemAt(b"quill")
        last = self.BarItemAt(b"notifications")
        mark = len(self.out)
        self.Hold((quill[0] + quill[2] // 2, quill[1] + quill[3] // 2 + 2))
        self.Move((last[0] + last[2] - 2, last[1] + last[3] // 2))
        self.Drop()
        yield from self.Told(
            mark,
            "shell: bar items setting workspaces,cpu,"
            "battery,network,volume,notifications,quill",
            "a drag moved Quill to the right",
        )
        yield from self.ItemWhere(0, "win", "focused")
        rogue = yield from self.ItemWhere(0, "rogue", "none")
        mark = len(self.out)
        self.Click(
            (rogue[0] + DOCK_ITEM // 2 - 7, rogue[1] - DOCK_ITEM // 2 + 7)
        )
        yield from self.Told(
            mark, "shell: dock pins win", "the cross unpinned the item"
        )
        mark = len(self.out)
        self.Tap("esc")
        yield from self.Told(
            mark, "shell: customize off", "Escape left the mode"
        )
        yield from self.Told(
            mark, "shell: settings saved", "the lists were written"
        )
        shells = STARTED_SHELL.findall(self.out)
        mark = len(self.out)
        self.Click((self.width // 2, BAR_HEIGHT // 2))
        self.stage = "a new shell that reads the settings"
        while len(STARTED_SHELL.findall(self.out)) <= len(shells):
            yield
        yield from self.Told(
            mark, "shell: settings read", "the settings file was read back"
        )
        yield from self.Told(
            mark, "shell: bar item notifications", "the new shell's bar"
        )
        if b"shell: bar item clock" in self.out[mark:]:
            self.failure = "the new bar has the clock that was removed"

    def Kept(self, removed):
        """T30 as far as A6a goes: the removed item is written to the
        settings file a second later, and a shell started again (its bar is
        pressed) reads it back: the dock has one item, not the two of --pin."""
        yield from self.Told(
            removed, "shell: settings saved", "the pins were written"
        )
        shells = STARTED_SHELL.findall(self.out)
        mark = len(self.out)
        self.Click((self.width // 2, BAR_HEIGHT // 2))
        self.stage = "a new shell that reads the settings"
        while len(STARTED_SHELL.findall(self.out)) <= len(shells):
            yield
        buffer = self.DockBuffer(1)
        yield from self.Told(
            mark, "shell: settings read", "the settings file was read back"
        )
        yield from self.Told(
            mark,
            f"shell: dock mapped {buffer[2]}x{buffer[3]} exclusive "
            f"{DOCK_EXCLUSIVE} bottom",
            "the new dock has the one item that was kept",
        )

    def Restart(self, maximized):
        shells = STARTED_SHELL.findall(self.out)
        first = int(shells[-1])
        window_process = int(Granted(b"win").search(self.out).group(1))
        bar = self.Layers(self.SceneOf(0))[0][0]
        bars = self.out.count(b"shell: bar mapped")
        mark = len(self.out)
        self.Click((self.width // 2, BAR_HEIGHT // 2))
        self.stage = "the first shell ended"
        ended = f"desktop: process {first} ended with".encode()
        while ended not in self.out[mark:]:
            yield
        # The window keeps its zone, in the area the layers left or, once
        # their zones went, in the whole output.
        full = ZoneRect("max", (0, 0, self.width, self.height))
        frame = self.Frame(self.SceneOf(0), WINDOW[0])
        if frame is None or frame["zone"] != "max":
            self.failure = f"the window left its zone: {frame}"
            return
        if (frame["x"], frame["y"], frame["w"], frame["h"]) not in (
            maximized,
            full,
        ):
            self.failure = f"the window moved to {frame}"
            return
        # A press meanwhile goes to the window, whose client dies at it.
        self.Click(
            (frame["x"] + frame["w"] // 2, frame["y"] + frame["h"] // 2)
        )
        yield from self.Told(
            mark,
            f"desktop: process {window_process} ended with",
            "the window's client heard the press",
        )
        self.stage = "a new shell and its bar"
        while (
            len(STARTED_SHELL.findall(self.out)) <= len(shells)
            or self.out.count(b"shell: bar mapped") <= bars
        ):
            yield
        yield from self.Until(
            mark,
            "the new bar in the scene",
            lambda s: (
                self.LayerProblem(s) is None and self.Layers(s)[0][0] != bar
            ),
        )

    def EndShellKey(self):
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        self.Chord(("shift", True), ("alt", True))
        self.Tap("esc")
        self.Chord(("alt", False), ("shift", False), (SUPER_KEY, False))

    def Counts(self):
        return (
            len(STARTED_SHELL.findall(self.out)),
            self.out.count(b"shell: bar mapped"),
        )

    def NewShell(self, counts, items, mark, window=True):
        """Waits for a shell started after `counts` with its layers mapped,
        and, with `window`, the window still in the scene."""
        self.stage = "a new shell and its bar"
        while self.Counts()[0] <= counts[0] or self.Counts()[1] <= counts[1]:
            yield
        scene = yield from self.Until(
            mark,
            "the new layers in the scene",
            lambda s: self.LayerProblem(s, items) is None,
        )
        if window and self.Frame(scene, WINDOW[0]) is None:
            self.failure = "the shell's end cost the window"

    def Feather(self):
        """T50 (M42 A4): the Feather menu's popover by a press and by keys,
        and a search that starts an app. Before it, the network item's
        popover opens and closes."""
        self.stage = "the bar's network item"
        while self.BarItemAt(b"network") is None:
            yield
        network = self.BarItemAt(b"network")
        mark = len(self.out)
        self.Click(
            (network[0] + network[2] // 2, network[1] + network[3] // 2)
        )
        yield from self.Told(
            mark, "shell: network popover open", "the network popover opened"
        )
        mark = len(self.out)
        time.sleep(SETTLE_SECONDS)
        self.Tap("esc")
        yield from self.Told(
            mark, "shell: network popover closed", "Escape closed it"
        )
        self.stage = "the workspaces item's right-click list"
        workspaces = self.BarItemAt(b"workspaces")
        if workspaces is None:
            self.failure = "the bar logged no workspaces item"
            return
        mark = len(self.out)
        self.Press(
            (
                workspaces[0] + workspaces[2] // 2,
                workspaces[1] + workspaces[3] // 2,
            ),
            "right",
        )
        yield from self.Told(
            mark,
            "shell: bar workspaces menu rows 7",
            "a right press listed the four workspaces",
        )
        mark = len(self.out)
        time.sleep(SETTLE_SECONDS)
        self.Tap("esc")
        yield from self.Told(
            mark, "shell: bar menu closed", "Escape closed the list"
        )
        found = re.compile(
            rb"^shell: bar item feather at (\d+),(\d+) (\d+)x(\d+)\r?$",
            re.MULTILINE,
        )
        self.stage = "the bar's Feather item"
        # The bar logs its items once, before the steps that came first.
        while True:
            matches = list(found.finditer(self.out))
            if matches:
                match = matches[-1]
                break
            yield
        x = int(match.group(1)) + int(match.group(3)) // 2
        y = int(match.group(2)) + int(match.group(4)) // 2

        mark = len(self.out)
        self.Click((x, y))
        yield from self.Told(
            mark, "shell: feather popover open", "the Feather popover opened"
        )
        mark = len(self.out)
        time.sleep(SETTLE_SECONDS)
        self.Tap("esc")
        yield from self.Told(
            mark, "shell: feather popover closed", "Escape closed the popover"
        )

        mark = len(self.out)
        self.Click((x, y))
        yield from self.Told(
            mark, "shell: feather popover open", "the Feather popover opened"
        )
        mark = len(self.out)
        time.sleep(SETTLE_SECONDS)
        self.Tap("right")
        yield from self.Told(
            mark,
            "shell: feather popover closed",
            "Right left the popover for the next menu",
        )
        mark = len(self.out)
        time.sleep(SETTLE_SECONDS)
        self.Tap("esc")
        yield from self.Told(
            mark, "shell: bar menu closed", "Escape closed that menu"
        )

        mark = len(self.out)
        self.Chord((SUPER_KEY, True))
        time.sleep(SETTLE_SECONDS)
        self.Tap("shift", "spc")
        self.Chord((SUPER_KEY, False))
        yield from self.Told(
            mark,
            "shell: feather popover open",
            "Super+Shift+Space opened the popover",
        )
        mark = len(self.out)
        for key in ("w", "i", "n"):
            time.sleep(SETTLE_SECONDS / 2)
            self.Tap(key)
        time.sleep(SETTLE_SECONDS)
        self.Tap("ret")
        yield from self.Told(
            mark, "shell: feather chose app win", "Enter started the match"
        )
        yield from self.Told(
            mark, "shell: feather popover closed", "the popover closed"
        )

    def OpenQuill(self):
        mark = len(self.out)
        self.SuperKey("spc")
        yield from self.Told(mark, "shell: quill open", "Quill opened")

    def Robust(self, items):
        """T32 (A10): `items` is the dock's item count once it is read back."""
        # desktop starts a shell at once only for four ends in a window of
        # time; this part causes three (the dock part's Kept is the fourth).
        shell = int(STARTED_SHELL.findall(self.out)[-1])
        counts = self.Counts()
        yield from self.OpenQuill()
        mark = len(self.out)
        self.SuperKey("f11")
        yield from self.Told(
            mark,
            f"desktop: process {shell} ended with",
            "the shell killed with Quill open ended",
        )
        yield from self.NewShell(counts, items, mark)
        if self.failure is not None:
            return

        shell = int(STARTED_SHELL.findall(self.out)[-1])
        counts = self.Counts()
        yield from self.OpenQuill()
        mark = len(self.out)
        frame = self.Frame(self.SceneOf(0), WINDOW[0])
        place = (frame["zone"], Geometry(frame))
        self.SuperKey("f9")
        hung = time.monotonic()
        yield from self.Until(
            mark, "the hung shell's layers ended", lambda s: not self.Layers(s)
        )
        gone = time.monotonic() - hung
        if not LAYERS_END_SECONDS[0] <= gone <= LAYERS_END_SECONDS[1]:
            self.failure = (
                f"the hung shell's layers ended after {gone:.1f} s, not in "
                f"{LAYERS_END_SECONDS} s"
            )
            return
        yield from self.Until(
            mark, "the window in its place", self.Where(WINDOW[0], *place)
        )
        yield from self.Told(
            mark,
            f"desktop: process {shell} ended with",
            "the hung shell ended by the watchdog",
        )
        ended = time.monotonic() - hung
        if not STUCK_END_SECONDS[0] <= ended <= STUCK_END_SECONDS[1]:
            self.failure = (
                f"the hung shell ended after {ended:.1f} s, not in "
                f"{STUCK_END_SECONDS} s"
            )
            return
        yield from self.NewShell(counts, items, mark)
        if self.failure is not None:
            return

        shell = int(STARTED_SHELL.findall(self.out)[-1])
        counts = self.Counts()
        yield from self.OpenQuill()
        mark = len(self.out)
        self.SuperKey("f9")
        hung = time.monotonic()
        time.sleep(1.0)
        self.EndShellKey()
        yield from self.Told(
            mark,
            f"desktop: process {shell} ended with",
            "the hung shell ended by Super+Shift+Alt+Esc",
        )
        ended = time.monotonic() - hung
        if ended > KEY_END_SECONDS:
            self.failure = (
                f"the key ended the hung shell after {ended:.1f} s, not in "
                f"{KEY_END_SECONDS} s"
            )
            return
        yield from self.NewShell(counts, items, mark)
        if self.failure is not None:
            return

        compositor = int(STARTED_COMPOSITOR.findall(self.out)[-1])
        shell = int(STARTED_SHELL.findall(self.out)[-1])
        window = int(Granted(b"win").findall(self.out)[-1])
        counts = self.Counts()
        started = len(STARTED_COMPOSITOR.findall(self.out))
        mark = len(self.out)
        self.SuperKey("f10")
        killed = time.monotonic()
        self.stage = "a new compositor"
        gone = f"desktop: process {window} ended with".encode()
        # The window's program does not reconnect: it ends by itself, which
        # `desktop` does not wait for before it starts the new compositor.
        while (
            len(STARTED_COMPOSITOR.findall(self.out)) <= started
            or gone not in self.out[mark:]
        ):
            yield
        for what, pid in (("compositor", compositor), ("shell", shell)):
            line = f"desktop: process {pid} ended with".encode()
            if line not in self.out[mark:]:
                self.failure = f"the old {what} {pid} was left over"
                return
        yield from self.NewShell(counts, items, mark, window=False)
        back = time.monotonic() - killed
        if self.failure is None and back > DESKTOP_BACK_SECONDS:
            self.failure = (
                f"the desktop was back after {back:.1f} s, not in "
                f"{DESKTOP_BACK_SECONDS} s"
            )
