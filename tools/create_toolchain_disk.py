#!/usr/bin/env python3
"""Builds the toolchain disk (docs/plans/r3-writable-system-disk.md): a GPT
with one ext4 partition labelled FEATHERTOOLS that FeatherOS mounts at /opt."""

import argparse
import atexit
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import create_test_disk

LABEL = "FEATHERTOOLS"
SECTOR_SIZE = create_test_disk.SECTOR_SIZE
FIRST_SECTOR = 2048
PARTITION_GUID = create_test_disk.uuid.UUID(
    "6F2D7E52-3C8E-4D4B-9A51-7A0E5B1C2D0C"
)
VOLUME_UUID = "6f2d7e52-3c8e-4d4b-9a51-7a0e5b1c2d0b"
DIRECTORIES = ("bin", "lib", "sysroot", "work", "work/tmp")
WRITABLE_DIRECTORIES = ("work", "work/tmp")
DIRECTORY_MODE = 0o040755
WRITABLE_DIRECTORY_MODE = 0o041777
FILE_MODE = 0o100644
PROGRAM_MODE = 0o100755
BLOCK_SIZE = 4096
MINIMUM_MIB = 16
DEFAULT_MIB = 1024
BINUTILS = (
    "llvm-nm",
    "llvm-objdump",
    "llvm-objcopy",
    "llvm-size",
    "llvm-readobj",
    "llvm-symbolizer",
    "llvm-cxxfilt",
)
LLVM_TOOLS = ("ld.lld", "llvm-ar", "llvm-mc", "clang", *BINUTILS)
# These tools pick their mode from the name they are started as, so each alias
# is a symlink beside the binary (the toolrun table names the alias).
TOOL_ALIASES = (
    ("llvm-ar", "llvm-ranlib"),
    ("llvm-objcopy", "llvm-strip"),
    ("llvm-readobj", "llvm-readelf"),
    ("llvm-symbolizer", "llvm-addr2line"),
    ("git-remote-https", "git-remote-http"),
)
# The ssh contract (docs/plans/d7-ssh.md): an implementation's files go to
# /opt/lib/ssh/<impl>/ and its two shims become /opt/bin/ssh and
# /opt/bin/ssh-keygen. A new implementation adds one entry here: (files of
# --ssh-dir that stay in the implementation's directory, shim for ssh, shim
# for ssh-keygen).
SSH_IMPLS = {
    "dropbear": (
        ("dbclient", "dropbearkey"),
        "ssh-dropbear",
        "ssh-keygen-dropbear",
    )
}
SDK_LIBRARIES = (
    "libfeatheros_c.a",
    "libfeatheros_cxx.a",
    "libfeatheros_eh.a",
    "libz.a",
    "crt0.o",
    "linker.ld",
)
CLANG_VERSION = "21"
# What `--dev-ux` writes (docs/plans/dev-ux.md): /opt/dev holds one link per
# tool to /bin/toolrun, which raises the page limit a plain spawn would not
# give (name, pages, program). Only tools on the volume get an entry.
DEV_UX_TOOLS = (
    ("clang", 65536, "/opt/bin/clang"),
    ("cc", 65536, "/opt/bin/clang"),
    ("clang++", 65536, "/opt/bin/clang++"),
    ("c++", 65536, "/opt/bin/clang++"),
    ("ld.lld", 98304, "/opt/bin/ld.lld"),
    ("ld", 98304, "/opt/bin/ld.lld"),
    ("llvm-ar", 65536, "/opt/bin/llvm-ar"),
    ("ar", 65536, "/opt/bin/llvm-ar"),
    ("llvm-mc", 65536, "/opt/bin/llvm-mc"),
    ("llvm-nm", 65536, "/opt/bin/llvm-nm"),
    ("nm", 65536, "/opt/bin/llvm-nm"),
    ("llvm-objdump", 65536, "/opt/bin/llvm-objdump"),
    ("objdump", 65536, "/opt/bin/llvm-objdump"),
    ("llvm-objcopy", 65536, "/opt/bin/llvm-objcopy"),
    ("objcopy", 65536, "/opt/bin/llvm-objcopy"),
    ("llvm-strip", 65536, "/opt/bin/llvm-strip"),
    ("strip", 65536, "/opt/bin/llvm-strip"),
    ("llvm-ranlib", 65536, "/opt/bin/llvm-ranlib"),
    ("ranlib", 65536, "/opt/bin/llvm-ranlib"),
    ("llvm-size", 65536, "/opt/bin/llvm-size"),
    ("size", 65536, "/opt/bin/llvm-size"),
    ("llvm-readobj", 65536, "/opt/bin/llvm-readobj"),
    ("readobj", 65536, "/opt/bin/llvm-readobj"),
    ("llvm-readelf", 65536, "/opt/bin/llvm-readelf"),
    ("readelf", 65536, "/opt/bin/llvm-readelf"),
    ("llvm-symbolizer", 65536, "/opt/bin/llvm-symbolizer"),
    ("symbolizer", 65536, "/opt/bin/llvm-symbolizer"),
    ("llvm-addr2line", 65536, "/opt/bin/llvm-addr2line"),
    ("addr2line", 65536, "/opt/bin/llvm-addr2line"),
    ("llvm-cxxfilt", 65536, "/opt/bin/llvm-cxxfilt"),
    ("c++filt", 65536, "/opt/bin/llvm-cxxfilt"),
    ("cxxfilt", 65536, "/opt/bin/llvm-cxxfilt"),
    ("ninja", 65536, "/opt/bin/ninja"),
    ("cmake", 32768, "/opt/bin/cmake"),
    ("swift-frontend", 98304, "/opt/bin/swift-frontend"),
    ("clangd", 32768, "/opt/bin/clangd"),
)
DEV_UX_TARGET = {
    "x86_64": "--target=x86_64-unknown-none-elf\n-mno-red-zone\n",
    "aarch64": (
        "--target=aarch64-unknown-none-elf\n-mcpu=generic\n-march=armv8-a\n"
        "-mno-outline-atomics\n-mcmodel=small\n"
    ),
}
# The "none" targets link through the driver's gcc job; -ccc-gcc-name makes
# that /bin/ldshim, which runs ld.lld. -nostdlib turns off gcc's own crt and
# library guesses: crt0 and the libraries are linker inputs here, which lld
# resolves in any order. The -Wl options only matter when linking, so the
# compile-only warning is turned off.
DEV_UX_COMMON = """-O1
-fpie
-fno-stack-protector
-fno-builtin
-isystem /opt/include
-Wno-unused-command-line-argument
-nostdlib
-ccc-gcc-name ldshim
-T /opt/lib/linker.ld
-Wl,--mmap-output-file
-Wl,-pie
-Wl,--no-dynamic-linker
-Wl,-z,text
-Wl,--eh-frame-hdr
-Wl,-e,_start
-Wl,--build-id=none
-Wl,-z,max-page-size=0x1000
-Wl,--no-dependent-libraries
-Wl,/opt/lib/crt0.o
"""
DEV_UX_C_LIBRARIES = "-Wl,/opt/lib/libfeatheros_c.a\n"
DEV_UX_CXX = """-std=c++20
-fexceptions
-frtti
-nostdinc++
-isystem /opt/include/c++
"""
# The freestanding headers a C program needs; the rest of clang's Headers
# directory is intrinsics for the host's CPU (megabytes).
RESOURCE_HEADERS = (
    "__float_*.h",
    "__stdarg_*.h",
    "__stddef_*.h",
    "float.h",
    "inttypes.h",
    "iso646.h",
    "limits.h",
    "stdalign.h",
    "stdarg.h",
    "stdatomic.h",
    "stdbool.h",
    "stddef.h",
    "stdint.h",
    "stdnoreturn.h",
    "varargs.h",
)
TOOLS_MARGIN_MIB = 16
SWIFT_FULL_MODULES = (
    "Swift",
    "SwiftOnoneSupport",
    "_Concurrency",
    "_RegexParser",
    "_StringProcessing",
    "RegexBuilder",
)
SWIFT_FULL_LINK_INPUTS = (
    "Swift.o",
    "SwiftOnoneSupport.o",
    "objects/runtime/stdlib_public_runtime_SwiftRT-ELF-WASM.o",
    "libfeatheros_swift_full_concurrency.a",
    "libfeatheros_swift_full_string_processing.a",
    "libfeatheros_swift_runtime.a",
)
SWIFT_CXX_MODULES = ("Cxx", "CxxStdlib")
SWIFT_CXX_LINK_INPUTS = (
    "libfeatheros_swift_full_cxx.a",
    "libfeatheros_swift_full_cxx_stdlib.a",
)
SWIFT_CXX_SHIMS = (
    "libcxxshim.h",
    "libcxxshim.modulemap",
    "libcxxstdlibshim.h",
)
LIBCXX_MODULE_MAP = (
    Path(__file__).resolve().parents[1] / "src/libcxx/swift/module.modulemap"
)
SWIFT_LIBC_MODULE_MAP = Path(__file__).resolve().parents[1] / "src/libc/swift"


