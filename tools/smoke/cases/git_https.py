import re
import subprocess
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SkipCase
from smoke.cases.git import Git
from smoke.hosts.git_http import (
    GIT_FIRST_TEXT,
    GIT_HOST_NAME,
    GIT_PASSWORD,
    GIT_USER,
    GitHttpServer,
)
from smoke.script import Lines, WaitFor

VERSION = "git-https-disk-v1"
DONE = "git-https-done"
TRUST = "-c http.sslCAInfo=/tmp/ca.pem"
SCRIPT = (
    "sleep 3\n"
    "echo 10.0.2.2 {name} >> /etc/hosts\n"
    "fetch -o /tmp/ca.pem http://10.0.2.2:{plain}/ca.pem\n"
    "cd /opt/work\n"
    f"git {TRUST} clone -q https://{{name}}:{{tls}}/repo.git a\n"
    f"git {TRUST} clone -q https://{{name}}:{{tls}}/moved/repo.git b\n"
    "cd a\n"
    "git log --oneline\n"
    "cat hello.txt\n"
    "git config user.name Feather\n"
    "git config user.email feather@example.org\n"
    "echo from-device > device.txt\n"
    "git add device.txt\n"
    "git commit -q -m from-device\n"
    f"git {TRUST} push origin main\n"
    "cd ../b\n"
    f"git {TRUST} pull -q\n"
    "git log --oneline\n"
    "cat device.txt\n"
    "cd ..\n"
    "git clone -q http://10.0.2.2:{plain}/repo.git c\n"
    "git clone -q "
    f"http://{GIT_USER}:{GIT_PASSWORD}@10.0.2.2:{{plain}}/private/repo.git d\n"
    "ls d\n"
    f"git clone http://{GIT_USER}:wrong@10.0.2.2:{{plain}}"
    "/private/repo.git e\n"
    "git clone https://{name}:{tls}/repo.git f\n"
    "git -c http.sslVerify=false clone -q "
    "https://{name}:{tls}/repo.git g\n"
    "ls g\n"
    f"echo {DONE}\n"
)


class GitHttps(Git):
    timeout = 900
    passed = (
        "git cloned, pushed to and pulled from a smart HTTP server over "
        "https and http with git-remote-https, with Basic auth from the URL, "
        "a redirect, and refused an unknown root and a wrong password"
    )

    def Start(self):
        git = Path(self.args.build_dir) / "git"
        if not git.is_file():
            raise SkipCase(
                f"{git} is missing: run ./build.sh --arch <arch> git"
            )
        self.server = GitHttpServer()
        helper = (
            Path(self.args.build_dir)
            / "programs"
            / f"git-remote-https-{self.args.arch}.elf"
        )
        if not helper.is_file():
            raise SkipCase(f"{helper} is missing: run ./build.sh build")
        with tempfile.TemporaryDirectory() as staging:
            # git runs a helper only from a file with the executable bit.
            copy = Path(staging) / "git-remote-https"
            subprocess.run(
                [f"{self.args.arch}-elf-strip", "-o", str(copy), str(helper)],
                check=True,
            )
            toolchain_disk.BuildDisk(
                self.image, VERSION, programs=[git, copy], staging=staging
            )

    def Stop(self):
        super().Stop()
        server = getattr(self, "server", None)
        if server is not None:
            self.host_log = server.Log(server.open_repository)
            self.host_requests = list(server.requests)
            server.Close()

    def Script(self, session):
        text = (
            SCRIPT.replace("{plain}", str(self.server.plain_port))
            .replace("{tls}", str(self.server.tls_port))
            .replace("{name}", GIT_HOST_NAME)
        )
        return [WaitFor("dhcp: leased")] + Lines(text.encode())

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
            "log after the pull": (
                r"^[0-9a-f]{7,} (\(HEAD[^)]*\) )?from-device\r?$"
            ),
            "file after the pull": r"^from-device\r?$",
            "listing of the private clone": r"^hello\.txt +20\r?$",
            "refused password": r"Authentication failed for",
            "refused root": r"not correctly signed",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        log = self.host_log
        if log[:1] != ["from-device"]:
            return f"the host repository's log is {log}"
        methods = [
            (r[0], r[1].split("?")[0], r[2]) for r in self.host_requests
        ]
        for expected in (
            ("POST", "/repo.git/git-receive-pack", 200),
            ("POST", "/repo.git/git-upload-pack", 200),
            ("GET", "/private/repo.git/info/refs", 401),
            ("GET", "/moved/repo.git/info/refs", 301),
        ):
            if expected not in methods:
                return f"the server never saw {expected}: {methods}"
        authorized = [r for r in self.host_requests if r[3] and r[2] == 200]
        if not authorized:
            return "no request carried the right credentials"
        return None
