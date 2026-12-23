# L4 stage 0a follow-up: the Swift compiler's C++ compiles completely

**Date:** 2026-12-22. Branch `feat/l4-cxx-fix`. Follows `docs/plans/l4-swift-0a.md`. Same flags (host `swift-6.4.2-RELEASE` clang-21, `<arch>-unknown-none-elf`, LLVM libc++, our libc headers, `-fno-exceptions -fno-rtti -std=c++17`). Run: `tools/llvm/swift_syntax_check.sh <arch> <toolchain-bin> build/<arch> <lib>...` (`OBJECTS=1` for objects; a name with a `/` is a path under the source root, `tools/driver`). It needs a `build/<arch>` with `llvm-runtime/` and `clang-work/build/{include,tools/clang/include}` (generated LLVM and clang headers) and `build/clang-host/bin/llvm-tblgen`.

## Result

| | x86-64 before | after | aarch64 before | after |
|---|---|---|---|---|
| `.cpp` in 35 library directories under `lib/` (972) | 958 ok, 14 fail | 969 ok, 0 fail, 3 excluded | first pass 26 failed | 969 ok, 0 fail, 3 excluded |
| `-O0 -c` to objects, all of them | not run | 969 objects, 820 MB, 450 s | not run | 969 objects, 888 MB, 568 s (10 jobs, a loaded machine) |
| 14 tool mains under `tools/` | not run | 8 ok, 6 fail | not run | 8 ok, 6 fail |

Largest libraries as objects (x86-64 / aarch64 MB, seconds): SILOptimizer 190 / 204, 105 s; Sema 149 / 158, 42 s; AST 143 / 153, 46 s; IRGen 80 / 87; SIL 72 / 79; ClangImporter 46; SILGen 47. All 42 directories under `lib/` were run; `ASTGen`, `Macros`, `CompilerSwiftSyntax`, `SwiftSyntax`, `SwiftRemoteInspection` and `SwiftRemoteMirror` hold no `.cpp` in this tree. The clang-generated headers for aarch64 came from the x86-64 and aarch64 `clang-work` of L2; they differ only in `llvm/Config`.

## Fixes (all in `tools/swift/swift-compiler.patch` unless noted; none in `llvm.patch`)

| Cause | Fix |
|---|---|
| No localization in libc++: `istringstream` (`Basic/Fingerprint.cpp`), `fstream` (`SILOptimizer/PassManager/PassManager.cpp`, `Utils/InstOptUtils.cpp`), `ostream_iterator` (`Frontend/DiagnosticHelper.cpp`) | Source patched to `StringRef::getAsInteger`, `llvm::MemoryBuffer` with `line_iterator`, and a plain loop. No libc++ change. |
| `__unix__` not defined for the target (`Driver/ToolChains.cpp`, `Driver/PluginPaths.h`, `DriverTool/swift_synthesize_interface_main.cpp`) | `|| defined(__featheros__)` at each test (the compile defines `__featheros__`). Not a global `-D__unix__`, which would change LLVM and libc++ behaviour. |
| `uuid/uuid.h` | `tools/swift/stubs-inc/uuid/uuid.h`: header-only, `arc4random_buf`, version-4 UUIDs for both generators. |
| `std::regex` (`IDE/SyntaxModel.cpp`) | Guarded by `__featheros__`: URL detection in doc comments is off (`searchForURL` returns true). |
| `size_t` is `uint64_t` (`DriverTool/swift_dependency_tool_main.cpp`) | `__featheros__` joins the `__linux__` test. |
| `ClosureSpecializer.cpp` | Excluded in the script (CMake builds it only without Swift-in-Swift). |
| `clock_t`, `clock`, `CLOCKS_PER_SEC`, `atan2l`, `iswalnum`/`iswdigit`/`iswspace`, `wcslen`, `wcstol`, `wint_t` | Libc gaps: `docs/plans/l4-libc-gaps.md`; `tools/swift/stubs-inc/swift_libc_gaps.h` is `-include`d by the check until `src/libc` has them. |

## Remaining gaps

- `lib/StaticMirror` (2 files) excluded: `RemoteInspection/TypeRefBuilder.h` writes through `std::ostream` (`std::cerr`, `std::endl`, `operator<<`), which libc++ without localization lacks. A reflection tool, not part of `swift-frontend`. Turning localization on would fix it and the tools below; it needs libc locale functions.
- Tool mains that fail: `swift-demangle`, `swift-demangle-yamldump` (`std::cin`), `lldb-moduleimport-test` (`ifstream`), `swift-refactor` (`std::regex`), `libStaticMirror` (as above), `swift-stdlib-tool` (Apple `copyfile.h`). None is part of the compiler. `tools/SourceKit` (46 files) not tried.
- Still not covered: the link (undefined symbols), `SwiftCompilerSources` and the Swift bridging build, `stdlib/public/runtime` C++, `-O2` codegen, anything run on the device. Object size is `-O0` without `-g`; a release build is smaller, the link will drop unreferenced code only with `--gc-sections`.