def parse_arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument(
        "--size-mib",
        type=int,
        help=f"default {DEFAULT_MIB}, or more when --tools-dir needs it",
    )
    parser.add_argument(
        "--staging",
        type=Path,
        help="a tree copied into the volume (bin, lib, sysroot)",
    )
    parser.add_argument(
        "--program",
        type=Path,
        action="append",
        default=[],
        help="a file copied to /bin, mode 0755 (for tests)",
    )
    parser.add_argument(
        "--tools-dir",
        type=Path,
        default=None,
        help="a directory with ld.lld, llvm-ar and llvm-mc (any subset) "
        "copied to /bin, mode 0755",
    )
    parser.add_argument(
        "--sdk-dir",
        type=Path,
        default=None,
        help="an SDK folder (make_sdk.py): include/c goes to /include, "
        "include/c++ to /include/c++, the libraries, crt0.o and linker.ld "
        "to /lib",
    )
    parser.add_argument(
        "--sdk-toolkit",
        action="store_true",
        help="also carry the desktop toolkit of --sdk-dir: include/user to "
        "/include/user and lib/libfeatheros_user.a to /lib, with its debug "
        "sections removed by --strip-tool when given (113 MB to 37 MB)",
    )
    parser.add_argument(
        "--strip-tool",
        type=Path,
        default=None,
        help="a binutils strip for the SDK's architecture",
    )
    parser.add_argument(
        "--clang-headers",
        type=Path,
        default=None,
        help="clang's lib/Headers directory: the freestanding headers go to "
        f"/lib/clang/{CLANG_VERSION}/include (clang's resource directory)",
    )
    parser.add_argument(
        "--swift-embedded-module",
        type=Path,
        default=None,
        help="the directory with the Embedded Swift.swiftmodule (the "
        "standard library built from source): its .swiftmodule file for "
        "--swift-triple goes to /lib/swift/embedded, the freestanding clang "
        "headers (--clang-headers) to /lib/swift/clang/include, the "
        "FeatherLibC module map to /swift",
    )
    parser.add_argument(
        "--swift-toolchain",
        type=Path,
        default=None,
        help="a swift.org toolchain's usr directory: lib/swift/shims goes to "
        "/lib/swift/shims, libswiftUnicodeDataTables.a to /lib",
    )
    parser.add_argument(
        "--swift-full-dir",
        type=Path,
        default=None,
        help="build/<arch>/src/user/swift_runtime: the full-Swift modules go "
        "to /lib/swift/full and the objects and archives a full-Swift link "
        "needs to /lib/swift-full",
    )
    parser.add_argument(
        "--swift-cxx",
        action="store_true",
        help="with --swift-full-dir and --swift-toolchain: the Cxx and "
        "CxxStdlib modules and archives, the toolchain's libcxx shims and the "
        "libc++ module map for C++ interoperability (/swift-cxx)",
    )
    parser.add_argument(
        "--user-sdk",
        action="store_true",
        help="with --sdk-dir: the toolkit headers (include/user) to "
        "/include/user and libfeatheros_user.a to /lib",
    )
    parser.add_argument(
        "--dev-ux",
        choices=("x86_64", "aarch64"),
        default=None,
        help="the daily-use layout for that architecture: /dev links that run "
        "the tools under their page limits, clang.cfg and clang++.cfg that "
        "make `cc hello.c -o hello` compile and link",
    )
    parser.add_argument(
        "--work-owner",
        type=int,
        default=0,
        help="the uid and gid that own everything staged under work/ (the "
        "desktop user, 1000, to edit it)",
    )
    parser.add_argument(
        "--toolrun-path",
        default="/bin/toolrun",
        help="where the base image has toolrun (/system/toolrun on the "
        "stick's RAM root)",
    )
    parser.add_argument("--swift-triple", default=None)
    parser.add_argument(
        "--ssh-dir",
        type=Path,
        help="directory with the files of the ssh implementation (SSH_IMPLS)",
    )
    parser.add_argument(
        "--ssh-impl",
        default=os.environ.get("SSH_IMPL", "dropbear"),
        choices=sorted(SSH_IMPLS),
        help="the ssh implementation behind /opt/bin/ssh (default $SSH_IMPL "
        "or dropbear)",
    )
    parser.add_argument(
        "--volume-only",
        action="store_true",
        help="write only the ext4 volume, for a partition made elsewhere",
    )
    parser.add_argument("--version", default="test")
    arguments = parser.parse_args()
    arguments.tools = find_tools(arguments.tools_dir)
    arguments.extra = find_extra(arguments)
    needed = needed_mib(arguments.tools, arguments.extra)
    if arguments.size_mib is None:
        arguments.size_mib = max(DEFAULT_MIB, needed)
    elif arguments.size_mib < max(MINIMUM_MIB, needed):
        sys.exit(
            f"create_toolchain_disk.py: --size-mib {arguments.size_mib} is "
            f"too small, at least {max(MINIMUM_MIB, needed)} MiB"
        )
    return arguments


