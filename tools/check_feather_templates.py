#!/usr/bin/env python3
"""Checks `feather new` for every template against a stand-in SDK: the files
exist, no @placeholder@ is left, feather.conf names the SDK version, and a
missing SDK is a clear error. Needs no build."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

FEATHER = Path(__file__).resolve().parent / "feather"
SOURCE = {"c": "main.c", "cpp": "main.cpp", "gui": "main.cpp"}
VERSION = "featheros-sdk x86_64 test-1"


def run(directory, environment, *arguments):
    return subprocess.run(
        [sys.executable, str(FEATHER), *arguments],
        cwd=directory,
        env=environment,
        capture_output=True,
        text=True,
    )


def main():
    errors = []
    with tempfile.TemporaryDirectory(prefix="feather-check-") as scratch:
        root = Path(scratch)
        sdk = root / "sdk"
        (sdk / "x86_64" / "cmake").mkdir(parents=True)
        (sdk / "x86_64" / "cmake" / "featheros-toolchain.cmake").write_text("")
        (sdk / "x86_64" / "VERSION").write_text(VERSION + "\n")
        environment = dict(os.environ, FEATHEROS_SDK=str(sdk))
        for template, main_file in SOURCE.items():
            name = f"p_{template}"
            result = run(
                root, environment, "new", name, "--template", template
            )
            if result.returncode != 0:
                errors.append(f"{template}: new failed: {result.stderr}")
                continue
            project = root / name
            for file in (main_file, "CMakeLists.txt", "feather.conf"):
                text = (
                    (project / file).read_text()
                    if (project / file).is_file()
                    else None
                )
                if text is None:
                    errors.append(f"{template}: {file} missing")
                elif "@" in text and file != main_file:
                    errors.append(f"{template}: {file} has a placeholder")
                elif "@NAME@" in text or "@MAIN@" in text:
                    errors.append(f"{template}: {file} has a placeholder")
            config = (project / "feather.conf").read_text()
            if (
                f"sdk={VERSION}" not in config
                or f"template={template}" not in config
            ):
                errors.append(
                    f"{template}: feather.conf lacks sdk or template"
                )
            if "expect=" not in config:
                errors.append(f"{template}: feather.conf has no expect=")
        result = run(
            root,
            dict(environment, FEATHEROS_SDK=str(root / "none")),
            "new",
            "q",
        )
        if result.returncode == 0 or "no SDK for x86_64" not in result.stderr:
            errors.append("a missing SDK is not reported")
        if (root / "q").exists():
            errors.append("a missing SDK still created the project")
        result = run(root, environment, "new", "p_c")
        if result.returncode == 0:
            errors.append("an existing folder was overwritten")
    for error in errors:
        print(f"check_feather_templates: {error}", file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
