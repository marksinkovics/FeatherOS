# Spike L0: LLVM (lld, Clang) on FeatherOS

**Status:** spike result, 2026-12-17. Measurement and census only: nothing was built for FeatherOS, nothing in `build/`, `deps/`, `src/` or another doc was changed. All scratch work is under `/private/tmp/claude-501/s/163427441115/scratchpad/spike-llvm` and may be cleared. Sizes S, M, L as in `docs/plans/on-device-dev.md`. A claim marked "unchecked" was not run or measured.

## Summary

- The Swift 6.4.2 tag of `swiftlang/llvm-project` is LLVM 21.1.6 and holds lld, Clang and libc++ in one tree. It patches the same way as `swift.patch` (shown below).
- With a few scratch stubs, 2182 of 2466 source files of lld, Clang and the LLVM libraries they link compile to objects with GCC 14 and our flags (`-O0`, `src/libc`, `src/libcxx` headers). The 284 failures come from about 15 causes, listed below.
- Missing in `src/libcxx`: `<list>`, `<forward_list>`, `<system_error>`, `<random>`, `<future>` with `std::bind`, `<sstream>`/`<ostream>`/`<fstream>`/`<iomanip>`, `<regex>`, and a `std::function` constraint bug. Missing in `src/libc`: about 25 names, nearly all stub-able. No unresolved libc or libcxx symbol was found among the 2182 objects except `__popcountdi2`.
- LLVM's libc++ configured with threads on (pthread API), no localization, no wide characters, no exceptions, no RTTI reaches the same pass rate on lld's sources (1511 of 1762) and its own 116 sources compile 104 of 116 against our libc. It needs only 3 libc names.
- The OS blockers are memory and stack, not libc: lld links a 12.6 MB program at 100 MB peak RSS, `clang -c` at 81 to 110 MB, the stripped binaries are 54 MB (lld) and 82 MB (clang), and the main thread has a 63-page stack where Clang asks for 8 MiB.

## 1. Source

| Item | Value |
|---|---|
| URL | `https://github.com/swiftlang/llvm-project.git` |
| Tag | `swift-6.4.2-RELEASE`, commit `fb5f84d903a3b4e7aea15cd5666598a46f56c833` (`swift-6.4.3-RELEASE` is the same commit) |
| LLVM version in the tree | 21.1.6 (`cmake/Modules/LLVMVersion.cmake`); the toolchain's own `ld.lld --version` prints "LLD 21.0.0" with this commit hash |
| Shallow full clone (`--depth=1`) | 61 s, 165,187 files, work tree 2.5 GB, `.git` 297 MB (pack 261.6 MiB) |
| Sparse clone (`--depth=1 --filter=blob:none`, directories `cmake third-party llvm lld clang libcxx libcxxabi runtimes`, minus `test`, `unittests`, `docs`, most of `llvm/utils` and `clang/tools`) | 373 MB on disk, `.git` 84 MB, 13,846 files. Unchecked: that this sparse set still configures. The census used the full clone |
| Upstream fallback | `llvmorg-21.1.8` exists (`42befb84c672d78de430feb4c96710e6aa4fc774`); not needed |

The pinned toolchain's `clang-21` (272,940,848 bytes) and `lld` (174,627,120 bytes) are built from this commit, so one LLVM tree would serve L1 to L3 and a later Swift frontend (L4).

## 2. Patching

`build.sh` (lines 455 to 480, `_fetch_swift_runtime_sources`) makes a shallow sparse clone, sets the sparse list every run, and compares `src/user/swift_concurrency/swift.patch` with the stamp `deps/swift.patch.applied` using `cmp`. If it differs it runs `git checkout -- .` then `git apply <patch>` and copies the patch to the stamp.

Shown with LLVM in the scratchpad:

1. In the clone: appended a line to `lld/Common/Version.cpp` (edit) and added `lld/Common/FeatherDemo.cpp` (new file, `git add -N`).
2. `git diff > llvm.patch` (`/private/tmp/claude-501/s/163427441115/scratchpad/spike-llvm/patchdemo/llvm.patch`, 21 lines).
3. Reverted the clone, made a second clone (`depth=1`, sparse `/lld/Common/`), ran `git apply llvm.patch`: both hunks applied, `Version.cpp` has the line and `FeatherDemo.cpp` exists.

So the mechanism works for LLVM unchanged: one `llvm.patch` in the repository, one stamp in `deps/`.

What a patch allows: any source change, including bug fixes (ours or backported upstream commits as diffs), new files and CMake entries, a `featheros` OS in `llvm/TargetParser/Triple` with a Driver toolchain (like `clang/lib/Driver/ToolChains/Fuchsia.cpp`) that sets `-static-pie`, the linker script, the C++ library paths and `-fuse-ld=lld`, new lld options or defaults, and removal of dependencies on features we lack (the patches the census asks for below). It cannot change ABI that the Swift frontend shares, if the Swift frontend is built from the same tree.

Upkeep: a patch release of the same Swift line (6.4.2 to 6.4.4) is a cherry-pick branch, so a patch confined to `lld/`, `clang/lib/Driver`, `llvm/lib/Support/Unix` applies with no change in the common case (unchecked, not tried). A line bump (LLVM 21 to 22) can conflict in `llvm/lib/Support/Unix/*.inc` and `Path.cpp`, which move often: expect S to M per bump, plus the same re-check that `swift.patch` already needs. Keep the patch small: new files and `#if defined(__featheros__)` guards conflict least. Unchecked: how many of the hunks below fail on 6.4.4.

## 3. C++ library and libc census

### Method

- Generated headers: `cmake` on the host (Apple clang 21, Ninja, Release; `LLVM_TARGETS_TO_BUILD=X86;AArch64`, `LLVM_ENABLE_THREADS=OFF`, `EH=OFF`, `RTTI=OFF`, zlib, zstd, terminfo, libxml2, libedit, curl, httplib, plugins, tests off) took 15.7 s; building the TableGen outputs took 27.5 s (511 steps); building every needed library on the host 108 s (1128 steps), the full `lld` and `clang-21` executables 1647 steps in all.
- Source list: the objects of every library that `bin/lld` and `bin/clang-21` link (ninja query), minus lld's COFF, Mach-O, MinGW, Wasm drivers: 2466 distinct files. 1762 are what `lld` links (lldCommon 13, lldELF 41 and the LLVM libraries: Support 174, CodeGen 233, Analysis 125, Transforms, MC, Object, DebugInfo, X86 and AArch64 and the rest); the eight Clang libraries asked for (Basic 74, Lex 25, Parse 18, Sema 90, AST 112, CodeGen 104, Frontend 38, Driver 77) are 538 files.
- Compile: `x86_64-elf-g++` (GCC 14.1.0) with the flags of a user program entry of `build/x86_64/compile_commands.json` (`-DARCH_x86_64 -I src/libc/include -isystem src/libcxx/include -O0 -std=gnu++23 -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-stack-protector -fpie -nostdlib -mno-red-zone`), but `-w` instead of `-Wall -Wextra -Werror`, no `-g`, no `-I src`, plus LLVM's own `-I`/`-D`. `.c` files (BLAKE3, regcomp) with `x86_64-elf-gcc -std=gnu11`. First `-fsyntax-only`, then `-c`.
- `llvm/Config/config.h` came from the macOS host; a copy in a scratch directory has the Apple-only and absent features switched off (backtrace, crash overrides, dlopen, `getrusage`, `pread`, `strerror_r`, `getpagesize`, `sbrk`, malloc zones, mach, ICU, iconv, pthread name calls). A real FeatherOS build needs its own `config.h` (CMake `try_compile` or hand-written). Triple and host-arch defines were not changed.
- Scratch stubs (not in the repository): `machine/endian.h` (little endian), empty `dlfcn.h`, `sys/utsname.h`, `sysexits.h`, `random`, `sstream`, `iosfwd`, `iomanip`, `regex`, `future`; a 60-line `<list>`, a 25-line `<forward_list>` and a 40-line `<system_error>` (with `EPROTO` and `ENOLCK` defined, because our `errno.h` lacks them). The stubs make the census go past the first fatal "No such file" of each file. They are not measured library work: their sizes are part of the estimates below.

