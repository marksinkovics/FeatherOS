import re

from smoke.cases.shell.part import Part
from smoke.script import Lines

# T20 against the real init: `service` lists, stops, starts and restarts dhcp
# (the one built-in service the system does not stand on), refuses a user, a
# console and a name init does not have, and switches dhcp at boot through
# /etc/init.disabled. anna is the account the accounts part added.
SERVICES_INPUT = Lines(
    b"service\nservice list\nservice stop dhcp\nsleep 1\nservice list\n"
    b"service stop dhcp\nservice start dhcp\nservice start dhcp\nsleep 1\n"
    b"service list\nservice restart dhcp\nsleep 1\nservice list\n"
    b"sudo -u anna service stop dhcp\nsudo -u anna service list\n"
    b"service stop /dev/tty1\nservice restart /dev/tty1\nservice stop nosuch\n"
    b"service disable dhcp\ncat /etc/init.disabled\nservice list\n"
    b"service disable dhcp\nservice enable dhcp\ncat /etc/init.disabled\n"
    b"service list\necho services done\n"
)
EXPECTED_SERVICES_OUTPUT = (
    "usage: service list|start|stop|restart|enable|disable [NAME]",
    "service: dhcp: nothing to do (already so)",
    "service: dhcp: not permitted (it needs uid 0",
    "service: /dev/tty1: the system stands on it and it is not changed",
    "service: nosuch: no such service",
    "services done",
)

DHCP = r"^dhcp +(\w+) +(\S+) +(at boot|not at boot)\r?$"
CONSOLE = r"^/dev/tty1 +running +\d+ +at boot, needed by the system\r?$"


def Check(result):
    lines = re.findall(DHCP, result.output, re.MULTILINE)
    # list, after stop, after start, after restart, as anna, then twice with
    # the boot switch.
    if len(lines) != 7:
        return f"the services part saw {len(lines)} dhcp lines in lists"
    states = [state for state, _, _ in lines]
    if states != [
        "running",
        "stopped",
        "running",
        "running",
        "running",
        "running",
        "running",
    ]:
        return f"the services part's dhcp states are {states}"
    processes = [process for _, process, _ in lines]
    if processes[1] != "-" or processes[0] == "-":
        return f"the services part's dhcp processes are {processes}"
    if processes[2] == processes[3] or processes[3] == "-":
        return "restart did not give dhcp a new process"
    if [boot for _, _, boot in lines] != [
        "at boot",
        "at boot",
        "at boot",
        "at boot",
        "at boot",
        "not at boot",
        "at boot",
    ]:
        return "the services part's boot flags are wrong"
    if re.search(CONSOLE, result.output, re.MULTILINE) is None:
        return "the services list did not show the console as needed"
    if (
        re.search(r"> cat /etc/init.disabled\r?\ndhcp\r?\n", result.output)
        is None
    ):
        return "disable did not write dhcp into /etc/init.disabled"
    if (
        re.search(
            r"> cat /etc/init.disabled\r?\n[^\n]*> service list", result.output
        )
        is None
    ):
        return "enable did not take dhcp out of /etc/init.disabled"
    return None


PART = Part(SERVICES_INPUT, EXPECTED_SERVICES_OUTPUT, Check)
