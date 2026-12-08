import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import (
    CONTROL_Z,
    INTERRUPT_RUNNING,
    SUSPEND_RUNNING,
    Lines,
    TypeWhen,
    WaitFor,
)

# Each command prints one line when everything it checks held, and a line
# "shmtest: <command>: <what failed>" otherwise.
SHM_COMMANDS = ("errors", "share", "faults", "kill", "zombie", "cycle")
SHM_INPUT = b"".join(
    b"shmtest " + name.encode() + b"\n" for name in SHM_COMMANDS
)
# The same for unixtest, the local-socket half.
UNIX_COMMANDS = ("names", "signal", "pair", "rights", "poll", "kill", "serve")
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
    "unixtest: rights ok, names by right and uid, peer credentials copied "
    "at the call",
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

# `desktop` (M42 A1c1) starts the compositor, the shell and one app of a
# registry made here, as a session leader would, and Ctrl+C ends it. The app
# is `wintest --descriptors`: what it holds before and after the gate goes to
# a file, and it asks the compositor for a role it has not got. The shell is
# `wintest --start-shell`: granted the Shell role by process, so the same
# request is not refused for its role. --grant-delay holds each grant back
# 1.5 s, so a program that does not wait at its gate would ask first and be
# refused: the shell would print error 8, not `served`.
GRANT_DELAY = "--grant-delay 1500"
FIRST_INPUT = (
    b"mkdir /tmp/apps\n",
    b"echo name=Leak > /tmp/apps/leak.app\n",
    b"echo command=/system/wintest --descriptors /tmp/leak.txt "
    b">> /tmp/apps/leak.app\n",
    b"desktop --user root --log --apps /tmp/apps --start leak "
    b'--shell "wintest --start-shell /tmp/shell.txt" --compositor --log '
    + GRANT_DELAY.encode()
    + b"\n",
    WaitFor("ended with 0", fresh=True),
    WaitFor("start-shell /tmp/shell.txt: attach served"),
    INTERRUPT_RUNNING,
    b"cat /tmp/shell.txt\n",
    b"cat /tmp/leak.txt\n",
)
# A second desktop, started by a program that holds descriptors 3 and 9 open
# (not close-on-exec): neither may reach the compositor, the shell, the
# reader or two apps started back to back, which are the registry's `leak2`
# and `leak3`. The shell and the reader report their own descriptors.
SECOND_INPUT = (
    b"echo name=Leak2 > /tmp/apps/leak2.app\n",
    b"echo command=/system/wintest --descriptors /tmp/leak2.txt "
    b">> /tmp/apps/leak2.app\n",
    b"echo name=Leak3 > /tmp/apps/leak3.app\n",
    b"echo command=/system/wintest --descriptors /tmp/leak3.txt "
    b">> /tmp/apps/leak3.app\n",
    b"wintest --parent-fds desktop --log --apps /tmp/apps "
    b'--start leak2,leak3 --shell "wintest --start-shell /tmp/s2" '
    b'--start-assistive "wintest --start-shell /tmp/r2" '
    b"--compositor --log " + GRANT_DELAY.encode() + b"\n",
    WaitFor("ended with 0", fresh=True),
    WaitFor("start-shell /tmp/s2: attach served"),
    WaitFor("start-shell /tmp/r2: attach error"),
    INTERRUPT_RUNNING,
    b"cat /tmp/s2\n",
    b"cat /tmp/r2\n",
    b"cat /tmp/leak2.txt\n",
    b"cat /tmp/leak3.txt\n",
)
# `feather-session` (M42 A1c2). The shell (`wintest --start-shell --script`)
# asks for launches as the user: hold twice (the second is "already running"),
# an app that does not exist, leak5 through the `launch` program (a program
# asking, not the shell), probe, and, once probe holds 20 connections and the
# server has refused the surplus, leak4 itself: the shell gets in on the
# connections kept for it, `launch` could not. hold sends
# half a request and waits for the server's 2 s; probe asks for what only the
# shell may, sends garbage and floods. leak4 and leak5 are started while
# those connections are open and at their gates (--grant-delay), so any of
# desktop's descriptors would show in what they hold. The shell then asks for
# the end of the session: desktop exits 0 by itself, which no program but the
# shell could make it do.
SESSION_SCRIPT = (
    "hold,hold,nothing,exec:leak5,probe,file:/tmp/p.txt.ready,leak4,"
    "file:/tmp/l4.txt,file:/tmp/l5.txt,file:/tmp/h.txt,end:logout"
)
FOURTH_INPUT = (
    b"echo name=Hold > /tmp/apps/hold.app\n",
    b"echo command=/system/wintest --session-hold /tmp/h.txt "
    b">> /tmp/apps/hold.app\n",
    b"echo name=Probe > /tmp/apps/probe.app\n",
    b"echo command=/system/wintest --session-probe /tmp/p.txt "
    b">> /tmp/apps/probe.app\n",
    b"echo name=Leak4 > /tmp/apps/leak4.app\n",
    b"echo command=/system/wintest --descriptors /tmp/l4.txt "
    b">> /tmp/apps/leak4.app\n",
    b"echo name=Leak5 > /tmp/apps/leak5.app\n",
    b"echo command=/system/wintest --descriptors /tmp/l5.txt "
    b">> /tmp/apps/leak5.app\n",
    b"desktop --user root --log --apps /tmp/apps "
    b'--shell "wintest --start-shell /tmp/s4 '
    b"--script "
    + SESSION_SCRIPT.encode()
    + b'" --compositor --log '
    + GRANT_DELAY.encode()
    + b"\n",
    WaitFor("desktop: exit 0", fresh=True),
    b"cat /tmp/s4\n",
    b"cat /tmp/h.txt\n",
    b"cat /tmp/p.txt\n",
    b"cat /tmp/l4.txt\n",
    b"cat /tmp/l5.txt\n",
)
# desktop pings the compositor every 4 s and ends one that does not answer in
# 10: the stand-in shell stops the compositor (SIGSTOP, which a channel that
# takes every write would never notice), and the log out it asks for after the
# new compositor is up ends the run.
FIFTH_INPUT = (
    b"desktop --user root --log --apps /tmp/apps "
    b'--shell "wintest --start-shell /tmp/s5 '
    b'--script stop:compositor,end:logout" --compositor --log\n',
    WaitFor("desktop: exit 0", fresh=True),
    b"cat /tmp/s5\n",
)
# A desktop whose compositor cannot start falls back to a text shell after
# three ends. Ctrl+C there is the shell's, not desktop's (the shell has the
# console in a group of its own), and while it waits desktop must be idle: its
# CPU time, which it logs at its end, stays far below the time it ran.
# The text shell is not its console's session leader, so the kernel does
# not spare it what it spares tty2's shell: Ctrl+Z at its prompt stops it
# (desktop continues it), Ctrl+Z on a program it runs stops the program as on
# tty2, Ctrl+C in its own `wait` must not end it, and what an inherited
# descriptor 3 would have given it (the parent holds 3 and 9) is gone.
THIRD_INPUT = (
    b"wintest --parent-fds desktop --log --compositor --no-such-option\n",
    WaitFor("running a text shell", fresh=True),
    CONTROL_Z,
    # The prompt the shell draws after the stop does not count as one for
    # the harness (job_control.py has the same note), so the line is typed
    # when the terminal echoes ^Z.
    TypeWhen("^Z", b"echo prompt survived Ctrl+Z\n", fresh=True),
    b"wintest --fds /tmp/ts-fds.txt\n",
    b"cat /tmp/ts-fds.txt\n",
    b"sleep 100\n",
    SUSPEND_RUNNING,
    b"jobs\n",
    b"fg\n",
    INTERRUPT_RUNNING,
    b"sleep 4 &\n",
    b"wait\n",
    INTERRUPT_RUNNING,
    b"echo shell lived through Ctrl+C\n",
    b"sleep 5\n",
    b"exit\n",
)
DESKTOP_INPUT = (
    FIRST_INPUT + SECOND_INPUT + FOURTH_INPUT + FIFTH_INPUT + THIRD_INPUT
)
# What the app held: 0 to 2 on /dev/null and the gate's pipe at 3 with
# FEATHER_GATE, and after the gate 0 to 2 and no FEATHER_ variable at all.
# Nothing else of `desktop`'s (its channel to the compositor, its listener, the
# pipes of other gates, what its parent held) was inherited.
LEAK_LINES = (
    "before fd 0 null",
    "before fd 1 null",
    "before fd 2 null",
    "before fd 3 pipe",
    "before env FEATHER_GATE=3",
    "gate 1",
    "after fd 0 null",
    "after fd 1 null",
    "after fd 2 null",
    "app attach error 8 needs a role",
)
SHELL_LINE = "wintest start-shell /tmp/shell.txt: attach served"
SHELL2_LINE = "wintest start-shell /tmp/s2: attach served"
READER_LINE = "wintest start-shell /tmp/r2: attach error 8 needs a role"
SHELL4_LINES = (
    "wintest start-shell /tmp/s4: attach served",
    "script launch hold: started with a process",
    "script launch hold: already running with a process",
    "script launch nothing: unknown app without",
    "script exec leak5: exit 0 launch: leak5: started",
    "script launch probe: started with a process",
    "script wait /tmp/p.txt.ready: found",
    "script launch leak4: started with a process",
    "script wait /tmp/l4.txt: found",
    "script wait /tmp/l5.txt: found",
    "script wait /tmp/h.txt: found",
    "script end:logout: started without",
)
HOLD_LINES = ("hold: closed after about 2 s",)
PROBE_LINES = (
    "script end: refused without",
    "script unknown: unknown app without",
    "script documents missing: no answer 2",
    "script document sent: unknown app without",
    "probe garbage: closed, no answer",
    "probe flood: refused enough",
)
EXIT_LINE = re.compile(
    r"^desktop: exit (\d+) cpu (\d+) ms of (\d+) ms rounds (\d+)\r?$", re.M
)
DESKTOP_MARKER = "desktop: exit 1 cpu"
# What a text shell may cost desktop while it waits: it runs for 5 s or more,
# and a loop that polls a dead channel uses all of that.
TEXT_SHELL_CPU_LIMIT_MS = 600
GATE_PID = re.compile(r"FEATHER_GATE=3:\d+")
GRANT_SHELL = re.compile(
    r"^compositor: grant process (\d+) roles 1 app shell flags 0\r?$", re.M
)
GRANT_APP = re.compile(
    r"^compositor: grant process (\d+) roles 0 app leak flags 1\r?$", re.M
)
REVOKE = re.compile(r"^compositor: revoke process (\d+)\r?$", re.M)
STARTED = re.compile(
    r"^desktop: started (compositor|shell|app) (\d+)\r?$", re.M
)
FIRST_RESOURCES = re.compile(
    r"^desktop: started compositor \d+\r?\n(?:.*\n)*?"
    r"compositor: resources clients 0 objects \d+ fds (\d+) ",
    re.M,
)


