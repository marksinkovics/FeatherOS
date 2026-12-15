#!/usr/bin/env python3
"""Holds the connection of one FeatherOS `probe` and runs commands on it for
tools/probe.py, which talks to this server over a unix socket in build/probe/.

    tools/probe_server.py --listen 192.168.18.11:8765

The secret both ends share is build/probe/secret (64 hex digits, made on first
use, mode 0600, never committed); tools/make_usb_stick.sh with PROBE=ip:port
writes a new one and bakes it into the stick. The listening socket binds the
given LAN address only.
Wire format: src/user/probe_protocol.h."""

import argparse
import hashlib
import hmac
import json
import os
import secrets
import socket
import struct
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROBE_DIR = os.path.join(ROOT, "build", "probe")
SECRET_PATH = os.path.join(PROBE_DIR, "secret")
CONTROL_PATH = os.path.join(PROBE_DIR, "control.sock")
NONCE_SIZE = 32
MAC_SIZE = 32
MAXIMUM_COMMAND = 4096
MAXIMUM_OUTPUT = 64 * 1024
PING_SECONDS = 30
DEFAULT_TIMEOUT = 60


def LoadSecret(path=SECRET_PATH):
    """The shared secret's 32 bytes, made the first time."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if not os.path.exists(path):
        descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(descriptor, "w") as file:
            file.write(secrets.token_hex(32) + "\n")
    with open(path) as file:
        text = file.read().strip()
    if len(text) != 64:
        raise SystemExit(f"probe_server: {path} must hold 64 hex digits")
    return bytes.fromhex(text)


def ReceiveExactly(connection, length):
    data = b""
    while len(data) < length:
        chunk = connection.recv(length - len(data))
        if not chunk:
            raise ConnectionError("the probe closed the connection")
        data += chunk
    return data


def ReceiveFrame(connection):
    (length,) = struct.unpack(">I", ReceiveExactly(connection, 4))
    if length == 0 or length > 13 + MAXIMUM_OUTPUT + MAC_SIZE:
        raise ConnectionError(f"frame of {length} bytes")
    return ReceiveExactly(connection, length)


def SendFrame(connection, payload):
    connection.sendall(struct.pack(">I", len(payload)) + payload)


class ProbeServer:
    """Accepts probe connections on (host, port), keeping the newest; Run sends
    one command over it and returns (status, output)."""

    def __init__(self, host, port, secret, log=None):
        self.secret = secret
        self.log = log or (lambda text: None)
        self.lock = threading.Lock()
        self.changed = threading.Condition(self.lock)
        self.connection = None
        self.nonce = None
        self.sequence = 0
        self.busy = threading.Lock()
        self.listener = socket.create_server((host, port))
        self.port = self.listener.getsockname()[1]
        threading.Thread(target=self.Accept, daemon=True).start()
        threading.Thread(target=self.Ping, daemon=True).start()

    def Accept(self):
        while True:
            try:
                connection, peer = self.listener.accept()
            except OSError:
                return
            try:
                connection.settimeout(15)
                hello = ReceiveFrame(connection)
                if len(hello) != 1 + NONCE_SIZE or hello[0:1] != b"H":
                    raise ConnectionError("no hello")
            except (OSError, ConnectionError) as error:
                self.log(f"probe_server: {peer[0]} refused: {error}")
                connection.close()
                continue
            connection.settimeout(None)
            with self.lock:
                if self.connection is not None:
                    self.connection.close()
                self.connection = connection
                self.nonce = hello[1:]
                self.sequence = 0
                self.changed.notify_all()
            self.log(f"probe_server: probe connected from {peer[0]}")

    def Ping(self):
        while True:
            time.sleep(PING_SECONDS)
            if not self.busy.acquire(blocking=False):
                continue
            try:
                with self.lock:
                    connection = self.connection
                if connection is not None:
                    try:
                        SendFrame(connection, b"P")
                    except OSError:
                        self.Drop(connection)
            finally:
                self.busy.release()

    def Drop(self, connection):
        with self.lock:
            if self.connection is connection:
                self.connection = None
        connection.close()

    def Connected(self):
        with self.lock:
            return self.connection is not None

    def WaitConnected(self, seconds):
        deadline = time.monotonic() + seconds
        with self.lock:
            while self.connection is None:
                left = deadline - time.monotonic()
                if left <= 0:
                    return False
                self.changed.wait(left)
        return True

    def Mac(self, nonce, data):
        return hmac.new(self.secret, nonce + data, hashlib.sha256).digest()

    def Run(self, command, timeout=DEFAULT_TIMEOUT, wait=0):
        """(status, output bytes); raises ConnectionError when no probe is
        connected or the connection fails."""
        text = command.encode()
        if len(text) > MAXIMUM_COMMAND or b"\0" in text:
            raise ValueError("a command is at most 4096 bytes, without NUL")
        if wait and not self.WaitConnected(wait):
            raise ConnectionError("no probe connected")
        with self.busy:
            with self.lock:
                connection, nonce = self.connection, self.nonce
                if connection is None:
                    raise ConnectionError("no probe connected")
                self.sequence += 1
                sequence = self.sequence
            frame = b"C" + struct.pack(">QI", sequence, timeout) + text
            try:
                connection.settimeout(timeout + 15)
                SendFrame(connection, frame + self.Mac(nonce, frame))
                result = ReceiveFrame(connection)
                connection.settimeout(None)
            except (OSError, ConnectionError) as error:
                self.Drop(connection)
                raise ConnectionError(f"lost the probe: {error}") from error
            body, mac = result[:-MAC_SIZE], result[-MAC_SIZE:]
            if (
                len(result) < 13 + MAC_SIZE
                or body[0:1] != b"R"
                or not hmac.compare_digest(mac, self.Mac(nonce, body))
            ):
                self.Drop(connection)
                raise ConnectionError("the result's mac is wrong")
            got_sequence, status = struct.unpack(">Qi", body[1:13])
            if got_sequence != sequence:
                self.Drop(connection)
                raise ConnectionError("the result answers another command")
            return status, body[13:]

    def Close(self):
        self.listener.close()
        with self.lock:
            if self.connection is not None:
                self.connection.close()
                self.connection = None


def ServeControl(server, path=CONTROL_PATH):
    """One JSON request per local connection: command, timeout, wait."""
    if os.path.exists(path):
        os.unlink(path)
    control = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    old_mask = os.umask(0o077)
    try:
        control.bind(path)
    finally:
        os.umask(old_mask)
    control.listen()

    def Handle(client):
        with client:
            try:
                data = b""
                while not data.endswith(b"\n"):
                    chunk = client.recv(65536)
                    if not chunk:
                        break
                    data += chunk
                request = json.loads(data)
                status, output = server.Run(
                    request["command"],
                    int(request.get("timeout", DEFAULT_TIMEOUT)),
                    float(request.get("wait", 0)),
                )
                reply = {
                    "status": status,
                    "output": output.decode("utf-8", "replace"),
                }
            except Exception as error:  # noqa: BLE001 - reported to the client
                reply = {"error": str(error)}
            client.sendall(json.dumps(reply).encode() + b"\n")

    while True:
        client, _ = control.accept()
        threading.Thread(target=Handle, args=(client,), daemon=True).start()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--listen",
        required=True,
        help="the LAN address and port, such as 192.168.18.11:8765",
    )
    args = parser.parse_args()
    host, _, port = args.listen.rpartition(":")
    if host in ("", "0.0.0.0", "::", "[::]") or not port.isdigit():
        raise SystemExit(
            "probe_server: --listen needs one address, not a wildcard, "
            "and a port"
        )
    server = ProbeServer(
        host, int(port), LoadSecret(), log=lambda text: print(text, flush=True)
    )
    print(
        f"probe_server: listening on {host}:{server.port}; "
        f"control {CONTROL_PATH}",
        flush=True,
    )
    try:
        ServeControl(server)
    except KeyboardInterrupt:
        pass
    finally:
        server.Close()
        if os.path.exists(CONTROL_PATH):
            os.unlink(CONTROL_PATH)
    return 0


if __name__ == "__main__":
    sys.exit(main())
