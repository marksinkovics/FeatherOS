"""build.ninja for a toolkit (window) app built on the device."""

from pathlib import Path

from smoke import ondevice_project as project

NAME = "sdk_gui"
TEMPLATE = project.ROOT / "tools/sdk/templates/gui/main.cpp"
FLAGS = "-Wall -Wextra -Werror -fno-asynchronous-unwind-tables"
LIBRARIES = (
    "/opt/lib/libfeatheros_user.a /opt/lib/libfeatheros_cxx.a "
    "/opt/lib/libfeatheros_c.a"
)

MANIFEST = """\
# Written by tools/smoke/ondevice_toolkit.py.
ninja_required_version = 1.10

rule cxx
  command = withpages {compile_pages} {clangxx} {common} $
    -DARCH_{arch} {flags} {opt} $
    -fno-exceptions -fno-rtti -MD -MF $out.d -c $in -o $out
  description = CXX $out
  depfile = $out.d
  deps = gcc

rule link
  command = withpages {link_pages} {lld} @$out.rsp
  description = LINK $out
  rspfile = $out.rsp
  rspfile_content = {link_flags} -o $out /opt/lib/crt0.o $in {libraries}

build main.o: cxx main.cpp
build {name}_dev: link main.o
default {name}_dev
"""


def Manifest(arch, opt, compile_pages, link_pages):
    return MANIFEST.format(
        clangxx=project.CLANGXX,
        lld=project.LLD,
        common=project.COMMON.format(work=project.WORK).replace(" -O0", ""),
        arch=arch,
        flags=FLAGS,
        opt=opt,
        link_flags=project.LINK_FLAGS,
        libraries=LIBRARIES,
        compile_pages=compile_pages,
        link_pages=link_pages,
        name=NAME,
    )


def Populate(work, arch, opt, compile_pages, link_pages):
    work = Path(work)
    (work / "main.cpp").write_text(
        TEMPLATE.read_text().replace("@NAME@", NAME)
    )
    (work / "build.ninja").write_text(
        Manifest(arch, opt, compile_pages, link_pages)
    )
