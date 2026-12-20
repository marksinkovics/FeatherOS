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
