<!-- spike result 2026-12-19; scratch files were under the session scratchpad and may be gone -->
# Spike L1: ld.lld on FeatherOS libc + LLVM libc++

Status 2026-12-20: the libc gaps are on `main`; the runtime build is lane B on `feat/llvm-deps` (`tools/llvm/`); the `ld.lld` run is in `docs/plans/l1-lld.md`.

Measurement only. Nothing committed. Worktree `/Users/marksinkovics/workspace/workspace_os/FeatherOS/.claude/worktrees/agent-a0fcef99ace0d1af9`, scratch `/private/tmp/claude-501/s/497483322110/scratchpad/spike-l1`.

## Bottom line

- LLVM libc++ and libc++abi build and RUN on our libc, both archs, with 5 small libc additions. A 27-check libc++ program (containers, function/bind, threads, mutex, condvar, future, async, atomics, random engines, system_error, statics, aligned new) passes on x86_64 and aarch64 in QEMU.
- ld.lld 21.1.6 (full lld, all 5 drivers) LINKS for x86_64 against our libc + libc++ + libc++abi + compiler-rt builtins. No libunwind, zlib or zstd needed. Stripped 58,435,368 bytes.
- It does not run yet: `l1lld -flavor gnu --version` prints `LLVM ERROR: out of memory` / `Buffer allocation failed`. Root cause: the 16384-page (64 MiB) per-process limit; the ~58 MB image alone is ~14,300 pages. Needs `feat/on-device-prep`'s page limit (up to 1 GiB, Identity right). I did not apply it (patch conflicts in libc headers; also needs a launcher to set the limit).
- Unchecked: aarch64 lld build/run, any real link in QEMU, zlib, zstd, llvm-ar, llvm-mc, ELF-only lld, regex (patched out instead), RSS measurement.

## Versions and config

- LLVM 21.1.6 from `swiftlang/llvm-project` tag `swift-6.4.2-RELEASE` (sparse: cmake third-party llvm lld clang libcxx libcxxabi runtimes compiler-rt libunwind libc). `libc` is needed for libc++ `charconv.cpp` (`shared/fp_bits.h`).
- Compiler: pinned clang-21 from the swift-6.4.2 toolchain. Targets `x86_64-unknown-none-elf`, `aarch64-unknown-none-elf`.
- Scripts and patches: `patches/` (all under `/private/tmp/claude-501/s/497483322110/scratchpad/spike-l1/patches/`): `cfg-libcxx.sh`, `cfg-lld.sh`, `fixup-config.sh`, `mk-l1test.sh`, `ldwrap.py`, `toolchain-*.cmake`, `featheros_compat.cpp`, `stubs-inc/`, `featheros-worktree.patch` (libc + test program + smoke part), `llvm.patch` (LLVM source edits).

### libc++ / libc++abi (cfg-libcxx.sh)
Runtimes build of `llvm/runtimes`, targets `cxx_static cxxabi_static`. Flags: `-ffreestanding -fno-stack-protector [-mno-red-zone] -fpie -nostdlibinc -isystem src/libc/include -O2`. Options: LOCALIZATION=OFF, WIDE_CHARACTERS=OFF, UNICODE=OFF, EXCEPTIONS=OFF, RTTI=OFF for libc++ but RTTI compile needed for `private_typeinfo.cpp`, THREADS=ON with pthread API, FILESYSTEM=OFF, RANDOM_DEVICE=ON (LLVM Support needs it), MONOTONIC_CLOCK=ON, TIME_ZONE_DATABASE=OFF, `LIBCXXABI_USE_LLVM_UNWINDER=OFF`, USE_COMPILER_RT=ON, shared output names renamed to avoid ninja "multiple rules generate libc++abi.a".
- Header order: libc++ include dir before `src/libc/include`, both `-isystem`.
- Link: `--no-dependent-libraries` (libc++ objects carry an autolink `pthread`). `extern "C" int main(int, char**);` needed under `-ffreestanding` (crt0 calls C `main`).
- libc++abi: drop 3 members that duplicate our libc (`cxa_guard`, `cxa_virtual`, `stdlib_new_delete`); 13 members remain (exceptions off, no unwinder).
- Sizes: libc++.a 624 KB (x86_64), 672 KB (aarch64); libc++abi-fos.a 654 KB / 700 KB.
- compiler-rt builtins: both built (x86_64 192,928 B, aarch64 335,654 B). x86 `cpu_model/x86.c` fails (our `assert.h` has no `static_assert`); not needed, archive assembled from the other objects. Our libc already ships `__udivti3` and friends in `compiler_runtime.cpp`.

