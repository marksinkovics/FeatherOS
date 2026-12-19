# Spike L0: the Swift frontend on FeatherOS

**Status:** findings, 2026-12-17. Measure and analyse only; nothing was built for FeatherOS and nothing in `build/`, `deps/`, `src/` or another doc was changed. Scratch (sources, measurement scripts and logs): `/private/tmp/claude-501/s/163427441115/scratchpad/spike-swift/`. Sizes S/M/L as in `docs/plans/gui-plan.md`. Anything not measured or read in code is marked "unchecked".

## Verdict

**Unknown, leaning feasible.** No hard blocker found: every run-time need of the frontend is either already in FeatherOS or removable by an OS change of size S to M, or a build option, or a small patch. But the compiler cannot be built the way the owner's constraint wants ("no Swift written parts"), the riskiest step (cross-compiling 53 494 lines of Swift-in-Swift, with C++ interop over the compiler's own headers, against our C++ library) has never been tried, and upstream supports none of this configuration. Only a build attempt settles it.

## 1. How the toolchain is pinned, and host numbers

- `.swift-version` is `6.4.2`. `build.sh` (`_swift_compiler`) uses `$SWIFTC`, else the toolchain `swiftly use --print-location` prints: `/Users/marksinkovics/Library/Developer/Toolchains/swift-6.4.2-RELEASE.xctoolchain` (`usr/bin/swiftc`). Xcode's swiftc is not used. The runtime sources come from the tag `swift-6.4.2-RELEASE` (`deps/swift`, sparse, patched by `src/user/swift_concurrency/swift.patch`).
- All numbers below are **host-build numbers**: the toolchain's own `swift-frontend` (a universal Mach-O; the host is arm64 macOS, 36 GiB RAM), compiling for `x86_64-unknown-none-elf`, run through `swiftc` with the exact command lines of `build/x86_64/build.ninja` (only `-o` and `-module-cache-path` redirected to the scratchpad). Peak RSS from `/usr/bin/time -l` is the largest process in the tree (the frontend). It includes pages of shared libraries and of memory-mapped files, so it is not a FeatherOS number (baseline: `swift-frontend -version` 36.7 MiB, an empty macOS compile 66.6 MiB).
- Debug flags are the default build (`-Onone -g`); "-O" is the Release flag set. Warm = module cache already filled; cold = empty cache (the Clang module for `FeatherLibC` is built). Warm values are the same in two runs within 1 percent unless a range is given.

| Case (source) | Lines | Mode | Wall (s) | Peak RSS (MiB) |
|---|---|---|---|---|
| (a) `hello.swift`, Embedded | 177 | -Onone -g warm / cold | 0.66 / 1.52 | 170.6 / 177.3 |
| (a) same | | -O warm | 0.66 | 170.5 |
| (b) `fullswiftbench` (swiftbench + life/grid.swift), full Swift | 303 + 297 | -Onone -g warm / cold | 0.21 / 0.27 | 101.2 / 107.8 |
| (b) same | | -O warm | 0.76 to 0.98 | 119.9 to 127.9 |
| (b) `fullhello`, full Swift | 67 | -Onone -g warm / cold | 0.11 / 0.18 | 84.1 / 90.5 |
| (b) `fullcodable`, full Swift | 163 | -Onone -g warm | 0.18 | 101.6 |
| (b) same | | -O warm | 0.52 to 0.70 | 113.6 to 121.2 |
| (c) `wickdeep` (15 files plus `featherfall/random.swift`, the largest in `src/user`), Embedded plus C++ interop | 4 397 | -Onone -g warm / cold | 1.82 / 2.19 | 234.3 / 242.0 |
| (c) same | | -O warm | 1.93 to 1.98 | 234.3 to 240.9 |
| (c) `featherfall` (second largest), Embedded plus C++ interop | 1 982 | -Onone -g warm | 0.95 | 174.5 |
| (c) same | | -O warm | 1.04 | 174.1 |
| (d) `fullcxxinterop`, full Swift importing C++ (`swift_cxx`, libc++ shim) | 78 | -Onone -g warm / cold | 0.34 / 0.89 | 176.5 / 207.7 |