def find_tools(directory):
    if directory is None:
        return []
    directory = Path(directory)
    if not directory.is_dir():
        sys.exit(f"create_toolchain_disk.py: {directory} is not a directory")
    return [
        directory / name for name in LLVM_TOOLS if (directory / name).is_file()
    ]


def find_extra(arguments):
    """(source, path under the volume) of the SDK and the clang headers."""
    extra = []
    sdk = arguments.sdk_dir
    if sdk is not None:
        include = Path(sdk) / "include" / "c"
        if not include.is_dir():
            sys.exit(f"create_toolchain_disk.py: {include} is not a directory")
        for path in sorted(include.rglob("*")):
            if path.is_file():
                extra.append(
                    (path, Path("include") / path.relative_to(include))
                )
        cxx = Path(sdk) / "include" / "c++"
        for path in sorted(cxx.rglob("*")) if cxx.is_dir() else ():
            if path.is_file():
                extra.append(
                    (path, Path("include/c++") / path.relative_to(cxx))
                )
        if arguments.user_sdk:
            user = Path(sdk) / "include" / "user"
            for path in sorted(user.rglob("*")):
                if path.is_file():
                    extra.append(
                        (path, Path("include/user") / path.relative_to(user))
                    )
            extra.append(
                (
                    Path(sdk) / "lib" / "libfeatheros_user.a",
                    Path("lib/libfeatheros_user.a"),
                )
            )
        for name in SDK_LIBRARIES:
            path = Path(sdk) / "lib" / name
            if path.is_file():
                extra.append((path, Path("lib") / name))
    if arguments.sdk_toolkit:
        extra += find_toolkit(arguments)
    headers = arguments.clang_headers
    if headers is not None:
        if not Path(headers).is_dir():
            sys.exit(f"create_toolchain_disk.py: {headers} is not a directory")
        target = Path("lib/clang") / CLANG_VERSION / "include"
        for pattern in RESOURCE_HEADERS:
            for path in sorted(Path(headers).glob(pattern)):
                extra.append((path, target / path.name))
    extra += find_swift_extra(arguments)
    extra += find_ssh_extra(arguments)
    return extra


