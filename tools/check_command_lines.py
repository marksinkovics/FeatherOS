#!/usr/bin/env python3
"""The kernel command line and Limine's quiet, as build.sh writes them for
every matrix case and for an interactive run: only the splash's own cases and
an interactive iso, run, debug or all carry boot=splash and quiet (M38 I2,
T13), so no other test's boot differs from what it was before the splash."""

import os
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)

import matrix  # noqa: E402

# The splash test parts that boot verbose: the panic screen needs no splash.
VERBOSE_PARTS = (
    "panic_early",
    "panic_late",
    "panic_tty2",
    "panic_fb",
    "panic_modes",
    "panic_two",
)


def Written(action, arch, build_type, settings):
    environment = matrix.Environment(arch, build_type, settings)
    result = subprocess.run(
        ["bash", matrix.BUILD_SCRIPT, action],
        cwd=matrix.REPO_ROOT,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(f"{action} {settings}: {result.stderr.strip()}")
    lines = dict(line.split(": ", 1) for line in result.stdout.splitlines())
    return lines["cmdline"], lines["quiet"]


def Splashes(command_line):
    return any(word.startswith("boot=") for word in command_line.split())


def Expect(failures, what, action, arch, settings, splash):
    command_line, quiet = Written(action, arch, "Debug", settings)
    if Splashes(command_line) != splash:
        failures.append(f"{what}: kernel command line '{command_line}'")
    if (quiet == "yes") != splash:
        failures.append(f"{what}: quiet is {quiet}")
    if splash and "boot=splash" not in command_line.split():
        failures.append(f"{what}: no boot=splash in '{command_line}'")


def main():
    failures = []
    for case in matrix.CASES:
        splash = (
            case.settings.get("SPLASH_TEST") == matrix.ON
            and case.settings.get("SPLASH_PART") not in VERBOSE_PARTS
        )
        Expect(
            failures,
            case.name,
            "command-line-smoke",
            case.arch,
            case.settings,
            splash,
        )
    # Outside the matrix: an interactive run plays the splash, any run that
    # asks for a test does not, whatever value its toggle has.
    for arch in ("x86_64", "aarch64"):
        Expect(failures, f"{arch} iso", "command-line", arch, {}, True)
        Expect(
            failures,
            f"{arch} iso, SPLASH=OFF",
            "command-line",
            arch,
            {"SPLASH": "OFF"},
            False,
        )
        Expect(
            failures,
            f"{arch} smoke, SPLASH=ON",
            "command-line-smoke",
            arch,
            {"SPLASH": "ON"},
            True,
        )
        for settings in (
            {"POWER_TEST": "reboot"},
            {"POWER_TEST": "shutdown"},
            {"POWER_TEST": "race"},
            {"PIXELS_TEST": matrix.ON},
            {"SHELL_TEST": "1"},
            {"ROOT_TEST": matrix.ON, "KERNEL_ROOT": "vda6"},
        ):
            Expect(
                failures,
                f"{arch} iso with {settings}",
                "command-line",
                arch,
                settings,
                False,
            )
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print(
        f"{len(matrix.CASES)} matrix cases and the interactive runs have the "
        "expected kernel command lines"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
