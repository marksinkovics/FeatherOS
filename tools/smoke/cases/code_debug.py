import re
import shutil
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases.code_build import PROJECT, CodeBuild
from smoke.cases.code_cmake import SOURCE as HELLO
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
            "the locals": r'ListItem "  a = 5 ',
            "the second local": r'ListItem "  b = 7 ',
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
    "advance 5000",
    "click Tab Debug --window code",
    "dump --window code",
    "wait Label 'Stopped at breakpoint' --window code --timeout 400000",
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

    ScriptLines = CPP_SCRIPT
    ScriptPath = CPP_SCRIPT_PATH
    ImageName = "code-debug-cpp.img"
    Owned = (
        "",
        "/main.cpp",
        "/CMakeLists.txt",
        "/.code",
        "/.code/breakpoints",
    )
    Needs = {
        "the stop at the breakpoint": r'Label "Stopped at breakpoint"',
        "the frame in main": r'ListItem "#0 main  main\.cpp:16"',
        "the output before the breakpoint": r"hello from FeatherOS C\+\+",
        "the exit": r'Label "Exited with status 0"',
    }

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / self.ImageName

    Version = "code-debug-cpp-disk-v1"

    def Extra(self, project):
        (project / ".code").mkdir()
        # 0-based: line 16 of main.cpp, `int sum = 0;`
        (project / ".code" / "breakpoints").write_text("15\tmain.cpp\n")

    def Script(self, session):
        lines = [
            "sleep 3",
            *(f"chown 1000 {PROJECT}{name}" for name in self.Owned),
            *Echoed(self.ScriptPath, self.ScriptLines),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.cpp" '
            f'--start-role tester "uitest --script {self.ScriptPath}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(self.ScriptLines)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        text = result.output
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        checks = {
            **self.Needs,
            "the script end": rf"^uitest: \[{len(self.ScriptLines)}\] exit 0",
        }
        missing = [
            name
            for name, pattern in checks.items()
            if re.search(pattern, text, re.MULTILINE) is None
        ]
        if missing:
            return f"the session lacks {missing}{result.limit_note}"
        return None


# The gutter of line 16 (`int sum = 0;`) of main.cpp in the code window, as
# screen pixels of the compositor placement (found with Ln/Col probes).
GUTTER_X = 351
GUTTER_Y = 374

CLICK_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Build --window code",
    "wait Label Done --window code --timeout 300000",
    "advance 500",
    "key Super+Shift+K",
    "advance 5000",
    f"click {GUTTER_X} {GUTTER_Y}",
    "advance 500",
    "click Button Debug --window code",
    "click Tab Debug --window code",
    "wait Label 'Stopped at breakpoint' --window code --timeout 400000",
    "advance 1500",
    "dump",
    "click Button Continue --window code",
    "wait Label 'Exited with status 0' --window code --timeout 60000",
    "advance 500",
    "dump",
)
CLICK_SCRIPT_PATH = "/tmp/code-debug-click"


class CodeDebugClick(CodeDebugCpp):
    passed = (
        "code opened the stick layout of hello-cpp (build.ninja, Makefile, "
        ".code/run), took a breakpoint from a real gutter click, built and "
        "stopped there"
    )

    Version = "code-debug-click-disk-v2"
    timeout = 800
    ScriptLines = CLICK_SCRIPT
    ScriptPath = CLICK_SCRIPT_PATH
    ImageName = "code-debug-click.img"
    Owned = (
        "",
        "/main.cpp",
        "/CMakeLists.txt",
        "/build.ninja",
        "/Makefile",
        "/.code",
        "/.code/run",
    )
    Needs = {
        "the stop at the breakpoint": r'Label "Stopped at breakpoint"',
        "the frame in main": r'ListItem "#0 main  main\.cpp:16"',
        "the breakpoint count": r"1 of 1 breakpoint set",
        "the configuration": r"Debug configuration, target ",
        "the exit": r'Label "Exited with status 0"',
    }

    def Extra(self, project):
        for name in ("build.ninja", "Makefile"):
            shutil.copy(HELLO / name, project / name)
        (project / ".code").mkdir()
        shutil.copy(HELLO / ".code" / "run", project / ".code" / "run")


