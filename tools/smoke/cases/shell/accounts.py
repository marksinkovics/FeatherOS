import re

from smoke.cases.shell.part import Part
from smoke.script import Lines

# init found the test disk's accounts and left them (security-version stays 2)
# and made /tmp/.auth; useradd adds a user to the three files and refuses a
# name or number in use.
ACCOUNTS_INPUT = (
    b"useradd -h\ncat /etc/security-version\nls -l /tmp\n"
    b"useradd -c Anna anna\ncat /etc/passwd\ncat /etc/group\ncat /etc/shadow\n"
    b"ls -l /home\nuseradd anna\nuseradd -u 1000 bert\nuseradd Bert\n"
)
EXPECTED_ACCOUNTS_OUTPUT = (
    "usage: useradd [-u <uid>] [-c <full name>] <name>",
    "anna:x:1001:1001:Anna:/home/anna:/system/shell",
    "anna:x:1001:",
    "anna:*",
    "useradd: anna: the name is in use",
    "useradd: bert: the user or group number is in use",
    "useradd: Bert: invalid name",
)

ACCOUNT_LINES = (
    re.compile(r"> cat /etc/security-version\r?\n2\r?$", re.MULTILINE),
    re.compile(r"^drwx------ .* \.auth\r?$", re.MULTILINE),
    re.compile(r"^drwxr-xr-x +\d+ +anna +anna .* anna\r?$", re.MULTILINE),
)


def Check(result):
    for line in ACCOUNT_LINES:
        if line.search(result.output) is None:
            return f"the accounts part is missing {line.pattern!r}"
    return None


PART = Part(Lines(ACCOUNTS_INPUT), EXPECTED_ACCOUNTS_OUTPUT, Check)
