# L1: `ld.lld`, `llvm-ar`, `llvm-mc` on the device

**Status:** plan, 2026-12-20. Inputs: `docs/plans/spike-l1-libs.md` (what builds and what fails), `docs/plans/spike-l0-llvm.md` (census, patching), `docs/plans/on-device-dev.md` (goal and D1). Sizes S, M, L as in `on-device-dev.md`.

## Decisions taken (owner, 2026-12-19/20)

- LLVM libc++, libc++abi and compiler-rt builtins are pinned third-party sources in `deps/llvm` plus a patch (`tools/llvm/llvm.patch`); our libc stays; `src/libcxx` stays for our programs and Swift.
- All three tools in the first pass: `ld.lld`, `llvm-ar`, `llvm-mc`.
- The tools live on the `FEATHERTOOLS` volume (`/opt/bin`), not in the initramfs or the default stick.
- Full matrix at the end of lane B (runtime build), then at the end of L1.

## Scope

- Linking host-built objects into a static PIE or a static non-PIE FeatherOS executable (the format `tools/` already produces with the host `ld.lld`), on both architectures. Archives with `llvm-ar`, assembling `.s` with `llvm-mc`.
- Out of scope: compiling C/C++ on the device (L3), the Swift frontend (L4), LTO, plugins, other targets than the native one, COFF/Mach-O/Wasm/MinGW drivers.
- Success: on the device `ld.lld -o out a.o b.o` produces a binary that runs and prints the expected output, on x86-64 and AArch64, in QEMU; the same through `llvm-ar rcs` then link; `llvm-mc` assembles a small file to an object that links and runs.

## Tasks

| ID | Task | Size | Depends |
|---|---|---|---|
| B1 | `deps/llvm` fetch with stamp, `tools/llvm/` from the spike, runtime build (`libc++.a`, `libc++abi.a`, builtins) both architectures, `l1test` matrix case (27 checks) | M | libc gaps merged |
| L1a | Config for an ELF-only lld: only the ELF driver, X86 and AArch64 targets, `LLVM_ENABLE_THREADS=ON`, no zlib/zstd; trim `llvm.patch` to what that set needs; hand-written `llvm/Config/config.h` per arch | M | B1 |
| L1b | Build `ld.lld` for both architectures with the pinned clang-21 against the runtime; record size (stripped) and unresolved symbols | S | L1a |
| L1c | Run `--version`, `--help` in QEMU with the per-spawn page limit raised (prep branch: up to 1 GiB, Identity right); fix what the first run shows | M | L1b |
| L1d | Link a host-built object pair on the device: needs `mmap` or read fallback for inputs, `ftruncate`, `rename`, `unlink`, `mkstemp`/`O_EXCL`, `fstat`; the spike did not exercise these. Fix libc/kernel gaps found (R4 items) | M | L1c |
| L1e | Measure peak RSS and wall time for a small and a larger link (the `libctest` objects); decide R2 (file-backed `mmap`) from numbers; limit in `docs/limits.md` | S | L1d |
| L1f | `llvm-ar` and `llvm-mc` builds, same recipe; archive round trip and an assembled object that runs | M | L1c |
| L1g | Toolchain disk: `tools/create_toolchain_disk.py` gets the tools from the build output; `/opt/bin` on PATH; matrix cases both architectures (link, ar then link, mc then link); docs (`docs/development/`, `docs/posix.md` for libc additions, handover) | M | L1d, L1f |

## Order and parallelism

- B1 first. L1a can start in parallel as a paper change to `llvm.patch`, but it needs B1's runtime to link.
- After L1c, L1d/L1e (lld run-time gaps) and L1f (the other two tools) are independent and can run in two worktrees.
- Libc gaps found by L1d go on small branches off `main` with host unit tests, merged before the matrix.

## Memory and size budget

