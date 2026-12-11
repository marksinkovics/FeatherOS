import re
import time

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case

ACCESS_TIMEOUT_SECONDS = SHELL_TIMEOUT_SECONDS
SCRIPT_PATH = "/tmp/a"
# What `uitest --script` runs, one command a line; a name with a space is
# quoted (src/user/uitest/commands.h, SplitWords).
SCRIPT = (
    "wait Button Primary --timeout 3600000",
    "screenshot --window elements /tmp/e.png",
    "dump --window elements",
    "do Button Primary Press",
    "do Button Primary Focus",
    "wait Button Primary Focused",
    "do Button 'Show notification' Press",
    "dump",
    "advance 4600",
    "dump",
    # A copy and a paste in one field double its text.
    "do TextField 'Search files' SetText feather",
    "click TextField 'Search files'",
    "key Ctrl+A Ctrl+C End Ctrl+V",
    "text 'elements/TextField:Search files'",
    "dump --desktop --bounds",
    # The title bar of the first window, which the compositor maps with its
    # content at 25,45.
    "drag 400 32 440 62",
    "advance 1000",
    "dump --desktop --bounds",
    "click --double 440 62",
    "advance 1000",
    "dump --desktop --bounds",
    "key Super+M",
    "advance 1000",
    "dump --desktop --bounds",
)
TOAST_STEP = 9
# The dumps of the compositor's tree: at the start, after the title bar's
# drag, after its double click and after Super+M.
DESKTOP_STEPS = (15, 18, 21, 24)
DRAGGED = (40, 30)
FRAME = re.compile(
    rb'Window "UI Elements" \{([^}]*)\} (-?\d+),(-?\d+) (\d+)x(\d+)'
)
# The compositor runs the reader with its roles by process, and a second
# `uitest` without any, which it must refuse.
COMPOSITOR = (
    'compositor --log --dev --start "elements --still --log" '
    f'--start-role tester "uitest --script {SCRIPT_PATH}" '
    '--start "uitest dump"'
)
REFUSED = (
    b"uitest: the compositor does not allow it: the program needs the "
    b"Assistive and Tester roles, and a test build"
)
ACTIVATED = b"elements: activated Primary"
EXITED = re.compile(rb"compositor: process \d+ exited with \d+")
REVOKED = re.compile(
    rb"compositor: revoked process \d+ roles now 0\r?$", re.MULTILINE
)
WINDOW = b'== elements "UI Elements"'
PRIMARY = b'Button "Primary"'
TOAST = b'Toast "Copy finished"'
# The host's picture of the same window has this checksum
# (tests/unit/scene/guest_tests.cpp).
SHOT = b"uitest: screenshot 762x542 checksum 0xd09af91e"
# The toast lasts 4.5 s, and the step advances compositor time by 4.6 s: it
# must take less real time than the toast lasts.
TOAST_REAL_SECONDS = 4.0


def Step(number, tail=rb""):
    return re.compile(
        rb"^uitest: \[" + str(number).encode() + rb"\] " + tail, re.MULTILINE
    )


def Segment(output, number):
    """What the script printed for command `number`, from its own line to its
    exit line, or None until that exit line is there."""
    begin = Step(number).search(output)
    end = Step(number, rb"exit (\d+)").search(output)
    if begin is None or end is None:
        return None, None
    return output[begin.end() : end.start()], int(end.group(1))


