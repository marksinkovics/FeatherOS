import datetime
import re

from zoneinfo import ZoneInfo

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TIMEZONE_INPUT = (
    b"timezone\n"
    b"timezone list\n"
    b"timezone Nowhere/City\n"
    b"timezone ../etc/passwd\n"
    b"timezone Europe/Berlin\n"
    b"echo zone-berlin\ndate\n"
    b"timezone\n"
    b"ls -l /etc\n"
    b"timezone America/New_York\n"
    b"echo zone-new-york\ndate\n"
    b"timezone Asia/Kathmandu\n"
    b"echo zone-kathmandu\ndate\n"
    b"timezone UTC\n"
    b"echo zone-utc\ndate\n"
    b"timezone Final/Zone\n"
)
GUI_ZONE = "Asia/Kathmandu"
# The bar's clock and then the calendar it opens, as `uitest` reads them. The
# click is on the clock, at the right end of a 1024 pixel wide bar.
GUI_SCRIPT = (
    "wait shell/MenuItem:Notifications --timeout 3600000",
    "dump",
    # A click right after the shell maps is lost.
    "advance 1000",
    "click 984 12",
    "advance 1000",
    "dump",
)
GUI_INPUT = (
    f"timezone {GUI_ZONE}\n"
    + "".join(
        f'echo "{line}" {">" if number == 0 else ">>"} /tmp/a\n'
        for number, line in enumerate(GUI_SCRIPT)
    )
    + 'compositor --log --dev --start-role shell "deskshell --dock --log" '
    '--start-role tester "uitest --script /tmp/a"\n'
).encode()
END_MARKER = "timezone: unknown zone Final/Zone"
GUI_END = re.compile(rb"uitest: \[6\][^\n]*exit")
EXPECTED_OUTPUT = (
    "UTC (UTC +0000)",
    "Europe/Berlin",
    "America/New_York",
    "Asia/Kolkata",
    "timezone: unknown zone Nowhere/City",
    "timezone: unknown zone ../etc/passwd",
)
DATE = r"(\d{4}-\d{2}-\d{2} \d{2}:\d{2}):\d{2} ([A-Z0-9+-]+)\r?$"
MAXIMUM_SKEW_SECONDS = 600


def DateAfter(output, marker):
    found = re.search(rf"^{marker}\r?\n[^\n]*> date\r?\n{DATE}", output, re.M)
    if found is None:
        return None
    return (
        datetime.datetime.strptime(found.group(1), "%Y-%m-%d %H:%M"),
        found.group(2),
    )


class Timezone(Case):
    serial_input = True
    timeout = SHELL_TIMEOUT_SECONDS
    passed = (
        "timezone set and listed; date, ls -l, the bar and the calendar show "
        "local time"
    )

    def Script(self, session):
        return Lines(TIMEZONE_INPUT + GUI_INPUT)

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return GUI_END.search(clean_output) is not None

    def CheckDesktop(self, output):
        now = datetime.datetime.now(ZoneInfo(GUI_ZONE))
        times = [now - datetime.timedelta(minutes=back) for back in range(4)]
        bar = [f'Button "{t:%a} {t.day} {t:%b}  {t:%H:%M}"' for t in times]
        if not any(text in output for text in bar):
            return f"the bar's clock is not {bar[0]}"
        calendar = [
            (f'Label "{t:%H:%M}"', f'Label "{t:%A} {t.day} {t:%B}"')
            for t in times
        ]
        if not any(a in output and b in output for a, b in calendar):
            return f"the calendar does not show {calendar[0]}"
        return None

    def Check(self, result):
        output = result.output
        missing = [text for text in EXPECTED_OUTPUT if text not in output]
        if missing:
            return f"timezone output is missing {missing}{result.limit_note}"
        if (
            re.search(
                r"^Europe/Berlin \((CET \+0100|CEST \+0200)\)\r?$",
                output,
                re.M,
            )
            is None
        ):
            return "timezone did not report Europe/Berlin with its offset"
        now = datetime.datetime.now(datetime.timezone.utc)
        for marker, name, abbreviations in (
            ("zone-berlin", "Europe/Berlin", ("CET", "CEST")),
            ("zone-new-york", "America/New_York", ("EST", "EDT")),
            ("zone-kathmandu", "Asia/Kathmandu", ("+0545",)),
            ("zone-utc", "UTC", ("UTC",)),
        ):
            printed = DateAfter(output, marker)
            if printed is None:
                return f"date after {marker} did not print a time and a zone"
            guest, abbreviation = printed
            if abbreviation not in abbreviations:
                return f"{name}: date printed the zone {abbreviation}"
            try:
                expected = now.astimezone(ZoneInfo(name)).replace(tzinfo=None)
            except Exception:
                continue
            skew = abs((guest - expected).total_seconds())
            if skew > MAXIMUM_SKEW_SECONDS:
                return f"{name}: date printed {guest}, the host has {expected}"
        listing = re.search(
            r"^-\S+ +\d+ +\S+ +\S+ +\d+ +"
            r"(\d{4}-\d{2}-\d{2} \d{2}:\d{2}) timezone\r?$",
            output,
            re.M,
        )
        berlin = DateAfter(output, "zone-berlin")
        if listing is None:
            return "ls -l /etc did not list timezone"
        modified = datetime.datetime.strptime(
            listing.group(1), "%Y-%m-%d %H:%M"
        )
        if abs((modified - berlin[0]).total_seconds()) > MAXIMUM_SKEW_SECONDS:
            return f"ls -l shows {modified}, date shows {berlin[0]}"
        return self.CheckDesktop(output)