### libc gaps libc++ itself hit (12 failing sources -> all compile after these)
`aligned_alloc` (fallback_malloc, stdlib_new_delete), `strerror_r` POSIX int version (system_error), `gettimeofday` + `sys/time.h` declaration (chrono, filesystem_clock), `_POSIX_TIMERS` macro in `unistd.h` (chrono picks `clock_gettime`), `charconv` needs `llvm/libc` sources, `private_typeinfo` needs RTTI flag. 5 libc additions, ~40 lines (`featheros-worktree.patch`). Size S.

## Step 2: libc++ test program
`src/user/l1test.cpp` (in the worktree patch). Smoke part `tools/smoke/cases/shell/l1.py`. `SHELL_TEST=ON ./build.sh --arch <arch> test`: both archs print `l1test: 27 checks passed, 0 failed` (mt19937 and mt19937_64 known values included; threads, promise/future, async, call_once, `__cxa_guard`, 64-byte aligned new all OK). Built at -O0 -g; ELF 1.99 MB x86_64. libc++ replaced `src/libcxx` for this test.

## Step 3: ld.lld
Config (`cfg-lld.sh`): `llvm/llvm` with `LLVM_ENABLE_PROJECTS=lld`, targets X86;AArch64, threads ON, zlib/zstd/libxml2/terminfo/curl/plugins/backtraces/crash handlers OFF, Release -O2, host-built `llvm-tblgen` (22 s). Build ~7 min on the Apple-silicon host.

Required scratch changes (all in `llvm.patch` or stubs):
1. CMake: `LLVM_ON_UNIX` is 0 for `CMAKE_SYSTEM_NAME=Generic`; patched `HandleLLVMOptions.cmake` (`FUCHSIA OR UNIX OR FEATHEROS`). Also `-DHAVE_SBRK=0 -DHAVE_REGISTER_FRAME=0 -DHAVE_DEREGISTER_FRAME=0 -DHAVE_UNW_ADD_DYNAMIC_FDE=0 -DHAVE__UNWIND_BACKTRACE=0`.
2. `ConvertUTF.h`/`ConvertUTFWrapper.cpp`: wstring parts guarded out (libc++ without wide chars has no `std::wstring`).
3. `raw_os_ostream.cpp` guarded out (needs `std::ostream`).
4. lld `ErrorHandler.cpp`: `std::regex` paths (VS diagnostics only) guarded out.
5. New `Unix/SignalsFeather.inc`: no-op signal handling, stack trace. `Path.inc`: `getMainExecutable` returns empty; `is_local` true.
6. `<sstream>`/`<iomanip>` shim (explicit `basic_ostringstream<char>` and `stringstream` specializations), because libc++ has no iostream content with localization off.
7. Driver template `main` declared `extern "C"`.
8. Link via `ldwrap.py` (ld.lld directly; the Apple ld in the compiler driver cannot be used), stub empty `libpthread.a libm.a libdl.a librt.a libc.a libpthreads.a libatomic.a`.

### Unresolved symbols at link (before stubs), by class
After all compile-time stubs, the first link had these undefined symbols:

| Class | Count | Symbols |
|---|---|---|
| libc (math) | 3 | `erf`, `logb`, `log1p` |
| libc (system) | 1 | `uname` |
| libc (dl) | 4 | `dlopen`, `dlsym`, `dlclose`, `dlerror` |
| LLVM-internal static decls, my shim lacked bodies | 2 | `findModulesAndOffsets`, `printMarkupContext` |
| crt0/driver | 1 | `main` (mangled; template fix) |
| libc++ | 0 | |
| libc++abi | 0 | |
| compiler-rt builtins | 0 | |
| libunwind / other | 0 | |
| kernel syscall (as a symbol) | 0 | |

All 4+3+1 libc names resolved with ENOSYS-style stubs in `featheros_compat.cpp`. Real libc gaps found at COMPILE time, stubbed by header shims (`stubs-inc/featheros_compat.h` and friends) and ENOSYS bodies: `alarm`, `pthread_sigmask`, `pthread_attr_setstacksize`, `msync`+`MS_SYNC`, `madvise`+`MADV_DONTNEED`, `mprotect`, `getpwnam_r`, `getpwuid_r`+`_SC_GETPW_R_SIZE_MAX`, `fork`, `execve`, `execv`, `wait4`+`struct rusage`, `gethostname`, `fstatvfs`/`f_flags`/`MNT_LOCAL`, `fchmod`, `fchown`, `struct flock`+`F_*LCK`, `RLIMIT_CORE/DATA/STACK/RSS`, `_SC_ARG_MAX`, `_POSIX_ARG_MAX`, `siginfo_t`/`SA_SIGINFO`/`SA_ONSTACK`, `<dlfcn.h>` incl. `dladdr`/`Dl_info`, `<sys/utsname.h>`, `<sysexits.h>`, `<machine/endian.h>`. `feat/on-device-prep` already adds `dlfcn.h`, `endian.h`, `struct flock`, `ARG_MAX`, `getpwnam_r/getpwuid_r`, `siginfo_t`/`SA_*`, extra `SIG*`, `HOST_NAME_MAX`. Still missing after prep (to my reading): `uname`, `fork/exec*` (may be intentionally absent, spawn only), `wait4`/`rusage`, `fstatvfs`, `fchown/fchmod`, `madvise/msync/mprotect`, `alarm`, `pthread_sigmask`, `erf/logb/log1p`, `sysexits.h`.

Real implementations needed, not stubs, for lld's actual work: `mmap` of an input file (lld uses MemoryBuffer; fallback to read works if mmap of files is refused? unverified), `ftruncate`, `rename`, `unlink`, `mkstemp`/`open` O_EXCL, `fstat`, `clock_gettime`, threads (`pthread_*`), `getrusage` (timing only). lld's `ThreadPool` uses `std::thread`, which the test program exercised.

### zlib / zstd
Not attempted (unchecked). lld needs them only for compressed debug sections (`--compress-debug-sections`, reading compressed inputs). Both are self-contained C: zlib (zlib licence, ~100 KB), zstd (BSD-3 or GPLv2, ~600 KB). Expected effort S-M each: compile as freestanding libs with our libc; zstd uses `pthread` only with multithreading off.

