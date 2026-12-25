import re
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case, SkipCase
from smoke.hosts.ssh import SSH_USER, SshServer
from smoke.script import Lines, TypeWhen, WaitUntil

VERSION = "ssh-disk-v1"
DONE = "ssh-done"
KEY = "/opt/work/.ssh/id_ed25519"
KNOWN_HOSTS = "/opt/work/.ssh/known_hosts"
PROMPT = "Do you want to continue connecting"


def Run(command):
    """One command in sh, where HOME names the directory with ~/.ssh."""
    return f'sh -c "export HOME=/opt/work; {command}"'


class Ssh(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "ssh ran a command and passed its output and exit status on, "
        "round-tripped a binary file through stdin, refused a changed host "
        "key, asked on /dev/tty for a new host and authenticated with a key "
        "made on the device"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "ssh.img"
        self.server = None

    def Start(self):
        missing = [
            name
            for name in (
                "ssh-dropbear",
                "ssh-keygen-dropbear",
                "dbclient",
                "dropbearkey",
            )
            if not (Path(self.args.build_dir) / name).is_file()
        ]
        if missing:
            raise SkipCase(
                f"{missing} missing in {self.args.build_dir}: run "
                "./build.sh --arch <arch> dropbear"
            )
        self.server = SshServer()
        with tempfile.TemporaryDirectory() as staging:
            toolchain_disk.BuildDisk(
                self.image,
                VERSION,
                staging=staging,
                ssh_dir=self.args.build_dir,
            )

    def Stop(self):
        server = self.server
        if server is not None:
            self.host_log = server.Log()
            server.Close()
        self.image.unlink(missing_ok=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        port = self.server.port
        wrong = self.server.wrong_host_key
        ssh = f"ssh -p {port} {SSH_USER}@10.0.2.2"
        lines = [
            "sleep 3",
            "mkdir /opt/work/.ssh",
            f'ssh-keygen -t ed25519 -f {KEY} -N ""',
            "ls /opt/work/.ssh",
            f"nc 10.0.2.2 {self.server.key_port} < {KEY}.pub",
            Run(f"echo '10.0.2.2 {wrong}' > {KNOWN_HOSTS}"),
            Run(f"echo '[10.0.2.2]:{port} {wrong}' >> {KNOWN_HOSTS}"),
        ]
        script = Lines(("\n".join(lines) + "\n").encode())
        script.append(WaitUntil(self.server.KeyReceived))
        script += Lines(b"")
        script += Lines(
            f"{Run(f'{ssh} echo must-not-run; echo refused-status=$?')}\n"
            f"rm {KNOWN_HOSTS}\n".encode()
        )
        script += Lines(f"{Run(f'{ssh} echo first-use-ran')}\n".encode())
        script.append(TypeWhen(PROMPT, b"y\n", fresh=True))
        rest = [
            Run(f"{ssh} echo hello-from-host; echo ok-status=$?"),
            Run(f"{ssh} 'echo to-stderr >&2; exit 7'; echo exit-status=$?"),
            Run(f"{ssh} cat < /opt/bin/ssh > /opt/work/echo.bin"),
            Run("cmp /opt/bin/ssh /opt/work/echo.bin; echo cmp-status=$?"),
            f"echo {DONE}",
        ]
        script += Lines(("\n".join(rest) + "\n").encode())
        return script

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        if DONE not in text:
            return f"the script did not finish{result.limit_note}"
        checks = {
            "key made on the device": r"^id_ed25519\.pub +96\r?$",
            "host key refused": r"^refused-status=[1-9][0-9]*\r?$",
            "command output": r"^hello-from-host\r?$",
            "exit status 0": r"^ok-status=0\r?$",
            "exit status 7": r"^exit-status=7\r?$",
            "remote stderr": r"^to-stderr\r?$",
            "binary round trip": r"^cmp-status=0\r?$",
            "first use": r"^first-use-ran\r?$",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        if "must-not-run" in re.sub(r"echo must-not-run", "", text):
            return "the command ran on a host with a changed key"
        if PROMPT not in text:
            return "the new host did not ask for confirmation"
        return None
