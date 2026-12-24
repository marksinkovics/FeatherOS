import re

from smoke.cases.shell.part import Part
from smoke.script import Lines

# chmod and chown on a /tmp file, read back through ls -l; id, whoami and ls
# print names where /etc/passwd and /etc/group have them (the test disk's
# root does) and numbers where not. The shell runs as uid 0.
PERMISSIONS_INPUT = (
    b"chmod -h\nchown -h\nid -h\nwhoami -h\n"
    b"write /tmp/perm.txt data\n"
    b"chmod 640 /tmp/perm.txt\nchown 1000:100 /tmp/perm.txt\nls -l /tmp\n"
    b"chmod u+x,g-r /tmp/perm.txt\nchown :7 /tmp/perm.txt\nls -l /tmp\n"
    b"chmod a=r,u+w /tmp/perm.txt\nls -l /tmp\n"
    b"chmod 99 /tmp/perm.txt\nchmod 644 /tmp/nothing.txt\n"
    b"chown root /tmp/perm.txt\nchown 1 /tmp/nothing.txt\n"
    b"id\nid -u\nid -g\nwhoami\nrm /tmp/perm.txt\n"
)
EXPECTED_PERMISSIONS_OUTPUT = (
    "usage: chmod [-R] <mode> <file>...",
    "usage: chown <uid>[:<gid>] <file>...",
    "usage: id [-u|-g]",
    "usage: whoami",
    "chmod: invalid mode: 99",
    "chmod: /tmp/nothing.txt: No such file or directory",
    "chown: invalid owner: root (numeric ids only)",
    "chown: /tmp/nothing.txt: No such file or directory",
)


def Listing(mode, owner, group):
    return re.compile(
        rf"^{re.escape(mode)} +1 +{owner} +{group} +\d+"
        r" +\d{4}-\d\d-\d\d \d\d:\d\d +perm\.txt\r?$",
        re.MULTILINE,
    )


PERMISSION_LINES = (
    Listing("-rw-r-----", "(?:1000|feather)", "(?:100|admin)"),
    Listing("-rwx------", "(?:1000|feather)", 7),
    Listing("-rw-r--r--", "(?:1000|feather)", 7),
    re.compile(
        r"> id\r?\nuid=0(\(root\))? gid=0(\(root\))? groups=0(\(root\))?\r?$",
        re.MULTILINE,
    ),
    re.compile(r"> id -u\r?\n0\r?$", re.MULTILINE),
    re.compile(r"> id -g\r?\n0\r?$", re.MULTILINE),
    re.compile(r"> whoami\r?\n(?:0|root)\r?$", re.MULTILINE),
)


def Check(result):
    for line in PERMISSION_LINES:
        if line.search(result.output) is None:
            return f"the permissions part is missing {line.pattern!r}"
    return None


PART = Part(Lines(PERMISSIONS_INPUT), EXPECTED_PERMISSIONS_OUTPUT, Check)
