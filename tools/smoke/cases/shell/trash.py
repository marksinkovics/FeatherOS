import re

from smoke.cases.shell.part import Part
from smoke.script import Lines

# The trash lives in $HOME/.trash on the ext4 root; /tmp is another file
# system, so a file there is refused. Names are absolute because the parts
# before this one move around.
TRASH_INPUT = (
    b"trash -h\ntrash\ntrash empty now\n"
    b"write /home/trash-a.txt first text\ntrash put /home/trash-a.txt\n"
    b"cat /home/trash-a.txt\ntrash list\n"
    b"write /home/trash-a.txt second text\n"
    b"trash restore trash-a.txt\ncat /home/trash-a.txt\n"
    b'cat "/home/trash-a.txt (restored)"\ntrash list\n'
    b"trash restore trash-a.txt\ntrash restore ..\n"
    b"write /tmp/trash-tmp.txt in tmp\ntrash put /tmp/trash-tmp.txt\n"
    b"trash put /system\ntrash put /home/trash-missing\ntrash list\n"
    b"mkdir /home/trash-dir\nwrite /home/trash-dir/inner.txt inner\n"
    b"trash put /home/trash-dir /home/trash-a.txt\ntrash list\n"
    b"trash empty\ntrash list\nls /home/trash-dir\n"
    b"rm /tmp/trash-tmp.txt\n"
    b'rm "/home/trash-a.txt (restored)"\n'
)
EXPECTED_TRASH_OUTPUT = (
    "usage: trash put <path>...",
    "usage: trash put <path>... | list [count] | restore <name> | empty",
    "trashed trash-a.txt",
    "cat: cannot open /home/trash-a.txt: No such file or directory",
    "restored /home/trash-a.txt",
    "first text",
    "restored /home/trash-a.txt (restored)",
    "second text",
    "trash: trash-a.txt: no info file; it cannot be put back",
    "trash: ..: not a name in the trash",
    "trash: /tmp/trash-tmp.txt: on another file system than the trash",
    "trash: /system: cannot be moved to the trash",
    "trash: /home/trash-missing: no such file or folder",
    "trashed trash-dir",
    "trashed trash-a.txt",
    "emptied 2",
)
TRASH_LINES = tuple(
    re.compile(line, re.MULTILINE)
    for line in (
        # The first list shows the file with its date and old place; the
        # console shows tabs as spaces.
        r"^trash-a\.txt +\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d"
        r" +/home/trash-a\.txt\r?$",
        # The list after restoring twice is empty: the prompt follows at once.
        r"> trash list\r?\n[^\n]*> trash restore trash-a\.txt\r?\n",
        # After the dir and the file are in the trash, both are listed.
        r"^trash-dir +\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d"
        r" +/home/trash-dir\r?$",
        # After empty the list is empty again.
        r"> trash list\r?\n[^\n]*> ls /home/trash-dir\r?\n",
        r"ls: /home/trash-dir: ",
    )
)


def Check(result):
    for line in TRASH_LINES:
        if line.search(result.output) is None:
            return f"the trash part is missing {line.pattern!r}"
    return None


PART = Part(Lines(TRASH_INPUT), EXPECTED_TRASH_OUTPUT, Check)
