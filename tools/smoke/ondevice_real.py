"""build.ninja for src/user programs built on the device."""

import re
import shutil
from pathlib import Path

from smoke import ondevice_project as project

USER = project.ROOT / "src/user"
CMAKE = USER / "CMakeLists.txt"
# The support-library sources each program links, as featheros_user_support
# lists them (checked against CMakeLists.txt by Support()).
PROGRAMS = {
    "wc": ("text_tools.cpp", "command_line.cpp"),
    "calc": ("calculator.cpp", "command_line.cpp"),
    "cppbench": ("command_line.cpp",),
}
HEADERS = ("command_line.h", "text_tools.h", "calculator.h")
FLAGS = "-Wall -Wextra -Werror -fno-asynchronous-unwind-tables"

HEADER = """\
# Written by tools/smoke/ondevice_real.py.
ninja_required_version = 1.10

rule cxx
  command = withpages {compile_pages} {clangxx} {common} {flags} {opt} $
    -fno-exceptions -fno-rtti -MD -MF $out.d -c $in -o $out
  description = CXX $out
  depfile = $out.d
  deps = gcc

rule link
  command = withpages {link_pages} {lld} @$out.rsp
  description = LINK $out
  rspfile = $out.rsp
  rspfile_content = {link_flags} -o $out /opt/lib/crt0.o $in {libraries}

"""


def Support():
    text = CMAKE.read_text()
    block = text[text.index("add_library(featheros_user_support") :]
    block = block[: block.index("\n)")]
    listed = set(re.findall(r"^\s+(\S+\.cpp)$", block, re.MULTILINE))
    for sources in PROGRAMS.values():
        for source in sources:
            if source not in listed:
                raise SystemExit(f"{source} is not in featheros_user_support")
    return listed


def ProgramSource(name):
    entries = re.search(
        r"set\(FEATHEROS_PROGRAMS(.*?)\n\)", CMAKE.read_text(), re.DOTALL
    ).group(1)
    for entry in entries.split():
        program, _, source = entry.partition(":")
        if program == name:
            return f"{source}.cpp"
    raise SystemExit(f"{name} is not in FEATHEROS_PROGRAMS")


def Sources(names):
    result = []
    for name in names:
        result += [ProgramSource(name), *PROGRAMS[name]]
    return list(dict.fromkeys(result))


def Manifest(names, opt, compile_pages, link_pages):
    Support()
    text = HEADER.format(
        clangxx=project.CLANGXX,
        lld=project.LLD,
        common=project.COMMON.format(work=project.WORK).replace(" -O0", ""),
        flags=FLAGS,
        opt=opt,
        link_flags=project.LINK_FLAGS,
        libraries=project.LIBRARIES,
        compile_pages=compile_pages,
        link_pages=link_pages,
    )
    for source in Sources(names):
        text += f"build {Path(source).stem}.o: cxx {source}\n"
    for name in names:
        objects = " ".join(
            f"{Path(s).stem}.o" for s in (ProgramSource(name), *PROGRAMS[name])
        )
        text += f"build {name}_dev: link {objects}\n"
    text += "default " + " ".join(f"{n}_dev" for n in names) + "\n"
    return text


def Populate(work, names, opt, compile_pages, link_pages):
    for source in (*Sources(names), *HEADERS):
        shutil.copyfile(USER / source, work / source)
    (work / "build.ninja").write_text(
        Manifest(names, opt, compile_pages, link_pages)
    )
