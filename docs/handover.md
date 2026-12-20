# Handover: on-device preparation (2026-12-20)

Delete this file once `feat/on-device-prep` and `feat/libc-lld-gaps` are merged into `main`. Plan and findings: `docs/plans/on-device-dev.md`; libc++ and lld spike: `docs/plans/spike-l1-libs.md`.

## State

- **`feat/on-device-prep`** (worktree `../FeatherOS-ondevice`, head 9c40d3ff, `main` merged in): R1 per-spawn page limit, 8 MiB stacks, 16 KiB environment and command line, toolchain libc stubs, `HEADROOM_TEST` (matrix 234, 235), R3 writable toolchain disk (`TOOLCHAIN_TEST` 602, 603; stick case 601). Not merged.
- **Full matrix 2026-12-20:** 33 failed; 26 were stale test expectations after the branch (environment limit 16384, ext labels in `/proc/partitions` and `/media/<label>`, `RLIMIT_STACK` valid, assert in Release) and are fixed and re-run green; 550 and 45 flaked. Seven fail identically on `main` (checked): 35, 36, 540, 541 (`dns fec0::3` missing, 300 s), 470 (`portaltest: over: files 1`), 47, 48 (`overflow: 61 events, expected 62`). Not fixed.
- **`feat/libc-lld-gaps`** (branch off the prep branch, e9a87067): `_POSIX_TIMERS`, C `static_assert`, `log1p`/`logb`/`erf`, `pthread_sigmask`, `fchmod`/`fchown`/`fstatvfs` (EBADF or ENOSYS). Lint and unit tests green; no QEMU run. Not merged.
- **Not verified:** SHELL after the libc commit, a real 2 GiB stick, hardware, the default aarch64 boot after R3 beyond the matrix.
- **Decision:** LLVM libc++, libc++abi and compiler-rt builtins come as pinned sources in `deps/` plus a patch file; our libc stays; `src/libcxx` stays for our programs and Swift.

## Next

1. Merge `feat/on-device-prep`, then `feat/libc-lld-gaps` (owner). `rm -rf build/matrix` (13 GB) afterwards.
2. Fetch and build step: `deps/llvm` (sparse, Swift 6.4.2 tag), `llvm.patch` plus stamp like `swift.patch`, cross-build `libc++.a`, `libc++abi.a` (minus `cxa_guard`, `cxa_virtual`, `stdlib_new_delete`) and compiler-rt builtins with the pinned clang-21 on both architectures. The spike's scripts and 190-line `llvm.patch` were in the session scratchpad (may be gone); recipe in `docs/plans/spike-l1-libs.md`. The libc++ test program (27 checks) becomes a matrix case.
3. L1: ELF-only `ld.lld` (full is 58 MB), `--version`, link a host-built object pair on both architectures, put it on the `FEATHERTOOLS` disk; measure peak RSS and whether lld needs file `mmap` (R2). Then `llvm-ar`, `llvm-mc`, zlib/zstd if needed.
4. The seven failures above; `build/night-matrix.log` (2026-12-18) is stale.