class Access(Case):
    """The compositor starts `elements --still --log`, `uitest --script` with
    the Assistive and Tester roles (`--start-role tester`, test builds only)
    and a plain `uitest dump`. The script takes a screenshot of the gallery's
    window, whose checksum is the host harness', dumps the window, presses
    the Primary button through the access tree (the gallery logs it), focuses
    it and waits for the state, opens the gallery's toast and advances the
    compositor's time by 4600 ms, which ends the toast with no real wait.
    Then, with injected input, it copies and pastes in a text field, drags
    the window by its title bar, maximizes it with a double click and
    minimizes it with Super+M. The plain `uitest` must be refused as not
    permitted."""

    serial_input = True
    timeout = ACCESS_TIMEOUT_SECONDS

    def __init__(self, args):
        super().__init__(args)
        self.finished = False
        self.toast_started = None
        self.toast_seconds = None

    @property
    def passed(self):
        return (
            "uitest took the host's picture of elements, dumped it, pressed "
            "and focused its Primary button, "
            "and saw the toast end after 4600 ms of advanced time in "
            f"{self.toast_seconds:.1f} s of real time; injected keys and "
            "clicks pasted, moved, maximized and minimized; a uitest without "
            "the roles was refused"
        )

    def Script(self, session):
        lines = [
            b"echo "
            + b'"'
            + SCRIPT[0].encode()
            + b'" > '
            + SCRIPT_PATH.encode()
            + b"\n"
        ]
        lines += [
            b'echo "' + line.encode() + b'" >> ' + SCRIPT_PATH.encode() + b"\n"
            for line in SCRIPT[1:]
        ]
        lines.append(COMPOSITOR.encode() + b"\n")
        return lines

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def OnOutput(self, session, clean_output):
        if self.toast_started is None and Step(TOAST_STEP).search(
            clean_output
        ):
            self.toast_started = time.monotonic()
        if (
            self.toast_seconds is None
            and self.toast_started is not None
            and Step(TOAST_STEP, rb"exit").search(clean_output)
        ):
            self.toast_seconds = time.monotonic() - self.toast_started
        # The refused uitest and the script's own end; what the script did
        # is read per step in Check, so a step that fails ends the run at once.
        self.finished = len(EXITED.findall(clean_output)) >= 2

    def Finished(self, clean_output):
        return self.finished

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return "the kernel panicked"
        if not self.finished:
            return f"the session ended early{result.limit_note}"
        output = result.output.encode()
        parts = {}
        for number in range(1, len(SCRIPT) + 1):
            parts[number] = Segment(output, number)
        wanted = (
            (1, 0, PRIMARY, "wait for the Primary button"),
            (2, 0, SHOT, "screenshot of the elements window"),
            (3, 0, WINDOW, "dump of the elements window"),
            (4, 0, ACTIVATED, "press on Primary"),
            (5, 0, b"elements: focus Button Primary", "focus on Primary"),
            (
                6,
                0,
                PRIMARY + b" {Enabled,Visible,Focusable,Focused}",
                "wait for Focused",
            ),
            (7, 0, b"elements: toast shown", "press on Show notification"),
            (8, 0, TOAST, "dump with the toast"),
            (9, 0, b"", "advance of 4600 ms"),
            (10, 0, PRIMARY, "dump after the toast"),
            (11, 0, b"", "text set in the field"),
            (12, 0, b"", "click on the field"),
            (13, 0, b"", "copy and paste by keys"),
            (14, 0, b"featherfeather", "text after the paste"),
            (16, 0, b"", "drag of the title bar"),
            (19, 0, b"", "double click on the title bar"),
            (22, 0, b"", "Super+M"),
        ) + tuple(
            (number, 0, b'Window "UI Elements"', "dump of the desktop")
            for number in DESKTOP_STEPS
        )
        for number, code, text, what in wanted:
            body, exit_code = parts[number]
            if body is None:
                return f"no result for the {what} (script line {number})"
            if exit_code != code or text not in body:
                return (
                    f"the {what} (script line {number}) exited with "
                    f"{exit_code} and printed {body[-300:]!r}, expected exit "
                    f"{code} and {text!r}"
                )
        windows = self.CheckWindows(parts)
        if windows is not None:
            return windows
        if TOAST in parts[10][0]:
            return "the toast was in the tree after 4600 ms of advanced time"
        if REVOKED.search(output) is None:
            return "the tester's roles were not gone when it exited"
        if REFUSED not in output:
            return (
                "a uitest without the roles was not refused as not permitted"
            )
        if b"exited with 2" not in output:
            return "the uitest without the roles did not exit with 2"
        limit = TOAST_REAL_SECONDS
        if self.toast_seconds is None or self.toast_seconds > limit:
            return (
                f"advancing 4600 ms took {self.toast_seconds} s of real time, "
                f"more than {limit} s"
            )
        return None

    def CheckWindows(self, parts):
        frames = []
        for number in DESKTOP_STEPS:
            found = FRAME.search(parts[number][0])
            if found is None:
                return f"no frame of the window (script line {number})"
            states = found.group(1)
            frames.append((states, *map(int, found.groups()[1:])))
        start, dragged, doubled, minimized = frames
        moved = (dragged[1] - start[1], dragged[2] - start[2])
        if moved != DRAGGED:
            return (
                f"the title bar's drag moved the window by {moved}, not "
                f"{DRAGGED} (from {start[1:]})"
            )
        if doubled[3] <= dragged[3]:
            return f"the double click did not maximize: {doubled[1:]}"
        if b"Visible" not in doubled[0] or b"Visible" in minimized[0]:
            return f"Super+M did not minimize: {minimized[0]!r}"
        return None