### Result

| Stage | lld set (1762) | 8 Clang libraries (538) | All (2466) |
|---|---|---|---|
| No stubs, `-fsyntax-only` | 40 compile; 1609 stop at `machine/endian.h` | not run | not run |
| `endian`, `system_error`, `random`, `sysexits` stubs | 116 | not run | not run |
| plus `list`, `future`, `sstream` and other empty stubs, `config.h` copy | 1360 | not run | not run |
| plus `forward_list`, errc and list fixes, `-c` to objects | 1564 | 493 | 2182 |

Still failing at the last stage (284 files), by cause, with the number of distinct files:

| Cause | Files |
|---|---|
| `std::future`, `std::shared_future`, `std::bind` (LLVM `ThreadPool.h` is included even with threads off) | 72 |
| `std::mt19937`, `mt19937_64`, `random_device`, `seed_seq`, distributions (`<random>`) | 67 |
| `std::ostringstream`, `stringstream`, `ostream`, `<fstream>`, `<iomanip>` (`hex`, `setw`, `setfill`, `setprecision`) | 40 plus 17 `ostream` |
| `std::function` constraint: `is_copy_constructible_v` evaluated on a class that holds a `std::function` (IRBuilder inserters, pass `Options` structs) gives "constraint depends on itself" or "not usable in a constant expression" | about 42 |
| `std::isdigit`, `isspace`, `isalpha`, `tolower` not found: LLVM headers rely on `<cctype>` coming in through `<string>` or `<algorithm>`, as in libstdc++ and libc++ | about 26 |
| `std::regex`, `regex_match`, `smatch` (lld `ErrorHandler.cpp` only) | 2 |
| `std::max`, `std::log2(int)` (missing integral overloads or transitive include), `std::new_handler`, `std::errc` enumerators `address_in_use`, `operation_would_block`, `operation_canceled`, `message_size` | about 6 |
| libc: see next table | about 12 |
| Stub quality (my `<list>` lacks `splice` forms, `sort`, `remove_if` variants; incomplete element types) | about 10 |
| Out of lld's path: CAS (Apple fork), `clangFormat` (`ostream`), `LLVMFrontendHLSL` | about 70 of the 284 |

lld itself: `lld/Common/ErrorHandler.cpp` (regex) and `lld/ELF/{BPSectionOrderer,Driver,InputFiles,LTO,Writer}.cpp` (`<random>`, `<future>`/`bind`) are the 6 failing files of 54.

Undefined symbols: `nm -u` over the 2182 objects, minus symbols defined in the objects, `libfeatheros_c.a` and `libfeatheros_cxx.a` (the archives in `build/x86_64`, dated 2026-12-16, may be a day older than the sources): 2235 remain. 2168 are LLVM and Clang symbols from the 284 files that did not compile. The other 67 are `__popcountdi2` (compiler runtime; or `-mpopcnt`), `_GLOBAL_OFFSET_TABLE_`, and the `std::error_category` members and the two category functions that my `<system_error>` stub declared but did not define. Everything the compiled code calls from libc was found; what libc lacks fails earlier, as an undeclared name, in the next table.

### libc gaps found (compile errors, group, effort)