def find_toolkit(arguments):
    if arguments.sdk_dir is None:
        sys.exit("create_toolchain_disk.py: --sdk-toolkit needs --sdk-dir")
    sdk = Path(arguments.sdk_dir)
    headers = sdk / "include" / "user"
    extra = [
        (path, Path("include/user") / path.relative_to(headers))
        for path in sorted(headers.rglob("*"))
        if path.is_file()
    ]
    library = sdk / "lib" / "libfeatheros_user.a"
    if not library.is_file():
        sys.exit(f"create_toolchain_disk.py: {library} is missing")
    if arguments.strip_tool is not None:
        scratch = tempfile.mkdtemp(prefix="toolkit-lib-")
        atexit.register(shutil.rmtree, scratch, ignore_errors=True)
        copy = Path(scratch) / library.name
        shutil.copyfile(library, copy)
        subprocess.run(
            [str(arguments.strip_tool), "--strip-debug", str(copy)], check=True
        )
        library = copy
    extra.append((library, Path("lib/libfeatheros_user.a")))
    return extra


def find_swift_extra(arguments):
    """The Embedded Swift compile and link files, see l4-swift-s1.md."""
    extra = []
    module = arguments.swift_embedded_module
    if module is not None:
        triple = arguments.swift_triple
        source = Path(module) / "Swift.swiftmodule" / f"{triple}.swiftmodule"
        if not source.is_file():
            sys.exit(f"create_toolchain_disk.py: {source} is missing")
        extra.append(
            (
                source,
                Path("lib/swift/embedded/Swift.swiftmodule") / source.name,
            )
        )
        extra.append(
            (
                SWIFT_LIBC_MODULE_MAP / "module.modulemap",
                Path("swift/module.modulemap"),
            )
        )
        headers = arguments.clang_headers
        if headers is not None:
            for pattern in RESOURCE_HEADERS:
                for path in sorted(Path(headers).glob(pattern)):
                    extra.append(
                        (path, Path("lib/swift/clang/include") / path.name)
                    )
    full = arguments.swift_full_dir
    if full is not None:
        modules = SWIFT_FULL_MODULES
        link_inputs = SWIFT_FULL_LINK_INPUTS
        if arguments.swift_cxx:
            modules += SWIFT_CXX_MODULES
            link_inputs += SWIFT_CXX_LINK_INPUTS
        for name in modules:
            source = (
                Path(full)
                / "module"
                / f"{name}.swiftmodule"
                / f"{arguments.swift_triple}.swiftmodule"
            )
            extra.append(
                (
                    source,
                    Path("lib/swift/full")
                    / f"{name}.swiftmodule"
                    / source.name,
                )
            )
        for name in link_inputs:
            extra.append(
                (Path(full) / name, Path("lib/swift-full") / Path(name).name)
            )
    toolchain = arguments.swift_toolchain
    if toolchain is not None:
        shims = Path(toolchain) / "lib/swift/shims"
        for path in sorted(shims.rglob("*")):
            if path.is_file():
                extra.append(
                    (path, Path("lib/swift/shims") / path.relative_to(shims))
                )
        tables = (
            Path(toolchain)
            / "lib/swift/embedded"
            / arguments.swift_triple
            / "libswiftUnicodeDataTables.a"
        )
        if tables.is_file():
            extra.append((tables, Path("lib") / tables.name))
        if arguments.swift_cxx:
            for name in SWIFT_CXX_SHIMS:
                extra.append(
                    (
                        Path(toolchain) / "lib/swift/embedded" / name,
                        Path("lib/swift/embedded") / name,
                    )
                )
    return extra


