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
    "dump --window elements",
    "do Button Primary Press",
    "do Button Primary Focus",
    "wait Button Primary Focused",
    "do Button 'Show notification' Press",
    "dump",
    "advance 4600",
    "dump",
)
TOAST_STEP = 8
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
    and a plain `uitest dump`. The script dumps the gallery's window, presses
    the Primary button through the access tree (the gallery logs it), focuses
    it and waits for the state, opens the gallery's toast and advances the
    compositor's time by 4600 ms, which ends the toast with no real wait. The
    plain `uitest` must be refused as not permitted."""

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
            "uitest dumped elements, pressed and focused its Primary button, "
            "and saw the toast end after 4600 ms of advanced time in "
            f"{self.toast_seconds:.1f} s of real time; a uitest without the "
            "roles was refused"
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
            (2, 0, WINDOW, "dump of the elements window"),
            (3, 0, ACTIVATED, "press on Primary"),
            (4, 0, b"elements: focus Button Primary", "focus on Primary"),
            (
                5,
                0,
                PRIMARY + b" {Enabled,Visible,Focusable,Focused}",
                "wait for Focused",
            ),
            (6, 0, b"elements: toast shown", "press on Show notification"),
            (7, 0, TOAST, "dump with the toast"),
            (8, 0, b"", "advance of 4600 ms"),
            (9, 0, PRIMARY, "dump after the toast"),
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
        if TOAST in parts[9][0]:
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
