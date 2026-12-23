# L4 stage 0a: the Swift compiler's C++ against FeatherOS (spike result)

**Date:** 2026-12-22. Branch `feat/l4-0a`. Plan: `docs/plans/l4-swift.md`. Syntax-only compiles (`-fsyntax-only`), no codegen and no link; both architectures; host toolchain `swift-6.4.2-RELEASE` clang-21 cross-compiling to `<arch>-unknown-none-elf` with the L2 flags (`tools/llvm/cfg-clang.sh`): LLVM libc++ headers, `stubs-inc`, our libc headers, `-fno-exceptions -fno-rtti -std=c++17`.

## What was fetched

| Item | Size |
|---|---|
| `deps/swift-compiler`: `swiftlang/swift` at `swift-6.4.2-RELEASE`, shallow sparse clone (`include/ lib/ tools/ stdlib/include stdlib/public/{SwiftShims,runtime} SwiftCompilerSources cmake utils bindings`) | 137 MB on disk (107 MB tree, 29 MB `.git`, 24 MB pack) |
| `deps/swift-cmark` (`swift-cmark` at the same tag) | 2.9 MB |
| `deps/swift-syntax` (same tag, full shallow clone, spike only) | 14 MB |

`./build.sh swift-compiler-fetch` fetches the first two (sparse list set on each run, patch `tools/swift/swift-compiler.patch` applied from a clean tree, as for LLVM). `deps/` is not committed.

## Approach

