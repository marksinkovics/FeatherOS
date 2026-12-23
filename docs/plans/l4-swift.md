# L4: `swift-frontend` on the device (feasibility spike)

**Status:** spike, 2026-12-22. Documentation and host measurements only; nothing in the kernel, libc or build changed. Parent: `docs/plans/on-device-dev.md` (L4 row), recipe: `docs/plans/l2-clang.md`, `docs/plans/l3-clangxx.md`. Sizes S, M, L as there. "Unchecked" means not measured or not read in the sources, because the Swift compiler sources are not in this tree.

## Verdict

Feasible, one big step beyond L3, and more work than L2 was. The device already has what the clang build needed (LLVM libc++, `llvm.patch`, threads, `posix_spawn`, a 1 GiB per-spawn limit). Three things are new: the Swift compiler sources and their build system do not know our OS, the binary contains Swift code that needs the full Swift runtime linked in, and the device needs a Swift SDK on the disk (about 50 MB per architecture). Memory is not the blocker: the estimates stay under 60,000 pages against 262,144.

## 1. What `swift-frontend` is made of

Measured on the pinned toolchain (`swift-6.4.2-RELEASE`, `swift-frontend -frontend`; the driver `swiftc` is a separate Swift program).

| Part | Evidence | Needed on the device |
|---|---|---|
| LLVM 21.1.6 libraries (Swift's fork, the tree already in `deps/llvm`): Support, IR, Passes, CodeGen, X86 and AArch64 back ends, MC, Object, Bitcode, Option, IRReader | The L1 to L3 builds link the same libraries | Yes. `LLVM_TARGETS_TO_BUILD="X86;AArch64"` as for clang |
| Clang libraries (Basic, Lex, Parse, Sema, AST, Serialization, CodeGen, Frontend) | The Clang importer reads C headers and module maps and links clang's CodeGen to emit C++ interop thunks | Yes, the L2/L3 clang libraries without the driver. Not the link of the `clang` tool |
| Swift C++ libraries: AST, Basic, ClangImporter, Demangling, Frontend, FrontendTool, IRGen, LLVMPasses, Markup (cmark), Parse, SIL, SILGen, SILOptimizer, Sema, Serialization, TBDGen, Threading, PrintAsClang, Index, IDE | The `swift-frontend` binary is a statically linked tool; `lib/Demangling` and `lib/Threading` are already in `deps/swift` for the runtime, the rest is not fetched (`deps/swift` is a sparse clone of the runtime directories only) | Yes. A full `swiftlang/swift` checkout at the 6.4.2 tag, plus `cmark` |
| Swift code compiled into the binary: the SIL optimizer in Swift (`SwiftCompilerSources`, 21 `Optimizer/*.swift` source paths in `strings`), the regex literal parser (`_RegexParser`, 39 symbols) | `strings` and `nm` on the binary; `otool -L` shows `libswiftCore.dylib` | The optimizer part builds as Embedded Swift (our toolchain already targets `x86_64-unknown-none-elf` and `aarch64-none-none-elf`). The regex parser is full Swift and needs the Swift runtime and stdlib linked in: the `libfeatheros_swift_runtime.a` (32 MB) and `Swift.o` (10 MB) that full Swift programs already link. Its CMake option (`SWIFT_BUILD_REGEX_PARSER_IN_COMPILER`, believed to exist) may turn it off at the cost of regex literals; unchecked |
| swift-syntax (`lib_CompilerSwiftSyntax.dylib` 27 MB, Parser 5.8 MB, ten more, 51 MB in total): ASTGen, macros, the new parser, the in-process plugin server | `otool -L`: the macOS binary loads 14 of them | Out. Macros need `dlopen` or a plugin process and full Swift Foundation-free libraries. The C++ parser remains the default parser, so a build without swift-syntax compiles ordinary Swift. No macros on the device (this includes `@Observable`, `#Preview`, `Testing`) |
| zlib (`compress2`, `crc32`, `uncompress` in the undefined symbols) | `nm -u` | No: `LLVM_ENABLE_ZLIB=OFF` as in L1 to L3 |
| The Swift SDK: `Swift.swiftmodule` (+ `.swiftdoc`, `.swiftsourceinfo`), `_Concurrency`, `_StringProcessing`, `SwiftOnoneSupport`, the shims directory, clang's resource headers, `FeatherLibC`'s module map and our libc headers | Our build already produces them for each architecture (`build/x86_64/src/user/swift_runtime/module`, 32 MB; Embedded: `aarch64-none-none-elf.swiftmodule` 21 MB + `.swiftdoc` 4 MB in the toolchain) | Yes. The compiler cannot compile anything without the stdlib's module files; they are compiler-version-locked (same tag, so fine) |
| The Clang module cache (PCMs of `FeatherLibC` and the shims module) | Cold cache of an Embedded file importing `FeatherLibC`: 6 PCMs, 616 KB | A writable directory (`/opt/work`), or prebuilt PCMs on the disk |
| Link: `ld.lld` (L1) plus the runtime archives | Existing link recipe in `build.ninja` | Already on the device |
| `swift-driver` (Swift, Foundation) | `on-device-dev.md`: use `swift-frontend -frontend` directly through our own script or build rules | Out |

What the L2 clang build does not give: Swift's C++ libraries and its CMake (the host variants are Darwin, Linux, FreeBSD, Android, Windows, Haiku, WASI; a new OS needs a patch to the SDK configuration, unchecked), `cmark`, the Swift-in-Swift step (built with the host `swiftc` as the cross compiler, Embedded), and the SDK files.

## 2. Size and memory

Host: macOS arm64, pinned toolchain's `swift-frontend`, `swiftc` driver timed with `/usr/bin/time -l` (the maximum resident set includes children). A cold module cache was used where noted. Peak footprint is the better number for the device, which has no demand paging: a binary read whole counts in full.

| Item | Measured |
|---|---|
| `swift-frontend` arm64 slice | 166,545,568 B unstripped, **138,693,760 B stripped (`strip -x`)**; x86-64 slice 179,447,104 B unstripped; with 15 swift-syntax and scan dylibs on top (not needed, above) |
| `clang-21` of the same toolchain, arm64, stripped | 111,938,160 B (ours, C and C++, 2 targets: 85.6 MB aarch64, 93.2 MB x86-64) |
| Embedded hello (`print("hello")`), `-Onone` | peak RSS 74.7 MB, **peak footprint 14.9 MB**, 0.13 s |
| Embedded hello, `-O` | 83.4 MB, footprint 16.8 MB, 0.16 s |
| Embedded file importing `FeatherLibC`, cold module cache | 84.4 MB, footprint 22.9 MB, 0.19 s (6 PCMs, 616 KB) |
| Full Swift, 47 dense lines (structs, generics, protocols, enums, closures, `Dictionary`, `sorted`), against our full stdlib module, `-Onone` | 101.6 MB, footprint 34.4 MB, 0.21 s, 69,544 B object |
| The same, `-O` | 130.1 MB, **footprint 57.0 MB**, 0.82 s |
| Link of `fullhello` (`-O0` objects, 19 MB output) with the toolchain `ld.lld` | 116.7 MB, footprint 31.3 MB |
| Largest Swift file of the repo (`fullcodable.swift`, 163 lines) | not run (needs the support module); expect between the two full rows |

Estimates for the device (not measured there):

| | Pages (4 KiB) | Basis |
|---|---|---|
| Image, x86-64 | about 28,000-34,000 (110-140 MB) | Mac frontend is 27 MB larger than Mac clang; our clang is 93 MB with only 2 targets. A frontend also carries ClangImporter, IRGen and SIL |
| Embedded hello | about 36,000-42,000 | image + footprint 15-23 MB (4,000-5,600 pages) + `Swift.swiftmodule` read whole (21-25 MB, about 5,500-6,300 pages) |
| Full Swift, 100 lines, `-O` | about 48,000-56,000 | image + footprint 57 MB (14,000) + modules (32 MB, 8,000) |
| Larger programs (the GUI toolkit files) | 100,000+ possible | Swift's type checker and the SIL optimizer grow quickly; a 1,000-line file at `-O` is expected to need several hundred MB (not measured) |

Compare: `clang` image 23,000 pages and compile peak 29,500 (L3). The 262,144-page (1 GiB) per-spawn limit is enough for everything up to stage 3. The ceiling to run it with is a decision for the first real measurement (65,536 for Embedded, 131,072 for full Swift). A cold first run reads about 140 MB from the ext volume: at L1's 0.3 s/MB that is about 40 s.

## 3. What the OS lacks

State after L1 to L3 and R4, from `docs/posix.md` and the symbol check below. The frontend's undefined symbols (`nm -u`, 272 C names; macOS-only ones such as `mach_*`, `objc_*`, `sysctl` and `malloc_zone_*` do not exist on an ELF build) were compared with `libfeatheros_c.a` (961 functions):

| Need | State | Evidence | Action |
|---|---|---|---|
| Threads | `pthread_create`, `join`, mutexes work. `pthread_rwlock_*` missing | `posix.md` line 337; the symbol compare lists `pthread_rwlock_init/rdlock/wrlock/unlock/destroy` and `pthread_setname_np` | Add rwlock (S). Swift's `lib/Threading` and `llvm::sys::RWMutex` use it. `-num-threads` stays 0 |
| `fork`, `exec` | `ENOSYS`; `posix_spawn` works | `posix.md` line 257 | The frontend does not fork in the paths we need (`-frontend -c`). Driver jobs use our scripts or build rules. As in L2, the in-process path |
| `mmap` of files | Only `MAP_SHARED` of sized memory objects; no file mapping | `posix.md` line 416 | LLVM `MemoryBuffer` falls back to `read`. Every module file costs one heap copy (counted above). Fix only if a measurement asks |
| `dlopen` | Always fails | `posix.md` line 499 | Fine: plugins and macros are out; the `-load-plugin-*` paths are never hit |
| Signals, `sigaltstack` | Accepted; handlers run on the thread stack | `posix.md` line 314 | LLVM crash handlers: `LLVM_ENABLE_CRASH_OVERRIDES=OFF` as before |
| `getrusage`, `wait4` | Zeros | `posix.md` line 406 | `-stats` and timers show 0. Harmless |
| Record locks | Always granted | `posix.md` line 256 | The Clang module cache and `LockFileManager` rely on them. With one process at a time this is harmless; with parallel jobs (D2 Ninja) two jobs may build the same PCM. Prebuild PCMs or use one cache per job |
| Missing in `libfeatheros_c.a` (Linux-relevant ones from the compare) | `pread`, `flock`, `getpagesize`, `realpath` variants, `getpriority`/`setpriority`, `statfs`, `setxattr`, `clonefile`/`copyfile` (Mac only), `feclearexcept`/`fetestexcept`, `wmemchr`, `bzero`, `confstr`, `posix_madvise`, `clock` | The compare against the 272 symbols | `pread`, `getpagesize`, `bzero`, `wmemchr`, `clock`, `posix_madvise` are S libc additions. `flock` is a no-op like `F_SETLK`. The Linux build may use others (the 272 are the macOS build's); a real list comes from the stage 0 link |
| C++ library | LLVM libc++ (as clang). Swift's compiler code uses `std::filesystem`? `<regex>`? `<sstream>`? | Unchecked: sources absent; `llvm.patch` already removes `std::regex`, `std::stringstream`, `std::ifstream` from clang | Use LLVM's libc++, same as L1 to L3 (one tag, one ABI, residual patches already exist). `src/libcxx` stays for our programs and the runtime |
| Swift runtime for the compiler's own Swift code | Built for full Swift programs (`swift_runtime`, `swift_stdlib`) | `build/x86_64/src/user/swift_runtime` | Link the compiler's Swift parts against it; the `swift.patch` upkeep covers it |
| Filesystem | ext4 on `FEATHERTOOLS` (`/opt`, 2048 MiB stick partition) holds the SDK; temp files need `/opt/work`, since `/tmp` is 4 MiB | `docs/limits.md` | Per architecture: frontend 110-140 MB, Embedded SDK about 30 MB, full SDK about 50 MB (32 MB of modules, 32 MB of runtime archives for the link), clang headers 1 MB, libc headers: about 250 MB with clang and lld, inside 2 GiB. Path lengths: Swift module cache names are long hashes; paths under 255 bytes per component were not a problem on the host; unchecked on ext4 |
| The R4 audit (`docs/plans/r4-filesystem-audit.md`) | Not in this tree | none | Compare when it lands |

## 4. Staged plan

| Stage | Content | Size | Risk |
|---|---|---|---|
| 0a | **Spike:** fetch `swiftlang/swift` at the 6.4.2 tag and `cmark` into `deps/` (sparse list grows to `lib/`, `include/`, `tools/driver`, `stdlib/include`, `SwiftCompilerSources`, `cmake`; Swift-syntax off). Configure for a FeatherOS host (patch the SDK/host variant, treat the OS as Linux-like), compile the Swift C++ libraries with LLVM libc++ against our libc, and count compile errors by group, as spike-l0 did for lld | M (3-4 days) | The new OS in Swift's CMake; libstdc++-isms in Swift's own C++; the `tablegen`-like host tools (`swift-def-to-yaml-converter`, `swift-serialize-diagnostics`, `libswiftDemangling` in-tree) built for the host |
| 0b | Build `SwiftCompilerSources` (SIL optimizer in Swift, Embedded) for our targets with the toolchain `swiftc`; decide the regex-parser option | S-M (1-2 days) | Embedded-only restrictions in 6.4's sources; version-locked to the host `swiftc` (6.4.2, fine) |
| 0c | `./build.sh --arch <arch> swift-frontend`: link the tool statically (`ldwrap.py` as for clang), strip, unresolved-symbol list; patches in `tools/llvm/` (a `swift-frontend.patch`) | L | The sum of 0a/0b plus link size; the `llvm.patch` interaction (the same LLVM tree, Swift's own LLVM patches must not clash) | **Done:** both arches link (127.7/118.8 MB stripped), `-version` runs on the device in 32k pages; details `l4-swift-0c.md`.
| 1 | `swift-frontend -frontend -c` of an Embedded Swift file on the device (`-parse-as-library`, `-wmo`, `-enable-experimental-feature Embedded`, `-target <arch>-...-elf`). SDK on the disk: `Swift.swiftmodule` (Embedded), `FeatherLibC` module map and headers, clang resource dir, shims. Matrix case `swift_emb`, both architectures. Page limit measured with `withpages` bisects as L2 | M | Module reading without `mmap`; `ClangImporter` modules cache and locks; first-run libc gaps (rwlock, `pread`) | **Done (x86-64, AArch64):** `l4-swift-s1.md`, matrix 712/713.
| 2 | Link with the on-device `ld.lld` against the Embedded runtime (`Swift.o`, `SwiftRT`, `libfeatheros_swift_support.a`, `libswiftUnicodeDataTables.a`), run the program | S-M | Mostly the existing link line; the archives are on the disk. Embedded Swift's `.o` embeds the stdlib parts, so no separate stdlib link is required | **Done:** the link needs only `crt0.o`, `libswiftUnicodeDataTables.a`, `libfeatheros_c.a`; `l4-swift-s1.md`.
| 3 | Full Swift: stdlib modules (`Swift`, `_Concurrency`, `_StringProcessing`, `SwiftOnoneSupport`), the runtime archives (32 MB + 10 MB), `-O0` first, then `-O` (memory); a 100-line file, then `FeatherSupport` | M-L | Memory at `-O`; page-in time; Swift mangling and the metadata sections (`__swift5_*`) in the link |
| 4 | GUI app through C++ interop: `-cxx-interoperability-mode=default`, our libcxx headers on the disk, the toolkit headers (`src/user/ui`), `CxxStdlib`/`Cxx` modules; first the `cxxinterop` program, then the calculator | L | Clang importer depth: libc++ module maps, long compile times, memory in the hundreds of MB; `-O0` only at first |
| 3 result | Done on both arches: floors, a 150-line full-Swift program at -Onone and -O (matrix 718/719), probes (752/753); macros on the device done: the frontend expands `#stringify` and a member macro through the plugin executable (matrix 750/751, `l4-swift-s3.md`) | | |
| 4 result | C++-interop console program (754/755) and a Swift window app on the toolkit built on the device and run under the desktop (756/757, floors measured); floors and gaps in `l4-swift-s4.md` | | |
| Gaps result | Regex literals and implicit `_Concurrency` on the device (770/771), library module plus executable (774/775), toolkit classes used directly from Swift through API notes (772/773); floors and remaining gaps in `l4-swift-gaps.md` | | |
| Later | `swift-driver`, parallel jobs (D2) | not planned | |

**0a result (2026-12-22):** 958 of 972 files in 35 Swift C++ library directories compile (`-fsyntax-only`, both architectures, LLVM libc++), 27 libraries clean; swift-syntax macro stack cross-compiles with the host `swiftc`. Recommendation: go. `docs/plans/l4-swift-0a.md`. **Follow-up (same day):** all 969 files (3 excluded) compile on both architectures, also to objects (`-O0`: 820 MB x86-64, 888 MB aarch64); fixes and gaps in `docs/plans/l4-swift-cxx.md`, libc list in `docs/plans/l4-libc-gaps.md`.

**0b result (2026-12-22):** SwiftCompilerSources (Basic, AST, SIL, Optimizer; 165 files) builds for both architectures with the host `swiftc` 6.4.2 through a script (`./build.sh --arch <arch> swift-in-swift`, `tools/swift/build_swift_in_swift.sh`), no source change: 12.8 MB `-Onone`, 8.6-10.2 MB `-O`; not Embedded; regex parser stays off in the C++ part. `docs/plans/l4-swift-0b.md`.

Order by value: 0a decides everything. Stages 1 and 2 give "Embedded Swift on the device" and should be the first milestone. Do not start stage 3 before the Embedded run is in the matrix.

### First spike

0a, time-boxed to 3 days: configure and compile the Swift C++ libraries (not the link) against LLVM libc++ and our libc, and count errors by group. It covers the largest unknowns at once: the build system's OS handling, what Swift's C++ needs from the C++ library, and what extra fetch size the sources cost. Run 0b (the Swift-in-Swift part) in parallel the same week; it needs only the host toolchain. Skip any run on the device until a binary exists.

## 5. Owner decisions (2026-12-22)

1. Macros are needed: swift-syntax stays in, so the device gets `@Observable`, `#Preview` and `Testing`. Macros run as separate plugin executables (`-load-plugin-executable`, spawned with `posix_spawn`), not by `dlopen`; the plugin servers are built with our existing full-Swift support. This adds a stage after 3 and about 50 MB to the toolchain disk.
2. The compiler is built against LLVM's libc++, as clang is; `src/libcxx` stays out of it.
3. The compiler sources and `cmark` are fetched into `deps/` as a pinned shallow sparse clone, patched with a file in `tools/`.
4. Both architectures from the start, as L1 to L3 did.
5. Memory ceiling: not asked; assume 131,072 pages while measuring, then fix it from the numbers.

## Not measured

- A cross build of any Swift C++ source (no compiler sources in the tree).
- Device numbers: image size, page-in time, peak pages.
- Stage 4 on the host (`-cxx-interoperability-mode` of `cxxinterop.swift`).
- Linux: the toolchain at hand is macOS arm64, so the symbol list is Darwin's; the RSS includes page-ins of the 139 MB binary, which the footprint figures leave out.