def Section(lines, command):
    """The lines a `cat` printed: after the last echo of its command, up to
    the next prompt."""
    starts = [
        index for index, line in enumerate(lines) if line.endswith(command)
    ]
    if not starts:
        return None
    section = []
    for line in lines[starts[-1] + 1 :]:
        if line.startswith("/home>") or line.startswith("/>"):
            break
        section.append(GATE_PID.sub("FEATHER_GATE=3", line))
    return section


def Descriptors(section, phase):
    return {
        int(line.split()[3])
        for line in section
        if line.startswith(f"{phase} fd ")
    }


class Ipc(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "shared memory and local socket commands reported success"

    def Script(self, session):
        return Lines(SHM_INPUT + UNIX_INPUT + PASS_INPUT) + list(DESKTOP_INPUT)

    def Markers(self):
        return (DESKTOP_MARKER.encode(), PANIC_MARKER.encode())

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
        return self.CheckDesktop(result.output, result.limit_note)

    @staticmethod
    def CheckDesktop(output, limit_note):
        lines = [line.rstrip("\r") for line in output.splitlines()]
        for text in (SHELL_LINE, SHELL2_LINE, READER_LINE):
            if text not in lines:
                return f"the desktop session printed no '{text}'{limit_note}"
        exits = EXIT_LINE.findall(output)
        if len(exits) != 5 or [code for code, _, _, _ in exits] != [
            "0",
            "0",
            "0",
            "0",
            "1",
        ]:
            return f"desktop's five ends were not 0, 0, 0, 0 and 1: {exits}"
        # The session of the fourth: hostile connections and seconds of
        # waiting must not have kept the loop busy. CPU time is no measure
        # (a spawn loads the program in the parent's time); rounds are: an
        # idle round waits up to 100 ms, and the connections add a few
        # dozen, never one in 10 ms.
        _, _, session_elapsed, session_rounds = exits[2]
        if int(session_rounds) * 10 > int(session_elapsed):
            return (
                "desktop's loop ran too often while programs held "
                f"feather-session: {session_rounds} rounds in "
                f"{session_elapsed} ms"
            )
        _, cpu, elapsed, _ = exits[4]
        if int(elapsed) < 4000 or int(cpu) > TEXT_SHELL_CPU_LIMIT_MS:
            return (
                "desktop used the CPU while a text shell ran: "
                f"{cpu} ms of {elapsed} ms"
            )
        if not re.search(
            r"^desktop: process \d+ ended with 0\r?$",
            output[output.rindex("running a text shell") :],
            re.M,
        ):
            return "the text shell did not end with 0: Ctrl+C reached desktop"
        text_shell = output[output.rindex("running a text shell") :]
        for line in (
            "prompt survived Ctrl+Z",
            "[1] Stopped  sleep 100",
            "shell lived through Ctrl+C",
        ):
            if not re.search(rf"^{re.escape(line)}\r?$", text_shell, re.M):
                return f"the text shell never printed '{line}'{limit_note}"
        section = Section(lines, "cat /tmp/ts-fds.txt")
        if section is None or {
            int(line.split()[2])
            for line in section
            if line.startswith("now fd ")
        } != {0, 1, 2}:
            return (
                "a program of the text shell held descriptors of desktop's "
                f"parent: {section}"
            )
        for command, label in (
            ("cat /tmp/leak.txt", "the first app"),
            ("cat /tmp/leak2.txt", "the second desktop's first app"),
            ("cat /tmp/leak3.txt", "the second desktop's second app"),
        ):
            section = Section(lines, command)
            if section is None or section[: len(LEAK_LINES)] != list(
                LEAK_LINES
            ):
                return (
                    f"what {label} held is not as expected: "
                    f"{None if section is None else section[:12]}"
                )
        # The shell and the reader started by a desktop whose parent held two
        # descriptors, and the shell of the first.
        for command, attach in (
            ("cat /tmp/shell.txt", SHELL_LINE),
            ("cat /tmp/s2", SHELL2_LINE),
            ("cat /tmp/r2", READER_LINE),
        ):
            section = Section(lines, command)
            if section is None:
                return f"{command} printed nothing"
            if (
                Descriptors(section, "program before") != {0, 1, 2, 3}
                or Descriptors(section, "program after") != {0, 1, 2}
                or attach not in section
                or any(
                    "FEATHER_" in line
                    for line in section
                    if line.startswith("program after")
                )
            ):
                return f"what {command[4:]} held is not as expected: {section}"
        for command, expected in (
            ("cat /tmp/s4", SHELL4_LINES),
            ("cat /tmp/h.txt", HOLD_LINES),
            ("cat /tmp/p.txt", PROBE_LINES),
        ):
            section = Section(lines, command)
            missing = [
                line
                for line in expected
                if section is None or line not in section
            ]
            if missing:
                return f"{command} lacks {missing}: {section}"
        # What leak4 (asked for by the shell) and leak5 (by `launch`) held,
        # with connections of hold and probe open in desktop.
        for command, label in (
            ("cat /tmp/l4.txt", "the app the shell launched"),
            ("cat /tmp/l5.txt", "the app `launch` started"),
        ):
            section = Section(lines, command)
            if section is None or section[: len(LEAK_LINES)] != list(
                LEAK_LINES
            ):
                return (
                    f"what {label} held is not as expected: "
                    f"{None if section is None else section[:12]}"
                )
        # The heartbeat: answered by a compositor that runs (the fourth run
        # lasts for the first ping), and a stopped one is ended and replaced.
        if output.count("compositor: ping ") < 1:
            return f"the compositor did not answer desktop's pings{limit_note}"
        if output.count("desktop: the compositor does not answer") != 1:
            return (
                "desktop did not end the stopped compositor, or ended others"
            )
        section = Section(lines, "cat /tmp/s5")
        expected_stop = (
            "script stop compositor: already done",
            "script end:logout: started without",
        )
        if section is None or any(
            line not in section for line in expected_stop
        ):
            return f"cat /tmp/s5 lacks {expected_stop}: {section}"
        # Only the shell's launches are the user's (I23): the grant of each.
        for app, flags in (
            ("hold", 1),
            ("probe", 1),
            ("leak4", 1),
            ("leak5", 0),
        ):
            if not re.search(
                rf"^compositor: grant process \d+ roles 0 app {app} "
                rf"flags {flags}\r?$",
                output,
                re.M,
            ):
                return (
                    f"the grant of {app} did not carry the user flag {flags}"
                )
        started = {}
        for kind, pid in STARTED.findall(output):
            # The first desktop's, which the grants searched for are too.
            started.setdefault(kind, int(pid))
        for kind in ("compositor", "shell", "app"):
            if kind not in started:
                return f"desktop started no {kind}{limit_note}"
        shell = GRANT_SHELL.search(output)
        app = GRANT_APP.search(output)
        if shell is None or int(shell.group(1)) != started["shell"]:
            return f"the shell was not granted its role by process: {shell}"
        if app is None or int(app.group(1)) != started["app"]:
            return f"the app was not granted by process: {app}"
        if "refused" in "".join(
            line for line in lines if line.startswith("compositor: grant")
        ):
            return "the compositor refused a grant"
        revoked = {int(pid) for pid in REVOKE.findall(output)}
        if started["app"] not in revoked:
            return f"the app's grant was not revoked when it ended: {revoked}"
        # The compositor of the second desktop holds what the first one did.
        counts = FIRST_RESOURCES.findall(output)
        if len(counts) < 2 or counts[0] != counts[1]:
            return (
                "the compositor of a desktop whose parent held descriptors "
                f"has other descriptors than the first: {counts}"
            )
        return None
