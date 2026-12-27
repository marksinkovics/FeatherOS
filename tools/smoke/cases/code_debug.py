import re
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.code_build import PROJECT, CodeBuild
from smoke.cases.code_cmake import CodeCmake
from smoke.cases.code_editor import Echoed
from smoke.script import Lines

VERSION = "code-debug-disk-v1"
SCRIPT_PATH = "/tmp/code-debug"
SOURCE = (
    "int putchar(int);\n"
    "int main(void)\n"
    "{\n"
    "    int a = 5;\n"
    "    int b = a + 2;\n"
    "    putchar(90);\n"
    "    return 3;\n"
    "}\n"
)
BUILD_NINJA = (
    "rule cc\n  command = cc -g -O0 -fno-omit-frame-pointer $in -o $out\n"
    "build app: cc main.c\n"
)
SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Debug --window code",
    "wait Label 'Stopped at breakpoint' --window code --timeout 300000",
    "advance 1500",
    "dump",
    "click Button 'Step Over' --window code",
    "advance 1500",
    "click Button 'Step Over' --window code",
    "advance 1500",
    "dump",
    "click Button Continue --window code",
    "wait Label 'Exited with status 3' --window code --timeout 60000",
    "advance 500",
    "dump",
)
ERRORS = ("PATH lacks", "toolrun:", "ld.lld: error", "LLVM ERROR", "Alert ")


class CodeDebug(CodeBuild):
    passed = (
        "code built a -g C project, stopped at a breakpoint from "
        ".code/breakpoints in the Debug tab, showed the call stack and "
        "locals, stepped over twice and ran to the exit status"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-debug.img"

    Version = VERSION

    def Source(self):
        return SOURCE, BUILD_NINJA, "3\tmain.c\n"

    def Script(self, session):
        lines = [
            "sleep 3",
            *(
                f"chown 1000 {PROJECT}{name}"
                for name in (
                    "",
                    "/main.c",
                    "/build.ninja",
                    "/.code",
                    "/.code/run",
                    "/.code/breakpoints",
                )
            ),
            *Echoed(SCRIPT_PATH, SCRIPT),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.c" '
            f'--start-role tester "uitest --script {SCRIPT_PATH}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        checks = {
            "the stop at the breakpoint": r'Label "Stopped at breakpoint"',
            "the frame in main": r'ListItem "#0 main  main\.c:4"',
            "the frame after two steps": r'ListItem "#0 main  main\.c:6"',
            "the locals": r'ListItem "a = 5 ',
            "the second local": r'ListItem "b = 7 ',
            "the program output": r'TextArea "Program output" =".*Z',
            "the exit": r'Label "Exited with status 3"',
            "the script end": rf"^uitest: \[{len(SCRIPT)}\] exit 0",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None


CPP_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Debug --window code",
    "wait Label 'Stopped at breakpoint' --window code --timeout 1500000",
    "advance 1500",
    "dump",
    "click Button Continue --window code",
    "wait Label 'Exited with status 0' --window code --timeout 60000",
    "advance 500",
    "dump",
)
CPP_SCRIPT_PATH = "/tmp/code-debug-cpp"


class CodeDebugCpp(CodeCmake):
    passed = (
        "code configured a CMake C++ project as a debug build, built it and "
        "stopped at a breakpoint from .code/breakpoints, then ran to the exit"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-debug-cpp.img"

    Version = "code-debug-cpp-disk-v1"

    def Extra(self, project):
        (project / ".code").mkdir()
        # 0-based: line 16 of main.cpp, `int sum = 0;`
        (project / ".code" / "breakpoints").write_text("15\tmain.cpp\n")

    def Script(self, session):
        lines = [
            "sleep 3",
            *(
                f"chown 1000 {PROJECT}{name}"
                for name in (
                    "",
                    "/main.cpp",
                    "/CMakeLists.txt",
                    "/.code",
                    "/.code/breakpoints",
                )
            ),
            *Echoed(CPP_SCRIPT_PATH, CPP_SCRIPT),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.cpp" '
            f'--start-role tester "uitest --script {CPP_SCRIPT_PATH}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(CPP_SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        checks = {
            "the stop at the breakpoint": r'Label "Stopped at breakpoint"',
            "the frame in main": r'ListItem "#0 main  main\.cpp:16"',
            "the output before the breakpoint": r"hello from FeatherOS C\+\+",
            "the exit": r'Label "Exited with status 0"',
            "the script end": rf"^uitest: \[{len(CPP_SCRIPT)}\] exit 0",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None
