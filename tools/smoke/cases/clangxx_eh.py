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

SOURCE = Path(__file__).resolve().parents[3] / "tests/sdk/eh/main.cpp"
EXPECTED = [
    "eh-test: 28 checks, 0 failed",
    "terminate called after throwing an instance of "
    "'(anonymous namespace)::AppError'",
    "  what():  uncaught test",
    "terminate called after throwing an instance of 'std::runtime_error'",
    "  what():  thread boom",
]
PAGES = {"x86_64": 49152, "aarch64": 49152}


def Response(level):
    text = CompileResponse(level, "/opt/work/eh.cpp", "/opt/work/eh.o")
    text = text.replace("-fno-exceptions -fno-rtti", "-fexceptions -frtti")
    head, tail = LINK_RESPONSE_FILE.split("/opt/lib/libfeatheros_cxx.a\n")
    link = (
        head.replace("/opt/work/hello", "/opt/work/eh").replace(
            "-z text\n", "-z text --eh-frame-hdr\n", 1
        )
        + "/opt/lib/libfeatheros_eh.a\n/opt/lib/libfeatheros_cxx.a\n"
        + tail
    )
    return text, link


class ClangxxEh(ClangxxBase):
    image_name = "clangxx-eh.img"
    version = "clangxx-eh-disk-v5"
    pages_variable = "CLANGXX_EH_PAGES"
    link_pages_variable = "CLANGXX_EH_LINK_PAGES"
    default_pages = PAGES
    default_link_pages = PAGES
    timeout = 600
    passed = (
        "clang++ compiled the exception test with -fexceptions -frtti, "
        "ld.lld linked it with libfeatheros_eh.a and it ran"
    )

    def __init__(self, args):
        super().__init__(args)
        self.level = os.environ.get("CXX_EH_OPT", "-O0")

    def Populate(self, work, lib):
        compile_text, link_text = Response(self.level)
        (work / "eh.cpp").write_text(SOURCE.read_text())
        (work / "c.rsp").write_text(compile_text)
        (lib / "link_eh.rsp").write_text(link_text)

    def Script(self, session):
        lines = ["sleep 2"]
        for pages in self.compile_pages:
            lines.append(f"withpages {pages} {CLANGXX} @/opt/work/c.rsp")
        for pages in self.link_pages:
            lines.append(f"withpages {pages} {LLD} @/opt/lib/link_eh.rsp")
        lines += [
            "/opt/work/eh",
            "/opt/work/eh uncaught",
            "/opt/work/eh uncaught-thread",
            f"echo {DONE}",
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Expected(self):
        return EXPECTED
