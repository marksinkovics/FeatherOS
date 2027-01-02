import os
import re
import shutil
import tempfile
from pathlib import Path

from smoke.boot import PANIC_MARKER
from smoke.cases import toolchain_disk
from smoke.cases.base import Case
from smoke.cases.code_debug import _watch
from smoke.cases.swiftemb import TRIPLE, SwiftToolchain
from smoke.script import Lines

TOOLS = Path(__file__).resolve().parents[2]
VERSION = "code-swift-ui-disk-v1"
SOURCE = TOOLS / "usb_projects" / "hello-ui-swift"
PROJECT = "/opt/work/hello-ui-swift"
SCRIPT_PATH = "/opt/work/code-swift-ui.script"
# "LINE<tab>FILE", LINE counted from 0: main.swift line 29, run at startup.
BREAKPOINTS = "28\tmain.swift\n"


def _forget(*rows):
    return tuple(
        step
        for row in rows
        for step in (
            f"click ListItem '{row}' --window code",
            "click Button Remove --window code",
        )
    )


BATCH_ONE = (
    "+ probeNumbers = count=3 {10, 20, 30}   (const struct {...})",
    "+ probeMaybe = some {7}   (const struct {...})",
    '  probeText = "a Swift string stored on the heap"   '
    "(const struct String)",
    '+ probePoint = {x = 3, ratio = 1.5, tag = "pt"}   '
    "(const struct ProbePoint)",
    "+ probePair = {a = 4, b = 9}   (const struct ProbePair)",
)
BATCH_TWO = (
    '+ probeWords = {a = "x", b = "y"}   (const struct ProbePair)',
    "  probeFn = closure {fn <closure #1 in hello>, context 0x0}   "
    "(const struct $sS2iIegyd_D)",
    "+ probeSquare = ProbeSquare {side = 6}   (const struct {...})",
    "+ probeBig = ProbeBig {a = 1, b = 2, c = 3, d = 4}   "
    "(const struct {...})",
    "+ probeAny = Int 42   (const struct $sypD)",
)
BATCH_THREE = (
    "+ probeFigure = rect {{0 = 3, 1 = 4}}   (const struct ProbeFigure)",
    "+ probeList = node {{0 = 1, 1 = node {{0 = 2, 1 = end}}}}   "
    "(const struct ProbeList)",
)
BATCH_FOUR = (
    "  probeAuto = closure {fn <implicit closure #2 in hello>, context 0x0}   "
    "(const struct $sSiIegd_D)",
    '  probeSub = "swift"   (const $sSs11SubSequenceaD)',
    "  probeRange = 2..<7   (const struct {...})",
)
BATCH_FIVE = (
    "+ probeSet = count=1 {5}   (const struct {...})",
    '+ probeDict = count=1 {"k": 1}   (const struct {...})',
    "+ probeResult = success {4}   (const struct {...})",
)
BATCH_SIX = (
    '  probeChar = "z"   (const struct Character)',
    "+ probeSlice = count=2 {20, 30}   (const struct {...})",
)


def _batch(*names):
    return tuple(step for name in names for step in _watch(name))


