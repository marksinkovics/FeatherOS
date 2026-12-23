# L4: libc gaps for the Swift compiler on the device (audit)

**Date:** 2026-12-22. Branch `feat/libc-swift`. Plan: `docs/plans/l4-swift.md` section 3, `docs/plans/l4-swift-0a.md`.

## Method

For three source trees, every identifier followed by `(` was collected with grep, intersected with the C function names the macOS SDK headers and a list of common glibc names declare, and diffed against the names `src/libc/include` and `src/libc/*.cpp` mention. Trees: `deps/swift-compiler` (`lib`, `include`, `tools`, `stdlib/public/runtime`), the Swift runtime (`runtime`, `Threading`, `Concurrency`, `include/swift/Threading`), LLVM Support (`llvm/lib/Support`). This over-reports (words in comments, other-OS branches that our target never compiles), so each hit was looked at by hand. The real list comes from the stage 0c link; this is the list before it.

## Added in this lane

| Function | Who needs it | Notes |
|---|---|---|
| `pthread_rwlock_init/destroy/rdlock/tryrdlock/wrlock/trywrlock/unlock`, `PTHREAD_RWLOCK_INITIALIZER` | `llvm::sys::RWMutex` (threaded build), Swift `lib/Threading` | Reader-preferring, on mutex plus condition variable |
| `clock`, `clock_t`, `CLOCKS_PER_SEC` | `Migrator/Diff.h`, `<ctime>` (`std::clock`) | `CLOCK_MONOTONIC` since first call; no CPU time source exists |
| `atanl atan2l asinl acosl tanl sinhl coshl tanhl log1pl powl hypotl`, `fminl fmaxl` | libc++ `<complex>` (`atan2l`) and `<cmath>` | x86-64 only; the first eleven go through `double` |

## Listed, not implemented

| Function | Who needs it | Exists? | Effort |
|---|---|---|---|
| `uuid_generate_random`, `uuid_unparse`, `uuid_parse`, `uuid_compare`, `uuid_clear` (`<uuid/uuid.h>`) | `lib/Basic/UUID.cpp`; LLVM `uuid_unparse` only on Apple | no | S, but not here by decision: patch `UUID.cpp` to `getrandom` (the Swift-compiler patch lane) |
| `atan2l` family on AArch64 | libc++ `<complex>` | no: `long double` is binary128 with no arithmetic and no `__extenddftf2`/`__trunctfdf2` | M: soft-float conversions and a decision about precision; or patch the one `<complex>` use out of the build |
| `pthread_getattr_np`, `pthread_attr_getstack` | `lib/Threading/Pthreads.cpp` and `Linux.cpp` (stack bounds for the main-thread check) | no | S if the kernel exposes the stack range (it does not today); else patch the call out. Needs a syscall or a user-space record of `[low, high)` per thread |
| `sigsetjmp`, `siglongjmp` | `runtime/CrashHandlerLinux.cpp` | `setjmp`/`longjmp` only | S as aliases that save no mask (signals are cooperative); only needed if the Linux crash handler is built, which it should not be |
| `getauxval` (`AT_SECURE`) | `runtime/Backtrace.cpp` | no | S stub returning 0; only if Backtrace.cpp is built |
| `backtrace`, `backtrace_symbols_fd` | `Basic/SourceLoc.cpp` and LLVM `Signals.inc` (guarded by `HAVE_BACKTRACE`) | no | S: leave unset so the code compiles it out |
| `dl_iterate_phdr` | LLVM Support, Swift runtime image lookup | no | M: needs the program's own headers from the loader; keep `dlopen` and image lists off instead |
| `syscall` | Swift `Threading/Impl/Linux/ulock.h` futex use | no | S stub returning `ENOSYS`; use `SWIFT_THREADING_PACKAGE=pthreads` so it is not reached |
| `pthread_setname_np`, `pthread_getname_np`, `pthread_setschedparam`, `sched_getaffinity`, `prctl` | LLVM `Threading.cpp`, `Program.inc` | no | S each as no-ops; LLVM guards most with `HAVE_*`. Add when the link names them |
| `getpagesize`, `bzero`, `getpriority`, `setpriority`, `confstr`, `posix_madvise`, `valloc`, `waitid`, `futimens`, `futimes` | LLVM Support (`rpmalloc`, `RWMutex.cpp` fallback, `Process.inc`, `Path.inc`) | no | S each; the L1-L3 builds did not reference them, so skip until a link asks |
| `ilogb` | `SILOptimizer/ConstantFolding.cpp` (`llvm::APFloat` ADL, not libc) | n/a | 0 |
| `cbrt` | named only in a comment in `PerformanceInliner.cpp` | n/a | 0 |
| `std::filesystem` and `<regex>` | LLVM Support, `IDE` | partly: libc++ without them | patches in `llvm.patch` and the Swift patch lane |
| File `mmap` | `MemoryBuffer` | no (`MAP_SHARED` of memory objects only) | M-L: page-cache mapping in the kernel; the `read` fallback works |
| `fork`, `execve` | driver jobs | `ENOSYS`; `posix_spawn` works | L: not needed for `-frontend` |
| `dlopen` | macro and compiler plugins | always fails | L: out of scope; macros run through an out-of-process plugin server instead (plan section 5) |
| `getrusage` real values, `CLOCK_PROCESS_CPUTIME_ID`, `times` | `-stats`, `llvm::sys::Process::GetTimeUsage` | zeros / absent | M: per-thread CPU accounting in the scheduler. `llvm::TimerGroup` then prints nonzero times; today the numbers are 0 and harmless |
| Real record locks, `flock` | module cache locking | always granted | M; harmless with one process |
| macOS-only (`mach_*`, `copyfile`, `proc_pid_rusage`, `sysctl*`, `pthread_*_np` Mach forms, `basename_r`, `mkpath_np`) | Darwin branches | n/a | 0: not compiled for ELF |

## Not checked

- `-Wl` link output: the true undefined-symbol list needs the stage 0c link.
- Swift code in `SwiftCompilerSources` and `ASTGen` (Swift, not C).
- Compile-time use of the added `<cmath>` long double names by libc++ headers on AArch64.