| Group | Names | Seen in | Effort |
|---|---|---|---|
| Host detection | `<machine/endian.h>` (the fall-through branch of `SwapByteOrder.h`); `Path.cpp` `#error GetMainExecutable is not implemented on this host` | 2389 files; `Path.cpp` | S: add `<endian.h>` and make LLVM use it, or patch both places |
| Headers | `<dlfcn.h>`, `<sys/utsname.h>` with `uname`, `<sysexits.h>` (`EX_IOERR`), `<fenv.h>`/`<cfenv>` | `DynamicLibrary`, `Host.cpp`, `CrashRecoveryContext`, 1 Clang file | S: stubs with `ENOSYS` |
| Process | `fork`, `execve`, `execv` (fallback path of `Program.inc`), `wait4` with `struct rusage`, `getrusage`, `alarm`, `gethostname` | `Program.cpp`, `Process.cpp`, `Watchdog.cpp`, `LockFileManager.cpp` | S for declarations and shims (`wait4` over `waitpid`); `fork` stays `ENOSYS` since `posix_spawn` is used (`HAVE_POSIX_SPAWN`) |
| Limits | `RLIMIT_CORE`, `RLIMIT_DATA`, `RLIMIT_STACK`, `RLIMIT_RSS`, and `getrlimit`/`setrlimit` for them; `_SC_ARG_MAX`, `_POSIX_ARG_MAX`, `_SC_GETPW_R_SIZE_MAX` | `Process.cpp`, `Program.cpp`, `ProgramStack.cpp`, Clang `cc1_main.cpp` | S |
| Memory | `mprotect`, `madvise` with `MADV_DONTNEED`, `msync` with `MS_SYNC` | `Memory.cpp`, `Path.inc` | S: `ENOSYS` stubs; never called when no JIT and no file mapping is used |
| Signals | `siginfo_t`, `SA_SIGINFO`, `SA_ONSTACK`, `sa_sigaction`, `sigaltstack` | `Signals.cpp` | S if patched out in LLVM; L if real in kernel and libc. Choose the patch |
| Files | `F_SETLK`, `F_SETLKW`, `F_RDLCK`, `F_WRLCK`, `F_UNLCK`, `struct flock`; `fstatvfs`, `f_flags`, `MNT_LOCAL`; `fchmod`, `fchown`; `getpwuid_r`, `getpwnam_r`; `arc4random` (only `arc4random_buf` exists) | `Path.cpp`, `LockFileManager`, `Process.cpp` | S: stubs, or patch the call sites |
| ctype, transitive | global `tolower`, `isdigit`, `isspace`, `isalpha`, `toupper` not declared in files that include `<cctype>` only through other headers; `stdin`, `stdout` not declared in a file that includes no `<stdio.h>` | about 12 files | S: the headers exist; the fix is include hygiene in `src/libcxx` |
| Time | `localtime_r` result converted from `int*`, `struct tm` ambiguity (`MasmParser.cpp`) | 1 file | S, cause not analysed (unchecked) |

Total libc: M (one session to a few), nearly all stubs and constants, documented in `docs/posix.md`.

### `src/libcxx` gaps, with sizes

| Group | What is missing | Size |
|---|---|---|
| Containers | `<list>`, `<forward_list>` (a conforming `splice`, `sort`, `remove_if`, `unique`, `merge`, allocator-aware, incomplete element types) | S each |
| Errors | `<system_error>`: `error_code`, `error_condition`, `error_category`, full `errc`, `generic_category`, `system_category`, `is_error_code_enum`, `system_error` (also `<stdexcept>`/`<typeinfo>` are not requested by these sources) | S to M |
| Functional | `std::bind` and `placeholders`; `std::function` constraint recursion fix (in `src/libcxx/include/functional` line 556) | S for the fix, M for `bind` |
| Concurrency | `<future>`: `promise`, `future`, `shared_future`, `packaged_task`, `async`, `launch`. LLVM only needs the declarations when threads are off; a patch of `ThreadPool.h` (guard the includes by `LLVM_ENABLE_THREADS`) is S | M real, S patched |
| Random | `mt19937`, `mt19937_64`, `random_device`, `seed_seq`, `uniform_int_distribution`, `uniform_real_distribution`, `bernoulli_distribution`, `std::shuffle` | M (engines S, distributions S, `random_device` over `/dev/random`) |
| Streams | `<sstream>`, `<ostream>`, `<fstream>`, `<iomanip>`, `<iosfwd>`: 40 LLVM files use `ostringstream`; a real implementation needs localization (L). Patch the call sites to `raw_string_ostream` (S each, about 10 on the lld path) or provide a small `ostringstream` for `<<` of strings and integers (M) | S patched, M mini, L real |
| Regex | `<regex>` (one lld file): patch to `llvm::Regex`, which LLVM carries | S patched, L real |
| Hygiene | `<string>`/`<algorithm>` including `<cctype>`, `<cmath>` integral overloads, `std::set_new_handler`, missing `errc` values | S |

