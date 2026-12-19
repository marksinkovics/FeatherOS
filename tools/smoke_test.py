#!/usr/bin/env python3

import argparse
import os
import shutil
import sys

from smoke import qemu, session
from smoke.boot import (
    APIC_MESSAGES,
    CALIBRATE_MESSAGES,
    MAX_CPU_PROTECTIONS,
    TIMER_RUN_MESSAGE,
)
from smoke.cases import AddArguments, Select
from smoke.cases.base import SkipCase
from smoke.cases.screen import DEFAULT_SCREEN, SCREEN_PATTERN


def main():
    parser = argparse.ArgumentParser(
        description="Boot FeatherOS in QEMU and check serial startup output."
    )
    parser.add_argument(
        "--arch", choices=("x86_64", "aarch64"), default="x86_64"
    )
    parser.add_argument(
        "--firmware",
        help="UEFI firmware image: required for AArch64, optional for x86-64 "
        "(OVMF instead of SeaBIOS)",
    )
    parser.add_argument("--disk", required=True, help="Raw virtio block image")
    parser.add_argument(
        "--disk-bus",
        choices=("virtio", "nvme", "nvme4k", "ahci"),
        default="virtio",
        help="How the disk is attached: virtio-blk, an NVMe namespace (512 "
        "or 4096-byte blocks) or an AHCI disk",
    )
    parser.add_argument(
        "--nic",
        choices=("virtio", "e1000e"),
        default="virtio",
        help="The network card: virtio-net or Intel e1000e (82574L)",
    )
    parser.add_argument(
        "--display-device",
        choices=("default", "virtio-gpu"),
        default="default",
        help="The display: VGA (x86-64) or ramfb (AArch64), or virtio-gpu",
    )
    parser.add_argument(
        "--build-dir", required=True, help="The build's folder, build/<arch>"
    )
    parser.add_argument(
        "--session-output",
        help="Where the whole session is saved; "
        "smoke-output.txt in the build folder by default",
    )
    parser.add_argument(
        "--cpu", help="QEMU CPU model; 'max' also requires its CPU protections"
    )
    parser.add_argument(
        "--keymap",
        choices=("us", "gb", "hu"),
        default="gb",
        help="The layout --expect-keymap types with (the kernel's keymap=)",
    )
    parser.add_argument(
        "--expect-apic",
        choices=tuple(APIC_MESSAGES),
        help="The kernel was given apic=x2apic: expect its log line for the "
        "mode entered (x2apic) or for a CPU without x2APIC (ignored)",
    )
    parser.add_argument(
        "--expect-calibrate",
        choices=tuple(CALIBRATE_MESSAGES),
        help="The kernel was given calibrate=: expect its log line for the "
        "source that served the LAPIC timer, or for a source that was absent",
    )
    parser.add_argument(
        "--screen",
        default=DEFAULT_SCREEN,
        metavar="WxH",
        help="The screen size the ISO was built with (SCREEN in build.sh)",
    )
    parser.add_argument(
        "--screen-requested",
        metavar="WxH",
        help="The size screen= asked for when the guest is expected to have "
        "another (SCREEN_GRANTED in build.sh)",
    )
    AddArguments(parser)
    parser.add_argument("iso", help="Path to the bootable FeatherOS ISO")
    args = parser.parse_args()
    if SCREEN_PATTERN.fullmatch(args.screen) is None:
        parser.error(f"--screen {args.screen!r} is not WIDTHxHEIGHT")
    if args.screen_requested is not None:
        if SCREEN_PATTERN.fullmatch(args.screen_requested) is None:
            parser.error(
                f"--screen-requested {args.screen_requested!r} is not "
                "WIDTHxHEIGHT"
            )
    case = Select(parser, args)

    qemu_name = (
        "qemu-system-aarch64"
        if args.arch == "aarch64"
        else "qemu-system-x86_64"
    )
    qemu_path = shutil.which(qemu_name)
    if qemu_path is None:
        print(f"ERROR: {qemu_name} was not found on PATH", file=sys.stderr)
        return 1
    if args.arch == "aarch64" and not args.firmware:
        print("ERROR: --firmware is required for AArch64", file=sys.stderr)
        return 1

    try:
        case.Start()
        result = session.Run(
            qemu.Command(qemu_path, args, case),
            case,
            args.arch,
            args.session_output
            or os.path.join(args.build_dir, "smoke-output.txt"),
        )
    except SkipCase as skip:
        print(f"SKIP: {skip}")
        return 0
    finally:
        case.Stop()

    serial_lines = [
        line for line in result.output.splitlines() if "KERN/" in line
    ]
    if serial_lines:
        print("\n".join(serial_lines))
    if (
        args.cpu == "max"
        and MAX_CPU_PROTECTIONS[args.arch] not in result.output
    ):
        print(
            "FAIL: kernel did not enable the protections of QEMU's max CPU",
            file=sys.stderr,
        )
        return 1
    if (
        args.expect_apic
        and APIC_MESSAGES[args.expect_apic] not in result.output
    ):
        print(
            f"FAIL: no '{APIC_MESSAGES[args.expect_apic]}' line",
            file=sys.stderr,
        )
        return 1
    if args.expect_calibrate:
        end = result.output.find(TIMER_RUN_MESSAGE)
        for line in CALIBRATE_MESSAGES[args.expect_calibrate]:
            position = result.output.find(line)
            if position < 0 or (end >= 0 and position > end):
                print(
                    f"FAIL: no '{line}' line before the end of the run",
                    file=sys.stderr,
                )
                return 1
    failure = case.Check(result)
    if failure is not None:
        print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print(f"PASS: {case.PassMessage(result)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
