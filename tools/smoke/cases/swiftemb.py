import os
import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "swift-emb-disk-v1"
TRIPLE = {
    "x86_64": "x86_64-unknown-none-elf",
    "aarch64": "aarch64-none-none-elf",
}
# Lowest passing withpages limits, by bisection in 1000-page steps (link: 500),
# and the limits used (lowest plus about 5 %, rounded up to 50). Compile, hello
# file: x86-64 39,000, AArch64 37,000; the 130-line file: 44,000 and 42,000;
# link: 16,000 and 14,500. When swift-frontend, ld.lld, the SDK or libc change,
# sweep again with SWIFT_EMB_COMPILE_PAGES and SWIFT_EMB_LINK_PAGES (comma
# separated lists, one boot).
COMPILE_PAGES = {"x86_64": 45100, "aarch64": 42750}
BIG_COMPILE_PAGES = {"x86_64": 50100, "aarch64": 47800}
LINK_PAGES = {"x86_64": 17350, "aarch64": 15750}
DONE = "swift-emb-done"
SOURCE = """@main
struct Hello {
    static func main() {
        print("swift-emb-ok")
    }
}
"""
EXPECTED = "swift-emb-ok"
# swift-frontend expands response files itself; the first line is its mode.
COMPILE_RESPONSE_FILE = """-frontend -c /opt/work/hello.swift
-o /opt/work/hello.o -target {triple}
-enable-experimental-feature Embedded -wmo
-parse-as-library -module-name hello -Onone -disable-stack-protector
-resource-dir /opt/lib/swift -I /opt/swift -I /opt/lib/swift/embedded
-Xcc -I/opt/include -Xcc -ffreestanding -module-cache-path /opt/work/mc
"""
LINK_RESPONSE_FILE = (
    "--mmap-output-file -pie --no-dynamic-linker -z text\n"
    "-T /opt/lib/linker.ld -e _start\n"
    "--build-id=none -z max-page-size=0x1000 --no-dependent-libraries\n"
    "-o /opt/work/hello /opt/lib/crt0.o /opt/work/hello.o\n"
    "/opt/lib/libswiftUnicodeDataTables.a /opt/lib/libfeatheros_c.a\n"
)
FULL_COMPILE_RESPONSE_FILE = """-frontend -c /opt/work/hello.swift
-o /opt/work/hello.o -target {triple} -resource-dir /opt/lib/swift
-wmo -runtime-compatibility-version none -disable-stack-protector
-parse-as-library -module-name hello -Onone
-I /opt/swift -I /opt/lib/swift/full
-Xcc -I/opt/include -Xcc -ffreestanding -Xcc -D__featheros__
-module-cache-path /opt/work/mc
"""
FULL_LINK_RESPONSE_FILE = (
    "--mmap-output-file -pie --no-dynamic-linker -z text\n"
    "-T /opt/lib/linker.ld -e _start --gc-sections\n"
    "--build-id=none -z max-page-size=0x1000 --no-dependent-libraries\n"
    "-o /opt/work/hello /opt/work/hello.o /opt/lib/crt0.o\n"
    "/opt/lib/swift-full/stdlib_public_runtime_SwiftRT-ELF-WASM.o\n"
    "/opt/lib/swift-full/Swift.o /opt/lib/swift-full/SwiftOnoneSupport.o\n"
    "--start-group\n"
    "/opt/lib/swift-full/libfeatheros_swift_full_string_processing.a\n"
    "/opt/lib/swift-full/libfeatheros_swift_full_concurrency.a\n"
    "/opt/lib/swift-full/libfeatheros_swift_runtime.a\n"
    "/opt/lib/libfeatheros_cxx.a /opt/lib/libfeatheros_c.a\n"
    "--end-group\n"
)
ERRORS = (
    "error:",
    "ld.lld: error",
    "LLVM ERROR",
    "Out of memory",
    "Stack dump",
)


def Pages(name, default):
    text = os.environ.get(name)
    return [int(item) for item in text.split(",")] if text else [default]


def SwiftToolchain(build_dir):
    """The usr directory of the toolchain the build used."""
    path = os.environ.get("SWIFTC")
    if path is None:
        cache = Path(build_dir) / "CMakeCache.txt"
        match = re.search(
            r"^FEATHEROS_SWIFTC:FILEPATH=(.+)$", cache.read_text(), re.M
        )
        if match is None or not match.group(1):
            raise SystemExit(f"no FEATHEROS_SWIFTC in {cache}")
        path = match.group(1)
    return Path(path).resolve().parent.parent


