from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

# Each command prints one line when everything it checks held, and a line
# "shmtest: <command>: <what failed>" otherwise.
SHM_COMMANDS = ("errors", "share", "faults", "kill", "zombie", "cycle")
SHM_INPUT = b"".join(
    b"shmtest " + name.encode() + b"\n" for name in SHM_COMMANDS
)
# The same for unixtest, the local-socket half.
UNIX_COMMANDS = ("names", "signal", "pair", "poll", "kill", "serve")
UNIX_INPUT = b"".join(
    b"unixtest " + name.encode() + b"\n" for name in UNIX_COMMANDS
)
# Descriptor passing: the receiver runs in the background, started by the
# shell, so it is unrelated to the sender; wait ends once both are done.
PASS_INPUT = (
    b"unixtest pass-receive &\n"
    b"unixtest pass-send\n"
    b"wait\n"
    b"unixtest gather\n"
    b"unixtest leak\n"
)
EXPECTED_SHM_OUTPUT = (
    "shmtest: errors ok, bad requests refused, copies through shared mappings",
    "shmtest: share ok, 8 MiB written and checked by two processes",
    "shmtest: faults ok, read-only, unmapped and executable accesses end "
    "the child",
    "shmtest: kill ok, 16 children killed while writing or mapping",
    "shmtest: zombie ok, a child that ended without unmapping holds nothing",
    "shmtest: cycle ok, 100 rounds of create, map in two processes and close",
)
EXPECTED_UNIX_OUTPUT = (
    "unixtest: names ok, binding, listening, connecting and the address "
    "rules hold",
    "unixtest: signal ok, EPIPE raises SIGPIPE unless MSG_NOSIGNAL",
    "unixtest: pair ok, a socketpair shared with a child, peer process "
    "checked",
    "unixtest: poll ok, wakes on data, on room and on hang-up",
    "unixtest: kill ok, 5 children killed while connecting or reading",
    "unixtest: serve ok, 4 clients exchanged 1 MiB each way with checksums",
    "unixtest: pass ok, an object, a pipe and a disk file reached an "
    "unrelated process and outlived their sender",
    "unixtest: gather ok, one sendmsg of several buffers is one datagram or "
    "one stream message",
    "unixtest: leak ok, descriptors never leak: unreceived, truncated, "
    "closed, killed, refused and over the limit",
)
EXPECTED_OUTPUT = EXPECTED_SHM_OUTPUT + EXPECTED_UNIX_OUTPUT


class Ipc(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "shared memory and local socket commands reported success"

    def Script(self, session):
        return Lines(SHM_INPUT + UNIX_INPUT + PASS_INPUT)

    def Markers(self):
        return (EXPECTED_UNIX_OUTPUT[-1].encode(), PANIC_MARKER.encode())

    def Check(self, result):
        missing = [
            text for text in EXPECTED_OUTPUT if text not in result.output
        ]
        if missing:
            failures = [
                line.strip()
                for line in result.output.splitlines()
                if line.startswith(("shmtest: ", "unixtest: "))
                and line.strip() not in EXPECTED_OUTPUT
            ]
            return (
                f"shmtest or unixtest output is missing {missing}; other "
                f"lines: {failures}{result.limit_note}"
            )
        return None
