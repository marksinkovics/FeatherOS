import subprocess
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[2]


def BuildDisk(
    image,
    version,
    programs=(),
    tools_dir=None,
    staging=None,
    size_mib=None,
    sdk_dir=None,
    clang_headers=None,
    swift_embedded_module=None,
    swift_toolchain=None,
    swift_triple=None,
    swift_full_dir=None,
    sdk_toolkit=False,
    strip_tool=None,
    swift_cxx=False,
    user_sdk=False,
    dev_ux=None,
    ssh_dir=None,
):
    command = [
        sys.executable,
        str(TOOLS / "create_toolchain_disk.py"),
        str(image),
    ]
    if size_mib is not None:
        command += ["--size-mib", str(size_mib)]
    if tools_dir is not None:
        command += ["--tools-dir", str(tools_dir)]
    if staging is not None:
        command += ["--staging", str(staging)]
    if sdk_dir is not None:
        command += ["--sdk-dir", str(sdk_dir)]
    if clang_headers is not None:
        command += ["--clang-headers", str(clang_headers)]
    if swift_embedded_module is not None:
        command += ["--swift-embedded-module", str(swift_embedded_module)]
    if swift_toolchain is not None:
        command += ["--swift-toolchain", str(swift_toolchain)]
    if swift_full_dir is not None:
        command += ["--swift-full-dir", str(swift_full_dir)]
    if sdk_toolkit:
        command.append("--sdk-toolkit")
    if strip_tool is not None:
        command += ["--strip-tool", str(strip_tool)]
    if swift_cxx:
        command += ["--swift-cxx"]
    if user_sdk:
        command += ["--user-sdk"]
    if dev_ux is not None:
        command += ["--dev-ux", dev_ux]
    if ssh_dir is not None:
        command += ["--ssh-dir", str(ssh_dir)]
    if swift_triple is not None:
        command += ["--swift-triple", swift_triple]
    for program in programs:
        command += ["--program", str(program)]
    command += ["--version", version]
    subprocess.run(command, check=True)


def QemuArguments(image):
    return [
        "-drive",
        f"if=none,id=toolchain_disk,file={image},format=raw",
        "-device",
        "nvme,serial=feather-tools,drive=toolchain_disk",
    ]
