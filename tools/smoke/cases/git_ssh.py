import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SkipCase
from smoke.cases.git import Git
from smoke.cases.ssh import PROMPT, Run
from smoke.hosts.git_http import GIT_FIRST_TEXT, MakeRepository, RunGit
from smoke.hosts.ssh import SSH_USER, SshServer
from smoke.script import Lines, TypeWhen, WaitUntil

VERSION = "git-ssh-disk-v1"
DONE = "git-ssh-done"
KEY = "/opt/work/.ssh/id_ed25519"
KNOWN_HOSTS = "/opt/work/.ssh/known_hosts"


class GitSsh(Git):
    timeout = 900
    passed = (
        "git cloned, pushed to and pulled from a host repository over ssh "
        "with ssh:// and user@host:path URLs, and refused a changed host key"
    )

    def Start(self):
        git = Path(self.args.build_dir) / "git"
        if not git.is_file():
            raise SkipCase(
                f"{git} is missing: run ./build.sh --arch <arch> git"
            )
        self.repositories = tempfile.mkdtemp(prefix="featheros-gitssh-")
        self.repository = MakeRepository(self.repositories, "repo.git")
        self.server = SshServer()
        with tempfile.TemporaryDirectory() as staging:
            toolchain_disk.BuildDisk(
                self.image,
                VERSION,
                programs=[git],
                staging=staging,
                ssh_dir=self.args.build_dir,
            )

    def Stop(self):
        super().Stop()
        server = getattr(self, "server", None)
        if server is not None:
            self.host_log = server.Log()
            server.Close()
        repositories = getattr(self, "repositories", None)
        if repositories is not None:
            try:
                self.host_commits = RunGit(
                    "log", "--format=%s", "main", directory=self.repository
                ).splitlines()
            except Exception:
                self.host_commits = []
            shutil.rmtree(repositories, ignore_errors=True)

    def Script(self, session):
        port = self.server.port
        repository = self.repository
        user = SSH_USER
        base = f"ssh://{user}@10.0.2.2:{port}{repository}"
        scp = f"{user}@10.0.2.2:{repository}"
        lines = [
            "sleep 3",
            "export HOME=/opt/work",
            "mkdir /opt/work/.ssh",
            f'ssh-keygen -t ed25519 -f {KEY} -N ""',
            f"nc 10.0.2.2 {self.server.key_port} < {KEY}.pub",
        ]
        script = Lines(("\n".join(lines) + "\n").encode())
        script.append(WaitUntil(self.server.KeyReceived))
        script += Lines(f"{Run(f'git clone -q {base} a')}\n".encode())
        script.append(TypeWhen(PROMPT, b"y\n", fresh=True))
        sshp = "GIT_SSH=/opt/work/bin/ssh"
        more = [
            "cd a",
            "git log --oneline",
            "cat hello.txt",
            "git config user.name Feather",
            "git config user.email feather@example.org",
            "echo from-device > device.txt",
            "git add device.txt",
            "git commit -q -m from-device",
            Run("git push -q origin main"),
            "cd ..",
            "mkdir /opt/work/bin",
            Run("echo '#!/bin/sh' > /opt/work/bin/ssh"),
            Run(f"echo '/opt/bin/ssh -p {port} $@' >> /opt/work/bin/ssh"),
            "chmod 755 /opt/work/bin/ssh",
            Run(f"{sshp} git clone -q {scp} b"),
            "ls b",
            "cd b",
            "git log --oneline",
            "cd ..",
            Run(
                f"echo '10.0.2.2 {self.server.wrong_host_key}' > {KNOWN_HOSTS}"
            ),
            Run(f"git clone {base} c; echo clone-c-status=$?"),
            f"echo {DONE}",
        ]
        script += Lines(("\n".join(more) + "\n").encode())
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
            "log of the clone": r"^[0-9a-f]{7,} second from host\r?$",
            "file of the clone": "^"
            + re.escape(GIT_FIRST_TEXT.strip())
            + r"\r?$",
            "scp-style clone": r"^device\.txt +\d*|^hello\.txt",
            "log after the push": (
                r"^[0-9a-f]{7,} (\(HEAD[^)]*\) )?from-device\r?$"
            ),
            "refused changed key": r"^clone-c-status=[1-9][0-9]*\r?$",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        if self.host_commits[:1] != ["from-device"]:
            return f"the host repository's log is {self.host_commits}"
        return None
