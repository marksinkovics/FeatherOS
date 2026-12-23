"""The project ninja builds on the device (plans/d5-ondevice-build.md)."""

import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "tests/ondevice"
SOURCES = (
    "geom.h",
    "parse.h",
    "vec.cpp",
    "shape.cpp",
    "parse.cpp",
    "area_main.cpp",
    "parse_main.cpp",
)
WORK = "/opt/work"
CLANGXX = "/opt/bin/clang++"
LLD = "/opt/bin/ld.lld"
AR = "/opt/bin/llvm-ar"
COMMON = (
    "-std=c++20 -O0 -fno-builtin -fpie -fno-stack-protector "
    "-isystem /opt/include -I {work}"
)
LINK_FLAGS = (
    "--mmap-output-file -pie --no-dynamic-linker -z text "
    "-T /opt/lib/linker.ld -e _start --build-id=none "
    "-z max-page-size=0x1000 --no-dependent-libraries"
)
LIBRARIES = "/opt/lib/libfeatheros_cxx.a /opt/lib/libfeatheros_c.a"
EH_LIBRARIES = "/opt/lib/libfeatheros_eh.a " + LIBRARIES

MANIFEST = """\
# Written by tools/smoke/ondevice_project.py.
ninja_required_version = 1.10

rule cxx
  command = withpages {compile_pages} {clangxx} {common} $eh $
    -MD -MF $out.d -c $in -o $out
  description = CXX $out
  depfile = $out.d
  deps = gcc

rule ar
  command = {ar} rcs $out $in
  description = AR $out

rule link
  command = withpages {link_pages} {lld} @$out.rsp
  description = LINK $out
  rspfile = $out.rsp
  rspfile_content = {link_flags} -o $out /opt/lib/crt0.o $in $libs

noeh = -fno-exceptions -fno-rtti
eh = -fexceptions -frtti

build vec.o: cxx vec.cpp
  eh = $noeh
build shape.o: cxx shape.cpp
  eh = $noeh
build area_main.o: cxx area_main.cpp
  eh = $noeh
build parse.o: cxx parse.cpp
build parse_main.o: cxx parse_main.cpp
build libgeom.a: ar vec.o shape.o
build area_main: link area_main.o libgeom.a
  libs = {libraries}
build parse_main: link parse_main.o parse.o libgeom.a
  libs = {eh_libraries}
default area_main parse_main
"""


def Manifest(compile_pages, link_pages):
    return MANIFEST.format(
        clangxx=CLANGXX,
        lld=LLD,
        ar=AR,
        common=COMMON.format(work=WORK),
        link_flags=LINK_FLAGS,
        libraries=LIBRARIES,
        eh_libraries=EH_LIBRARIES,
        compile_pages=compile_pages,
        link_pages=link_pages,
    )


def Populate(work, compile_pages, link_pages):
    for name in SOURCES:
        shutil.copyfile(PROJECT / name, work / name)
    (work / "build.ninja").write_text(Manifest(compile_pages, link_pages))
