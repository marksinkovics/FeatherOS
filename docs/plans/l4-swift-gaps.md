# L4 Swift gaps (regex literals, implicit imports, toolkit, packages)

**Status:** 2026-12-23, branch `feat/swift-gaps`. Matrix 770-775; toggles `SWIFT_GAPS_TEST`, `SWIFT_TOOLKIT_DIRECT_TEST`, `SWIFT_PACKAGE_TEST`.

## Results

| Gap | Result |
|---|---|
| Regex literals | Work on both arches. The compiler only needed `-DSWIFT_BUILD_REGEX_PARSER_IN_COMPILER=1` (`tools/swift/build_swift_cxx.sh`); `_CompilerRegexParser` was already built for ASTGen. Bare `/re/` needs `-enable-bare-slash-regex` in the frontend arguments (Swift 5 mode); `#/re/#` works without. |
| Implicit `_Concurrency` | Works. `shouldImportConcurrencyByDefault` returned false for the `-none-elf` triples and `DisableImplicitConcurrencyModuleImport` defaulted to true; both changed in `tools/swift/swift-compiler.patch`. Async main, `Task`, actors, `async let` and `withTaskGroup` compile with no import (770/771). |
| Toolkit used directly | 772/773. The toolkit classes with virtual methods or no copy are not imported by Swift C++ interop. A clang API notes file (`Toolkit.apinotes`, `SwiftImportAs: reference`, immortal retain and release) next to the module map imports `Window`, `Label`, `Application` without header changes or flags. Reference types cannot be constructed from Swift, and `unique_ptr` and `std::function` do not cross, so a small inline factory header (`toolkit.h`: create peer, connection, application, add label and button with a C callback) remains. Much thinner than the old shim: no `GuiShim::Run`. |
| Multi-file build | 774/775. Library module `Shapes` compiled with `-wmo -emit-module-path`, then `main.swift` and `format.swift` each with `-primary-file`, linked with `ld.lld`. x86-64: library 45 s, main 23 s, format 19 s, link 153 s under load. |
| -O memory | Not measured in this lane: a `SWIFT_FULL_BIG_OPT=O` run through `build.sh smoke` hit the smoke harness time limit under load (two other lanes ran). Run matrix 718/719 with `SWIFT_FULL_BIG_OPT=O` and `SWIFT_EMB_COMPILE_PAGES` lists. Macro limits (750/751, 48,300 / 46,250 against peaks 42,908 / 40,105) were not re-derived. |

## Floors

- Toolkit window program, compile: x86-64 fails at 74,000 and 77,000 pages (`LLVM ERROR: out of memory`), peak 80,592 unconstrained; AArch64 peak 77,854. Case limits 84,600 / 81,800 (peak + 5%, the exact floor lies between 77,000 and 80,592 on x86-64). Link: x86-64 peak 73,180, AArch64 75,577; limits 77,700 / 79,800 pass.
- Library plus app (774/775): compile peaks 43,966 (lib) / 41,146 on the limits 48,300 / 46,250; link limits 52,500 / 68,300. These are the 150-line program's limits, not bisected below.
- 770/771: limits 48,300 / 46,250 compile and 52,500 / 68,300 link, not bisected.

## Remaining

- Floors bisected for 770/771, 774/775; a -O run; macro limits.
- `GuiShim` can be dropped once the factory header is folded into the toolkit headers.
- A smoke run needs a test build (`KERNEL_TESTS=ON`): the compositor rejects `--start-role tester` otherwise (usage text, exit 1).
