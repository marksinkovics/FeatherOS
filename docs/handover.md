# Handover: on-device preparation (2026-12-18)

Work stopped before the matrix. Plan and findings: `docs/plans/on-device-dev.md` ("Where it stands"). Delete this file once `feat/on-device-prep` is merged.

## State

- **`feat/on-device-prep`** (worktree `../FeatherOS-ondevice`, 4 commits on `main` e4738e24, head a0d64320): per-spawn page limit, 8 MiB stacks, 16 KiB environment and command line, toolchain libc stubs, `HEADROOM_TEST` (matrix 226, 227). Verified: lint, unit tests, SECURITY and HEADROOM on both architectures. Not verified: full matrix, SHELL, Release, large page limits as non-root. Not merged.
- **Uncommitted on `main`:** `docs/plans/on-device-dev.md`, `spike-l0-llvm.md`, `spike-l0-swift.md`, `docs/roadmap.md`, `docs/plans/m51-m54.md`, `docs/ideas.md`, `docs/status.md`, `docs/deferred.md`, this file, and `tools/smoke/cases/shell/dmesg.py` (x86-64 first lines now include `EC: not used`; the SHELL `dmesg` part was not re-run).

## Next

1. Run `tools/check.sh --arch both --matrix` on the branch. Known flaky: `apps_fileslist` on aarch64. Number 226 is used twice (`shell_ui_1080p`, `headroom`); renumber.
2. Merge after the owner confirms; then `rm -rf build/matrix`.
3. R3: a writable system disk for the toolchain (lld 54 MB, clang 82 MB do not fit the RAM root or the read-only initramfs); plan in `docs/plans/`. Then spike L1 (lld linking host-built objects).
4. `build/night-matrix.log` (2026-12-18, `main`) still holds 31 FAIL lines; see `docs/deferred.md`.
