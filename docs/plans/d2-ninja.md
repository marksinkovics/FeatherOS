# D2: Ninja on the device

**Status:** built, 2026-12-22 (`docs/plans/on-device-dev.md`, row D2). Matrix cases 640 and 641 (`NINJA_TEST`).

## Decisions
- Ninja v1.12.1, imported (decision 1 of the plan), fetched into `deps/ninja`, patched by `tools/ninja/ninja.patch`.
- Built with the cross GCC against the SDK (`tools/ninja/build_ninja.sh`), not the pinned clang-21: it is the toolchain every user program uses, our libcxx has what Ninja needs (no exceptions, no RTTI) and it needs no LLVM runtime fetch.

## Run notes
- Gaps hit and how they were closed: `ppoll` and `POLLPRI` in the C library (`src/libc/poll.cpp`, checked in `libctest`); in the patch: `sys/select.h`, `sigpending` (the handler sets `interrupted_`), `posix_spawnattr_setsigmask`, `getloadavg`, `truncate` (`ENOSYS`; `ftruncate` only sizes memory objects), `<iostream>` in `missing_deps.cc` (now `printf`), `/bin/sh` (now `/system/shell`) and `POSIX_SPAWN_BACKGROUND` so the console stays with Ninja's group. `getopt` is Ninja's own `src/getopt.c`.
- Truncating an ext file to its own size did not touch its times, so Ninja's lock file kept an old mtime and every second run rebuilt the last edge. `Ext2Filesystem::TruncateFile` now updates `mtime` and `ctime` as Linux does (test in `ext2_write_tests.cpp`).
- Not run: a Ninja started from the desktop, `-j` above the default, `.ninja_deps` repair (needs `truncate`).
