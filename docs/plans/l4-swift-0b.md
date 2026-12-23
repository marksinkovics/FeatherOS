# L4 stage 0b: SwiftCompilerSources for FeatherOS (result)

**Date:** 2026-12-22. Branch `feat/l4-0b`. Plan: `docs/plans/l4-swift.md`. Compile only, no link.

## Result

`./build.sh --arch <arch> swift-in-swift` (`tools/swift/build_swift_in_swift.sh`) builds all four modules, Basic, AST, SIL, Optimizer (165 `.swift` files), on both architectures with the pinned host `swiftc` 6.4.2. No source patch. Output in `build/<arch>/swift-compiler/`: `<Module>.o`, `<Module>.swiftmodule`, `libswiftCompilerModules.a`, logs.

| Build | x86-64 .a | aarch64 .a | Time (x86-64) |
|---|---|---|---|
| `-Onone` | 12.8 MB (Basic 120 KB, AST 622 KB, SIL 4.96 MB, Optimizer 6.10 MB) | 12.9 MB (124 KB, 660 KB, 5.13 MB, 6.00 MB) | 3 s |
| `-O` without CMO | 8.6 MB | 8.9 MB | 41 s |
| `-O -cross-module-optimization` (as upstream's Release) | 10.2 MB (79 KB, 524 KB, 4.00 MB, 4.64 MB) | not measured | 84 s |

aarch64 `-Osize -cross-module-optimization`: 9.9 MB (AST 574 KB, SIL 4.32 MB, Optimizer 3.95 MB). Set `SWIFT_OPT=-O` (or `-Osize`); the default is `-Onone`.

## Approach: (b) a script, not Swift's CMake

The upstream CMake (`add_swift_compiler_modules_library`) is one `swiftc -wmo -parse-as-library` call per module, in order Basic, AST, SIL, Optimizer. A script reproduces it in 100 lines without configuring LLVM, Swift and their host tools; 0a's C++ check is a script too. 0c can still call the same flag set from a CMake or ninja file.

## Flags (differences from upstream hosttools mode)

- Not Embedded. The sources use the full standard library and C++ interop; the CMake has no Embedded flag. They build against our full-Swift `Swift.swiftmodule` and resource dir (`build/<arch>/src/user/swift_runtime`, from `./build.sh build`), `-target <arch>-...-elf`, `-runtime-compatibility-version none`, `-Xfrontend -disable-stack-protector`.
- Upstream's set kept: `-parse-as-library -wmo -cxx-interoperability-mode=default -Xfrontend -validate-tbd-against-ir=none -Xfrontend -disable-target-os-checking -Xcc -std=c++17 -Xcc -DCOMPILED_WITH_SWIFT -Xcc -DSWIFT_TARGET -Xcc -DNDEBUG`, the `IB*` undefs, `-disable-implicit-string-processing-module-import`, `-disable-legacy-type-info`, plus `-disable-implicit-concurrency-module-import`.
- `-Xcc -DPURE_BRIDGING_MODE`: the bridging functions are out-of-line, defined by `lib/*/…Bridging.cpp`. Upstream picks INLINE for release builds; PURE avoids a second Swift/C++ inlining dependency and is what Debug uses.
- Clang include paths: LLVM, generated LLVM (`clang-work/build/include`), clang, generated clang, `deps/swift-compiler/include`, a generated `swift/Config.h` (all options 0), SwiftShims.
- C++ library: LLVM libc++ as for 0a, but through `build/<arch>/swift-compiler/libcxx-headers/` (symlinks to every header except `module.modulemap`). With libc++'s module map clang builds a `std` module and fails (`mbstate_t`, `wmemcmp`... "unresolved using declaration": our libc has no `wchar.h`, and libc++ was built without wide characters or localization); textual headers avoid it. The `FeatherLibC` module is not imported: the sources import no libc.
- Needs the `clang` action's generated headers (`build/<arch>/clang-work/build`); the action stops with a message if they are missing.

## Regex parser

`SWIFT_BUILD_REGEX_PARSER_IN_COMPILER` is a C++ define of `lib/Parse` and `lib/Sema` only; `SwiftCompilerSources` does not look at it. CMake forces it off without `SWIFT_BUILD_SWIFT_SYNTAX`, and the 0a C++ check already builds with it 0 (`Lexer::tryScanRegexLiteral` returns no regex, `TypeCheckRegex` is unreachable). Decision: keep it off in 0c; regex literals (`/.../`, `#/.../#`) are then rejected by the on-device compiler. It comes back with the ASTGen/swift-syntax stage, since the owner decided macros stay in; no separate work.

## Link check

`nm` on the `-O` x86-64 library: 1230 undefined symbols, none unexpected.

| Group | Count | Source |
|---|---|---|
| Swift standard library and runtime (`$s...`, `swift_*`) | 264 | all defined in `Swift.o` and the `swift_runtime` archives (0 missing) |
| libc | 5 | `free`, `malloc_usable_size`, `memcpy`, `memmove`, `memset`: all in our libc |
| Bridging C++ (`_Z...Bridged*`, `SIL*`, `register*`) | 961 | `lib/AST/Bridging`, `lib/SIL/Utils/SILBridging.cpp`, `lib/SILOptimizer/Utils/OptimizerBridging.cpp`, `lib/Basic/BasicBridging.cpp`. Names found in those sources or their `*BridgingImpl.h` (macro-generated `Bridged*_asDecl` and `ASSERT_inBridgingHeader` not matched by text; 0c settles it by linking) |

The Swift side has no reference to `dlopen` or other missing libc calls.

## Effort for 0c

Unchanged: L. 0b adds the Swift half as a ready library; 0c must link it with the C++ objects and `swift_runtime` (full-Swift link line from `src/user/CMakeLists.txt`, `featheros_add_full_swift_program`), call `initializeSwiftModules()` from the frontend, and pick `-O` (about 10 MB per architecture; the `-Onone` 13 MB is also acceptable on the device).

## Risks

- Link not tried: duplicate or missing symbols appear only in 0c; the Swift runtime in the compiler binary doubles as the device's full-Swift runtime and adds metadata/conformance sections (`__swift5_*`) the linker script must keep.
- The sources are version-locked: host `swiftc` 6.4.2 reads them; a changed pin needs a rerun.
- `libcxx-headers` hides libc++'s module map from Swift for these modules only; the C++ libraries use textual includes as well, so consistent. A future libc++ with wide characters could drop the workaround.
- `-O` with CMO takes 84 s per architecture on the host; the resulting .a does not run on the device before 0c.
