from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

# Each command prints one line when everything it checks held, and a line
# "sectest: <case>: <what failed>" otherwise. The cases run as user 1000,
# started by sectest with SpawnWith. viewtest does the same with "viewtest: "
# lines, for children confined to a view; limittest t24 fills user 1000's
# accounts, one by one, with "limittest: " lines. It runs first: it needs
# user 1000 to hold nothing, which the other two leave no longer true.
COMMANDS = (
    "list",
    "t16",
    "t17",
    "t18",
    "t19",
    "t20",
    "t20b",
    "t21",
    "t22",
    "t23",
    "pages",
)
VIEW_COMMANDS = ("entries", "t18", "t19", "t20", "t21", "proc", "dhcp")
INPUT = (
    b"limittest t24\n"
    + b"libctest stubs\n"
    + b"".join(b"sectest " + name.encode() + b"\n" for name in COMMANDS)
    + b"".join(b"viewtest " + name.encode() + b"\n" for name in VIEW_COMMANDS)
)
EXPECTED_OUTPUT = (
    "libctest: stubs ok, 69 checks of the toolchain stubs passed",
    "limittest: t24 ok, user 1000 was refused its 128th process (sudos "
    "waiting among them), 65th socket pair, 33rd name, 5th pseudo-terminal, "
    "33rd /tmp entry, bytes past a quarter of /tmp, 257th object region and "
    "objects past half the frames, while uid 0 and user 1001 were not, a "
    "login of the full user started, and a kill of the user's group gave "
    "back every charge",
    "sectest: covered T16 file refusals",
    "sectest: not covered /proc/1/maps",
    "sectest: t16 ok, a user cannot read /etc/shadow, write /bin/ls or add to "
    "/etc/init.d, and its new file in its home is 0644 and its own",
    "sectest: t17 ok, operations that name a right are refused to a user "
    "without it and change nothing",
    "sectest: t18 ok, three generations each narrower, no way back by Spawn, "
    "SpawnWith or Restrict, Service and Identity dropped by a plain Spawn",
    "sectest: t19 ok, a child started with SpawnLimitDescriptors holds only "
    "the descriptors below the limit",
    "sectest: t20 ok, a setuid settest on an ext2 mounted with MountSetuid "
    "starts reset and out of its caller's reach, and copies on the root, "
    "FAT16, /tmp and a plain or squashed ext2 run as the caller",
    "sectest: t20b ok, only sudo, su and passwd have a set-id bit, in /system "
    "and not in /bin or /sbin, and as user 1000 sudo ran a command as root, "
    "while a wrong password, an account without one and no terminal were "
    "refused",
    "sectest: t21 ok, a uid 0 open raced against a user's swap of "
    "/tmp/sectest-x never read /etc/shadow",
    "sectest: t22 ok, a user cannot link /etc/shadow into its home or set "
    "its times, and can link its own file",
    "sectest: t23 ok, 1000 spawns gave rising process IDs and a kill of each "
    "exited ID was ESRCH",
    "sectest: pages ok, a page limit above the default needs Identity, has a "
    "ceiling and is not inherited, and a full environment of 128 variables in "
    "16 KiB and a command line of 128 words in 16 KiB arrive whole",
    "viewtest: entries ok, SpawnWith with a view gave EFAULT for a bad view "
    "or path address, ENOENT, EACCES and ENAMETOOLONG for an entry the "
    "caller cannot name, EINVAL for the malformed ones, and started a child "
    "for 1 and 16 entries",
    "viewtest: t18 ok, a child of user 1000 confined to /system, three "
    "folders, a file and libc's devices got ENOENT outside the view, EACCES "
    "inside without the bit, and could do its work inside",
    "viewtest: t19 ok, a confined child could start a child with a narrower "
    "view and was refused a wider one with EPERM, a child without a view "
    "shared its parent's, and a set-user-ID program ran as its confined "
    "caller",
    "viewtest: t20 ok, 10000 opens below a link that another thread of the "
    "confined process swapped between a folder in the view and one outside "
    "it never read a file outside",
    "viewtest: t21 ok, a confined child read a file outside its view through "
    "a descriptor passed over a socket pair, and a write on that read-only "
    "descriptor was EBADF",
    "viewtest: proc ok, /proc/<pid>/view of a live confined child listed the "
    "resolved entries and the devices, is 0400 and the user's, was refused to "
    "another user and is empty for a process without a view, and a narrower "
    "grandchild kept its parent's view origin",
    "viewtest: dhcp view: r-x /system, r-x /sbin, r-- /etc, r-- /dev/random, "
    "rw- /dev/null, r-- /dev/zero, r-- /dev/random, rw- /dev/tty",
    "viewtest: dhcp ok, init gave dhcp a view of /system and /sbin (r-x), "
    "/etc and /dev/random (r--) and libc's four devices",
)


class Security(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "sectest, viewtest and limittest passed the covered checks"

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
                if line.startswith(
                    ("sectest: ", "viewtest: ", "limittest: ", "libctest: ")
                )
                and not line.startswith(
                    ("sectest: covered", "sectest: not covered")
                )
                and line.strip() not in EXPECTED_OUTPUT
            ]
            return (
                f"sectest, viewtest or limittest output is missing {missing}; "
                f"other lines: {failures}{result.limit_note}"
            )
        return None
