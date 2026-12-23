# L4 stage 3: full Swift on the device (floors, a real program, macros)

Plans: `l4-swift.md`, `l4-swift-s1.md`, `l4-swift-0c.md`, `l4-plugin.md`. Matrix 710-719 and 752/753 here; times are QEMU under load from other lanes.

## Floors (`withpages`, pages of 4 KiB)

| Case | x86-64 compile | x86-64 link | AArch64 compile | AArch64 link |
|---|---|---|---|---|
| full hello | 39,000 | 50,000 | 40,000 passes, 38,000 fails (`LLVM ERROR: out of memory`) | 65,000 passes (64 s), 60,000 does not finish in 300 s |
| `swiftfull_big` -Onone | 46,000 passes, 44,000 crashes | 46,000 passes (26 s) | 44,000 passes, 42,000 fails | 62,000 passes (31 s) |
| Embedded 130 lines | - | - | - | (14,000, 14,500] |

Case limits are the measured floor plus 5 percent: full hello 41,000/42,000 compile, 52,500/68,300 link; big program 48,300/46,250 compile, 52,500/68,300 link (x86-64/AArch64). A link below its floor on AArch64 thrashes instead of failing, so a sweep must go downward and ends the boot at the first hang.

## A 150-line program (`tools/smoke/cases/swiftfull_big.swift`, matrix 718/719)

Protocols with default implementations, structs with mutating methods, enums with associated values, `throws`/`try`, `Result`, generics, `Set`, `Dictionary(grouping:)`, lazy sequences, `sequence(state:)`, closures, interpolation, String methods. Output equals the host run on both arches.

| | compile | link | run |
|---|---|---|---|
| x86-64 -Onone | 65 s | 132 s (131,072 pages) | ok |
| x86-64 -O | 43 s | 106 s | ok |
| AArch64 -Onone | 37 s | 68 s | ok |
| AArch64 -O | 62 s | 69 s | ok |

`SWIFT_FULL_BIG_OPT=O` selects -O. `RegexBuilder` was added to the Swift module list of the toolchain disk.

## Features probed (`swiftprobe/`, matrix 752/753, `SWIFT_FULL_PROBE_TEST`)

Work, both arches: runtime `Regex("...")`, `RegexBuilder`, `matches(of:)`, property wrappers, result builders, `@dynamicMemberLookup`, key paths, `Mirror`, `any` existentials, `actor`, `Task`, `async let`. -O compile of the p3 mix takes 150-180 s.

Fail:
- `withTaskGroup` / `group.addTask` (p1, p7): `swift-frontend` crashes with SIGSEGV in the type checker (`ExplicitCaughtTypeRequest`). Cause: the frontend is built without `SWIFT_BUILD_SWIFT_SYNTAX`, so `MacroDefinitionRequest` cannot resolve the stdlib's builtin macro `#isolation` (the default argument of `isolation:`). Workaround: pass `isolation: nil` (p8 passes on AArch64).
- Regex literals `/.../`: "'/' is not a prefix unary operator", because the compiler-side regex parser (`_CompilerRegexParser`) is not built in.
- `_Concurrency` is not imported implicitly; `import _Concurrency` fixes it.

A patch of the non-swift-syntax branch of `MacroDefinitionRequest` (`lib/Sema/TypeCheckMacros.cpp`) that text-matched `Builtin.IsolationMacro` and `Builtin.ExternalMacro` compiled but did not stop the crash (x86-64 p1/p7 still SIGSEGV), so it was dropped. The root cause is not found. p1 and p7 run only with `SWIFT_FULL_PROBE_ALL=1`.

## Macros on the device (matrix 750/751): not done

`-load-plugin-executable` needs the `SWIFT_BUILD_SWIFT_SYNTAX` half of the compiler: about 30 C++ files (Sema, Parse, AST, Frontend, IDE, Basic) and the Swift libraries `swiftASTGen`, `swiftMacroEvaluation` (Macros.swift, PluginHost.swift, SourceManager.swift) and `swiftBasicSwift` (about 15,000 lines), compiled with swift-syntax modules the build does not make yet (`SwiftLexicalLookup`, `SwiftWarningControl`, `_CompilerRegexParser`) and the clang modules `ASTBridging` and `BasicBridging`. It also needs real `swift_Basic_createStaticBuildConfiguration` and the `swift_Macros_*` / `swift_ASTGen_*` entry points the 0c stubs removed. The link grows by the swift-syntax code (about 10-15 MB at -O). Estimate 1-2 days plus about 20 min per C++ rebuild per arch; not a stub-level fix. The plugin executable itself already runs on the device (`l4-plugin.md`, matrix 690/691), so the device-side half (spawn over pipes) is known to work.

## Next (stage 4, C++ interop)

- Land the builtin-macro patch (below) so `withTaskGroup` works without `isolation: nil`.
- Build the ASTGen half for macros, then 750/751.
- Stage 4: `-cxx-interoperability-mode=default` with our libcxx headers on the disk; expect more memory than 48,300 pages (Clang importer).