Caveats: the C++-interop programs listed under (d) and (c) are the only ones that import C++ headers; `wickdeep` is both the largest program and a C++-importing one. Full-Swift programs are cheap because `FeatherSupport` and the standard library are precompiled `.swiftmodule` files. A full-Swift compile of a program the size of `wickdeep` was not measured (none exists). Nothing was measured on FeatherOS; the frontend there would run under QEMU TCG or on the T480, slower by an amount that is unchecked.

### Files a compile reads at run time (x86-64 Debug build tree unless noted)

| File | Size | Used by |
|---|---|---|
| `swift-frontend`, x86_64 slice (the arm64 slice is 166 545 568 B) | 179 447 104 B (171 MiB) | all; the toolchain's `swift-driver`/`swiftc` is 230 720 B and needs Foundation |
| swift-syntax as 14 dylibs (`lib/swift/host/compiler/lib_Compiler*.dylib`, without `lib_InternalSwiftScan`) | 48 918 880 B | macros, new parser; not in the static link question below |
| `Swift.swiftmodule` Embedded, built by `featheros_add_swift_stdlib` (`swift_stdlib/module`) | 21 848 908 B (Release: same size) | Embedded programs |
| `Swift.swiftmodule` full (`swift_runtime/module`), `SwiftOnoneSupport`, `_StringProcessing`, `_RegexParser`, `Cxx`, `CxxStdlib` | 17 629 216 + 220 208 + 552 236 + 1 153 408 + 207 620 + 186 236 B | full Swift |
| `FeatherSupport.swiftmodule`, Embedded / full | 1 735 276 / 236 092 B | all |
| libc headers (`src/libc/include`), module map, libcxx headers | 244 KiB, 4 KiB, 1 292 KiB (`du`) | Clang importer |
| Clang resource headers (`lib/clang/21/include`) | 15 MiB on the host (only a few are read; which ones: unchecked) | Clang importer |
| Clang module cache, `FeatherLibC` / with C++ interop | 0.6 MiB (hello) / 14 MiB (`fullcxxinterop`) | Clang importer; built by the frontend itself on the first compile |
| `libswiftUnicodeDataTables.a` (Embedded, at link only) | 826 540 B | link |

`-emit-dependencies` lists only 4 to 31 files per program (sources, `.swiftmodule` files); the Clang-side headers are not in it. `swiftc -###` of `hello` shows one job: a single `swift-frontend -frontend -c`, with `-in-process-plugin-server-path` and two `-plugin-path` entries the driver adds (absent paths are harmless; unchecked on FeatherOS).

## 2. Build anatomy (sources of `swift-6.4.2-RELEASE`, scratch copies)

`swift-frontend` (`tools/driver/CMakeLists.txt`) is `driver.cpp` linked with `swiftDriverTool` and `swiftCompilerModules`, and, when `SWIFT_BUILD_SWIFT_SYNTAX` is on, `swiftCore` plus the swift-syntax libraries. Through `swiftDriverTool` it links all of: the Swift C++ compiler (`lib/` 44 MiB of source, `include/` 15 MiB), the Swift fork of LLVM, Clang (in process: the Clang importer, and `-Xcc` flags go to it), cmark-gfm (doc comments, `lib/Markup`), zlib (`otool -L` shows `libz`), and the Swift written parts.

