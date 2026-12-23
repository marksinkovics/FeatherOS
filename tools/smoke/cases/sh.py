import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

DONE = "sh-done"
# The interactive shell passes double-quoted text through unchanged, so every
# line is one sh -c command whose script uses single quotes inside.
SCRIPT = (
    b'sh -c "x=hi; echo v1:$x:${x}ok:$((2+3*4)):${y:-def}:${#x}"\n'
    b"sh -c \"echo 'q2:a  b' d' 'q e\\ f\"\n"
    b'sh -c "echo q3:$(echo sub; echo two) $(echo $(echo nest))"\n'
    b'sh -c "false || echo o4a; true && echo o4b; false; echo s4:$?"\n'
    b'sh -c "for i in 1 2 3; do echo f5:$i; done; i=0; '
    b'while [ $i -lt 2 ]; do i=$((i+1)); echo w5:$i; done"\n'
    b'sh -c "case abc.c in *.h) echo c6:h;; *.c|*.cc) echo c6:c;; esac; '
    b"if [ -d /tmp -a 3 -gt 2 ]; then echo i6:yes; "
    b"elif true; then echo i6:no; "
    b'else echo i6:else; fi"\n'
    b'sh -c "f() { echo fn7:$1:$#; return 3; }; f a b; echo r7:$?"\n'
    b'sh -c "echo p8:one | upper; echo p8:two > /tmp/p8.txt; '
    b'echo p8:three >> /tmp/p8.txt; cat < /tmp/p8.txt"\n'
    b'sh -c "ls /nonexistent-d1 2>/tmp/e9.txt; echo st9:$?; '
    b'echo e9:to-err 1>&2 2>&1; cat /tmp/e9.txt | wc -l"\n'
    b'sh -c "set -e; echo e10:a; false; echo e10:not-reached"\n'
    b'sh -c "echo a11:$1:$2:$# $@" sh x y\n'
    b"sh -c \"printf 'p12:%s=%d:%x\\n' k 5 255; echo -n n12; echo :end\"\n"
    b"sh -c \"printf '#!/bin/sh\\necho s14:$1:$0\\ncat <<E\\nh13:$1\\nE\\n"
    b"exit 4\\n' > /tmp/s14.sh\"\n"
    b"/tmp/s14.sh arg\n"
    b"sh /tmp/s14.sh arg2\n"
    b'/bin/sh -c "echo b15:ok"\n'
    b'sh -c "cd /tmp && pwd; echo t16:$(pwd); exit 5"\n'
    b'sh -c "echo n17"; echo shell-saw\n' + f"echo {DONE}\n".encode()
)
EXPECTED = {
    "variables": r"^v1:hi:hiok:14:def:2\r?$",
    "quoting": r"^q2:a  b d q e f\r?$",
    "substitution": r"^q3:sub two nest\r?$",
    "and-or": r"^o4a\r?$(?s:.*?)^o4b\r?$(?s:.*?)^s4:1\r?$",
    "for": r"^f5:1\r?$(?s:.*?)^f5:3\r?$",
    "while": r"^w5:1\r?$(?s:.*?)^w5:2\r?$",
    "case": r"^c6:c\r?$",
    "if and test": r"^i6:yes\r?$",
    "function": r"^fn7:a:2\r?$(?s:.*?)^r7:3\r?$",
    "pipe": r"^P8:ONE\r?$",
    "redirects": r"^p8:two\r?$(?s:.*?)^p8:three\r?$",
    "stderr to file": r"^st9:[1-9]\d*\r?$",
    "set -e": r"^e10:a\r?$",
    "arguments": r"^a11:x:y:2 x y\r?$",
    "printf and echo -n": r"^p12:k=5:ff\r?$(?s:.*?)^n12:end\r?$",
    "here-document": r"^h13:arg\r?$",
    "shebang": r"^s14:arg:/tmp/s14\.sh\r?$",
    "sh script": r"^s14:arg2:/tmp/s14\.sh\r?$",
    "/bin/sh": r"^b15:ok\r?$",
    "cd and exit": r"^/tmp\r?$(?s:.*?)^t16:/tmp\r?$",
}


class Sh(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "sh ran quoting, substitution, control flow, pipes and scripts"

    def Script(self, session):
        return Lines(SCRIPT)

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        missing = [
            name
            for name, pattern in EXPECTED.items()
            if re.search(pattern, result.output, re.MULTILINE) is None
        ]
        if re.search(r"^e10:not-reached", result.output, re.MULTILINE):
            missing.append("set -e stopped the script")
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