## Step 3/4: run and size
- x86_64: build OK, link OK. Unstripped `bin/lld` 72,922,792 B, stripped 58,435,368 B (full lld with COFF, MachO, Wasm, MinGW drivers; ELF-only would be much smaller, unmeasured). It is placed in the initramfs only (the test disk's 127 MiB root cannot hold it next to a Debug build: mke2fs "Could not allocate block").
- Run in QEMU x86_64: `l1lld -flavor gnu --version` -> `LLVM ERROR: out of memory`, `Buffer allocation failed`, `shell: Aborted`. Root cause: per-process page limit of 16384 pages (64 MiB) in `docs/limits.md`; image of ~58 MB plus heap. Everything before main (crt0, static init, libc++ init, threads pool setup) got far enough to hit LLVM's own allocator-failure handler, so no earlier crash.
- aarch64: lld not built. Needs `featheros_compat-aarch64.o` in `toolchain-lld-aarch64.cmake` then `cfg-lld.sh aarch64`. Expect the same result.
- Peak RSS: unmeasured; L0 host figure is ~100 MB for a big link, so the 1 GiB ceiling of prep is enough.
- GCC 14.1: cannot build libc++ 21. Only `typeinfo.cpp` of ~94 sources compiled. Clang-only builtins (`__decay`, `__add_pointer`, `__remove_all_extents`, `__add_lvalue_reference`, `__builtin_operator_new`), plus libc gaps seen through GCC headers (`fpos_t`, `system`, `float_t`). libc++ itself says "only supports GCC 14 and later", yet it fails. Use clang (the swift toolchain is already pinned).

## Own vs third party, per gap (S small, M medium, L large)

| Piece | Own (src/libc, src/libcxx) | Third party | View |
|---|---|---|---|
| libc missing names (~12 real: aligned_alloc, strerror_r, gettimeofday, uname, math erf/logb/log1p, fchown...) | S each, M total | n/a | own; they are our POSIX surface |
| libc ENOSYS stubs (dl*, fork, exec, mprotect, madvise, msync) | S | n/a | own, honest ENOSYS |
| libc++ core (containers, string, algorithm, function, memory, atomic, thread, mutex, future, random, system_error, chrono, charconv) | L (src/libcxx today covers a subset; LLVM uses a lot) | take LLVM libc++: built unmodified with 5 libc additions, passes tests on both archs | third party, pinned, patch via `deps/` patch file if needed |
| libc++abi | M | take, minus 3 members our libc owns; 13 members, no exceptions | third party |
| compiler-rt builtins | M-L (many soft float/int routines, atomics) | take: builds, 193-336 KB | third party; ship only needed objects |
| iostream/sstream/iomanip/locale/wide chars | L | libc++ with localization needs `locale` support in libc (`newlocale`, `wcs*`, `iswalpha`...) = M-L in libc | avoid: shim or patch LLVM; 3 LLVM files + sstream shim worked |
| libunwind | M-L | not needed with exceptions off (LLVM is built without) | skip |
| zlib | M | take (small, permissive) | third party, S to integrate |
| zstd | L | take (BSD-3/GPL dual) | third party, S to integrate |
| lld itself | not own-able | take, with `llvm.patch` (~190 lines) | third party, pinned tag + patch file, like vcpkg overlay |
| kernel/libc runtime (page limit, mmap file, threads, 8 MiB stacks) | M | n/a | prep branch covers limit and stacks |

Vcpkg-like workflow is feasible: `deps/` fetch pinned LLVM tag, apply `patches/llvm.patch` plus a `stubs-inc` overlay, configure via the scripts. The patch is small (11 spots) and mostly guards around missing C++ library surface.

## Recommendation
1. Take LLVM libc++, libc++abi and compiler-rt builtins as pinned third-party deps built with clang; keep our own libc. Do not extend `src/libcxx` for this.
2. Land the 5 libc additions plus `uname`, math three, `fchown`, `fchmod`, `wait4`, `fstatvfs` as small libc work (M).
3. Merge `feat/on-device-prep`, then re-run `l1lld` with a page-limited spawn; expect `--version` to work. Then try a tiny object link.
4. Build an ELF-only lld (drop COFF, MachO, Wasm, MinGW) to cut the 58 MB image roughly to a quarter (unmeasured).
5. Add zlib and zstd later, only if compressed debug sections matter.

## Unchecked
aarch64 lld; a real link in QEMU; zlib/zstd builds; llvm-ar, llvm-mc; ELF-only lld size; peak RSS; whether lld `mmap`s inputs; `Path.inc`/signal stubs' behavior under a real link; `-O0` libc++ test only (no -O2 run); the full clang-tidy/unit/matrix suites (not run, as instructed); the prep branch applied to this worktree.