| Part | Written in | Needs a Swift host compiler to build | Can it be dropped |
|---|---|---|---|
| Swift compiler `lib/` | C++ | no | no |
| LLVM, Clang (`swiftlang/llvm-project`, tag `swift-6.4.2-RELEASE`) | C++ | no | LLVM targets can be cut to X86 and AArch64 (`LLVM_TARGETS_TO_BUILD`; the release presets use `AArch64;X86`) |
| cmark-gfm | C | no | no (`SWIFT_INCLUDE_TOOLS` does `find_package(cmark-gfm)`) |
| zlib | C | no | optional in LLVM (`LLVM_ENABLE_ZLIB`); unchecked what is lost |
| SwiftCompilerSources, "Swift in the compiler" (`SwiftCompilerSources/Sources`: SIL 115 imports, AST, Basic, Optimizer) | **Swift**, 166 files, 53 494 lines | **yes** (`BOOTSTRAPPING_MODE=HOSTTOOLS`, or `CROSSCOMPILE` with `SWIFT_NATIVE_SWIFT_TOOLS_PATH`) | **no**: `SWIFT_ENABLE_SWIFT_IN_SWIFT=OFF` still exists as an option, but `lib/SILOptimizer/PassManager/PassManager.cpp` says `#error "Building the compiler without Swift sources is not supported anymore"` and the top `CMakeLists.txt` says "turning off bootstrapping is not supported anymore". The Swift passes include the mandatory ones Embedded Swift relies on (`MandatoryPerformanceOptimizations.swift`, `EmbeddedSwiftDiagnostics.swift`, `AllocBoxToStack`, `DiagnoseInfiniteRecursion`, `LifetimeDependence*`, `ClosureSpecialization`, ...). |
| swift-syntax (`swiftlang/swift-syntax`, tag `swift-6.4.2-RELEASE`: SwiftSyntax 120 307 lines, SwiftParser 28 134, all targets 188 065 lines, 886 files) | **Swift** | yes | **yes, by default**: `SWIFT_BUILD_SWIFT_SYNTAX` defaults to FALSE (release builds switch it on). Without it: no macros (`TypeCheckMacros.cpp`, `#file`-style builtin macros), no swift-syntax diagnostics, and `SWIFT_BUILD_REGEX_PARSER_IN_COMPILER` is forced off, so **no regex literals** (`Lexer::tryScanRegexLiteral`; `fullregex` and `regex` use them). 78 `#if SWIFT_BUILD_SWIFT_SYNTAX` sites in `lib/` guard these. `import Foundation` appears in none of the swift-syntax library targets (11 hits are test support and docs); the toolchain's dylibs link only `libswiftCore` (weak `libswiftDarwin`). |
| `_StringProcessing` and `_RegexParser` inside the compiler | Swift | yes | with swift-syntax off, yes |

Facts about the Swift-in-Swift code: it imports only `SIL`, `AST`, `Basic` and the C++ bridging modules (`SILBridging`, `ASTBridging`, `OptimizerBridging`, `BasicBridging`), never Foundation. It is compiled with `-cxx-interoperability-mode=default -Xcc -std=c++17`, so Swift's C++ importer reads the compiler's headers (LLVM ADT, `swift/AST/*.h`) and the C++ standard library. It is full Swift, not Embedded; the frontend therefore links the full runtime and `libswiftCore`. FeatherOS already runs full Swift programs and has the `Cxx` and `CxxStdlib` overlays (`swift_cxx`), so the primitives exist; their strength against LLVM-size headers is unchecked.

**Upstream cross-build support.** Host variants for the compiler are an enumerated list in the top `CMakeLists.txt`: Linux, FreeBSD, OpenBSD, Cygwin, Windows, Haiku, Android, WASI, Emscripten, and the Apple platforms; any other `CMAKE_SYSTEM_NAME` stops with "Unable to detect SDK for host system". Documented cross-builds of the compiler exist for Windows (`docs/WindowsCrossCompile.md`); `docs/Android.md` documents the standard library only (`--build-swift-tools=0`). There is no freestanding, no custom-OS and no static-compiler path. The realistic route is to present FeatherOS as `SWIFT_HOST_VARIANT_SDK=LINUX` through a CMake toolchain file and patch what breaks (unchecked), the way `swift.patch` patches the runtime sources.

**Imported code, complete list for a frontend-only build:** swiftlang/swift (compiler, `include/` `lib/` `tools/driver`, `SwiftCompilerSources`), swiftlang/llvm-project (LLVM, Clang; lld separately for linking), cmark-gfm (needs its source pinned; the sources in `utils/update_checkout` name it), zlib, and optionally swift-syntax. The standard library, runtime and overlay sources are already imported (`deps/swift`, `deps/swift-experimental-string-processing`). `swift-driver` (with swift-argument-parser, swift-tools-support-core, llbuild) is not needed. A fresh pinned clone of swift (332 MiB working tree), swift-syntax (14 MiB) and a sparse llvm-project (60 MiB, the few directories read here) are in the scratchpad; the full llvm-project size was not measured.

## 3. Run-time needs of the frontend

Searched in the Swift compiler `lib/`, `include/`, `tools/driver`, and in `llvm/lib/Support`, `clang/lib/{Lex,Serialization,Basic,Frontend}` of the Swift LLVM fork (the part of Clang under `clang/lib/Sema`, `CodeGen`, `Parse` was not searched).

