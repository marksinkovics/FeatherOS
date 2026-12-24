import re

from smoke.cases.shell.part import Part
from smoke.script import INTERRUPT_RUNNING, SUSPEND_RUNNING, Lines

# sudo and su as real uid 0, which needs no password: the command's identity,
# rights and environment, and sudo as one job with its command under Ctrl+Z and
# Ctrl+C. anna is the account the accounts part added. The set-id path and the
# password are not reached before the programs carry the bit.
ELEVATE_INPUT = (
    *Lines(
        b"sudo -h\nsu -h\nsudo\nsudo id\nsudo -u anna id\nsudo -u anna env\n"
        b"sudo -u anna grep Rights /proc/self/status\nsudo -u nobody1 id\n"
        b"sudo nosuchcommand\nsu nosuch\nsu anna\nwhoami\npwd\nexit\n"
        b"sudo sleep 4\n"
    ),
    SUSPEND_RUNNING,
    *Lines(b"jobs\nfg\nsudo sleep 30\n"),
    INTERRUPT_RUNNING,
    b"echo after sudo\n",
)
EXPECTED_ELEVATE_OUTPUT = (
    "usage: sudo [-u user] [-S] command [argument...]",
    "usage: su [user]",
    "uid=0(root) gid=0(root)",
    "uid=1001(anna) gid=1001(anna) groups=1001(anna)",
    "HOME=/home/anna",
    "SUDO_USER=root",
    "sudo: nobody1: no such user",
    "sudo: nosuchcommand: No such file or directory",
    "su: nosuch: no such user",
    "[1] Stopped  sudo sleep 4",
    "sleep: slept 4 s",
    "after sudo",
)

ELEVATE_LINES = (
    re.compile(
        r"> sudo -u anna env\r?\n"
        r"PATH=/bin:/sbin:/system\r?\n"
        r"HOME=/home/anna\r?\n"
        r"USER=anna\r?\n"
        r"LOGNAME=anna\r?\n"
        r"SHELL=/system/shell\r?\n"
        r"SUDO_USER=root\r?\n"
    ),
    # Signal, NetClient, NetServer, Ipc, Power, Seat, Elevate, Sound and Pages.
    re.compile(r"^Rights:\s+0x3b66\r?$", re.MULTILINE),
    re.compile(r"> sudo id\r?\nuid=0\(root\) gid=0\(root\)"),
    re.compile(r"/home/anna> whoami\r?\nanna\r?\n"),
    re.compile(r"^/home/anna\r?$", re.MULTILINE),
)


def Check(result):
    for line in ELEVATE_LINES:
        if line.search(result.output) is None:
            return f"the elevate part is missing {line.pattern!r}"
    return None


PART = Part(
    ELEVATE_INPUT, EXPECTED_ELEVATE_OUTPUT, Check, interrupts=1, suspends=1
)
