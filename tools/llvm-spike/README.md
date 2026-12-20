# Spike L1 artifacts (2026-12-19)

Raw scripts and patches from the libc++/lld spike (`docs/plans/spike-l1-libs.md`), kept so the work is not lost. Not wired into the build; paths inside the scripts point at the spike's scratch tree and need adjusting. To become `tools/llvm.patch` plus a `deps/llvm` fetch in the L1 build step, then delete this directory.

- `llvm.patch`: LLVM source edits (wstring guards, `raw_os_ostream`, regex, signal and path stubs, `LLVM_ON_UNIX` for a Generic target).
- `cfg-libcxx.sh`, `cfg-lld.sh`, `toolchain-*.cmake`, `fixup-config.sh`, `ldwrap.py`: configure and link recipes.
- `stubs-inc/`, `featheros_compat.cpp`: header shims and ENOSYS bodies for names lld references.
- `mk-l1test.sh`, `featheros-worktree.patch`: the libc++ test program (`src/user/l1test.cpp`, `tools/smoke/cases/shell/l1.py`) and the spike's libc edits (the libc part is superseded by `feat/libc-lld-gaps`).