SCRIPT_MAIN = (
    "wait TextArea Code --window code --timeout 600000",
    "click Button Build --window code",
    "wait Label Done --window code --timeout 900000",
    "advance 500",
    "click Button Run --window code",
    "wait Button Click --window hello-ui-swift --timeout 120000",
    "dump",
    "click Button Click --window hello-ui-swift",
    "advance 500",
    "dump",
    "click Button Stop --window code",
    "advance 1500",
    "click Button Debug --window code",
    "advance 20000",
    "click Tab Debug --window code",
    "dump --window code",
    *_batch(
        "probeNumbers", "probeMaybe", "probeText", "probePoint", "probePair"
    ),
    "advance 3000",
    "dump --window code",
    *_forget(*BATCH_ONE),
    *_batch("probeWords", "probeFn", "probeSquare", "probeBig", "probeAny"),
    "advance 3000",
    "dump --window code",
    *_forget(*BATCH_TWO),
    *_batch("probeFigure", "probeList"),
    "advance 3000",
    "dump --window code",
    *_forget(*BATCH_THREE),
    *_batch("probeAuto", "probeSub", "probeRange"),
    "advance 3000",
    "dump --window code",
    *_forget(*BATCH_FOUR),
    *_batch("probeSet", "probeDict", "probeResult"),
    "advance 3000",
    "dump --window code",
    *_forget(*BATCH_FIVE),
    *_batch("probeChar", "probeSlice"),
    "advance 3000",
    "dump --window code",
    *_forget(*BATCH_SIX),
    *_batch("probeBox", "probeBase", "probeNamed", "probeLink", "probeLeaf"),
    "advance 3000",
    "dump --window code",
    "advance 40000",
    "dump --window code",
)
# SWIFT_PROBE_SET=types: type probes (spare-bit enums, existentials).
# Their rows stay, since a row with an address cannot be removed by text.
PROBE_SET = os.environ.get("SWIFT_PROBE_SET")
TYPES = PROBE_SET in ("types", "gaps", "closures", "generics")
SCRIPT_GAPS = (
    *SCRIPT_MAIN[: SCRIPT_MAIN.index("click Tab Debug --window code") + 2],
    *_batch("probeOptSub", "probeRefs", "probeResC", "probeResS", "probeResE"),
    "advance 3000",
    "dump --window code",
    "advance 40000",
    "dump --window code",
)
SCRIPT_GENERICS = (
    *SCRIPT_MAIN[: SCRIPT_MAIN.index("click Tab Debug --window code") + 2],
    *_batch(
        "probeGHeld", "probeGOpt", "probeGMode", "probeGNested", "probeGBoxes"
    ),
    "advance 3000",
    "dump --window code",
    "advance 40000",
    "dump --window code",
)
GENERICS_SOURCE = (
    "struct Couple<T> { var item: T; var tag: Int8 }; "
    "final class Crate<T> { var value: T; var count = 2; "
    "init(_ value: T) { self.value = value } }; "
    "enum ProbeGMode { case on, off, idle }; "
    "let probeGPair = Couple(item: [4, 5], tag: 1); "
    "let probeGList = [Couple(item: 7, tag: 2)]; "
    "let probeGHeld = Crate([Couple(item: 1, tag: 3)]); "
    "let probeGNest = Couple<Couple<Int?>>"
    "(item: Couple(item: 6, tag: 4), tag: 5); "
    "let probeGOpt: Crate<Int>? = Crate(9); "
    "let probeGMode: ProbeGMode? = .off; "
    "let probeGNested: ProbeBase?? = probeBase; "
    "let probeGBoxes: [ProbeBase?] = [probeBase, nil]; "
    'print("generics \\(probeGPair.tag) \\(probeGList.count) '
    '\\(probeGHeld.count) \\(probeGNest.tag) \\(probeGOpt!.count)"); '
)
SCRIPT_CLOSURES = (
    *SCRIPT_MAIN[: SCRIPT_MAIN.index("click Tab Debug --window code") + 2],
    *_batch("probeThunk", "probePartial"),
    "advance 3000",
    "dump --window code",
    "advance 40000",
    "dump --window code",
)
SCRIPT_TYPES = (
    *SCRIPT_MAIN[: SCRIPT_MAIN.index("click Tab Debug --window code") + 2],
    *_batch(
        "probeSpares", "probeWides", "probeThunk", "probeSoles", "probeExist"
    ),
    "advance 3000",
    "dump --window code",
    "advance 40000",
    "dump --window code",
)
TYPES_SOURCE = (
    "enum ProbeNum { case p(Bool), q(Bool), r }; "
    "enum ProbeWide { case x(String), y(Int), z }; "
    "enum ProbeRef { case a(Int8), b(ProbeBase), c, d }; "
    "enum ProbeSole { case a(ProbeBase), b, c, d }; "
    'let tN = 5; let tA: Int8 = 7; let tS = "wide text"; '
    "struct ProbeSpares { var num = ProbeNum.q(true); "
    "var numEmpty = ProbeNum.r; var optNum: ProbeNum? = nil; "
    "var optSome: ProbeNum? = ProbeNum.p(false) }; "
    "struct ProbeWides { var w1 = ProbeWide.x(tS); "
    "var w2 = ProbeWide.y(tN); var w3 = ProbeWide.z }; "
    "struct ProbeRefs { var r1 = ProbeRef.a(tA); "
    "var r2 = ProbeRef.b(probeBase); var r3 = ProbeRef.c; "
    "var r4 = ProbeRef.d }; "
    "struct ProbeSoles { var s1 = ProbeSole.a(probeBase); "
    "var s2 = ProbeSole.b; var s3 = ProbeSole.d }; "
    "struct ProbeExist { var maybe: (any ProbeShape)? = ProbeSquare(); "
    "var none: (any ProbeShape)? = nil; "
    "var tuple: (Int, any ProbeShape) = (tN, ProbeSquare()); "
    "var list: [any ProbeShape] = [ProbeSquare(), ProbeBig()] }; "
    "let probeSpares = ProbeSpares(); let probeWides = ProbeWides(); "
    "let probeRefs = ProbeRefs(); let probeSoles = ProbeSoles(); "
    "let probeExist = ProbeExist(); "
    "let probeOptSub: Substring? = probeFull.dropFirst(6).prefix(5); "
    "let probeOptNone: Substring? = nil; "
    "final class ProbeErr: Error {}; "
    "let probeResC: Result<ProbeBase, ProbeErr> = .success(probeBase); "
    "let probeResS: Result<ProbeBase, ProbeErr> = .failure(ProbeErr()); "
    "let probeResE: Result<ProbeBase, any Error> = .failure(ProbeFail.bad); "
    'print("types a \\(tA) wide \\(tS) n \\(tN) ref \\(probeBase.id)"); '
)
SCRIPT = (
    SCRIPT_GENERICS
    if PROBE_SET == "generics"
    else SCRIPT_GAPS
    if PROBE_SET == "gaps"
    else SCRIPT_CLOSURES
    if PROBE_SET == "closures"
    else SCRIPT_TYPES
    if TYPES
    else SCRIPT_MAIN
)
ERRORS = ("PATH lacks", "toolrun:", "ld.lld: error", "LLVM ERROR", "Alert ")


