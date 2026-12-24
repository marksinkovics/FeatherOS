import os
import re
import shutil
import tempfile
from datetime import datetime
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case, SkipCase
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "parallel-build-disk-v1"
DONE = "parallel-done"
MODULES = 8
JOBS = 4
# PARALLEL_BUILD_DEFINE replaces the quoted define, to time a tree whose
# spawn path cannot carry a quote.
DEFINE = os.environ.get("PARALLEL_BUILD_DEFINE", '-DNAME=\\"parallel\\"')

MODULE = """\
#include <stdio.h>
#include <string.h>
#include "mod.h"

static const char *const words[] = {{"alpha", "beta", "gamma", "delta", "pi"}};
static const int table[] = {{3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3}};

static int Mix(int value, int round)
{{
    int total = value;
    for (int index = 0; index < 64; ++index)
    {{
        total += table[(index + round) % 16] * (index + {n});
        total ^= (total << 3) + (total >> 2);
    }}
    return total;
}}

int Mod{n}(int x)
{{
    char text[64];
    int sum = Mix(x, {n});
    for (int index = 0; index < 5; ++index)
    {{
        snprintf(text, sizeof(text), "%s-%d", words[index], sum);
        sum += (int)strlen(text) * (index + 1);
    }}
    return sum & 0xffff;
}}
"""
MAIN = """\
#include <stdio.h>
#include "mod.h"
#ifndef NAME
#define NAME "none"
#endif

int main(void)
{
    int total = 0;
%s
    printf("parallel-prog %%s %%d\\n", NAME, total);
    return 0;
}
"""
HEADER = "".join(f"int Mod{n}(int x);\n" for n in range(MODULES))
NPROC = """\
#include <stdio.h>
#include <unistd.h>

int main(void)
{
    printf("parallel-cpus %ld\\n", sysconf(_SC_NPROCESSORS_ONLN));
    return 0;
}
"""
QUOTE = """\
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

int main(void)
{
    int status = system(
        "echo quote-system \\"a b\\" 'c d' \\\\\\"q\\\\\\" back\\\\\\\\slash");
    printf("quote-system-status %d\\n", status);
    FILE *pipe = popen("echo quote-popen \\"x y\\"", "r");
    char line[128] = "";
    if (pipe != NULL)
    {
        if (fgets(line, sizeof(line), pipe) == NULL)
            line[0] = '\\0';
        pclose(pipe);
    }
    printf("%s", line);
    char *const arguments[] = {"echo", "quote-spawn", "a\\"b", "c\\\\d",
                               "e f", NULL};
    pid_t pid;
    if (posix_spawnp(&pid, "echo", NULL, NULL, arguments, environ) != 0)
    {
        puts("quote-spawn-failed");
        return 1;
    }
    int wait_status = 0;
    waitpid(pid, &wait_status, 0);
    printf("quote-spawn-status %d\\n", wait_status);
    return 0;
}
"""


def Makefile():
    return (
        f"CC := cc\nCFLAGS := -O0 {DEFINE}\n"
        "SRCS := $(sort $(wildcard *.c))\n"
        "OBJS := $(patsubst %.c,%.o,$(filter-out nproc.c quote.c,$(SRCS)))\n\n"
        "prog: $(OBJS)\n\t@echo LINK $@\n\t$(CC) $^ -o $@\n\n"
        "%.o: %.c mod.h\n\t@echo CC $<\n\t$(CC) $(CFLAGS) -c $< -o $@\n\n"
        "clean:\n\t$(RM) prog $(OBJS)\n\n.PHONY: clean\n"
    )


def Manifest():
    names = [f"mod{n}" for n in range(MODULES)]
    lines = [
        "rule cc",
        f"  command = cc -O0 {DEFINE} -c $in -o $out",
        "  description = CC $in",
        "rule link",
        "  command = cc $in -o $out",
        "  description = LINK $out",
    ]
    for name in ["main", *names]:
        lines.append(f"build {name}.o: cc {name}.c | mod.h")
    objects = " ".join(f"{name}.o" for name in sorted([*names, "main"]))
    lines.append(f"build prog: link {objects}")
    lines.append("default prog")
    return "\n".join(lines) + "\n"


def Sources():
    files = {"mod.h": HEADER, "nproc.c": NPROC, "quote.c": QUOTE}
    calls = "\n".join(f"    total += Mod{n}({n + 1});" for n in range(MODULES))
    files["main.c"] = MAIN % calls
    for n in range(MODULES):
        files[f"mod{n}.c"] = MODULE.format(n=n)
    files["Makefile"] = Makefile()
    files["build.ninja"] = Manifest()
    return files