Rough total to run the whole lld link: S + S + (S to M) + S + M (random; or patch) + patches. Our library holds up for the rest: the other 2182 files compile against it with no change.

### LLVM's libc++ as the alternative

Configuration tried (`runtimes/`, `LLVM_ENABLE_RUNTIMES="libcxx;libcxxabi"`): `LIBCXX_ENABLE_LOCALIZATION=OFF`, `WIDE_CHARACTERS=OFF`, `EXCEPTIONS=OFF`, `RTTI=OFF`, `THREADS=ON`, `FILESYSTEM=OFF`, `RANDOM_DEVICE=OFF`, `UNICODE=OFF`, `TIME_ZONE_DATABASE=OFF`, static, `LIBCXXABI_USE_LLVM_UNWINDER=OFF`. The generated `__config_site` on macOS selected no thread API, so the pthread API was set by hand (`_LIBCPP_HAS_THREAD_API_PTHREAD 1`); for FeatherOS the build must set it. libc++ 21 needs Clang (the pinned toolchain's `clang-21` was used with `--target=x86_64-unknown-none-elf -nostdinc++ -nostdlibinc`); GCC 14 is below its minimum (unchecked).

| Experiment | Result |
|---|---|
| lld set, threads off, wide off | 61 of 2466 compile: LLVM includes `<mutex>`, `<shared_mutex>`, `<condition_variable>` unconditionally, which libc++ hides without threads |
| lld set, threads on, wide on | 15 of 1762: libc++'s wide `char_traits` needs `<wchar.h>` (`wcschr`, `wmemchr`, `WEOF`), which our libc lacks |
| lld set, threads on, wide off, localization off (the usable configuration) | 1511 of 1762, against 1515 with our library and my stubs. Still failing: `std::wstring` in LLVM's `ConvertUTF.h` (171 files; patch the declarations out under `_WIN32`, S), `ostringstream` (33), `isdigit` (8), `random_device` (2), `regex` (1) and libc names from the table above. List, forward_list, future, bind, random engines, `std::function` and `system_error` come from libc++ |
| libc++ and libc++abi sources (84 and 32 files) | 104 of 116 compile as objects against our libc, no unresolved libc symbol among them. Failing: `gettimeofday` and the monotonic clock selection in `chrono.cpp`, `aligned_alloc` (`fallback_malloc`, `new_delete`), `strerror_r` (`system_error.cpp`), and `private_typeinfo.cpp` (needs RTTI; leave it out) |

Effort for this route: S to M, namely the configure and CMake integration (cross build of 116 files as `libc++.a`, `libc++abi.a`), three libc names, and three LLVM patches (wide strings, streams, regex). Unchecked: linking a whole `lld` against it, and `libc++`'s own atomics and `__cxa_guard` on our threads.

### Recommendation

Use LLVM's libc++ for the imported tools (decision D1 allows it), and keep `src/libcxx` for our own programs and the Swift runtime. Reasons: it closes seven of the nine `src/libcxx` groups at once (containers, `system_error`, `function`/`bind`, `future`, `random`) with the same pass rate on the lld set; it is version-locked to the LLVM tag, so a bump of LLVM does not open a new gap hunt in our library; the residual patches (wide strings, streams, regex) are needed on either route. Extending `src/libcxx` instead costs M to L once and a tail at each LLVM bump, and drags `<sstream>` and `<regex>` towards localization. It would keep one C++ library in the OS and keep the M26 Part 6 decision (the Swift sources are the only other outside code), which is a real argument; the two libraries do not meet in one binary, so the only cost of two is disk (about 3 MB of `libc++.a`, unchecked) and mangling (`std::__1` against `std`).

## 4. What the OS needs

Read from `llvm/lib/Support/Unix`, lld, and Clang driver sources; not run on FeatherOS.

| Need | Where | FeatherOS today | Remove by configuration or patch | If kept |
|---|---|---|---|---|
| Memory | whole process | 64 MiB per process including image and stack (`docs/limits.md`) | none | R1: a limit of at least 256 MiB; 512 MiB comfortable. Size M |
| Main stack | Clang `cc1_main.cpp` and `clang/Basic/Stack.h`: `DesiredStackSize = 8 MiB`; `getrlimit(RLIMIT_STACK)`, `setrlimit` to raise it | 63-page (252 KiB) user stack | no option | a main stack that grows on demand to 8 MiB, and `RLIMIT_STACK`. Size M, kernel |
| Anonymous `mmap` | `Memory.cpp` (`Memory::allocateMappedMemory`), lld's in-memory output buffer | supported, no `MAP_FIXED` | not needed | none |
| File-backed read-only `mmap` | `MemoryBuffer::getFile` for files of 16 KiB or more (`MemoryBuffer.cpp:373`, `Path.inc:843`) | not provided (R2) | falls back to `read` into a buffer when mapping fails (`MemoryBuffer.cpp:497-520`; read from the code, unrun). Costs a copy and memory | R2, only for speed. Size M |
| File-backed writable shared `mmap`, `ftruncate` of a regular file | `FileOutputBuffer.cpp` on-disk path: lld with `--no-mmap-output-file`, which is the default of this tag (`lld/ELF/Driver.cpp:1481` is `false`; `F_mmap` selects the in-memory buffer, whose option help says "(default)": the code and the help disagree) | not provided; `ftruncate` works on memory objects only | `--mmap-output-file` selects the in-memory buffer, which writes with `write` at commit; or patch the default. Unchecked on a run | none |
| `mprotect`, `madvise`, `msync` | `Memory.cpp`, `Path.inc` | not provided | only reached for JIT or file mappings; add `ENOSYS` stubs for linking | none |
| `fork`, `execve` | `Program.inc` fallback path (line 261) | not provided (`posix_spawn` only) | `HAVE_POSIX_SPAWN` takes the `posix_spawn` path; the fallback still compiles, so stub or patch it out | none |
| `posix_spawn` with file actions, `wait4` | `Program.inc` (`addopen`, `adddup2`, `destroy`); the Clang driver runs `ld.lld` this way (`-cc1` runs in-process: `-fintegrated-cc1`) | `posix_spawn`, `addopen`, `adddup2`, `addclose`, `waitpid`, `kill` exist | `wait4` and `struct rusage`: a 5-line libc shim over `waitpid` | S |
| Threads, thread-local storage | `ThreadPool`, `Parallel`, `Threading.inc`; `thread_local` in `CrashRecoveryContext`, `PrettyStackTrace`, `Parallel`, `TimeProfiler`, Clang `Stack.cpp` | pthreads (16 per process), `thread_local` with constructors work | `LLVM_ENABLE_THREADS=OFF` leaves lld single threaded and removes Clang's big-stack helper thread; `thread_local` remains and is supported | threads on: pthread API only, no `pthread_attr_setstacksize` (stack size "cannot be chosen"), 16 threads |
| Signals | `Signals.inc` (`sigaction` with `SA_SIGINFO`, `sigaltstack`, `siginfo_t`), `CrashRecoveryContext`, `Watchdog` (`alarm`) | `sigaction` without `SA_SIGINFO`; no `sigaltstack`, `alarm` | `LLVM_ENABLE_CRASH_OVERRIDES=OFF`, `ENABLE_BACKTRACES=OFF` did not remove the compile need in `Signals.cpp`; patch it to no-ops (S) | kernel and libc work (L) |
| File locking | `Path.inc` `lockFile` (`fcntl F_SETLK`), `LockFileManager` (module cache); also `CGDebugInfo.cpp` | `fcntl` has `F_DUPFD`, `F_GETFD`, `F_SETFD`, `F_GETFL`, `F_SETFL` only | not used by a plain lld link or `clang -c`; stub with `ENOSYS` | S, if Clang modules come later |
| `realpath` | `Path.inc` | provided | none | none |
| `mkstemp`, `mkdtemp` | LLVM uses its own `createUniqueFile` (`open` with `O_EXCL`); one Clang driver use | not provided | none for lld; the Clang use is in the driver's temp files (`-save-temps`, assembly): unchecked | S when needed |
| Resource limits, `getrusage` | `Process.inc` (`getrlimit(RLIMIT_CORE)` to disable core dumps, timings) | `getrlimit` for `RLIMIT_NOFILE`, `RLIMIT_NPROC` only; no `getrusage` | `HAVE_GETRUSAGE` off (done in the scratch `config.h`); `LLVM_ENABLE_CRASH_DUMPS` off | S for constants and a zero `getrusage` |
| `dlopen` | `DynamicLibrary.inc` | none | `HAVE_DLOPEN` off, `LLVM_ENABLE_PLUGINS=OFF` | none |
| Large files in `read` | programs of 10 to 82 MB | the kernel loads a program from its segments, file size does not matter (`docs/posix.md`); the 4 MiB file limit R3 mentions is for fonts. Unchecked for these sizes | none | R3 check |
| Disk space | 54 MB lld, 82 MB clang, headers 1.5 MB (ours) plus 10 compiler headers (38,790 bytes) per compile | the initramfs holds 140 programs of 3 to 21 MB each in `build/x86_64/programs` | install the tools on a disk volume, not the initramfs. Unchecked: the volume and image size | |

Not found in the sources searched: any need for `epoll`, `inotify`, `sendfile`, `getifaddrs`, or `sched_getaffinity` on the lld path (the last is in `Threading.inc`, with threads off).

## 5. Host measurements

All on macOS 26.6.0, Apple silicon, 14 CPUs, other sessions loading the machine (load average 9 to 24 at the start). Wall times are noisy; the first run of each command was cold (0.22 s for lld, 1.04 s for a Clang). Peak RSS from `/usr/bin/time -l`. These are host (arm64 Mach-O) numbers and differ on FeatherOS: x86-64 ELF code and sizes, no shared libraries, a QEMU or laptop CPU that is slower, and a page cache of its own. The RSS values include about 15 MB that `--version` alone needs (lld 15.9 MB, clang 15.3 MB).

### Linking (`ld.lld` of the pinned 6.4.2 toolchain)

Command: the user program link line of `build/x86_64` with `ld.lld -pie --no-dynamic-linker -z text -T src/user/linker_x86_64.ld -e _start --build-id=none -z max-page-size=0x1000`, the objects of the Debug build (`-O0 -g`), `libfeatheros_user_support.a` (111,706,646 bytes), `libfeatheros_cxx.a` (1,151,834 bytes), `libfeatheros_c.a` (3,084,566 bytes).

| Program | Output | Wall | Peak RSS |
|---|---|---|---|
| compositor | 12,589,752 bytes (GNU ld: 11,535,528) | 0.03 to 0.05 s (cold 0.22 s) | 98.1 to 103.6 MB; `--threads=1` 102.3 MB; `--gc-sections --threads=1` 100.4 MB and a 11,821,504-byte output |
| calculator | 11,409,136 bytes | 0.03 to 0.05 s | 98.1 to 98.6 MB |

The same link with my host build of this tag (static, X86 and AArch64 only, threads off): 0.03 to 0.05 s, 99.9 MB.

### Compiling (`clang++` of the 6.4.2 toolchain, `--target=x86_64-unknown-none-elf`, our flags, `-c`)

| Source | Size | `-O0` wall, RSS | `-O2` wall, RSS |
|---|---|---|---|
| `src/user/ui/window.cpp` | 51,140 bytes | 0.19 to 0.22 s, 81.0 to 81.3 MB | 0.44 to 0.48 s, 95.4 MB |
| `src/user/ui/gallery.cpp` | 33,825 bytes | 0.23 to 0.24 s, 89.1 MB | 0.67 to 0.68 s, 110.0 to 110.2 MB |

Host-built static `clang-21` of this tag on `gallery.cpp`: `-O0` 1.04 s (cold), 85.2 MB; `-O2` 0.64 s, 105.7 MB. Net of the 15 MB baseline, a compile of a 30 to 50 KB toolkit file needs 66 to 95 MB, so even a small toolkit source does not fit in 64 MiB. Larger files (`window.cpp` includes 26 libcxx headers) were not tried beyond these two; unchecked for the largest sources of `src/user`.

### File sizes

| File | Bytes |
|---|---|
| Toolchain `clang-21` (all targets, macOS arm64) | 272,940,848 |
| Toolchain `lld` (all-in-one) | 174,627,120 |
| My host build `clang-21`, X86 and AArch64, threads off, Release | 101,644,664; stripped 81,844,848 |
| My host build `lld` (with COFF, Mach-O, MinGW, Wasm drivers), Release | 66,433,136; stripped 54,286,784 |
| Clang resource headers, toolchain (`lib/clang/21/include`) | about 15 MB, 253 files |
| Headers read by one `window.cpp` compile (51 files) | clang resource 10 files, 38,790 bytes; libc 2 files, 3,672 bytes; libcxx 26 files, 548,050 bytes; FeatherOS `src` 13 files, 84,063 bytes; total 674,575 bytes |

An ELF-only `lld` (no COFF, Mach-O, MinGW, Wasm, no `libLLVMWindowsDriver`, `RemoteCaching`) and `-Os` would be smaller; unchecked. For Clang the Apple-only parts (CAS, `RemoteCachingService`) can be dropped by patch or by building only the needed libraries with our own `CMakeLists`.

## 6. Effort and recommendation

| Gap | Size |
|---|---|
| libc names, headers and stubs (section 3) | M |
| LLVM patch: `Path.cpp`, `Signals`, `Program` fallback, `ThreadPool.h`, `ConvertUTF.h`, `ostringstream` call sites, lld `regex`, host-detect | M |
| Own `config.h` and a CMake cross build for lld and Clang (ELF only, two targets, threads off) | M |
| libc++ and libc++abi build (route A) | S to M |
| or `src/libcxx` extension: list, forward_list, system_error, bind, function fix, hygiene (route B, without random, future, streams) | M; with `random` and `future` M more |
| R1: memory limit above 64 MiB (to 256 MiB or more) | M (already R1) |
| Main stack of 8 MiB | M |
| `wait4`, `getrusage`, `RLIMIT_*` constants, `mprotect`/`madvise`/`msync` stubs | S |
| File-backed read-only `mmap` (R2) | M, optional |
| Real `siginfo_t`, `SA_SIGINFO`, `sigaltstack` | L, avoided by patch |

Next steps for L1: take route A; cross-build `lld` (ELF only) with `LLVM_ENABLE_THREADS=OFF`; run it on the device with `--mmap-output-file` on an input made by the host. Before that, R1 and the stack change are the only kernel work; everything else is libc stubs and patches. Not done in this spike: link a complete lld or Clang for FeatherOS, run anything on the device, measure on QEMU or the laptop, build in Release (`-O2`) the census objects, check that the sparse tree configures, or try the 6.4.4 tag against the patch.
