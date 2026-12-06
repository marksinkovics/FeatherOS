from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

# Each command prints one line when everything it checks held, and a line
# "sectest: <case>: <what failed>" otherwise. The cases run as user 1000,
# started by sectest with SpawnWith.
COMMANDS = ("list", "t17", "t18", "t19", "t23")
INPUT = b"".join(b"sectest " + name.encode() + b"\n" for name in COMMANDS)
EXPECTED_OUTPUT = (
    "sectest: covered T17 refusals without a right",
    "sectest: not covered /proc/1/maps and every file rule",
    "sectest: t17 ok, operations that name a right are refused to a user "
    "without it and change nothing",
    "sectest: t18 ok, three generations each narrower, no way back by Spawn, "
    "SpawnWith or Restrict, Service and Identity dropped by a plain Spawn",
    "sectest: t19 ok, a child started with SpawnLimitDescriptors holds only "
    "the descriptors below the limit",
    "sectest: t23 ok, 1000 spawns gave rising process IDs and a kill of each "
    "exited ID was ESRCH",
)


class Security(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "sectest reported the covered security checks as passing"

    def Script(self, session):
        return Lines(INPUT)

    def Markers(self):
        return (EXPECTED_OUTPUT[-1].encode(), PANIC_MARKER.encode())

    def Check(self, result):
        missing = [
            text for text in EXPECTED_OUTPUT if text not in result.output
        ]
        if missing:
            failures = [
                line.strip()
                for line in result.output.splitlines()
                if line.startswith("sectest: ")
                and not line.startswith(
                    ("sectest: covered", "sectest: not covered")
                )
                and line.strip() not in EXPECTED_OUTPUT
            ]
            return (
                f"sectest output is missing {missing}; other lines: "
                f"{failures}{result.limit_note}"
            )
        return None