def Build(label, tool, jobs, clean):
    return [
        f"echo seg-{label}",
        "date",
        f"{tool} -j{jobs}",
        "date",
        f"echo seg-{label}-end",
        f"cp prog prog.{label}",
        "./prog",
        clean,
    ]


SCRIPT = [
    "sleep 3",
    "cd /opt/work",
    "cc nproc.c -o nproc",
    "./nproc",
    "cc quote.c -o quote",
    "./quote",
    *Build("make-j1", "make", 1, "make clean"),
    *Build("make-j4", "make", JOBS, "make clean"),
    *Build("ninja-j1", "ninja", 1, "ninja -t clean"),
    *Build("ninja-j4", "ninja", JOBS, "ninja -t clean"),
    "echo seg-cmp",
    "cmp prog.make-j1 prog.make-j4",
    "cmp prog.make-j1 prog.ninja-j1",
    "cmp prog.make-j1 prog.ninja-j4",
    "echo seg-cmp-end",
    f"echo {DONE}",
]


class ParallelBuild(Case):
    timeout = 3600
    serial_input = True
    passed = ""

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "parallel_build.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name
            for name in (
                "make",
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
                    f"{tool} is missing: run ./build.sh --arch <arch> make, "
                    "ninja, clang, lld and llvm-tools first"
                )
        self.staging = Path(tempfile.mkdtemp(prefix="parallel-staging-"))
        work = self.staging / "work"
        work.mkdir()
        for name, text in Sources().items():
            (work / name).write_text(text)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=512,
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
        override = os.environ.get("PARALLEL_BUILD_COMMANDS")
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

    def Seconds(self, segment):
        stamps = re.findall(
            r"^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) ", segment, re.MULTILINE
        )
        if len(stamps) != 2:
            return None
        first, last = (
            datetime.strptime(stamp, "%Y-%m-%d %H:%M:%S") for stamp in stamps
        )
        return (last - first).total_seconds()

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        problems = []
        cpus = re.search(r"^parallel-cpus (\d+)", text, re.MULTILINE)
        if cpus is None or int(cpus.group(1)) < 2:
            problems.append("two or more CPUs in sysconf")
        for line in (
            r"quote-system a b c d \"q\" back\\slash",
            r"quote-popen x y",
            r"quote-spawn a\"b c\\d e f",
        ):
            if re.search(rf"^{line}\r?$", text, re.MULTILINE) is None:
                problems.append(f"the quote line {line}")
        for status in ("quote-system-status 0", "quote-spawn-status 0"):
            if status not in text:
                problems.append(status)
        times = {}
        for label in ("make-j1", "make-j4", "ninja-j1", "ninja-j4"):
            segment = self.Segment(text, f"seg-{label}", f"seg-{label}-end")
            seconds = None if segment is None else self.Seconds(segment)
            if segment is None or seconds is None:
                problems.append(f"the {label} segment")
                continue
            times[label] = seconds
            compiled = len(
                re.findall(r"^(?:CC|\[\d+/\d+\] CC) ", segment, re.M)
            )
            if compiled != MODULES + 1:
                problems.append(f"{label} compiling {MODULES + 1} files")
        if (
            len(re.findall(r"^parallel-prog \S+ \d+\r?$", text, re.MULTILINE))
            != 4
        ):
            problems.append("four runs of ./prog")
        outputs = set(
            re.findall(r"^parallel-prog (.*)\r?$", text, re.MULTILINE)
        )
        if len({line.strip() for line in outputs}) != 1:
            problems.append("equal program output from every build")
        compare = self.Segment(text, "seg-cmp", "seg-cmp-end")
        if compare is None:
            problems.append("the cmp segment")
        elif "differ" in compare or "cmp:" in compare:
            problems.append("equal executables from every build")
        for tool in ("make", "ninja"):
            one, four = times.get(f"{tool}-j1"), times.get(f"{tool}-j4")
            if one is not None and four is not None and four > one + 2:
                problems.append(f"{tool} -j{JOBS} not slower than -j1")
        for marker in (
            "clang: error",
            "error:",
            "make: ***",
            "FAILED:",
            "ld.lld: error",
        ):
            if marker in text:
                problems.append(f"the session shows {marker!r}")
        if problems:
            return f"the session lacks {problems}{result.limit_note}"
        report = ", ".join(f"{k} {v:.0f} s" for k, v in times.items())
        cpu_note = cpus.group(1) if cpus else "?"
        self.passed = (
            f"make and ninja built {MODULES + 1} C files with -j1 and "
            f"-j{JOBS} to the same executable on {cpu_note} CPUs ({report}); "
            "quotes and backslashes reached system, popen and posix_spawn"
        )
        return None
