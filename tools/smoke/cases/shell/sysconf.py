import re

from smoke.cases.shell.part import Part
from smoke.script import Lines

# T21 against the real files: sysconf, as uid 0, changes /etc/session,
# /etc/resolv.conf and /etc/init.disabled by a temporary and a rename and keeps
# the lines it does not own; it refuses a user, a value that is not one value
# and a name that is not a person. anna is the account the accounts part added.
# resolv.conf is put back at the end; /etc/session is not in the image.
SYSCONF_INPUT = Lines(
    b"sysconf -h\nsysconf\nsysconf dns\n"
    b"cp /etc/resolv.conf /tmp/resolv.keep\n"
    b"echo scale=200 > /etc/session\nsysconf autologin anna\n"
    b"cat /etc/session\n"
    b"sysconf autologin off\ncat /etc/session\n"
    b"sysconf autologin root\nsysconf autologin nosuch\n"
    b"echo search lan > /etc/resolv.conf\nsysconf dns 1.1.1.1\n"
    b"cat /etc/resolv.conf\nsysconf dns 9.9.9.9\ncat /etc/resolv.conf\n"
    b"sysconf dns 1.1\nsysconf dns nameserver\ncat /etc/resolv.conf\n"
    b"sysconf dhcp off\nsysconf dhcp off\ncat /etc/init.disabled\n"
    b"sysconf dhcp on\nsysconf dhcp maybe\necho marker\n"
    b"cat /etc/init.disabled\n"
    b"sudo -u anna sysconf dns 8.8.8.8\nsudo -u anna sysconf dhcp off\n"
    b"cp /tmp/resolv.keep /etc/resolv.conf\nrm /tmp/resolv.keep\n"
    b"rm /etc/session\necho sysconf done\n"
)
EXPECTED_SYSCONF_OUTPUT = (
    "usage: sysconf autologin NAME|off | dns ADDRESS|auto | dhcp on|off",
    "sysconf: root: not a person of /etc/passwd",
    "sysconf: nosuch: not a person of /etc/passwd",
    "sysconf: the value is not accepted",
    "sysconf: needs uid 0 (use sudo)",
    "sysconf done",
)


def Check(result):
    for command, text, what in (
        (
            "cat /etc/session",
            r"scale=200\r?\nautologin=anna\r?\n/home> ",
            "autologin did not keep the scale line and add its own",
        ),
        (
            "cat /etc/resolv.conf",
            r"nameserver 1\.1\.1\.1\r?\nsearch lan\r?\n/home> ",
            "dns did not put the nameserver first and keep search",
        ),
        (
            "cat /etc/init.disabled",
            r"httpd\r?\nntp\r?\ndhcp\r?\n/home> ",
            "dhcp off did not name dhcp once",
        ),
    ):
        if (
            re.search(
                "> " + re.escape(command) + r"\r?\n" + text, result.output
            )
            is None
        ):
            return f"the sysconf part: {what}"
    if re.search(r"> echo marker\r?\nmarker\r?\n", result.output) is None:
        return "the sysconf part did not reach its marker"
    return None


PART = Part(SYSCONF_INPUT, EXPECTED_SYSCONF_OUTPUT, Check)