RELEASE_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Build --window code",
    "wait Label Done --window code --timeout 1500000",
    "advance 500",
    "click Tab Build --window code",
    "dump",
    f"click {GUTTER_X} {GUTTER_Y}",
    "advance 500",
    "click Button Debug --window code",
    "advance 5000",
    "click Tab Debug --window code",
    "dump --window code",
    "wait Label 'Stopped at breakpoint' --window code --timeout 400000",
    "advance 1500",
    "dump",
    "click Button Continue --window code",
    "wait Label 'Exited with status 0' --window code --timeout 60000",
    "advance 500",
    "dump",
)
RELEASE_SCRIPT_PATH = "/tmp/code-debug-release"


class CodeDebugRelease(CodeDebugCpp):
    passed = (
        "code built the Release configuration into build-release, and "
        "Debug still built Debug and stopped at a gutter breakpoint"
    )

    Version = "code-debug-release-disk-v1"
    timeout = 800
    ScriptLines = RELEASE_SCRIPT
    ScriptPath = RELEASE_SCRIPT_PATH
    ImageName = "code-debug-release.img"
    Owned = ("", "/main.cpp", "/CMakeLists.txt", "/.code", "/.code/config")
    Needs = {
        "the Release build folder": r"build-release",
        "the Release flags": r"-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG",
        "the Debug switch": r"Debug uses the Debug configuration",
        "the stop at the breakpoint": r'Label "Stopped at breakpoint"',
        "the frame in main": r'ListItem "#0 main  main\.cpp:16"',
        "the exit": r'Label "Exited with status 0"',
    }

    def Extra(self, project):
        (project / ".code").mkdir()
        (project / ".code" / "config").write_text("Release\n")


def _frame(function, line):
    item = f"'#0 {function}  main.cpp:{line}'"
    return f"wait ListItem {item} --window code --timeout 60000"


STEP_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Debug --window code",
    "advance 5000",
    "click Tab Debug --window code",
    "wait Label 'Stopped at breakpoint' --window code --timeout 400000",
    _frame("main", 15),
    # line 15 calls operator<< and endl: Step Over runs to the return
    "click Button 'Step Over' --window code",
    _frame("main", 16),
    "click Button 'Step Over' --window code",
    _frame("main", 17),
    "click Button 'Step Over' --window code",
    _frame("main", 18),
    # line 18 calls Square: Step Over stays in main, then loops to line 17
    "click Button 'Step Over' --window code",
    _frame("main", 17),
    "click Button 'Step Over' --window code",
    _frame("main", 18),
    "click Button 'Step Into' --window code",
    _frame("Square", 4),
    "dump",
    "click Button Finish --window code",
    _frame("main", 18),
    "dump",
    "click Button Continue --window code",
    "wait Label 'Exited with status 0' --window code --timeout 60000",
    "advance 500",
    "dump",
)
STEP_SCRIPT_PATH = "/tmp/code-debug-step"


class CodeDebugStep(CodeDebugCpp):
    passed = (
        "code stepped hello-cpp line by line: Step Over across libc++ calls "
        "and a loop, Step Into a function, Finish, then ran to the exit"
    )

    Version = "code-debug-step-disk-v1"
    timeout = 800
    ScriptLines = STEP_SCRIPT
    ScriptPath = STEP_SCRIPT_PATH
    ImageName = "code-debug-step.img"
    Needs = {
        "the stop at the breakpoint": r'Label "Stopped at breakpoint"',
        "the step into Square": r'ListItem "#0 Square  main\.cpp:4"',
        "the exit": r'Label "Exited with status 0"',
    }

    def Extra(self, project):
        (project / ".code").mkdir()
        # 0-based: line 15 of main.cpp, `std::cout << line << std::endl;`
        (project / ".code" / "breakpoints").write_text("14\tmain.cpp\n")