class SwiftEmbedded(Case):
    expected = EXPECTED
    also_expected = ()
    compile_pages = COMPILE_PAGES
    link_pages = LINK_PAGES
    image_name = "swift-emb.img"
    compile_response = COMPILE_RESPONSE_FILE
    link_response = LINK_RESPONSE_FILE
    full = False
    cxx = False
    user_sdk = False
    dev_ux = False
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "swift-frontend compiled an Embedded Swift file on the device, "
        "ld.lld linked it and the program ran"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / self.image_name
        self.staging = None

    def Source(self):
        return SOURCE

    def Stage(self, work, lib, triple):
        pass

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [build_dir / "swift-frontend", build_dir / "ld.lld"]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(
                    f"{tool} is missing: run ./build.sh --arch <arch> "
                    "swift-frontend and lld first"
                )
        triple = TRIPLE[self.args.arch]
        self.staging = Path(tempfile.mkdtemp(prefix="swift-emb-staging-"))
        work = self.staging / "work"
        work.mkdir()
        (work / "hello.swift").write_text(self.Source())
        (work / "s.rsp").write_text(
            self.compile_response.format(triple=triple)
        )
        lib = self.staging / "lib"
        lib.mkdir()
        (lib / "link.rsp").write_text(self.link_response)
        self.Stage(work, lib, triple)
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
            swift_embedded_module=build_dir / "src/user/swift_stdlib/module",
            swift_toolchain=SwiftToolchain(build_dir),
            swift_triple=triple,
            swift_full_dir=build_dir / "src/user/swift_runtime"
            if self.full
            else None,
            swift_cxx=self.cxx,
            user_sdk=self.user_sdk,
            dev_ux=self.args.arch if self.dev_ux else None,
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        lines = ["sleep 2", "uptime"]
        arch = self.args.arch
        for pages in Pages(
            "SWIFT_EMB_COMPILE_PAGES", self.compile_pages[arch]
        ):
            lines += [
                f"echo compile-limit {pages}",
                f"withpages {pages} /opt/bin/swift-frontend @/opt/work/s.rsp",
                "uptime",
            ]
        for pages in Pages("SWIFT_EMB_LINK_PAGES", self.link_pages[arch]):
            lines += [
                f"echo link-limit {pages}",
                f"withpages {pages} /opt/bin/ld.lld @/opt/lib/link.rsp",
                "uptime",
            ]
        lines += ["/opt/work/hello", f"echo {DONE}"]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (f"\n{DONE}\r".encode(), PANIC_MARKER.encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        failed = [text for text in ERRORS if text in result.output]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        for text in (*self.also_expected, self.expected):
            if text not in result.output:
                return f"the program printed no '{text}'{result.limit_note}"
        return None


class SwiftEmbeddedBig(SwiftEmbedded):
    expected = "swift-emb-big-ok"
    also_expected = (
        "squares 38",
        "largest-square 25",
        "rectangles 34",
        "rectangle\r",
        "triangles 21",
        "fib-sum 232",
        "2 8 14 16 18",
    )
    compile_pages = BIG_COMPILE_PAGES
    image_name = "swift-emb-big.img"
    passed = (
        "swift-frontend compiled a 130-line Embedded Swift file with "
        "protocols, generics and arrays, ld.lld linked it and it ran"
    )

    def Source(self):
        return (Path(__file__).parent / "swiftemb_big.swift").read_text()


FULL_SOURCE = """@main
struct Hello {
    static func main() {
        print("swift-full-ok", [1, 2, 3].map { $0 * 2 })
    }
}
"""


# Full-Swift limits: the high-water mark withpages prints (PeakPages of
# /proc/<pid>/status) plus 25 %, rounded up to 16384 pages; docs/limits.md.
class SwiftFull(SwiftEmbedded):
    expected = "swift-full-ok"
    compile_response = FULL_COMPILE_RESPONSE_FILE
    link_response = FULL_LINK_RESPONSE_FILE
    full = True
    compile_pages = {"x86_64": 49152, "aarch64": 49152}
    link_pages = {"x86_64": 49152, "aarch64": 49152}
    image_name = "swift-full.img"
    passed = "swift-frontend compiled a full-Swift file, ld.lld linked it"

    def Source(self):
        return FULL_SOURCE


class SwiftFullBig(SwiftFull):
    """150-line full-Swift program; SWIFT_FULL_BIG_OPT=O compiles with -O."""

    expected = "swift-full-big-ok"
    also_expected = tuple(
        (Path(__file__).parent / "swiftfull_big.expected")
        .read_text()
        .splitlines()
    )
    compile_response = FULL_COMPILE_RESPONSE_FILE.replace(
        "-Onone",
        "-O" if os.environ.get("SWIFT_FULL_BIG_OPT") == "O" else "-Onone",
    ).replace("-module-name hello", "-module-name big")
    compile_pages = {"x86_64": 49152, "aarch64": 49152}
    link_pages = {"x86_64": 49152, "aarch64": 49152}
    image_name = "swift-full-big.img"
    timeout = 900
    passed = (
        "swift-frontend compiled a full-Swift program (String, Array, "
        "Dictionary, Set, generics, protocols, enums, closures, errors, lazy "
        "sequences), ld.lld linked it and its output matched the host run"
    )

    def Source(self):
        return (Path(__file__).parent / "swiftfull_big.swift").read_text()


PROBE_PAGES = {"x86_64": 49152, "aarch64": 49152}
PROBES = ("p2", "p3", "p4", "p5", "p6", "p8")
if os.environ.get("SWIFT_FULL_PROBE_ALL"):
    PROBES = ("p1", "p7") + PROBES


class SwiftFullProbe(SwiftFull):
    """Concurrency, regex, and property wrapper/result builder programs."""

    timeout = 1500
    image_name = "swift-full-probe.img"
    passed = (
        "swift-frontend compiled three full-Swift probe programs (actors and "
        "task groups; regex literals and builders; property wrappers, result "
        "builders, key paths, Mirror), ld.lld linked them and they ran"
    )

    def Stage(self, work, lib, triple):
        directory = Path(__file__).parent / "swiftprobe"
        for name in PROBES:
            (work / f"{name}.swift").write_text(
                (directory / f"{name}.swift").read_text()
            )
            response = (
                FULL_COMPILE_RESPONSE_FILE.replace("hello", name)
                .replace("-Onone", "-O")
                .format(triple=triple)
                + "\n"
            )
            (work / f"{name}.rsp").write_text(response)
            (lib / f"{name}.rsp").write_text(
                FULL_LINK_RESPONSE_FILE.replace("hello", name)
            )

    def Script(self, session):
        lines = ["sleep 2", "uptime"]
        pages = PROBE_PAGES[self.args.arch]
        for name in PROBES:
            lines += [
                f"echo probe {name}",
                f"withpages {pages} /opt/bin/swift-frontend "
                f"@/opt/work/{name}.rsp",
                "uptime",
                f"withpages {pages} /opt/bin/ld.lld @/opt/lib/{name}.rsp",
                "uptime",
                f"/opt/work/{name}",
            ]
        lines.append(f"echo {DONE}")
        return Lines(("\n".join(lines) + "\n").encode())

    def Check(self, result):
        if PANIC_MARKER in result.output:
            return f"the kernel panicked{result.limit_note}"
        for name in PROBES:
            if f"{name}-ok" not in result.output.replace(
                f"echo {name}-ok", ""
            ):
                return f"probe {name} did not run{result.limit_note}"
        return None


MACRO_SOURCE = """@freestanding(expression)
macro stringify<T>(_ value: T) -> (T, String) =
    #externalMacro(module: "macroplugin", type: "StringifyMacro")

@attached(member, names: named(macroDescription))
macro AddDescription() =
    #externalMacro(module: "macroplugin", type: "AddDescriptionMacro")

@AddDescription
struct Point {
    var x = 1
}

@main
struct MacroApp {
    static func main() {
        let a = 2
        let b = 3
        let (sum, text) = #stringify(a + b)
        print("macro-sum", sum, text)
        print("macro-member", Point().macroDescription)
        print("swift-macro-ok")
    }
}
"""


class SwiftMacroDevice(SwiftFull):
    """Freestanding and member macros expanded through a plugin executable."""

    expected = "swift-macro-ok"
    also_expected = ("macro-sum 5 a + b", "macro-member Point")
    compile_response = (
        FULL_COMPILE_RESPONSE_FILE.replace(
            "-module-name hello", "-module-name app"
        )
        + "-load-plugin-executable /opt/bin/macroplugin#macroplugin\n"
    )
    compile_pages = {"x86_64": 49152, "aarch64": 49152}
    link_pages = {"x86_64": 49152, "aarch64": 49152}
    image_name = "swift-macro.img"
    timeout = 900
    passed = (
        "swift-frontend expanded a freestanding and a member macro by "
        "spawning the swift-syntax plugin over pipes, ld.lld linked the "
        "result and it ran"
    )

    def Source(self):
        return MACRO_SOURCE

    def Stage(self, work, lib, triple):
        plugin = (
            Path(self.args.build_dir)
            / "programs"
            / f"macroplugin-{self.args.arch}.elf"
        )
        if not plugin.is_file():
            raise SystemExit(
                f"{plugin} is missing: run SWIFT_SYNTAX_OPT=O "
                "./build.sh --arch <arch> swift-syntax"
            )
        bin_dir = self.staging / "bin"
        bin_dir.mkdir(exist_ok=True)
        shutil.copyfile(plugin, bin_dir / "macroplugin")