`tools/llvm/swift_syntax_check.sh <arch> <toolchain-bin> <build-dir> <lib>...` compiles every `.cpp` of the named `lib/<Name>` directories (a glob, not Swift's CMake lists) with the flags above. Generated inputs it makes itself: `swift/Config.h` (all options 0), `swift/Option/Options.inc` and `SwiftCacheToolOptions.inc` (host `llvm-tblgen`), `SortedCFDatabase.def` (`utils/gyb.py`), `swift/Runtime/CMakeConfig.h`, empty revision `.inc` files. LLVM and clang generated headers come from an existing `build/<arch>/clang-work/build`. The full Swift CMake build was not tried: the script was faster to a result.

## Result

972 `.cpp` files in 35 library directories. After the config fixes (below), x86-64: 958 compile, 14 fail (aarch64: same failing set as x86-64 before the last round; the last round was run on x86-64 only). Failing files by cause:

| # | Cause | Files | Example | Fix |
|---|---|---|---|---|
| 1 | libc++ built without wide characters: `std::basic_string<wchar_t>` in `StableHasher.h`; affected 845 files through one header | 1 header | `implicit instantiation of undefined template 'std::char_traits<wchar_t>'` | Patch: drop the overload (in `tools/swift/swift-compiler.patch`). S |
| 2 | libc++ built without localization: `<sstream>`, `<fstream>`, `std::cerr`, `ostream_iterator` | 6 (Basic/Fingerprint, SILOptimizer/PassManager and InstOptUtils, Frontend/DiagnosticHelper, StaticMirror x2 via `TypeRefBuilder.h`) | `std::basic_fstream<char>` undefined | Patch the call sites to `raw_fd_ostream`/`std::string` (as `llvm.patch` did for clang), or turn localization on in our libc++ (it was off because of libc locale gaps). S-M |
| 3 | Libc gaps: `clock_t`, `std::clock`, `CLOCKS_PER_SEC`; `atan2l` (libc++ `<complex>`) | 3 (Migrator/Diff.h, DriverTool/swift_parse_test_main, SILOptimizer/AddressLowering) | `unknown type name 'clock_t'` | Libc additions. S |
| 4 | Host OS test: `__unix__` is not defined for our target | 1 (Driver/ToolChains.cpp, `#error Unknown compiler host`) | `#error Unknown compiler host` | Define `__unix__` for the build or patch the test. Other OS tests (8 files test `__linux__`, 22 `__APPLE__`, 39 `_WIN32`) do not break the compile: the POSIX fallback is taken. S |
| 5 | `libuuid` (`<uuid/uuid.h>`) | 1 (Basic/UUID.cpp) | `fatal error: 'uuid/uuid.h' file not found` | Patch UUID.cpp to our `getrandom` or write a 20-line `uuid` shim. S |
| 6 | `size_t` and `uint64_t` are the same type | 1 (DriverTool/swift_dependency_tool_main.cpp) | `redefinition of 'ScalarTraits<unsigned long>'` | A tool main; not needed for `swift-frontend`. Skip |
| 7 | `std::regex` | 1 (IDE/...) | `no type named 'regex' in namespace 'std'` | Patch (`llvm.patch` already does this for clang) or drop IDE. S |
| 8 | Built by design only with Swift sources | 1 (SILOptimizer/IPO/ClosureSpecializer.cpp) | `ClosureSpecializer.h` not found | Not part of the build with `SWIFT_ENABLE_SWIFT_IN_SWIFT`; excluded in CMake. 0 |

The first pass (without the config fixes) failed 864 of 972: 845 of them were cause 1 alone, the rest missing include directories (`lib/<Lib>` private headers), `SWIFT_VERSION_MAJOR/MINOR`, `SWIFT_ENABLE_SWIFT_IN_SWIFT`, generated files, cmark, and `stdlib/public/runtime` (not in the first sparse list).

Libraries that compile clean (27 of 35): Threading, Demangling, Option, AST (147 files), Parse, Sema (93), SIL (75), SILGen, IRGen (70), Serialization, ClangImporter (23), Markup, Refactoring, FrontendTool, LLVMPasses, PrintAsClang, Index, DependencyScan, APIDigester, ASTSectionImporter, ConstExtract, Immediate, Localization, RemoteAST, SymbolGraphGen, Tooling, IDETool, SwiftDemangle. With one or two files failing: Basic (2 of 43), SILOptimizer (4 of 240; one by design), Frontend (1 of 22), IDE (1 of 40), Driver (1 of 12), DriverTool (2 of 15), Migrator (1 of 7), StaticMirror (2 of 2).

All of this is syntax and type checking. Not covered: link errors and missing libc symbols (the `nm -u` list in the plan stays the guide), template instantiation that happens only at codegen, `SwiftCompilerSources`, the Swift-bridging (`include/swift/Bridging`, `BRIDGING_MODE`) build, `lib/ASTGen` and `lib/Macros` (need swift-syntax).

## swift-syntax

Fetched `swift-syntax` at `swift-6.4.2-RELEASE` and compiled its modules with the host `swiftc` for `x86_64-unknown-none-elf`, using the full-Swift flags of `src/user/CMakeLists.txt` (our `Swift.swiftmodule`, resource directory and `FeatherLibC`, `-Onone`): SwiftSyntax (87 files, 29.6 MB object), SwiftDiagnostics, SwiftParser, SwiftBasicFormat, SwiftParserDiagnostics, SwiftSyntaxBuilder, SwiftIfConfig, SwiftLexicalLookup, SwiftOperators, SwiftSyntaxMacros, SwiftSyntaxMacroExpansion, SwiftCompilerPluginMessageHandling, SwiftCompilerPlugin: all 13 compile, 43 MB of objects in total, no source change. Four flags were needed that SwiftPM passes: `-package-name swift-syntax`, `-enable-upcoming-feature InternalImportsByDefault` (the macro expansion modules), `-Xfrontend -import-module -Xfrontend FeatherLibC` (the plugin message handling uses `read`, `write`, `dup`, `close` and imports a libc only under `canImport(Glibc/Darwin/Musl/ucrt)`; a real build patches the import), and the `_SwiftSyntaxCShims` and `_SwiftLibraryPluginProviderCShims` module maps. Not tried: linking, the `swift-plugin-server`/macro plugin executable (the only part with `dlopen` use in `_SwiftLibraryPluginProviderCShims/LoadLibrary.c`; an executable plugin does not need it), `-O`, aarch64, running anything. The host-side `ASTGen`/`CompilerSwiftSyntax` glue (the compiler's own use of swift-syntax) is separate Swift code in `lib/` and `SwiftCompilerSources`; not tried.

## Estimate for 0b and 0c

| Step | Work | Size |
|---|---|---|
| 0b | `SwiftCompilerSources` (SIL optimizer in Swift, Embedded) plus the C++ bridging headers, with the host `swiftc`; the same for ASTGen/Macros if macros stay in | M (2-3 days) |
| Patches | Causes 1 to 5 and 7 as `tools/swift/swift-compiler.patch` plus libc additions (`clock`, `clock_t`, `atan2l`, `pread`, `pthread_rwlock_*`) | S (1 day) |
| 0c | A real build of the libraries (CMake over `lib/`, or a ninja file generated from the file lists, with the generated `.inc` and `.def` files and `swift-def-to-yaml-converter`), then the link with `ldwrap.py`, strip, unresolved-symbol list; the clang libraries (L2) linked in, ClangImporter against our `llvm.patch` clang | L (4-6 days) |
| swift-syntax | A cross build of the macro stack for both targets as a library and a plugin executable; the import patch | M (2 days) |

## Risks

- Link size and the unresolved-symbol list are unknown; the syntax pass hides every definition the code needs from our libc and the LLVM support library.
- `SwiftCompilerSources` and the bridging layer are the only parts not looked at, and `-enable-experimental-feature Embedded` for 6.4.2's optimizer sources is unproven for a 2-arch cross build.
- Localization off in libc++: 6 files now, more when `swift-frontend`'s tools and the diagnostics printer are added. Turning it on needs libc locale functions (`docs/posix.md`).
- The device compile peak (stage 1) is still an estimate; the 131,072-page ceiling is only an assumption.

## Recommendation

Go. 958 of 972 files already compile with one one-line source patch and four config fixes; none of the failures is structural. The Swift C++ is no worse than clang's for us; the open risks are the Swift-in-Swift part (0b), the link, and the memory measure, all of which a continued 0b/0c settles. Order: 0b next (host only, parallel), then the patch file and libc additions, then 0c.
