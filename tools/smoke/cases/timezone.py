import datetime
import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.script import Lines

try:
    from zoneinfo import ZoneInfo
except ImportError:  # pragma: no cover
    ZoneInfo = None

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
END_MARKER = "timezone: unknown zone Final/Zone"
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
    timeout = 120
    passed = "timezone set and listed; date and ls -l show local time"

    def Script(self, session):
        return Lines(TIMEZONE_INPUT)

    def Markers(self):
        return (END_MARKER.encode(), PANIC_MARKER.encode())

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
            if ZoneInfo is None:
                continue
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
        return None
