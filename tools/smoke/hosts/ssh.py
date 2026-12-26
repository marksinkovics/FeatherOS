import getpass
import glob
import os
import shutil
import socket
import subprocess
import tarfile
import tempfile
import threading
import time
from pathlib import Path

from smoke.cases.base import SkipCase

REPO = Path(__file__).resolve().parents[3]
HOST_BUILD = REPO / "build" / "host-dropbear"
SSH_USER = getpass.getuser()
BUILD_LOCK = threading.Lock()


def BuildHostDropbear():
    """A host dropbear and dropbearkey from the pinned tarball in deps/, in
    build/host-dropbear: no sshd or Python package is needed on the host."""
    server = HOST_BUILD / "dropbear"
    keygen = HOST_BUILD / "dropbearkey"
    if server.is_file() and keygen.is_file():
        return server, keygen
    with BUILD_LOCK:
        return BuildLocked(server, keygen)


def BuildLocked(server, keygen):
    if server.is_file() and keygen.is_file():
        return server, keygen
    tarballs = sorted(glob.glob(str(REPO / "deps" / "dropbear-*.tar.bz2")))
    if not tarballs:
        raise SkipCase(
            "deps/dropbear-*.tar.bz2 is missing: run ./build.sh --arch <arch> "
            "dropbear"
        )
    HOST_BUILD.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"tmp-{os.getpid()}-", dir=HOST_BUILD))
    try:
        return BuildIn(work, tarballs[-1], server, keygen)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def BuildIn(work, tarball, server, keygen):
    with tarfile.open(tarball) as archive:
        archive.extractall(work / "unpack", filter="data")
    source = next((work / "unpack").iterdir())
    # A session's default PATH is /usr/bin:/bin; git needs the host's.
    (source / "localoptions.h").write_text(
        f'#define DEFAULT_PATH "{os.environ.get("PATH", "/usr/bin:/bin")}"\n'
    )
    try:
        subprocess.run(
            [
                "./configure",
                "--disable-zlib",
                "--disable-pam",
                "--disable-lastlog",
                "--disable-utmp",
                "--disable-utmpx",
                "--disable-wtmp",
                "--disable-wtmpx",
            ],
            cwd=source,
            check=True,
            capture_output=True,
        )
        subprocess.run(
            [
                "make",
                f"-j{os.cpu_count() or 4}",
                "PROGRAMS=dropbear dropbearkey",
            ],
            cwd=source,
            check=True,
            capture_output=True,
        )
    except (OSError, subprocess.CalledProcessError) as error:
        raise SkipCase(f"cannot build the host dropbear: {error}") from error
    for built, target in (
        (source / "dropbearkey", keygen),
        (source / "dropbear", server),
    ):
        staged = work / f"{target.name}.new"
        shutil.copy(built, staged)
        os.replace(staged, target)
    return server, keygen


def GenerateKey(keygen, path):
    """Writes an ed25519 key; returns [type, base64] of its public key."""
    output = subprocess.run(
        [str(keygen), "-t", "ed25519", "-f", str(path)],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    return next(
        line for line in output.splitlines() if line.startswith("ssh-ed25519 ")
    ).split(" ")[0:2]


class SshServer:
    """A dropbear server on 127.0.0.1 (the guest reaches it as 10.0.2.2) run
    as the invoking user, with a throwaway host key and no authorized key
    until the guest sends its own public key to key_port, which is how a key
    made on the device is trusted. wrong_host_key is the public key of a
    second key, for a known_hosts line that must make the guest refuse."""

    def __init__(self):
        server, keygen = BuildHostDropbear()
        self.directory = tempfile.mkdtemp(prefix="featheros-ssh-")
        os.chmod(self.directory, 0o700)
        self.authorized = os.path.join(self.directory, "auth")
        os.mkdir(self.authorized, 0o700)
        GenerateKey(keygen, Path(self.directory) / "host_key")
        self.wrong_host_key = " ".join(
            GenerateKey(keygen, Path(self.directory) / "other_key")
        )
        self.received = []
        self.key_listener = socket.socket()
        self.key_listener.bind(("127.0.0.1", 0))
        self.key_listener.listen(4)
        self.key_port = self.key_listener.getsockname()[1]
        threading.Thread(target=self.ReceiveKeys, daemon=True).start()
        probe = socket.socket()
        probe.bind(("127.0.0.1", 0))
        self.port = probe.getsockname()[1]
        probe.close()
        self.log = open(os.path.join(self.directory, "dropbear.log"), "w+")
        self.process = subprocess.Popen(
            [
                str(server),
                "-F",
                "-E",
                "-s",
                "-p",
                f"127.0.0.1:{self.port}",
                "-r",
                os.path.join(self.directory, "host_key"),
                "-D",
                self.authorized,
            ],
            stdout=self.log,
            stderr=subprocess.STDOUT,
        )
        deadline = time.time() + 10
        while time.time() < deadline:
            with socket.socket() as probe:
                if probe.connect_ex(("127.0.0.1", self.port)) == 0:
                    return
            time.sleep(0.1)
        self.Close()
        raise SkipCase("the host dropbear did not start")

    def ReceiveKeys(self):
        while True:
            try:
                connection, _ = self.key_listener.accept()
            except OSError:
                return
            with connection:
                connection.settimeout(30)
                data = b""
                try:
                    while b"\n" not in data:
                        chunk = connection.recv(4096)
                        if not chunk:
                            break
                        data += chunk
                except OSError:
                    pass
            line = data.decode("ascii", "replace").strip()
            if line.startswith("ssh-ed25519 "):
                path = os.path.join(self.authorized, "authorized_keys")
                with open(path, "a") as file:
                    file.write(line + "\n")
                os.chmod(path, 0o600)
                self.received.append(line)

    def KeyReceived(self):
        return bool(self.received)

    def Log(self):
        self.log.flush()
        self.log.seek(0)
        return self.log.read()

    def Close(self):
        self.key_listener.close()
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(10)
            except subprocess.TimeoutExpired:
                self.process.kill()
        self.log.close()
        shutil.rmtree(self.directory, ignore_errors=True)
