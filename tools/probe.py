#!/usr/bin/env python3
"""Runs one command on the FeatherOS machine whose probe is connected to
tools/probe_server.py, prints its output and exits with its status (255 when
the server or the probe could not run it).

    tools/probe.py "nicdbg stats"
    tools/probe.py -t 120 -w 60 "speedtest -t 20 http://192.168.18.11:8000/big"
"""

import argparse
import json
import socket
import sys

from probe_server import CONTROL_PATH, DEFAULT_TIMEOUT


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("command", help="a shell command line for the guest")
    parser.add_argument(
        "-t",
        "--timeout",
        type=int,
        default=DEFAULT_TIMEOUT,
        help="seconds before the guest kills it",
    )
    parser.add_argument(
        "-w",
        "--wait",
        type=float,
        default=0,
        help="seconds to wait for the probe to connect",
    )
    args = parser.parse_args()
    request = {
        "command": args.command,
        "timeout": args.timeout,
        "wait": args.wait,
    }
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.connect(CONTROL_PATH)
            client.sendall(json.dumps(request).encode() + b"\n")
            data = b""
            while not data.endswith(b"\n"):
                chunk = client.recv(65536)
                if not chunk:
                    break
                data += chunk
    except OSError as error:
        print(f"probe: no server at {CONTROL_PATH}: {error}", file=sys.stderr)
        return 255
    reply = json.loads(data)
    if "error" in reply:
        print(f"probe: {reply['error']}", file=sys.stderr)
        return 255
    sys.stdout.write(reply["output"])
    if reply["output"] and not reply["output"].endswith("\n"):
        sys.stdout.write("\n")
    print(f"[exit {reply['status']}]", file=sys.stderr)
    return reply["status"] & 0xFF if reply["status"] >= 0 else 255


if __name__ == "__main__":
    sys.exit(main())
