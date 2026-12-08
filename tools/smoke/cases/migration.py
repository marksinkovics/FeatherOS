"""T27 (docs/design/security.md 6.3, 7.3): the test disk's root turned into
one from before owners and modes were enforced, then booted twice.

Not checked until spawn enforces them: that the planted sudo does not run
(S3b-5; only its mode is read) and that the setuid program in /home runs as
its caller (S3c-2; only its dropped bit is read)."""

import re
import tempfile
from pathlib import Path

from create_test_disk import FAT16_START, ROOT_START, SECTOR_SIZE

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.disk_checks import (
    Debugfs,
    E2fsck,
    FindE2fsprogs,
    NotFound,
    PartitionBytes,
    RunDebugfsWrite,
)
from smoke.script import Lines, TypeWhen

PROMPT = "init: press a key to apply this now"
STARTED = "init: tightening the owners and modes of this disk, once"
FINISHED = "init: the disk's owners and modes are done"
SERVICES = "init: FeatherOS is starting its services"
LISTED = (
    "init: change /etc: owner 0:0 -> 0:0, mode 0777 -> 0755",
    "init: change /extra: owner 0:0 -> 0:0, mode 0777 -> 0755",
    "init: change /bin/sudo: owner 0:0 -> 0:0, mode 0777 -> 0644",
    "init: change /home/suid: owner 0:0 -> 1000:1000, mode 4755 -> 0755",
    "init: leave /home/x: more than one link, stays uid 0's",
    "init: leave /bin/to-home: a link, not followed",
    "init: service file on this disk: /etc/init.d/planted",
    "init: found /bin/sudo, which would be run instead of /system's",
    "init: create /home/feather",
)
# path: permission bits and owner afterwards.
AFTERWARDS = {
    "/": (0o755, 0),
    "/bin": (0o755, 0),
    "/bin/ls": (0o755, 0),
    "/bin/sudo": (0o644, 0),
    "/etc": (0o755, 0),
    "/etc/old.conf": (0o644, 0),
    "/etc/init.d": (0o755, 0),
    "/etc/init.d/planted": (0o644, 0),
    "/etc/passwd": (0o644, 0),
    "/etc/group": (0o644, 0),
    "/etc/shadow": (0o600, 0),
    "/etc/security-version": (0o644, 0),
    "/extra": (0o755, 0),
    "/home/x": (0o755, 0),
    "/home/suid": (0o755, 1000),
    "/home/notes": (0o666, 1000),
    "/home/feather": (0o755, 1000),
    # What the link in /bin points at keeps its mode.
    "/home": (0o777, 0),
}
STAT_MODE = re.compile(r"Mode:\s+([0-7]+)")
STAT_USER = re.compile(r"User:\s+(\d+)")


class Migration(Case):
    """Init lists what it would change on an old disk and applies it after a
    key; the second boot changes nothing; debugfs and e2fsck agree."""

    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    shuts_down = True
    reboots = True

    def Start(self):
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            self.Age(Path(work), volume)
            problem = E2fsck(str(volume))
            if problem:
                raise RuntimeError(f"the planted image is broken: {problem}")
            with open(self.args.disk, "r+b") as disk:
                disk.seek(ROOT_START * SECTOR_SIZE)
                disk.write(volume.read_bytes())

    def Age(self, work, volume):
        debugfs = FindE2fsprogs("debugfs")
        if debugfs is None:
            raise RuntimeError("debugfs not found; install e2fsprogs")
        plain = work / "plain"
        plain.write_bytes(b"# planted\n")
        program = work / "program"
        programs = Path(self.args.build_dir) / "disk-programs" / "bin"
        program.write_bytes((programs / "echo").read_bytes())
        commands = [
            f"rm /etc/{name}"
            for name in ("passwd", "group", "shadow", "security-version")
        ]
        commands += [
            "rmdir /home/feather",
            "mkdir /etc/init.d",
            f"write {plain} /etc/init.d/planted",
            f"write {plain} /etc/old.conf",
            "mkdir /extra",
            "rm /bin/sudo",
            f"write {program} /bin/sudo",
            f"write {program} /home/suid",
            f"write {plain} /home/notes",
            "symlink /bin/to-home /home",
            # debugfs links without counting.
            "ln /bin/ls /home/x",
            "set_inode_field /bin/ls links_count 2",
        ]
        modes = {
            0o040777: ("/", "/bin", "/etc", "/etc/init.d", "/extra", "/home"),
            0o100666: ("/etc/init.d/planted", "/etc/old.conf", "/home/notes"),
            0o100777: ("/bin/sudo",),
            0o104755: ("/home/suid",),
        }
        for mode, paths in modes.items():
            commands += [
                f"set_inode_field {path} mode 0{mode:o}" for path in paths
            ]
        for path in (
            "/etc/init.d/planted",
            "/etc/old.conf",
            "/bin/sudo",
            "/home/notes",
            "/home/suid",
        ):
            commands += [
                f"set_inode_field {path} uid 0",
                f"set_inode_field {path} gid 0",
            ]
        script = work / "commands"
        script.write_text("\n".join(commands) + "\n")
        RunDebugfsWrite(debugfs, str(volume), str(script))

    def Script(self, session):
        return [
            TypeWhen(PROMPT, b"y"),
            *Lines(
                b"cat /etc/security-version\n"
                b"reboot\n"
                b"cat /etc/security-version\n"
                b"shutdown\n"
            ),
        ]

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Check(self, result):
        output = result.output
        if PANIC_MARKER in output:
            return f"the kernel panicked{result.limit_note}"
        for line in (PROMPT, STARTED, FINISHED, *LISTED):
            if line not in output:
                return f"the log lacks {line!r}{result.limit_note}"
        for line in (PROMPT, STARTED, FINISHED):
            if output.count(line) != 1:
                return f"expected {line!r} once, in the first boot"
        if output.index(PROMPT) > output.index(FINISHED):
            return "the disk was changed before the key"
        if output.count(SERVICES) < 2:
            return f"expected two boots{result.limit_note}"
        if not result.exited_by_itself:
            return f"QEMU kept running after shutdown{result.limit_note}"
        return self.CheckImage()

    def CheckImage(self):
        debugfs = FindE2fsprogs("debugfs")
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            image = str(volume)
            problem = E2fsck(image)
            if problem:
                return problem
            for path, (mode, user) in AFTERWARDS.items():
                text = Debugfs(debugfs, image, f"stat {path}").decode(
                    errors="replace"
                )
                found_mode = STAT_MODE.search(text)
                found_user = STAT_USER.search(text)
                if found_mode is None or found_user is None:
                    return f"debugfs cannot stat {path}"
                found = (int(found_mode[1], 8), int(found_user[1]))
                if found != (mode, user):
                    return (
                        f"{path} is {found[0]:o} of {found[1]}, "
                        f"not {mode:o} of {user}"
                    )
            if Debugfs(debugfs, image, "cat /etc/security-version") != b"2\n":
                return "security-version is not 2"
            if NotFound(debugfs, image, "/bin/to-home"):
                return "the link in /bin is gone"
        return None

    def PassMessage(self, result):
        return (
            "an old root was listed, tightened after a key without following "
            "a link, left alone by the second boot, and clean under e2fsck "
            "and debugfs"
        )
