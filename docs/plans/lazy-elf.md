# Lazy ELF loading

Goal: a big program (clang 93 MB, `swift-frontend` 130-144 MB, `ld.lld` 50 MB) starts without reading and copying its whole image. The loader mapped, read and zeroed every page of every PT_LOAD segment at exec (`docs/plans/ondevice-perf.md`).

## Before (eager loader, x86-64 Debug, QEMU TCG, `PERF_TEST=ON`, case 790)

| Step | Guest time | Program file reads | Pages mapped at load | Load time |
| --- | --- | --- | --- | --- |
| `clang++ --version`, cold | 8.80 s | 103.8 MB in 1,622 reads | 24,504 | 7.68 s |
| compile of a C++ file (two loads) | 15.45 s | 103.8 MB (warm cache) | 24,504 | 2.81 s |
| same compile again | 14.77 s | 103.8 MB | 24,504 | 4.22 s |
| `ld.lld` link + run | 16.58 s | 61.7 MB | 14,840 | 13.0 s (cold) |

## After (lazy loader)

| Step | x86-64 time | Program bytes read | Pages filled by faults | AArch64 time |
| --- | --- | --- | --- | --- |
| `clang++ --version`, cold | 1.83 s (-79 %) | 7.2 MB in 148 reads | 5,752 | 1.22 s |
| compile of a C++ file | 12.28 s (-21 %) | 7.2 MB | 12,772 | 12.06 s |
| same compile again | 13.24 s (-10 %) | 7.2 MB | 12,936 | not recorded |
| `ld.lld` link + run | 8.58 s (-48 %) | 3.3 MB | 6,043 | not recorded |

The cold start of `clang --version` drops from 8.8 s to 1.8 s; a compile still runs for 12 s because most of that is clang's own work, and its page faults (800, 1.5 s) now cost about what the eager load did. Fault time is in the `lazy_fill` row of `/proc/perf` (units are pages). Not measured eagerly on AArch64: only the lazy numbers exist there. The device numbers are guest time on a loaded host, rough orders.

## Design

- Which segments: a PT_LOAD segment that is read-only, has file bytes, is at least 1 MiB (`LazyMinimumSegmentSize`), shares no page with another segment and does not hold the PT_TLS template (`ELF::LoadSegments`, `LoadOperations::defer`). Every other segment loads as before: writable segments (`.data`, `.data.rel.ro`, `.bss`) are copied, zeroed and relocated at exec, since relocations write them and a kernel copy to a user page must never need a file read. Small programs load whole and never see a fault.
- Private copies, no sharing: a fault reads the file through the page cache (`Files::ProgramFile::ReadAt`, one read of the 16-page window around the fault, up to 64 KiB, `LazyWindowPages`), takes a frame for each page of the window that is not mapped, copies the file bytes in (the rest of the page is zero) and maps it read-only (plus execute for code). Two processes running the same binary each hold their own frames. Sharing the page-cache frames needs reference counts on frames; not done.
- No write fault path: a lazy page is never writable, so there is no copy-on-write. A write to one kills the process as before.
- Faults: x86-64 not-present faults (`HandleUserPageFault`, tried after stack growth) and AArch64 translation faults, now also from instruction aborts (EC 0x20). The handler blocks for the read exactly as a syscall does. Any failure (read error, no page, page limit) returns false and the process is killed like any other bad access (exit status `ExitStatusFault`); nothing panics.
- Kernel copies: `UserCopy::Target::populate` runs before each page of a copy is resolved, so a syscall that passes a pointer into an unfilled page fills it first. It fails (the copy returns `SyscallErrorBadAddress`) when the task holds a different volume's lock, because the kernel allows one (`ProgramFile::ReadAt` refuses instead of panicking).
- Page limit: counts resident pages. A lazy page is charged when it is mapped (`AllocateProgramPage`), including the neighbours of a fault in its window, and never at load. The limit is the same number as before and a program loaded eagerly fits whenever the lazy one does, so no matrix limit changes; the lowest passing `withpages` values in `docs/limits.md` are now conservative, not re-measured.
- The executable stays open for the life of the process (`LazyImage::file`, closed when the process is reaped): the same use count that stops a second exec of a file being written now stops opening a running executable for writing (`SyscallErrorBusy`, the ETXTBSY rule). Unlinking it follows the file system's rule for any open file (ext2 keeps the inode until the close).
- Not done: dropping clean lazy pages under memory pressure (they count against the limit until the process exits), sharing frames between processes, lazy writable segments.
- SMP: `LazyImage::read_lock` (a `Sync::Mutex`) serializes the file's seek position and the window buffer; the page tables change under `UserProgram::memory_lock` per page, after a re-check that no other thread mapped it first.

## Tests

Host: `[ELF64 loader defers ...]` cases in `tests/unit/kernel/elf/elf_loader_tests.cpp`. QEMU: matrix 810/811 `lazy_elf` (`LAZY_ELF_TEST=ON`, `tools/smoke/cases/lazy_elf.py`: the perf session with bounds on pages filled and bytes read in the cold start), plus 604/605, 618/619, 712/713, SECURITY and SHELL on both architectures (run log below).

## Run log

- Page limit at load: a deferred segment is checked against the limit (`mapped pages + reserved lazy pages`) when it is recorded, so an oversized program still fails to spawn with `SyscallErrorNoMemory` (the `hardening` check); charging stays per resident page.
- Both architectures: 810/811, SECURITY, 604/605 (`LLVM_LIBCXX_TEST`), 618/619 (`CLANGXX_OPT_TEST`) pass. SHELL passes `hardening: 94 checks passed`; its only misses are the two `only http URLs are supported` lines, stale since the base branch made `https` URLs parse (also on x86-64 without this change's code path: the `http` and `fullhttp` programs are small and load eagerly).
- 712/713 (`SWIFT_EMBEDDED_TEST`) not run: `build/<arch>/swift-frontend` is not built in this worktree.