| Need | Where | In FeatherOS (`docs/posix.md`, `limits.md`) | Removal |
|---|---|---|---|
| `dlopen`/`dlsym` | `lib/Basic/LoadDynamicLibrary.cpp` (macro and plugin libraries), `lib/Immediate` (JIT, `swift -e`), `lib/Threading/ThreadSanitizer.cpp` | none (static PIE only) | Without swift-syntax there are no macros; patch `LoadDynamicLibrary` to fail, drop `lib/Immediate` from the link (needed for `swift-frontend -interpret` only; unchecked that it links out cleanly); `SWIFT_THREADING_HAS_DLSYM=OFF` |
| Macro plugins as separate processes | `lib/AST/PluginRegistry.cpp`, `lib/Basic/Program.cpp`: `posix_spawn` with pipes, `fork`+`execv` fallback, `signal(SIGPIPE)` | `posix_spawn`, `pipe`, `dup2` and `signal` exist; no `fork`, no `exec` | not used without macros; with swift-syntax on, plugins are run as separate processes, the in-process server is a dylib (needs `dlopen`) |
| `fork`/`exec` otherwise | `lib/Driver` only (the driver, which we replace); `lib/Basic/Program.cpp::ExecuteWithPipe` | no `fork` | none needed for a single `-frontend -c` job |
| Threads | `lib/IRGen/IRGen.cpp` lines 1617 and 1993: **unconditional** `std::thread(SILModuleRelease)`; parallel IRGen with `-num-threads`; `lib/Threading` (packages `pthreads`, `linux`, `c11`, `none`); LLVM `ThreadPool` | `pthread_create`, mutex, condvar, `pthread_once`, keys; `<thread>`, `<mutex>`, `<condition_variable>`; 16 threads per process, 63-page (252 KiB) stacks | `SWIFT_THREADING_PACKAGE=none` (`Nothreads.h` exists) and `LLVM_ENABLE_THREADS=OFF` remove most; the two IRGen threads need either working threads (they exist) or a two-line patch to call the lambda inline |
| libdispatch, Foundation | compiler `lib/` | not used (the `dispatch` and `Foundation` word hits are comments, Objective-C and SourceKit sections; unchecked per hit) | none needed |
| Module files read with `mmap` | `SerializedModuleLoader.cpp` -> `FileSystem::getBufferForFile` -> `llvm::MemoryBuffer`; `shouldUseMmap` only for files of 16 KiB and more | no file-backed `mmap` (`EINVAL`), no `mprotect` | **`read()` suffices.** `MemoryBuffer.cpp`: when the `mmap` constructor reports an error it falls through to `getNewUninitMemBuffer` plus `readNativeFileSlice`. `-enable-volatile-modules` forces this path. Cost: each `.swiftmodule` is copied into the heap (21.8 MB or 17.6 MB plus others per compile). |
| Output `.o` written with `mmap` | `llvm/lib/Support/FileOutputBuffer.cpp`: `createOnDiskBuffer` falls back to `createInMemoryBuffer` when `mapped_file_region` fails; `Path.inc` `mapped_file_region::init` uses `mmap(MAP_SHARED, PROT_WRITE)` | `MAP_SHARED` with a file descriptor is accepted only for memory objects | falls back by design; unchecked that the failed `mmap` returns an error rather than something else |
| `GlobalModuleIndex`, Clang `ModuleCache` | `clang/lib/Serialization` uses `mapped_file_region` and `LockFileManager` | | compile with the module cache pre-filled and read-only, or explicit modules (`-Xcc -fno-implicit-modules` or Swift's explicit module build); unchecked which flags work for `FeatherLibC` |
| File locking | `sys::fs::lockFile` (`fcntl(F_SETLKW)`), `LockFileManager` (symlink, `gethostname`, `kill(pid, 0)`, sleep), Swift `-disable-interface-lockfile` | `fcntl` has `F_DUPFD`, `F_GETFD`, `F_SETFD`, `F_GETFL`, `F_SETFL` only; `symlink`, `kill` exist; no `gethostname`; `docs/posix.md` mentions `flockfile` (stdio) only | stub `F_SETLK(W)` to succeed and add `gethostname` (S); or avoid implicit module builds so locks are never taken (unchecked) |
| Signals in LLVM | `Signals.inc`: `sigaltstack`, `sigaction` with `SA_ONSTACK|SA_SIGINFO|SA_NODEFER|SA_RESETHAND`; `backtrace`, `dladdr` in the stack-trace printer; `lib/DriverTool/driver.cpp`: `std::signal(SIGINT)` | `sigaction`, `signal` exist; **no `SA_SIGINFO`, no `sigaltstack`**; a CPU fault ends the program with `SIGSEGV` and runs no handler | `LLVM_ENABLE_CRASH_OVERRIDES=OFF` (declared in `llvm/CMakeLists.txt`; unchecked that it removes every call), else add the two flag/function stubs (S) |
| `getrusage` | `llvm/lib/Support/Unix/Process.inc` (timers), `lib/Basic/Statistic.cpp` | none | stub (S) |
| `getpwuid_r`/`getpwnam_r`, `sysconf(_SC_GETPW_R_SIZE_MAX)` | `Path.inc` home directory | `getpwuid` only; `sysconf` has 4 names | `HOME` is set first; stub (S) |
| `isatty`, `ioctl(TIOCGWINSZ)`, `realpath`, `readlink`, `ftruncate` on files | `Process.inc`, `Path.inc` | `isatty`, `realpath`, `readlink` exist; `ftruncate` only on memory objects | `ftruncate` is used for files in `Path.inc` resize paths and the on-disk output buffer; unchecked whether a compile reaches it |
| Executable path | `Path.inc` `getMainExecutable` via `/proc/self/exe` or `argv[0]`; Swift derives the resource dir from it | `/proc` exists; whether `/proc/self/exe` does: unchecked | pass `-resource-dir` explicitly, as the project does already |
| `mmap` of JIT memory, `mprotect` | `llvm/lib/Support/Unix/Memory.inc` (only for JIT/ORC) | none | not linked if `lib/Immediate` and `ExecutionEngine` are not linked; otherwise stub |
| Exceptions, RTTI | LLVM defaults to both off; Swift lib/include has 3 `try {`/`catch (` and 8 `dynamic_cast`/`typeid` lines (unchecked individually) | programs are built with `-fno-exceptions -fno-rtti` | matches |
| C++ library | Swift `lib`/`include`: `<sstream>` 9, `<fstream>` 4, `<iostream>` 3, `<random>` 3, `<ostream>` 3, `<forward_list>` 2, `<list>`, `<regex>`, `<complex>`, `<cwchar>`, `<cwctype>`, `<iomanip>`; `<system_error>` 19 in Swift and 46 in LLVM Support and Clang | `src/libcxx/include` has none of `system_error`, `sstream`, `fstream`, `iostream`, `ostream`, `istream`, `ios`, `locale`, `list`, `forward_list`, `random`, `regex`, `iomanip`, `stdexcept`, `typeinfo`, `complex`, `future`, `filesystem`, `any`, `ranges`, `numbers` | the decision of the LLVM spike: extend `src/libcxx` (M to L, and `system_error` alone is pervasive) or take LLVM's libc++ for the imported tools |
| Memory and stack | see section 5 | 16384 pages per process; 63-page stack | |

Mmap of `.swiftmodule` and `.pcm`: Clang's PCM reader also goes through `MemoryBuffer`, so the same fallback applies (unchecked in `ASTReader`, not in the sparse tree).

## 4. Link step, SDK on the disk, and replacing the driver

- **Linker:** `ld.lld`. The project already links full-Swift programs with the toolchain's lld directly (`FEATHEROS_SWIFT_LLD` in `src/user/CMakeLists.txt`: `-pie --no-dynamic-linker -z text -T linker_<arch>.ld -e _start --build-id=none -z max-page-size=0x1000 --gc-sections`, objects, `--start-group` archives `--end-group`). Embedded and C++ programs link through GCC; on the device lld replaces both. lld is part of the LLVM spike (L1). The driver's own link step (clang, `swift-autolink-extract`) is not needed: the CMake files disable autolinking and list every archive.
- **What a compile needs on the disk (a "FeatherOS Swift SDK"):**
  - Embedded: the `Swift` module from `featheros_add_swift_stdlib` (21.8 MB), `FeatherSupport.swiftmodule` (1.7 MB) and its object or archive, libc headers and `module.modulemap`, Clang's resource headers, `libswiftUnicodeDataTables.a` (0.8 MB), `crt0`, `libfeatheros_c.a` (3.1 MB Debug, 0.5 MB Release), `libfeatheros_cxx.a` (1.2 MB), the linker script.
  - Full: the full `Swift.swiftmodule` and its siblings (listed in section 1), `libfeatheros_swift_runtime.a` (32.1 MB Debug, 3.3 MB Release), concurrency (7.1 MB Debug), string-processing (3.9 MB), `FeatherSupport` full, the `libcxxshim` files in `swift_runtime/resource/embedded`, and the resource dir layout the project builds (`swift_runtime/resource`: symlinks into the toolchain, 154 MB on the host because it links the toolchain's `lib/swift`; what is really needed is far smaller and unchecked).
  - C++ interop adds the libcxx headers (1.3 MB) and the std module cache (14 MB, or precompiled).
  - The module caches are written at first use; precompile them on the host (read-only on the device) to avoid locks and 1 to 2 s of cold start.
- **Replacing swift-driver:** a compile is one command, `swift-frontend -frontend -c <files> -target ... -module-name ... -o <obj>` plus the per-mode flags from `FEATHEROS_SWIFT_FLAGS` / `FEATHEROS_SWIFT_FULL_FLAGS` in `src/user/CMakeLists.txt` (`-wmo`, `-Xfrontend -disable-stack-protector`, `-Xcc -ffreestanding`, `-I`, `-enable-experimental-feature Embedded`, or `-resource-dir`, `-runtime-compatibility-version none`). The link is one `ld.lld` command. A `feather build` script (the shell subset of D1, or a small C++/Swift program using `posix_spawn`) can issue both. `swift-driver` itself needs Foundation (`otool -L` shows Foundation, TSCBasic, SwiftDriver dylibs), llbuild and `fork`-free process execution through Foundation's `Process`; porting Foundation is out of scope. Multi-module builds (several modules, `-emit-module`, `-emit-dependencies`) are driven by the build tool (D2), not the driver. The frontend flags are not a stable interface, but the project pins the compiler, so only a pinned script is needed.

## 5. Memory

- **Binary size.** The x86_64 `swift-frontend` is 171 MiB with swift-syntax in separate 46.7 MiB dylibs; a static, stripped, X86-and-AArch64-only link with swift-syntax linked in is estimated at 120 to 200 MiB (unchecked; needs a build). Programs on FeatherOS today are at most 21.2 MB (Debug full Swift). The kernel's ELF loader copies segments into frames at spawn (`docs/development/userspace.md`: no demand paging), so the whole image is resident, and counts against the page limit.
- **Working set.** Host peak RSS is 84 to 128 MiB for full Swift, 171 to 242 MiB for Embedded (the Clang importer plus `Swift.swiftmodule` plus FeatherLibC), 177 to 208 MiB with C++ interop. These include 20 to 40 MiB of mapped shared libraries, but on FeatherOS the module files are read into the heap, so the two roughly cancel. Expected process footprint on FeatherOS: image plus 150 to 300 MiB, so **about 0.3 to 0.5 GiB** (estimate, unchecked). Larger programs, `-O`, or whole-program inlining of the standard library will grow it; LLVM's allocator patterns under a `sbrk`-only `malloc` (`malloc` never uses `mmap`, only the heap top is returned) may fragment (unchecked).
- **Limits today.** 16384 pages (64 MiB) per process, 256 mappings, memory objects at most 65536 pages and half the machine's frames together, a user stack of 63 pages (252 KiB), thread stacks of 63 pages. QEMU runs use `-m 2G` (`tools/qemu_run.py`). The T480's RAM is not stated in `docs/hardware.md` (unchecked).
- **Stack.** The frontend's type checker, SIL passes and Clang recurse deeply; upstream tools rely on an 8 MiB main stack (`ModuleInterfaceBuilder` even starts an 8 MiB thread, `ThreadStackSize = 8 << 20`). 252 KiB will not do; how much it really needs is unchecked (measure with `ulimit -s` on the host).
- **Must change:** the per-process page limit rises to about 1 GiB for these programs (R1, by right, as planned); the loader must stay eager (workable) or use file-backed pages (R2, optional); the main stack and thread stacks need a configurable size of at least 8 to 16 MiB (new, S to M, since stacks are carved from a pool); the OOM policy of R1 decides what happens to the machine when a compile outgrows RAM.

## 6. What the OS must gain (Swift frontend only)

| # | Change | Size | Needed for | Overlap with the LLVM spike |
|---|---|---|---|---|
| 1 | Per-process memory limit of about 1 GiB, OOM policy (R1) | M | everything; image alone is 120 to 200 MiB | **same as R1** |
| 2 | Configurable main and thread stack size, 8 to 16 MiB | S to M | type checker, Clang | probably shared (Clang is deep too; unchecked) |
| 3 | Threads | none for the frontend (exist), but IRGen threads need ThreadPool-free build or a 2-line patch | | **shared** (LLVM ThreadPool, `-j`); already present up to 16 threads |
| 4 | File-backed private read-only `mmap`, `mprotect` (R2) | M | **not required**: `MemoryBuffer` and `FileOutputBuffer` fall back to `read`/in-memory; helps memory (module files not copied) and loader | **same as R2**; LLVM's lld also falls back, but benefits |
| 5 | libc stubs: `F_SETLK(W)`, `gethostname`, `getrusage`, `sigaltstack`, `SA_SIGINFO`, `getpwnam_r`, more `sysconf` names | S | module cache locks, LLVM Support | shared (R4) |
| 6 | C++ library: `system_error`, `sstream`, `fstream`, `iostream`, `list`, `random`, `locale` basics, `stdexcept`, ... or LLVM's libc++ | M to L | whole compiler | **same decision as the LLVM spike** |
| 7 | Large files and many files on the volumes: 171 MiB binary, 40 to 60 MiB of SDK modules, page cache sizing | S to M | install, load | shared (R3) |
| 8 | Build host side: a `build.sh` path that cross-builds LLVM, Clang, cmark, the frontend and the Swift-in-Swift modules for both architectures; a CMake toolchain presenting FeatherOS as `LINUX` | L | the compiler itself; not an OS change | LLVM part shared |
| 9 | `/proc/self/exe`, `fcntl` locks, `ftruncate` on files | S each, unchecked need | | |

No `fork`, `exec`, `dlopen`, libdispatch or Foundation is needed for a driverless frontend.

## 7. Blockers and open risks, in order

1. **Swift-in-Swift cannot be dropped** (compile-time `#error`). Cross-compiling its 53 494 lines needs a host `swiftc` that targets FeatherOS in full-Swift mode with C++ interop reading the compiler's headers (C++17) against our C++ library. FeatherOS's `Cxx` overlays are used today on small headers only. Highest risk; test first with a small subset (`Basic` and `AST` modules) before any LLVM build.
2. **No upstream route for a new host OS**; expect a patch file with CMake and source changes, as for the runtime (`swift.patch` precedent). Disguising as `LINUX` is the cheapest start. Each Swift upgrade re-opens the patch.
3. **C++ library gap** (same as the LLVM spike).
4. **Without swift-syntax there are no macros and no regex literals**; with it, 188 065 more lines of Swift in a static link and `dlopen`-based plugin loading patched out. Our programs use `-enable-bare-slash-regex` (`fullregex`). Decision for the owner: accept losing both for on-device compiles (the host build still has them), or build swift-syntax statically (its CMake forces `BUILD_SHARED_LIBS ON`, so a patch).
5. **Memory:** about 0.3 to 0.5 GiB per compile, against 64 MiB today and an unknown laptop RAM size.
6. **Speed:** unmeasured on FeatherOS; the host compiles the biggest program in 1.8 s, so even 30 times slower is under a minute per program.

## 8. Next steps if the owner continues

1. Build only the frontend's C++ side for Linux x86-64 on a Linux host with `SWIFT_BUILD_SWIFT_SYNTAX=OFF`, `LLVM_TARGETS_TO_BUILD=X86;AArch64`, `SWIFT_THREADING_PACKAGE=none`, `LLVM_ENABLE_THREADS=OFF`; record the binary size and run the Embedded hello compile to see which flags the frontend refuses without swift-syntax. (Not done: no Linux build host used here.)
2. In parallel, cross-compile `SwiftCompilerSources/Sources/Basic` and `AST` with the project's full-Swift flags and report the C++ interop failures.
3. Run the same frontend under `strace` on Linux to turn the "unchecked" system-call lists above into a measured one.
