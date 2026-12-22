import subprocess
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[2]


def BuildDisk(
    image, version, programs=(), tools_dir=None, staging=None, size_mib=None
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