def _watch(expression):
    field = "TextField 'Watch expression' --window code"
    return (
        f"do {field} SetText '{expression}'",
        f"click {field}",
        "key Enter",
    )


WATCH_SCRIPT = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Debug --window code",
    "advance 5000",
    "click Tab Debug --window code",
    "wait Label 'Stopped at breakpoint' --window code --timeout 400000",
    _frame("main", 20),
    *_watch("sum"),
    *_watch("i * 2"),
    *_watch("words"),
    *_watch("line"),
    *_watch("d"),
    *_watch("nums"),
    *_watch("owner"),
    *_watch("maybe"),
    "advance 3000",
    "dump --window code",
    "focus List Watch --window code",
    "key Down Down Down Enter",
    "advance 3000",
    "dump --window code",
    "key Down Down Down Down Down Down Down Enter",
    "advance 3000",
    "dump --window code",
    "key Down Down Down Down Down",
    "advance 3000",
    "dump --window code",
    "click Button 'Step Over' --window code",
    _frame("main", 19),
    "focus List Watch --window code",
    "key " + "Up " * 16,
    "advance 3000",
    "dump --window code",
    "click Button Continue --window code",
    "advance 5000",
    "dump --window code",
    "click Button 'Stop Debug' --window code",
    "advance 2000",
    "dump",
)
WATCH_SCRIPT_PATH = "/tmp/code-debug-watch"


class CodeDebugWatch(CodeDebugCpp):
    passed = (
        "code showed watch expressions in the Debug tab at a breakpoint, "
        "expanded a vector, kept both across a step and a continue"
    )

    Version = "code-debug-watch-disk-v1"
    timeout = 800
    ScriptLines = WATCH_SCRIPT
    ScriptPath = WATCH_SCRIPT_PATH
    ImageName = "code-debug-watch.img"
    Needs = {
        "the stop at the breakpoint": r'Label "Stopped at breakpoint"',
        "the sum watch": r'ListItem "  sum = 0   \(int\)"',
        "the expression watch": r'ListItem "  i \* 2 = 2   \(int\)"',
        "the expanded watch": r'ListItem "- words = ',
        "the string watch shows its text": (
            r'ListItem "  line = \\?"hello from FeatherOS C\+\+'
        ),
        "the watch after the step": r'ListItem "  sum = 1   \(int\)"',
        "a custom struct with a base class": (
            r'ListItem "[+-] d = \{<Base> = \{id = 7\}, level = 3\}'
        ),
        "a vector of ints": r'ListItem "[+-] nums = size=3 \{10, 20, 30\}',
        "a unique_ptr": r'ListItem "[ +-] owner = 0x[0-9a-f]+',
        "an optional": r'ListItem "[+-] maybe = engaged \{42\}',
        "an element of the expanded vector": (
            r'ListItem "    \[0\] = \\?"hello'
        ),
        "an element of the expanded int vector": (
            r'ListItem "    \[0\] = 10   \(int\)"'
        ),
    }

    def Extra(self, project):
        (project / ".code").mkdir()
        # Added types and locals share lines: only the two includes shift it.
        # 0-based line 19 of main.cpp is `sum += Square(i);`
        source = (project / "main.cpp").read_text()
        source = (
            source.replace(
                "#include <vector>\n",
                "#include <memory>\n#include <optional>\n#include <vector>\n",
            )
            .replace(
                "static int Square(int v) { return v * v; }\n",
                "static int Square(int v) { return v * v; } "
                "struct Base { int id = 7; }; "
                "struct Derived : Base { int level = 3; };\n",
            )
            .replace(
                "    std::string line;\n",
                "    std::string line; Derived d; "
                "std::vector<int> nums = {10, 20, 30}; "
                "auto owner = std::make_unique<int>(5); "
                "std::optional<int> maybe = 42;\n",
            )
        )
        (project / "main.cpp").write_text(source)
        (project / ".code" / "breakpoints").write_text("19\tmain.cpp\n")
