#!/usr/bin/env python3
"""The accounts of the test disk's root (docs/design/security.md 4.7).

The text follows src/user/auth: passwd and group lines of accounts.h, a
shadow hash of shadow.h. tests/unit/user/auth_test_disk_tests.cpp parses what
`--write` produces with those parsers.
"""

import argparse
import hashlib
from pathlib import Path

SECURITY_VERSION = 2
PASSWORD = "feather"
# Fixed, so the disk is reproducible; a low count keeps the login quick at -O0.
SALT = bytes(range(16))
ITERATIONS = 1000

PASSWD = (
    "root:x:0:0:System administrator:/:/system/shell",
    "_dhcp:x:10:10:DHCP client:/:",
    "_ntp:x:11:11:Time client:/:",
    "_httpd:x:12:12:Web server:/:",
    "_greeter:x:21:21:Greeter:/:",
    "feather:x:1000:1000:Feather User:/home/feather:/system/shell",
)
GROUP = (
    "root:x:0:",
    "_dhcp:x:10:",
    "_ntp:x:11:",
    "_httpd:x:12:",
    "_greeter:x:21:",
    "admin:x:100:feather",
    "feather:x:1000:",
)


def make_hash(password, salt=SALT, iterations=ITERATIONS):
    digest = hashlib.pbkdf2_hmac("sha256", password.encode(), salt, iterations)
    return f"$fp1${iterations}${salt.hex()}${digest.hex()}"


def shadow_lines():
    # uid 0 has no password: one becomes it by sudo (design 4.7).
    lines = ["root:*"]
    lines += [f"{name}:*" for name in ("_dhcp", "_ntp", "_httpd", "_greeter")]
    lines.append(f"feather:{make_hash(PASSWORD)}")
    return lines


# name under /etc -> (text, mode)
ETC_FILES = {
    "passwd": ("\n".join(PASSWD) + "\n", 0o644),
    "group": ("\n".join(GROUP) + "\n", 0o644),
    "shadow": ("\n".join(shadow_lines()) + "\n", 0o600),
    "security-version": (f"{SECURITY_VERSION}\n", 0o644),
}

HOME_USER = 1000
HOME_MODE = 0o755


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", type=Path, required=True, metavar="DIR")
    args = parser.parse_args()
    args.write.mkdir(parents=True, exist_ok=True)
    for name, (text, mode) in ETC_FILES.items():
        path = args.write / name
        path.write_text(text)
        path.chmod(mode)


if __name__ == "__main__":
    main()
