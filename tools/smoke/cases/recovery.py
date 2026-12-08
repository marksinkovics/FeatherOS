import re

from smoke.boot import PANIC_MARKER, SHELL_BANNER
from smoke.cases.base import INPUT_TIMEOUT_SECONDS, Case
from smoke.script import Lines

RECOVERY_MESSAGE = "KERN/W: Init: recovery: starting /system/init recovery"
INIT_MESSAGE = "init: recovery: a uid 0 shell on /dev/tty1, no services"
SHELL_USER = re.compile(r"^uid=0\(root\) gid=0\(root\)", re.MULTILINE)
# ls prints a name and its size. The test disk's /etc holds the accounts
# already, so what shows that init made none is that its /tmp/.auth is missing
# and that no temporary of its writes is left.
ETC_ENTRY = re.compile(r"^(hosts|resolv\.conf) +\d+\r?$", re.MULTILINE)
TEMPORARY_ENTRY = re.compile(r"^\S+\.new +\d+\r?$", re.MULTILINE)
NO_AUTH_DIRECTORY = "ls: /tmp/.auth: no such directory"
DHCP_MESSAGE = "dhcp: leased "
ACCOUNTS_MESSAGE = "init: cannot create the first accounts"


class Recovery(Case):
    """The word recovery on the kernel command line: the kernel starts
    /system/init recovery, which prints its one line and runs a uid 0 shell on
    tty1 with no services, no first accounts, no migration and no /tmp/.auth,
    and no DHCP client runs."""

    timeout = INPUT_TIMEOUT_SECONDS
    serial_input = True
    shuts_down = True
    passed = (
        "recovery: a uid 0 shell on tty1, no services, no /tmp/.auth, "
        "no DHCP client"
    )

    def Script(self, session):
        return Lines(b"id\nls /etc\nls /tmp/.auth\nsync\nshutdown\n")

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return "the kernel panicked"
        for message, failure in (
            (RECOVERY_MESSAGE, "the kernel did not start init recovery"),
            (INIT_MESSAGE, "init did not say it is in recovery"),
            (SHELL_BANNER, "the shell did not start"),
        ):
            if message not in output:
                return f"{failure}{result.limit_note}"
        if SHELL_USER.search(output) is None:
            return f"the shell is not uid 0{result.limit_note}"
        if len(set(ETC_ENTRY.findall(output))) != 2:
            return f"ls /etc missed hosts or resolv.conf{result.limit_note}"
        if TEMPORARY_ENTRY.search(output) is not None:
            return "a temporary file is left under /etc"
        if NO_AUTH_DIRECTORY not in output:
            return f"init made /tmp/.auth{result.limit_note}"
        for message, failure in (
            (DHCP_MESSAGE, "the DHCP client ran"),
            (ACCOUNTS_MESSAGE, "init made the first accounts"),
        ):
            if message in output:
                return failure
        if not result.exited_by_itself:
            return "QEMU kept running after shutdown"
        return None
