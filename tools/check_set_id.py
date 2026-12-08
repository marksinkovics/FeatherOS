#!/usr/bin/env python3
"""Fails on any set-user-ID or set-group-ID bit but the three programs'
(docs/design/security.md 5.9), in the initramfs archive and in the test disk's
root volume. build.sh runs it after writing each."""

import argparse
import subprocess
import sys
import tarfile
from pathlib import Path

from create_test_disk import ROOT_START, SECTOR_SIZE, find_debugfs, find_mke2fs

SET_ID_BITS = 0o6000
SET_USER_ID_MODE = 0o4755
PROGRAMS = ("sudo", "su", "passwd")
ARCHIVE_PROGRAMS = {f"system/{name}" for name in PROGRAMS}
# The disk's directories hold plain copies: a /bin program would come before
# /system's in PATH.
IMAGE_DIRECTORIES = ("/bin", "/sbin")


def check_archive(archive):
    errors = []
    found = set()
    with tarfile.open(archive) as tar:
        for member in tar.getmembers():
            name = member.name.lstrip("./")
            if name in ARCHIVE_PROGRAMS:
                found.add(name)
                if member.mode & 0o7777 != SET_USER_ID_MODE:
                    errors.append(
                        f"{name}: mode {member.mode & 0o7777:o}, "
                        f"wanted {SET_USER_ID_MODE:o}"
                    )
            elif member.mode & SET_ID_BITS:
                errors.append(
                    f"{name}: set-id bits ({member.mode & 0o7777:o})"
                )
    for name in sorted(ARCHIVE_PROGRAMS - found):
        errors.append(f"{name}: missing from the archive")
    return errors


def debugfs_list(debugfs, volume, directory):
    """(inode mode, name) of each entry, as `ls -p` prints them."""
    result = subprocess.run(
        [debugfs, "-R", f"ls -p {directory}", volume],
        capture_output=True,
        text=True,
        check=False,
    )
    entries = []
    for line in result.stdout.splitlines():
        fields = line.split("/")
        if len(fields) < 6 or not fields[2]:
            continue
        entries.append((int(fields[2], 8), fields[5]))
    if result.returncode != 0 or not entries:
        sys.exit(
            f"check_set_id.py: debugfs could not list {directory}: "
            f"{result.stderr.strip()}"
        )
    return entries


def check_volume(debugfs, volume, directory, errors):
    for mode, name in debugfs_list(debugfs, volume, directory):
        if name in (".", ".."):
            continue
        path = f"{directory.rstrip('/')}/{name}"
        if mode & 0o170000 == 0o040000:
            check_volume(debugfs, volume, path, errors)
        elif mode & SET_ID_BITS:
            errors.append(f"{path}: set-id bits ({mode & 0o7777:o})")
        elif directory in IMAGE_DIRECTORIES and name in PROGRAMS:
            errors.append(f"{path}: shadows /system/{name} in PATH")


def check_image(image):
    debugfs = find_debugfs(find_mke2fs())
    volume = f"{image}?offset={ROOT_START * SECTOR_SIZE}"
    errors = []
    check_volume(debugfs, volume, "/", errors)
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--image", type=Path)
    arguments = parser.parse_args()
    if arguments.archive is None and arguments.image is None:
        parser.error("give --archive, --image or both")
    errors = []
    if arguments.archive is not None:
        errors += [
            f"{arguments.archive}: {e}"
            for e in check_archive(arguments.archive)
        ]
    if arguments.image is not None:
        errors += [
            f"{arguments.image}: {e}" for e in check_image(arguments.image)
        ]
    if errors:
        sys.exit("check_set_id.py:\n  " + "\n  ".join(errors))


if __name__ == "__main__":
    main()