def find_ssh_extra(arguments):
    if arguments.ssh_dir is None:
        return []
    files, ssh, keygen = SSH_IMPLS[arguments.ssh_impl]
    directory = Path(arguments.ssh_dir)
    extra = [
        (directory / name, Path("lib/ssh") / arguments.ssh_impl / name)
        for name in files
    ]
    extra.append((directory / ssh, Path("bin/ssh")))
    extra.append((directory / keygen, Path("bin/ssh-keygen")))
    for path, _ in extra:
        if not path.is_file():
            sys.exit(f"create_toolchain_disk.py: {path} is missing")
    return extra


def needed_mib(tools, extra=()):
    """Each file once, plus ext4 overhead (and a block per small file) and a
    margin."""
    total = sum(tool.stat().st_size for tool in tools)
    total += sum(max(path.stat().st_size, BLOCK_SIZE) for path, _ in extra)
    if not tools and not extra:
        return 0
    return -(-total * 5 // 4 // (1024 * 1024)) + TOOLS_MARGIN_MIB


def build_tree(source, arguments):
    for directory in DIRECTORIES:
        (source / directory).mkdir(parents=True, exist_ok=True)
    if arguments.staging is not None:
        shutil.copytree(arguments.staging, source, dirs_exist_ok=True)
    for program in [*arguments.tools, *arguments.program]:
        target = source / "bin" / program.name
        shutil.copyfile(program, target)
        target.chmod(0o755)
        if program.name == "clang":
            (source / "bin" / "clang++").symlink_to("clang")
    for original, alias in TOOL_ALIASES:
        if (source / "bin" / original).exists():
            (source / "bin" / alias).symlink_to(original)
    for path, name in arguments.extra:
        target = source / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)
        executable = name.parts[0] == "bin" or name.parts[:2] == ("lib", "ssh")
        target.chmod(0o755 if executable else 0o644)
    if arguments.dev_ux is not None:
        write_dev_ux(source, arguments.dev_ux, arguments.toolrun_path)
    if arguments.swift_cxx:
        # The std module's headers sit at /include/c++ here, not next to it.
        target = source / "swift-cxx" / "module.modulemap"
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(
            LIBCXX_MODULE_MAP.read_text().replace(
                '"../include/', '"../include/c++/'
            )
        )
    (source / "VERSION").write_text(arguments.version + "\n")
    for path in [source, *source.rglob("*")]:
        os.utime(
            path,
            (create_test_disk.EXT2_TIME, create_test_disk.EXT2_TIME),
            follow_symlinks=False,
        )


