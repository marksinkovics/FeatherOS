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

# A second uid 0 account with no password, only on the login smoke's disk:
# nothing but login's uid rule can refuse it, so the refusal shows that rule
# and not a hash.
SECOND_ROOT = "toor"


def etc_files_with_second_root():
    files = dict(ETC_FILES)
    passwd, mode = files["passwd"]
    files["passwd"] = (
        f"{SECOND_ROOT}:x:0:0:Second administrator:/:/system/shell\n" + passwd,
        mode,
    )
    shadow, mode = files["shadow"]
    files["shadow"] = (f"{SECOND_ROOT}:\n" + shadow, mode)
    return files


def etc_files_without_password():
    files = dict(ETC_FILES)
    _, mode = files["shadow"]
    lines = [*shadow_lines()[:-1], "feather:"]
    files["shadow"] = ("\n".join(lines) + "\n", mode)
    return files


HOME_USER = 1000
HOME_MODE = 0o755


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", type=Path, required=True, metavar="DIR")
    parser.add_argument("--second-root", action="store_true")
    args = parser.parse_args()
    args.write.mkdir(parents=True, exist_ok=True)
    files = etc_files_with_second_root() if args.second_root else ETC_FILES
    for name, (text, mode) in files.items():
        path = args.write / name
        path.write_text(text)
        path.chmod(mode)


if __name__ == "__main__":
    main()
