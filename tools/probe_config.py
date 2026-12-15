#!/usr/bin/env python3
"""Settings of a remote-probe image (docs/development/build.md,
"Remote probe").

probe_config.py secret <path>            write a new random secret (0600)
probe_config.py port                     print a free TCP port on 127.0.0.1
probe_config.py conf <path> <ipv4:port> <secret path>
                                         write system/probe.conf (0600)
probe_config.py check-absent <file>...   fail if a file holds a probe string
"""

import ipaddress
import os
import re
import secrets
import socket
import sys

# What only an image built with FEATHEROS_PROBE=ON carries.
PROBE_STRINGS = (b"probe_server", b"nicdbg", b"probe.conf")


def WritePrivate(path, text):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    if os.path.exists(path):
        os.remove(path)
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "w") as file:
        file.write(text)


def NewSecret(path):
    WritePrivate(path, secrets.token_hex(32) + "\n")


def FreePort():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def WriteConf(path, address, secret_path):
    match = re.fullmatch(r"(\d+\.\d+\.\d+\.\d+):(\d+)", address)
    if match is None or not 0 < int(match.group(2)) < 65536:
        raise SystemExit(
            f"probe_config: address must be <ipv4>:<port>, not {address!r}"
        )
    ipaddress.IPv4Address(match.group(1))
    with open(secret_path) as file:
        secret = file.read().strip()
    if re.fullmatch(r"[0-9a-fA-F]{64}", secret) is None:
        raise SystemExit(
            f"probe_config: {secret_path} must hold 64 hex digits"
        )
    WritePrivate(path, f"address={address}\nsecret={secret}\n")


def CheckAbsent(paths):
    found = []
    for path in paths:
        with open(path, "rb") as file:
            data = file.read()
        found += [
            f"{path}: {text.decode()}"
            for text in PROBE_STRINGS
            if text in data
        ]
    for line in found:
        print(
            f"probe_config: probe string in an image without the probe: {line}"
        )
    return 1 if found else 0


def Main(arguments):
    if len(arguments) == 2 and arguments[0] == "secret":
        NewSecret(arguments[1])
        return 0
    if arguments == ["port"]:
        print(FreePort())
        return 0
    if len(arguments) == 4 and arguments[0] == "conf":
        WriteConf(*arguments[1:])
        return 0
    if len(arguments) >= 2 and arguments[0] == "check-absent":
        return CheckAbsent(arguments[1:])
    print(__doc__.strip(), file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(Main(sys.argv[1:]))
