import os
from pathlib import Path

from smoke.cases.clangxx import LINK_RESPONSE_FILE
from smoke.cases.clangxx_opt import (
    CLANGXX,
    DONE,
    LLD,
    ClangxxBase,
    CompileResponse,
)
from smoke.script import Lines

CORPUS = Path(__file__).resolve().parents[3] / "tests/cxx"
# Chosen for coverage: containers, strings, the iostream family, memory,
# variants, random, exceptions and the formatting library.
PROGRAMS = (
    "vector_algo",
    "map_set",
    "string_ops",
    "list_forward",
    "iostream_basic",
    "sstream_float",
    "fstream_basic",
    "memory_smart",
    "variant_optional",
    "any_basic",
    "function_bind",
    "random_basic",
    "exceptions_std",
    "format_basic",
    "filesystem_basic",
    "path_ops",
    "regex_basic",
    "future_async",
    "ranges_basic",
)
PAGES = {"x86_64": 31700, "aarch64": 31700}
LINK_PAGES = {"x86_64": 18560, "aarch64": 18560}


def Responses(name, level):
    text = CompileResponse(
        level, f"/opt/work/{name}.cpp", f"/opt/work/{name}.o"
    )
    text = text.replace("-fno-exceptions -fno-rtti", "-fexceptions -frtti")
    head, tail = LINK_RESPONSE_FILE.split("/opt/lib/libfeatheros_cxx.a\n")
    link = (
        head.replace("/opt/work/hello", f"/opt/work/{name}")
        + "/opt/lib/libfeatheros_eh.a\n/opt/lib/libfeatheros_cxx.a\n"
        + "/opt/lib/libfeatheros_eh.a\n"
        + tail
    )
    return text, link


class CxxCorpus(ClangxxBase):
    image_name = "cxx-corpus.img"
    version = "cxx-corpus-disk-v1"
    pages_variable = "CXX_CORPUS_PAGES"
    link_pages_variable = "CXX_CORPUS_LINK_PAGES"
    default_pages = PAGES
    default_link_pages = LINK_PAGES
    # Fourteen compiles of 20-60 s and links of 10-20 s each under QEMU.
    timeout = 1800
    passed = (
        "clang++ compiled the C++ corpus subset with -fexceptions -frtti, "
        "ld.lld linked each program and every one reported ok"
    )

    def __init__(self, args):
        super().__init__(args)
        self.level = os.environ.get("CXX_CORPUS_OPT", "-O0")
        names = os.environ.get("CXX_CORPUS_PROGRAMS")
        self.programs = names.split(",") if names else list(PROGRAMS)

    def Populate(self, work, lib):
        (work / "check.h").write_text((CORPUS / "check.h").read_text())
        for name in self.programs:
            compile_text, link_text = Responses(name, self.level)
            (work / f"{name}.cpp").write_text(
                (CORPUS / f"{name}.cpp").read_text()
            )
            (work / f"{name}.rsp").write_text(compile_text)
            (lib / f"link_{name}.rsp").write_text(link_text)

    def Script(self, session):
        lines = ["sleep 2"]
        for name in self.programs:
            for pages in self.compile_pages:
                lines.append(
                    f"withpages {pages} {CLANGXX} @/opt/work/{name}.rsp"
                )
            for pages in self.link_pages:
                lines.append(
                    f"withpages {pages} {LLD} @/opt/lib/link_{name}.rsp"
                )
            lines.append(f"/opt/work/{name}")
        lines.append(f"echo {DONE}")
        return Lines(("\n".join(lines) + "\n").encode())

    def Expected(self):
        return [f"{name}: ok" for name in self.programs]
