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
VERSION = "make-disk-v1"
DONE = "make-done"
HEADER = "int Add(int a, int b);\nconst char *Word(void);\n"
MAIN_SOURCE = """#include <stdio.h>
#include "util.h"

int main(void)
{
    printf("make-prog %d %s\\n", Add(40, 2), Word());
    return 0;
}
"""
MATH_SOURCE = (
    '#include "util.h"\n\nint Add(int a, int b)\n{\n    return a + b;\n}\n'
)
TEXT_SOURCE = (
    '#include "util.h"\n\nconst char *Word(void)\n'
    '{\n    return "feather";\n}\n'
)
# Recipes are tab-indented; each recipe line is its own `sh -c`.
MAKEFILE = """\
CC := cc
CFLAGS := -O0
SRCS := $(sort $(wildcard *.c))
OBJS := $(patsubst %.c,%.o,$(SRCS))

prog: $(OBJS)
\t@echo LINK $@ from $^
\t$(CC) $^ -o $@

%.o: %.c util.h
\t@echo CC $< to $@
\t$(CC) $(CFLAGS) -c $< -o $@

clean:
\t$(RM) prog $(OBJS)

shelltest:
\t@x=$$(echo sub); test "$$x" = sub && echo SH-OK subst || echo SH-FAIL subst
\t@true && echo SH-OK and
\t@false || echo SH-OK or
\t@echo data > redir.txt; test -s redir.txt && echo SH-OK redirect
\t@mkdir -p sub && cd sub && echo SH-OK cd-and
\t@for i in 1 2 3; do printf "%s" $$i; done > loop.txt
\t@echo "SH-OK for $$(cat loop.txt)"
\t@if [ -f Makefile ]; then echo SH-OK test-bracket; fi
\t@test -f Makefile && echo SH-OK test
\t@export FOO=bar; sh -c 'test $$FOO = bar' && echo SH-OK export
\t@false; echo "SH-OK status $$?"
\t@echo "SH-OK pid $$$$"
\t@case abc in a*) echo SH-OK case;; esac
\t@printf 'one\\ntwo\\n' | while read l; do echo "SH-OK read $$l"; done

par: par1 par2

par1 par2:
\t@echo start $@; sleep 2; echo end $@

.PHONY: clean shelltest par par1 par2
"""
SCRIPT = [
    "sleep 3",
    "cd /opt/work",
    "make --version",
    "make shelltest",
    "make",
    "./prog",
    "make",
    "echo seg-touch",
    "touch text.c",
    "make",
    "echo seg-touch-end",
    "./prog",
    "make clean",
    "ls",
    "echo seg-par",
    "make -j2 par",
    "echo seg-par-end",
    "echo seg-jobs",
    "make -j2",
    "echo seg-jobs-end",
    "./prog",
    f"echo {DONE}",
]
SH_CHECKS = (
    "subst",
    "and",
    "or",
    "redirect",
    "cd-and",
    "for",
    "test-bracket",
    "test",
    "export",
    "status 1",
    "pid [0-9]+",
    "case",
    "read one",
    "read two",
)


class Make(Case):
    timeout = 1800
    serial_input = True
    passed = (
        "make built a three-file C program with cc from a Makefile, rebuilt "
        "only the touched file, ran recipes through sh and ran make -j2"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "make.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name
            for name in ("make", "clang", "ld.lld", "llvm-ar", "llvm-mc")
        ]
        for tool in tools:
            if not tool.exists():
                raise SkipCase(
                    f"{tool} is missing: run ./build.sh --arch <arch> make, "
                    "clang, lld and llvm-tools first"
                )
        self.staging = Path(tempfile.mkdtemp(prefix="make-staging-"))
        work = self.staging / "work"
        work.mkdir()
        (work / "util.h").write_text(HEADER)
        (work / "main.c").write_text(MAIN_SOURCE)
        (work / "math.c").write_text(MATH_SOURCE)
        (work / "text.c").write_text(TEXT_SOURCE)
        (work / "Makefile").write_text(MAKEFILE)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=384,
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
        # MAKE_COMMANDS (separated by ';;') replaces the commands, for looking
        # at a failure on the device.
        override = os.environ.get("MAKE_COMMANDS")
        if override:
            lines = ["sleep 3", "cd /opt/work", *override.split(";;")]
            lines.append(f"echo {DONE}")
            return Lines(("\n".join(lines) + "\n").encode())
        return Lines(("\n".join(SCRIPT) + "\n").encode())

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
        if re.search(r"^GNU Make 4\.4\.1\r?$", text, re.MULTILINE) is None:
            problems.append("version GNU Make 4.4.1")
        for check in SH_CHECKS:
            if re.search(rf"^SH-OK {check}\b", text, re.MULTILINE) is None:
                problems.append(f"recipe shell {check}")
        if "SH-FAIL" in text:
            problems.append("a SH-FAIL line")
        if text.count("make-prog 42 feather") < 3:
            problems.append("three runs of ./prog")
        if re.search(r"^LINK prog from ", text, re.MULTILINE) is None:
            problems.append("the first link")
        if "'prog' is up to date" not in text:
            problems.append("a second make with nothing to do")
        touched = self.Segment(text, "seg-touch", "seg-touch-end")
        if touched is None:
            problems.append("the touch segment")
        else:
            if "CC text.c to text.o" not in touched:
                problems.append("text.c rebuilt after touch")
            for name in ("main.c", "math.c"):
                if f"CC {name}" in touched:
                    problems.append(f"{name} rebuilt after touching text.c")
        parallel = self.Segment(text, "seg-par", "seg-par-end")
        if parallel is None:
            problems.append("the make -j2 par segment")
        elif not (
            0 <= parallel.find("start par2") < parallel.find("end par1")
        ):
            problems.append("make -j2 ran two recipes at once")
        jobs = self.Segment(text, "seg-jobs", "seg-jobs-end")
        if jobs is None:
            problems.append("the make -j2 segment")
        else:
            for name in ("main", "math", "text"):
                if f"CC {name}.c to {name}.o" not in jobs:
                    problems.append(f"make -j2 compiled {name}.c")
        for marker in ("clang: error", "error:", "make: ***", "ld.lld: error"):
            if marker in text:
                problems.append(f"the session shows {marker!r}")
        if problems:
            return f"the session lacks {problems}{result.limit_note}"
        return None
