import re

from smoke.boot import PANIC_MARKER, SHELL_BANNER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import SUSPEND_RUNNING, Lines, TypeWhen

LOGIN_PROMPT = "login: "
PASSWORD_PROMPT = "Password: "
REFUSED = "Login incorrect"
# The test disk's feather has the password feather (tools/disk_accounts.py).
USER = b"feather\n"


def Attempt(name, password):
    return [
        TypeWhen(LOGIN_PROMPT, name, fresh=True),
        TypeWhen(PASSWORD_PROMPT, password, fresh=True),
    ]


SCRIPT = [
    *Attempt(b"toor\n", b"\n"),
    *Attempt(b"root\n", b"\n"),
    *Attempt(USER, b"wrong\n"),
    *Attempt(b"nobody1\n", b"feather\n"),
    *Attempt(USER, b"feather\n"),
    *Lines(b"id\npwd\nwhoami\ncat /etc/shadow\ncat /dev/tty2\nsleep 4\n"),
    SUSPEND_RUNNING,
    *Lines(b"jobs\nexit\n"),
    *Attempt(USER, b"feather\n"),
    *Lines(b"shutdown\n"),
]
SHELL_USER = re.compile(
    r"^uid=1000\(feather\) gid=1000\(feather\) groups=.*\b100\(admin\)",
    re.MULTILINE,
)
HOME = re.compile(r"^/home/feather\r?$", re.MULTILINE)
WHOAMI = re.compile(r"> whoami\r?\nfeather\r?$", re.MULTILINE)
STOPPED = re.compile(r"^\[1\] Stopped +sleep 4", re.MULTILINE)
ROOT_SHELL = re.compile(r"^uid=0\(", re.MULTILINE)


class Login(Case):
    """login on tty1 of the ext4 root, whose feather has a password. toor
    (uid 0, an empty hash, so only the uid rule can refuse it), root (hash
    *), a wrong password and an unknown user are refused with no shell. The
    right password gives a shell as feather that leads its session, cannot
    read shadow or open another console, and stops a job; its exit gives a
    new prompt."""

    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    shuts_down = True
    passed = (
        "login refused uid 0, a wrong password and an unknown user, ran a "
        "shell as feather twice, and shutdown ended the run"
    )

    def Script(self, session):
        return list(SCRIPT)

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return "the kernel panicked"
        if output.count(REFUSED) != 4:
            return (
                f"expected four refusals, saw {output.count(REFUSED)}"
                f"{result.limit_note}"
            )
        if output.count(SHELL_BANNER) != 2:
            return (
                f"expected the shell twice, saw {output.count(SHELL_BANNER)}"
                f"{result.limit_note}"
            )
        first_shell = output.index(SHELL_BANNER)
        if output.rindex(REFUSED) > first_shell:
            return "a refusal came after the first shell"
        if ROOT_SHELL.search(output) is not None:
            return "a shell ran as uid 0"
        for pattern, failure in (
            (SHELL_USER, "id is not feather's with the admin group"),
            (HOME, "the shell did not start in /home/feather"),
            (WHOAMI, "whoami is not feather"),
            (STOPPED, "Ctrl+Z did not stop the job"),
        ):
            if pattern.search(output) is None:
                return f"{failure}{result.limit_note}"
        if output.count(LOGIN_PROMPT) < 6:
            return f"login did not prompt again after exit{result.limit_note}"
        for denied in (
            "cat: cannot open /etc/shadow: Permission denied",
            "cat: cannot open /dev/tty2: Permission denied",
        ):
            if denied not in output:
                return f"missing {denied!r}{result.limit_note}"
        if "root:*" in output:
            return "the shell read /etc/shadow"
        if not result.exited_by_itself:
            return "QEMU kept running after shutdown"
        return None


FALLBACK_MESSAGE = "init: cannot use /system/init.conf; starting a login"


class LoginFallback(Login):
    """The same session when init has no /system/init.conf and no init.d
    service: its own fallback is /system/login, never a uid 0 shell."""

    passed = (
        "init without init.conf started /system/login, which refused uid 0, "
        "a wrong password and an unknown user, and ran a shell as feather"
    )

    def Check(self, result):
        if FALLBACK_MESSAGE not in result.output:
            return f"init did not start its fallback login{result.limit_note}"
        return super().Check(result)
