import re

from smoke.cases.shell.part import Part
from smoke.script import Lines

DF_INPUT = b"df -h\ndf\ndf /tmp\ndf /system/init\ndf /nonexistent\n"
EXPECTED_DF_OUTPUT = (
    "usage: df [path...]",
    "Mounted on        1K-blocks       Used  Available  Use% Mode",
    "df: /nonexistent: No such file or directory",
)
NO_HEADER_BEFORE_ERROR = r"> df /nonexistent\r?\ndf: "
LINE = r"^{point} +(\d+) +(\d+) +(\d+) +(\d+%|-) +{mode}\r?$"
TMP_SIZE_KIB = 4096


def Line(output, point, mode):
    found = re.search(
        LINE.format(point=re.escape(point), mode=mode), output, re.M
    )
    return found


def Check(result):
    output = result.output
    start = output.find("> df -h")
    if start < 0:
        return "the df part did not run"
    output = output[start:]
    root = Line(output, "/", "rw")
    if root is None or int(root.group(1)) == 0:
        return "df shows no space for the root volume"
    if int(root.group(2)) + int(root.group(3)) != int(root.group(1)):
        return (
            f"df: the root's used and available do not add up: {root.group(0)}"
        )
    if int(root.group(2)) == 0:
        return "df: the root shows nothing used"
    tmp = Line(output, "/tmp", "rw")
    if tmp is None or int(tmp.group(1)) != TMP_SIZE_KIB:
        return "df shows /tmp without its 4096 KiB limit"
    if int(tmp.group(2)) + int(tmp.group(3)) != TMP_SIZE_KIB:
        return f"df: /tmp's used and available do not add up: {tmp.group(0)}"
    for point in ("/system", "/proc"):
        if (
            Line(output, point, "ro") is None
            or Line(output, point, "ro").group(4) != "-"
        ):
            return f"df shows {point} with space counts"
    after = output.find("> df /tmp")
    if after < 0 or Line(output[after:], "/tmp", "rw") is None:
        return "df /tmp does not print the /tmp line"
    system = output.find("> df /system/init")
    if system < 0 or Line(output[system:], "/system", "ro") is None:
        return "df /system/init does not print the /system line"
    if re.search(NO_HEADER_BEFORE_ERROR, output) is None:
        return "df /nonexistent printed a header before its error"
    return None


PART = Part(Lines(DF_INPUT), EXPECTED_DF_OUTPUT, Check)