- Spike: full lld stripped is 58,435,368 bytes, about 14,300 pages for the image alone. The default 16,384-page limit is not enough; the per-spawn limit from `feat/on-device-prep` is required. Expect an ELF-only build well below 58 MB (not measured).
- Peak RSS on the host was about 100 MB for a large link (L0); a 1 GiB ceiling covers it. Real figures come from L1e.
- `/tmp` is 4 MiB; builds happen in `/opt/work`. Output and temp files of lld (`mkstemp` next to the output) must land there.

## Risks

- lld uses file `mmap` for inputs; if the read-into-heap fallback is slow or too big, R2 becomes a task (measured 1.4 s warm for lld-size inputs).
- `fchmod`, `fchown` and `fstatvfs` are ENOSYS stubs; lld calls `fchmod`-like behaviour after writing the output to set the executable bit (it uses `llvm::sys::fs::setPermissions`, a path call if patched, else fd). Check in L1d; patch `Path.inc` to use the path form if needed.
- Threads: lld's parallel algorithms create a worker thread per core; FeatherOS thread and stack limits (8 MiB stacks, per-process page budget) multiply. May need `--threads=1` or a patch to the default.
- Static init, `__cxa_guard` and atomics on our threads passed in the 27-check test at -O0 only; L1b is the first -O2 run.
- Version bumps: `llvm.patch` conflicts in `llvm/lib/Support/Unix/*.inc` move often (spike section 2); keep the patch small, new files over edits.
- clang-21 is the only compiler that builds libc++ 21; the GCC 14 cross compilers cannot (clang-only builtins).

## Tests

- Matrix: `l1test` (B1), `ld.lld --version`, link pair, `llvm-ar` round trip, `llvm-mc` assemble-and-run, all both architectures, on the toolchain disk (`TOOLCHAIN_TEST`-style second NVMe disk).
- Unit: host tests for each libc addition.
- Cadence per CLAUDE.md: affected cases while working, full matrix at the end of B1 and at the end of L1.

## Run notes

- L1a-c (2026-12-22): ELF-only `ld.lld` builds for both architectures (`./build.sh --arch <arch> lld`, `LLD_TEST=ON` case `lld`): stripped 55,850,264 B x86-64, 51,513,864 B aarch64 (the LTO code generators stay linked, so only 2.6 MB less than the full lld); no unresolved symbols after `dladdr` and `pthread_attr_setstacksize` went into libc. `--version` and `--help` pass in QEMU on both under `withpages 262144`.
- First-run finding: `operator new(size, align_val_t(4))` called `posix_memalign`, which refuses alignments below 8, so LLVM's `allocate_buffer` reported "out of memory"; libc now clamps. Not added to the matrix (left for L1g).
- L1f (2026-12-22): `./build.sh --arch <arch> llvm-tools` (`tools/llvm/build_tools.sh`) builds stripped `llvm-ar` and `llvm-mc` (X86 and AArch64, no lld): 11,519,920 / 13,649,432 B x86-64, 11,189,640 / 13,250,784 B aarch64; no unresolved symbols. Case `llvm_ar_mc` (610/611, `LLVM_AR_MC_TEST=ON`): `rcs`, `t`, `x` round trip and `llvm-mc -filetype=obj` pass on both.
- L1f findings: `llvm-mc`'s `main` needed `extern "C"` (`-ffreestanding` mangles it); `TempFile::keep` renamed an open file, which the kernel refuses with EBUSY, so `llvm.patch` closes it first (needed by any LLVM tool that writes through a temp file). Not run: linking the assembled object (L1d's lane).

## L1d audit

lld 21 (ELF) file calls against libc and kernel, 2026-12-20. Source read: spike LLVM tree `FileOutputBuffer.cpp`, `MemoryBuffer.cpp`, `Unix/Path.inc`, lld `Writer.cpp`.