class CodeSwiftUi(Case):
    timeout = int(os.environ.get("CODE_SWIFT_UI_TIMEOUT", "1200"))
    serial_input = True
    passed = (
        "code built the hello-ui-swift project with ninja and swift-frontend "
        "on the device, ran it as a window and stopped it at a Debug "
        "breakpoint in main.swift"
    )

    def __init__(self, args):
        super().__init__(args)
        self.image = Path(args.disk).parent / "code-swift-ui.img"
        self.staging = None

    def Start(self):
        build_dir = Path(self.args.build_dir)
        tools = [
            build_dir / name for name in ("swift-frontend", "ld.lld", "ninja")
        ]
        for tool in tools:
            if not tool.exists():
                raise SystemExit(f"{tool} is missing: run ./build.sh first")
        arch = self.args.arch
        self.staging = Path(tempfile.mkdtemp(prefix="code-swift-ui-staging-"))
        project = self.staging / "work" / "hello-ui-swift"
        shutil.copytree(SOURCE, project)
        source = project / "main.swift"
        source.write_text(
            source.read_text().replace(
                'let name = "hello-ui-swift"\n',
                'let name = "hello-ui-swift"; '
                "struct ProbePoint { var x: Int; var ratio: Double; "
                "var tag: String }; "
                'final class ProbeBox { var count = 5; var title = "box" }; '
                'let probePoint = ProbePoint(x: 3, ratio: 1.5, tag: "pt"); '
                "let probeBox = ProbeBox(); "
                "let probeNumbers = [10, 20, 30]; "
                "let probeMaybe: Int? = 7; "
                'let probeText = "a Swift string stored on the heap"; '
                "struct ProbePair<T> { var a: T; var b: T }; "
                "class ProbeBase { var id = 1 }; "
                'final class ProbeKid: ProbeBase { var label = "kid" }; '
                "let probePair = ProbePair(a: 4, b: 9); "
                'let probeWords = ProbePair(a: "x", b: "y"); '
                "let probeBase: ProbeBase = ProbeKid(); "
                "let probeFn: (Int) -> Int = { $0 + 1 }; "
                "protocol ProbeShape { var area: Int { get } }; "
                "struct ProbeSquare: ProbeShape { var side = 6; "
                "var area: Int { side * side } }; "
                "struct ProbeBig: ProbeShape { var a = 1; var b = 2; "
                "var c = 3; var d = 4; var area: Int { a + d } }; "
                "protocol ProbeNamed: AnyObject { "
                "var label: String { get } }; "
                'final class ProbeTag: ProbeNamed { var label = "tag"; '
                "var n = 8 }; "
                "enum ProbeFigure { case circle(Int), rect(Int, Int), none }; "
                "indirect enum ProbeList { case end; "
                "case node(Int, ProbeList) }; "
                "final class ProbeLink { var count = 4; "
                "weak var next: ProbeLink?; unowned var up: ProbeLink?; "
                "init(up: ProbeLink?) { self.up = up } }; "
                "let probeSquare: ProbeShape = ProbeSquare(); "
                "let probeBig: ProbeShape = ProbeBig(); "
                "let probeAny: Any = 42; "
                "let probeNamed: ProbeNamed = ProbeTag(); "
                "let probeW = 3; let probeH = 4; "
                "let probeFigure = ProbeFigure.rect(probeW, probeH); "
                "let probeHead = 1; let probeNext = 2; "
                "let probeList = ProbeList.node(probeHead, "
                ".node(probeNext, .end)); "
                "let probeLeaf = ProbeLink(up: nil); "
                "let probeLink = ProbeLink(up: probeLeaf); "
                "probeLink.next = probeLeaf; "
                "func probeAdder(_ n: Int) -> (Int) -> Int { { $0 + n } }; "
                "func probePass<T>(_ x: T) -> T { x }; "
                "func probeLazy(_ f: @autoclosure @escaping () -> Int) "
                "-> () -> Int { f }; "
                "enum ProbeFail: Error { case bad }; "
                "let probeAuto = probeLazy(probeW + 1); "
                "let probeThunk: (Int) -> Int = probePass(probeFn); "
                "let probePartial = probeAdder(probeW); "
                'let probeFull = "hello swift world"; '
                "let probeSub = probeFull.dropFirst(6).prefix(5); "
                "let probeRange = 2..<7; let probeSet: Set<Int> = [5]; "
                'let probeDict: [String: Int] = ["k": 1]; '
                "let probeResult: Result<Int, ProbeFail> = .success(4); "
                'let probeChar: Character = "z"; '
                "let probeSlice = probeNumbers[1...]; "
                + (TYPES_SOURCE if TYPES else "")
                + (GENERICS_SOURCE if PROBE_SET == "generics" else "")
                + 'print("probe pair \\(probePair.a) \\(probePair.b) '
                "id \\(probeBase.id) fn \\(probeFn(1)) "
                'words \\(probeWords.a)\\(probeWords.b)"); '
                'print("probe shapes '
                "\\((probeSquare as! ProbeSquare).side) "
                "\\((probeBig as! ProbeBig).d) "
                "any \\(probeAny) tag \\(probeNamed.label) "
                "link \\(probeLink.count) "
                "fig \\(probeW) \\(probeH) "
                'list \\(probeHead) \\(probeNext)")\n',
                1,
            )
        )
        (self.staging / "work" / "code-swift-ui.script").write_text(
            "\n".join(SCRIPT) + "\n"
        )
        (project / ".code").mkdir(exist_ok=True)
        (project / ".code" / "run").write_text("build/hello\n")
        (project / ".code" / "breakpoints").write_text(BREAKPOINTS)
        # ninja's swift-frontend reads and writes the module cache here.
        (self.staging / "work" / ".swift-module-cache").mkdir()
        toolchain_disk.BuildDisk(
            self.image,
            VERSION,
            programs=tools,
            staging=self.staging,
            size_mib=1024,
            sdk_dir=build_dir / "sdk",
            clang_headers=TOOLS.parent / "deps/llvm/clang/lib/Headers",
            swift_embedded_module=build_dir / "src/user/swift_stdlib/module",
            swift_toolchain=SwiftToolchain(build_dir),
            swift_triple=TRIPLE[arch],
            swift_full_dir=build_dir / "src/user/swift_runtime",
            swift_cxx=True,
            user_sdk=True,
            dev_ux=arch,
        )

    def Stop(self):
        self.image.unlink(missing_ok=True)
        if self.staging is not None:
            shutil.rmtree(self.staging, ignore_errors=True)

    def QemuArguments(self):
        return toolchain_disk.QemuArguments(self.image)

    def Script(self, session):
        names = (
            "",
            "/main.swift",
            "/build.ninja",
            "/compile.rsp",
            "/link.rsp",
        )
        names += ("/toolkit.h", "/module.modulemap", "/Toolkit.apinotes")
        names += ("/.code", "/.code/run", "/.code/breakpoints")
        lines = [
            "sleep 3",
            "chown 1000 /opt/work /opt/work/.swift-module-cache",
            *(f"chown 1000 {PROJECT}{name}" for name in names),
            "compositor --log --dev --start "
            f'"code {PROJECT}/main.swift" '
            f'--start-role tester "uitest --script {SCRIPT_PATH}"',
        ]
        return Lines(("\n".join(lines) + "\n").encode())

    def Markers(self):
        return (PANIC_MARKER.encode(), b"usage: compositor")

    def Finished(self, clean_output):
        last = rf"^uitest: \[{len(SCRIPT)}\] exit".encode()
        return re.search(last, clean_output, re.MULTILINE) is not None

    def CheckTypes(self, text, result):
        rows = re.findall(r'ListItem "[+ -] (probe\w+ = [^"]*)"', text)
        for row in rows:
            print("TYPEROW", row)
        if PROBE_SET == "closures":
            # Addresses and closure numbers vary: check the shape only.
            shapes = {
                "a partial apply forwarder": r"probeThunk = closure \{fn "
                r"<partial apply forwarder[^>]*>, context 0x[0-9a-f]+\}",
                "a captured closure": r"probePartial = closure \{fn "
                r"<[^>]+>, context 0x[0-9a-f]+\}",
            }
            lacking = [
                n
                for n, pattern in shapes.items()
                if not any(re.match(pattern, r) for r in rows)
            ]
            if lacking or any("unsupported" in r for r in rows):
                return f"closure rows lack {lacking}{result.limit_note}"
            return None
        if len(rows) < 5:
            return f"fewer than five type rows{result.limit_note}"
        if PROBE_SET == "generics":
            wanted = {
                "a generic class": "probeGHeld = Crate 0x",
                "an optional generic class": "probeGOpt = some {Crate 0x",
                "an optional enum": "probeGMode = some {off}",
                "a nested optional reference": (
                    "probeGNested = some {some {0x"
                ),
                "an array of optionals": "probeGBoxes = count=2 {some {0x",
            }
            lacking = [
                n for n, t in wanted.items() if not any(t in r for r in rows)
            ]
            bad = [r for r in rows if "unsupported" in r or "<invalid>" in r]
            if lacking or bad:
                return f"generic rows lack {lacking} or are bad {bad}"
            return None
        if PROBE_SET == "gaps":
            gaps = {
                "an optional Substring": "probeOptSub = some {",
                "references in an enum": "probeRefs = {r1 = a {7}, r2 = b {",
                "a Result of two references": "probeResC = success {",
                "a failed Result": "probeResS = failure {ProbeErr 0x",
                "a Result of an existential": "probeResE = failure",
            }
            lacking = [
                n for n, t in gaps.items() if not any(t in r for r in rows)
            ]
            bad = [r for r in rows if "unsupported" in r or "<invalid>" in r]
            if lacking or bad:
                return f"gap rows lack {lacking} or are bad {bad}"
            return None
        want = {
            "spare-bit enums": "probeSpares = {num = q {true}, numEmpty = r, "
            "optNum = nil, optSome = some {p {false}}}",
            "a reference payload with empty cases": "probeSoles = {s1 = a {",
            "a thunk closure": "probeThunk = closure {fn <partial apply "
            "forwarder>, context 0x",
            "existentials": "probeExist = {maybe = some "
            "{ProbeSquare {side = 6}}, "
            "none = nil, tuple = {0 = 5, 1 = ProbeSquare {side = 6}}, "
            "list = count=2 {ProbeSquare {side = 6}, ProbeBig {",
        }
        lacking = [
            n for n, text in want.items() if not any(text in r for r in rows)
        ]
        if lacking:
            return f"the type rows lack {lacking}{result.limit_note}"
        bad = [row for row in rows if "unsupported" in row]
        if bad:
            return f"unsupported type rows {bad}{result.limit_note}"
        return None

    def Check(self, result):
        text = result.output
        if PANIC_MARKER in text:
            return f"the kernel panicked{result.limit_note}"
        failed = [item for item in ERRORS if item in text]
        if failed:
            return f"the session shows {failed}{result.limit_note}"
        late = text.split("compositor: ready", 1)[-1]
        if (
            "USERFAULT" in late
            or "out of memory" in late
            or "ended by signal" in late
        ):
            return f"a user program faulted{result.limit_note}"
        if TYPES:
            return self.CheckTypes(text, result)
        printed = re.search(
            r"probe pair (\d+) (\d+) id (\d+) fn (\d+) words (\w)(\w)", text
        )
        if printed is None:
            return f"the program printed no probe line{result.limit_note}"
        first, second, ident, called, word_a, word_b = printed.groups()
        shapes = re.search(
            r"probe shapes (\d+) (\d+) any (\d+) tag (\w+) link (\d+) "
            r"fig (\d+) (\d+) list (\d+) (\d+)",
            text,
        )
        if shapes is None:
            return f"the program printed no shapes line{result.limit_note}"
        side, deep, anything, label, links, width, height, head, after = (
            shapes.groups()
        )
        address = r"0x[0-9a-f]+"
        checks = {
            "the built window": r'Label "Hello from FeatherOS Swift"',
            "the click": r'Label "Clicked 1 times"',
            "the stop at the breakpoint": r"Stopped at breakpoint",
            "a Swift Array watch": (
                r'ListItem "[+ -] probeNumbers = count=3 \{10, 20, 30\}'
            ),
            "a Swift Optional watch": (
                r'ListItem "[+ -] probeMaybe = some \{7\}'
            ),
            "a heap Swift String watch": (
                r'ListItem "  probeText = \\?"a Swift string stored on '
                "the heap"
            ),
            "a Swift struct watch": (
                r'ListItem "[+ -] probePoint = \{x = 3, ratio = 1.5, tag = '
            ),
            "a Swift class watch": (
                r'ListItem "[+ -] probeBox = ProbeBox 0x[0-9a-f]+ '
                r'\{count = 5, title = \\?"box\\?"\}'
            ),
            "a generic Int struct watch": (
                rf'ListItem "[+ -] probePair = '
                rf"\{{a = {first}, b = {second}\}}"
            ),
            "a generic String struct watch": (
                r'ListItem "[+ -] probeWords = '
                rf'\{{a = \\?"{word_a}\\?", b = \\?"{word_b}\\?"\}}'
            ),
            "a closure watch": (
                r'ListItem "[+ -]? ?probeFn = '
                r"closure \{fn [^,]+, context 0x[0-9a-f]+\}"
            ),
            "the subclass of a base typed variable": (
                r'ListItem "[+ -] probeBase = ProbeKid 0x[0-9a-f]+ '
                rf'\{{id = {ident}, label = \\?"kid\\?"\}}'
            ),
            "an inline struct in a protocol value": (
                rf'ListItem "[+ -] probeSquare = ProbeSquare '
                rf"\{{side = {side}\}}"
            ),
            "a boxed struct in a protocol value": (
                r'ListItem "[+ -] probeBig = ProbeBig '
                r"\{a = 1, b = 2, c = 3, "
                rf"d = {deep}\}}"
            ),
            "an Any holding an Int": (
                rf'ListItem "[+ -] probeAny = Int {anything}   '
            ),
            "a class-bound protocol value": (
                rf'ListItem "[+ -] probeNamed = ProbeTag {address} '
                rf'\{{label = \\?"{label}\\?", n = 8\}}'
            ),
            "a multi-payload enum": (
                rf'ListItem "[+ -] probeFigure = rect \{{\{{0 = {width}, '
                rf"1 = {height}\}}\}}"
            ),
            "an indirect enum": (
                rf'ListItem "[+ -] probeList = node \{{\{{0 = {head}, '
                rf"1 = node \{{\{{0 = {after}, 1 = end\}}\}}\}}\}}"
            ),
            "a weak and an unowned reference": (
                rf'ListItem "[+ -] probeLink = ProbeLink {address} '
                rf"\{{count = {links}, next = ProbeLink {address}, "
                rf"up = some \{{ProbeLink {address}\}}\}}"
            ),
            "a nil weak reference": (
                rf'ListItem "[+ -] probeLeaf = ProbeLink {address} '
                r"\{count = 4, next = nil, up = nil\}"
            ),
            "an implicit closure": (
                r'ListItem "[+ -]? ?probeAuto = closure \{fn <implicit '
                r"closure #\d+ in hello>, context 0x0\}"
            ),
            "a Substring": (r'ListItem "[+ -]? ?probeSub = \\?"swift\\?"   '),
            "a Range": r'ListItem "[+ -]? ?probeRange = 2\.\.<7   ',
            "a Set": r'ListItem "[+ -] probeSet = count=1 \{5\}   ',
            "a Dictionary": (
                r'ListItem "[+ -] probeDict = count=1 \{\\?"k\\?": 1\}   '
            ),
            "a Result": r'ListItem "[+ -] probeResult = success \{4\}   ',
            "a Character": r'ListItem "[+ -]? ?probeChar = \\?"z\\?"   ',
            "an ArraySlice": (
                r'ListItem "[+ -] probeSlice = count=2 \{20, 30\}   '
            ),
            "the closure result": rf"fn {called} words",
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
