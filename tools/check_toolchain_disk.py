#!/usr/bin/env python3
"""Checks create_toolchain_disk.py with dummy LLVM tools: the volume lists
them in /bin, a volume that is too small is refused, and without --tools-dir
/bin stays empty."""

import subprocess
import sys
import tempfile
from pathlib import Path

import create_test_disk
import create_toolchain_disk

TOOLS = Path(__file__).resolve().parent
SCRIPT = TOOLS / "create_toolchain_disk.py"
MIB = 1024 * 1024


def build(image, *extra):
    return subprocess.run(
        [sys.executable, str(SCRIPT), str(image), "--volume-only", *extra],
        capture_output=True,
        text=True,
        check=False,
    )


def listing(image, path):
    debugfs = create_test_disk.find_debugfs(create_test_disk.find_mke2fs())
    out = subprocess.run(
        [debugfs, "-R", f"ls -l {path}", str(image)],
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    return out


def main():
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        tools = work / "tools"
        tools.mkdir()
        for name in create_toolchain_disk.LLVM_TOOLS:
            (tools / name).write_bytes(b"\x7fELF" + name.encode() * 4096)
        (tools / "unrelated").write_bytes(b"x")

        image = work / "tools.img"
        result = build(image, "--size-mib", "32", "--tools-dir", str(tools))
        assert result.returncode == 0, result.stderr
        out = listing(image, "/bin")
        for name in create_toolchain_disk.LLVM_TOOLS:
            assert name in out, f"{name} missing from /bin:\n{out}"
        assert "unrelated" not in out, out
        assert "100755" in out, out

        sdk = work / "sdk"
        (sdk / "include/c/sys").mkdir(parents=True)
        (sdk / "include/c/stdio.h").write_text("/* stdio */\n")
        (sdk / "include/c/sys/types.h").write_text("/* types */\n")
        (sdk / "lib").mkdir()
        for name in create_toolchain_disk.SDK_LIBRARIES:
            (sdk / "lib" / name).write_bytes(b"x")
        headers = work / "Headers"
        headers.mkdir()
        for name in ("stddef.h", "__stddef_size_t.h", "immintrin.h"):
            (headers / name).write_text("/* h */\n")
        withsdk = work / "sdk.img"
        result = build(
            withsdk,
            "--size-mib",
            "32",
            "--sdk-dir",
            str(sdk),
            "--clang-headers",
            str(headers),
        )
        assert result.returncode == 0, result.stderr
        assert "stdio.h" in listing(withsdk, "/include"), "stdio.h"
        assert "types.h" in listing(withsdk, "/include/sys"), "types.h"
        assert "crt0.o" in listing(withsdk, "/lib"), "crt0.o"
        out = listing(withsdk, "/lib/clang/21/include")
        assert "stddef.h" in out and "__stddef_size_t.h" in out, out
        assert "immintrin.h" not in out, out

        empty = work / "empty.img"
        assert build(empty, "--size-mib", "32").returncode == 0
        out = listing(empty, "/bin")
        for name in create_toolchain_disk.LLVM_TOOLS:
            assert name not in out, out

        with (tools / "ld.lld").open("r+b") as big:
            big.truncate(40 * MIB)
        refused = build(
            work / "small.img", "--size-mib", "32", "--tools-dir", str(tools)
        )
        assert refused.returncode != 0 and "too small" in refused.stderr
        grown = build(work / "grown.img", "--tools-dir", str(tools))
        assert grown.returncode == 0, grown.stderr
        assert (work / "grown.img").stat().st_size >= 40 * MIB * 5 // 4
    print("check_toolchain_disk: ok")


if __name__ == "__main__":
    main()
