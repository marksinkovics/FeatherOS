import os
import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case, SkipCase
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "cmake-disk-v1"
DONE = "cmake-done"
CXX_FILES = {
    "CMakeLists.txt": """\
cmake_minimum_required(VERSION 3.20)
project(demo CXX)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/stamp.h
  COMMAND ${CMAKE_COMMAND} -E copy
          ${CMAKE_SOURCE_DIR}/stamp.h.in ${CMAKE_BINARY_DIR}/stamp.h
  DEPENDS ${CMAKE_SOURCE_DIR}/stamp.h.in)
add_library(greet STATIC greet.cpp ${CMAKE_BINARY_DIR}/stamp.h)
target_include_directories(greet PUBLIC
  ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
add_executable(app main.cpp)
target_link_libraries(app PRIVATE greet)
""",
    "stamp.h.in": "#define STAMP 40\n",
    "greet.h": "#include <string>\nstd::string Greeting(int n);\n",
    "greet.cpp": (
        '#include "greet.h"\n#include "stamp.h"\n'
        "std::string Greeting(int n)\n{\n"
        '    return "feather " + std::to_string(n + STAMP - 38);\n}\n'
    ),
    "main.cpp": (
        '#include <iostream>\n#include "greet.h"\n'
        "int main()\n{\n"
        '    std::cout << "cmake-app " << Greeting(40) << std::endl;\n'
        "    return 0;\n}\n"
    ),
}
C_FILES = {
    "CMakeLists.txt": """\
cmake_minimum_required(VERSION 3.20)
project(democ C)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/stamp.h
  COMMAND ${CMAKE_COMMAND} -E copy
          ${CMAKE_SOURCE_DIR}/stamp.h.in ${CMAKE_BINARY_DIR}/stamp.h
  DEPENDS ${CMAKE_SOURCE_DIR}/stamp.h.in)
add_library(util STATIC util.c ${CMAKE_BINARY_DIR}/stamp.h)
target_include_directories(util PUBLIC
  ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
add_executable(capp main.c)
target_link_libraries(capp PRIVATE util)
""",
    "stamp.h.in": "#define STAMP 40\n",
    "util.h": "int Add(int a, int b);\n",
    "util.c": (
        '#include "util.h"\n#include "stamp.h"\n'
        "int Add(int a, int b)\n{\n    return a + b + STAMP - 40;\n}\n"
    ),
    "main.c": (
        '#include <stdio.h>\n#include "util.h"\n'
        "int main(void)\n{\n"
        '    printf("cmake-capp %d\\n", Add(40, 2));\n'
        "    return 0;\n}\n"
    ),
}
SCRIPT = [
    "sleep 3",
    "cd /opt/work",
    "cmake --version",
    "echo seg-configure",
    "cmake -G Ninja -S . -B build",
    "echo seg-configure-end",
    "echo seg-build",
    "ninja -C build",
    "echo seg-build-end",
    "{binary}",
    "echo seg-again",
    "ninja -C build",
    "echo seg-again-end",
    f"echo {DONE}",
]


class CmakeBase(Case):
    timeout = 3600
    serial_input = True
    files = CXX_FILES
    binary = "./build/app"
    expect = "cmake-app feather 42"
    passed = ""

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "cmake.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name
            for name in (
                "cmake",
                "ninja",
                "clang",
                "ld.lld",
                "llvm-ar",
                "llvm-mc",
            )
        ]
        for tool in tools:
            if not tool.exists():
                raise SkipCase(
                    f"{tool} is missing: run ./build.sh --arch <arch> cmake, "
                    "ninja, clang, lld and llvm-tools first"
                )
        share = build_dir / "cmake-share"
        if not share.is_dir():
            raise SkipCase(f"{share} is missing: run ./build.sh cmake")
        self.staging = Path(tempfile.mkdtemp(prefix="cmake-staging-"))
        work = self.staging / "work"
        work.mkdir()
        for name, text in self.files.items():
            (work / name).write_text(text)
        shutil.copytree(share, self.staging / "share")
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=768,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
            dev_ux=self.args.arch,
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        if self.staging is not None:
            shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        override = os.environ.get("CMAKE_COMMANDS")
        if override:
            lines = ["sleep 3", "cd /opt/work", *override.split(";;")]
            lines.append(f"echo {DONE}")
            return Lines(("\n".join(lines) + "\n").encode())
        lines = [line.format(binary=self.binary) for line in SCRIPT]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Segment(self, text, start, end):
        begin = text.find(f"\n{start}\r")
        finish = text.find(f"\n{end}\r", begin + 1)
        if begin < 0 or finish < 0:
            return None
        return text[begin:finish]

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        problems = []
        if (
            re.search(r"^cmake version 3\.31\.12\r?$", text, re.MULTILINE)
            is None
        ):
            problems.append("version cmake version 3.31.12")
        configure = self.Segment(text, "seg-configure", "seg-configure-end")
        if configure is None:
            problems.append("the configure segment")
        else:
            if "Build files have been written to:" not in configure:
                problems.append("a finished configure")
        build = self.Segment(text, "seg-build", "seg-build-end")
        if build is None:
            problems.append("the build segment")
        elif "Linking" not in build:
            problems.append("a link step in the build")
        if self.expect not in text.split("seg-build-end", 1)[-1]:
            problems.append(f"the program output {self.expect!r}")
        again = self.Segment(text, "seg-again", "seg-again-end")
        if again is None:
            problems.append("the second ninja segment")
        elif "no work to do" not in again:
            problems.append("a second ninja with no work to do")
        for marker in (
            "CMake Error",
            "clang: error",
            "error:",
            "FAILED:",
            "ld.lld: error",
        ):
            if marker in text:
                problems.append(f"the session shows {marker!r}")
        if problems:
            return f"the session lacks {problems}{result.limit_note}"
        return None


class Cmake(CmakeBase):
    passed = (
        "cmake -G Ninja configured a C++ project with a library, an "
        "executable and a custom command, ninja built it and the program ran"
    )


class CmakeC(CmakeBase):
    files = C_FILES
    binary = "./build/capp"
    expect = "cmake-capp 42"
    passed = (
        "cmake -G Ninja configured a C project with a library, an "
        "executable and a custom command, ninja built it and the program ran"
    )