def write_dev_ux(source, arch, toolrun="/bin/toolrun"):
    present = []
    for name, pages, program in DEV_UX_TOOLS:
        if (source / Path(program).relative_to("/opt")).exists():
            present.append((name, pages, program))
    directory = source / "dev"
    directory.mkdir(exist_ok=True)
    (directory / "toolrun.conf").write_text(
        "".join(
            f"{name} {pages} {program}\n" for name, pages, program in present
        )
    )
    for name, _, _ in present:
        (directory / name).symlink_to(toolrun)
    libraries = DEV_UX_C_LIBRARIES
    cxx_libraries = DEV_UX_C_LIBRARIES
    if (source / "lib/libfeatheros_cxx.a").exists():
        cxx_libraries = "-Wl,/opt/lib/libfeatheros_cxx.a\n" + cxx_libraries
    if (source / "lib/libfeatheros_eh.a").exists():
        cxx_libraries = "-Wl,/opt/lib/libfeatheros_eh.a\n" + cxx_libraries
    base = DEV_UX_TARGET[arch] + DEV_UX_COMMON
    bin_dir = source / "bin"
    bin_dir.mkdir(exist_ok=True)
    (bin_dir / "clang.cfg").write_text(base + libraries)
    (bin_dir / "clang++.cfg").write_text(base + DEV_UX_CXX + cxx_libraries)


def tree_modes(source):
    """Full i_mode values for every entry: -d copies the host's owners and
    modes."""
    modes = {}
    for path in sorted(source.rglob("*")):
        name = path.relative_to(source).as_posix()
        if path.is_symlink():
            modes[name] = 0o120777
        elif path.is_dir():
            writable = name in WRITABLE_DIRECTORIES
            modes[name] = (
                WRITABLE_DIRECTORY_MODE if writable else DIRECTORY_MODE
            )
        elif os.access(path, os.X_OK):
            modes[name] = PROGRAM_MODE
        else:
            modes[name] = FILE_MODE
    return modes


def main():
    arguments = parse_arguments()
    environment = dict(
        os.environ, E2FSPROGS_FAKE_TIME=str(create_test_disk.EXT2_TIME)
    )
    mke2fs = create_test_disk.find_mke2fs()
    image = arguments.image
    disk_sectors = arguments.size_mib * 1024 * 1024 // SECTOR_SIZE
    volume_sectors = (
        disk_sectors
        if arguments.volume_only
        else disk_sectors - 2 * FIRST_SECTOR
    )
    with tempfile.TemporaryDirectory() as work:
        source = Path(work) / "tree"
        source.mkdir()
        volume = Path(work) / "volume.img"
        build_tree(source, arguments)
        modes = tree_modes(source)
        create_test_disk.run_mke2fs(
            mke2fs,
            ("-t", "ext4", "-b", str(BLOCK_SIZE), "-I", "256"),
            LABEL,
            VOLUME_UUID,
            source,
            volume,
            volume_sectors,
            environment,
            size_suffix="k",
        )
        links = {name for name, mode in modes.items() if mode == 0o120777}
        create_test_disk.set_owners(
            create_test_disk.find_debugfs(mke2fs),
            volume,
            modes,
            links,
            lambda name: (
                (arguments.work_owner,) * 2
                if name.startswith("work/")
                else (0, 0)
            ),
            environment,
            modes,
        )
        image.unlink(missing_ok=True)
        if arguments.volume_only:
            shutil.copyfile(volume, image)
            return
        with image.open("wb") as disk_file:
            disk_file.truncate(disk_sectors * SECTOR_SIZE)
        create_test_disk.copy_volume(volume, image, FIRST_SECTOR)
    with image.open("r+b") as disk_file:
        create_test_disk.write_gpt(
            disk_file,
            (
                (
                    create_test_disk.LINUX_FILESYSTEM_TYPE,
                    PARTITION_GUID,
                    FIRST_SECTOR,
                    FIRST_SECTOR + volume_sectors - 1,
                    LABEL,
                ),
            ),
            disk_sectors=disk_sectors,
        )


if __name__ == "__main__":
    main()