| Call | State | Effect on lld |
|---|---|---|
| `open` O_CREAT/O_EXCL/O_TRUNC, `read`, `write`, `lseek`, `close` | work (libctest) | LLVM temp names use `createUniqueFile` (O_EXCL), not `mkstemp` |
| `stat`, `fstat`, `lstat`, `realpath`, `chmod`, `unlink`, `rename` | work; rename over an existing file works, an open file gives EBUSY | none |
| `mkstemp`, `mkdtemp`, `fsync`, `fdatasync` | were missing; added (`temporary_file.cpp`, `unistd.cpp`) | not used by lld; ports need them |
| `mmap` of a file | EINVAL (MAP_PRIVATE) or ENODEV (MAP_SHARED) | inputs: `MemoryBuffer` falls back to read, so costs one heap copy of each input |
| `ftruncate` on a file | EINVAL (kernel truncates memory objects only); `O_TRUNC` works; shrink-only exists in `VFS::Truncate`, grow does not (`CoreDriver::Truncate` refuses `new_size > size`) | BLOCKS the default output path: `createOnDiskBuffer` does temp file, `ftruncate` to the full size, `mmap`, and only a failed `mmap` falls back; a failed `ftruncate` is a hard error |
| `lseek` past the end | EINVAL (`VFS::Seek`); no sparse files | not used by the in-memory output path |
| `fchmod` | ENOSYS | only `setPermissions(FD)`; the output mode comes from `open(..., 0777)` and `chmod(path)` works |
| `pread`, `pwrite` | absent | LLVM guards `pread` with `HAVE_PREAD`; the `lseek` + `read` branch is used |
| `fcntl` F_SETLK, `madvise`, `msync`, `mprotect` | stubs | harmless |
| 10-60 MB writes | 8 MiB write and read-back on the writable `/home` ext volume passes (libctest `stubs`); 60 MB, ext4 toolchain disk and FAT not run | the toolchain disk is ext4 (`/opt`), not FAT |

Decision: no kernel change. lld must run with `--mmap-output-file` (flag `F_mmap` selects the in-memory buffer: anonymous `mmap`, then `open(CD_CreateAlways, 0777)` and one write at commit, no temp file, no `ftruncate`). L1c/L1g launch lines and any wrapper pass it; patching the default in `lld/ELF/Driver.cpp` is the alternative. Optional later: file `ftruncate` grow in `CoreDriver` (R2/L1e), a QEMU case needed.
- L1d/L1e (2026-12-22): on-device link of `crt0.o`, two host-built objects and `libfeatheros_c.a` with `--mmap-output-file` runs and prints the right sum on both architectures (matrix 608/609, `LLD_TEST=ON`, `@/opt/lib/link.rsp`). One patch was needed: `tryCreateFile` probed the output with an on-disk buffer (`ftruncate` EINVAL) before any `--mmap-output-file` took effect; `llvm.patch` passes `F_mmap` there. The shell drops characters from a long typed line, hence the response file.
- Measured (x86-64 TCG, QEMU shared with other jobs): the link needs between 15000 and 16384 pages (about 60-64 MiB, the 14,300-page image included); `--version` runs at 14500. Wall time 5-8 s for the link, 0.3-3.5 s for `--version` (cold or warm). 262144 pages is ample for objects this small; the larger link (`libctest` objects) is not measured, so R2 stays open.
- L1e (2026-12-22, QEMU TCG x86-64, shared host): larger link of `libctest.o` (7834 relocations, -O0 -g) with `libfeatheros_cxx.a`, `libfeatheros_c.a` and the libc++ archives (6.4 MB read) needs 16750-17000 pages (about 66 MiB, ~2700 over the image), 4-6 s; a link that also takes the 113 MB debug `libfeatheros_user_support.a` (117 MB read) needs 45000-50000 pages (~190 MiB), 7-15 s warm, 38-42 s on the first, cold run. aarch64: the 6.4 MB link ran at 16750 (3-5 s), the 117 MB one at 50000 (3.4 s warm, 37 s cold).
- R2 decision: not needed. The read fallback costs one heap copy of every input file in full (archives are read whole, used or not): peak = ~56 MiB image + inputs + ~10 MiB + output. The cold read (~0.3 s/MB, disk to heap) dominates; warm it is ~0.03-0.1 s/MB. The 1 GiB ceiling breaks at about 900 MiB of inputs (all named files together); a debug-built program set links far below that. Matrix 608/609 now also link the libctest objects (6.4 MB).
