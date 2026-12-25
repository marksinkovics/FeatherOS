# FeatherOS — agent quick start

Hobby kernel for **x86-64 and AArch64**, booted by Limine, freestanding C/C++ + ASM, built with CMake/Ninja via `build.sh`, run and tested in QEMU. Read this first; open the docs below only when the task needs them.

## Status (keep this section current)

One short line per item; summaries in `docs/status.md`, full records in `docs/milestones/`.

- **On `main`:** M1–M16, M19 Part 2, M19 Part 1 (read-only FAT32/exFAT), M20–M30 (M28 Part 3 optional), M32–M45, M48, M49, M51, M52, M54.1 slices 0-1, the rights lane, Task Manager, games in windows, L1 (LLVM libc++, `ld.lld`, `llvm-ar`, `llvm-mc` on the device). Details: `docs/status.md`, `docs/milestones/`.
- **On `feat/on-device-dev`, not merged:** L2 (`clang` compiles C), L3 (`clang++`, exceptions and RTTI), L4 stages 0-4 (`swift-frontend` compiles Embedded and full Swift, macros, C++ interop, window apps), D1 `sh`, D2 `ninja`, D4 `zlib` and `git`, D5 ninja builds C++, `src/user` and toolkit apps, B1 `make`, dev-ux launchers (`cc`, `swiftc` by name), compile speed (read-ahead, `/proc/perf`), C++ library gaps (`<filesystem>`, `<regex>`, `<future>`), file times (syscalls 95/96), the `code` editor E0-E5 (build panel, check on save, Search, Bookmarks, Git), H2/H3 host SDK and `feather`, R4 libc gaps, D8 backtraces, LLVM binary tools, userland audit tools, D7 entropy (`getrandom`, virtio-rng) and TLS (`fetch` https), the `Pages` right, B2 CMake 3.31, lazy ELF loading, parallel builds, `QEMU_MEMORY` and `memfill`, git over https (`git-remote-https`), `code` Open Folder, Swift limits from measured peaks, the dev stick (`DEV_STICK=1`, `write_usb_stick.sh --update`). Build actions: `./build.sh --arch <arch> sdk|ninja|zlib|git|make|cmake|clang|swift-compiler-fetch|swift-in-swift|swift-syntax|swift-frontend`. Details: `docs/status.md`, `docs/plans/on-device-dev.md`.
- **Open:** the owner's M45 laptop run (`docs/hardware.md`); no T480 check of the 2026-12-17 tree; clang-tidy not run on compositor restart survival and eject. On-device: no hardware run of `feat/on-device-dev` (the dev stick laptop test is pending; a `LABEL=` miss and a `hwreport` EBUSY there are unexplained); `tools/weekly.sh` not run on it; debugger/ptrace, `clangd`, git over ssh, `feather.build` backend (E3 stub), `<ranges>`, `.eh_frame_hdr`, H1 installable apps (design only).
- **Planned:** M19 Part 1 rest (NTFS, writes), M31, GUI M46 (`docs/plans/gui-plan.md`); M45b and M47 deferred; M50 is an idea.
- **Next:** owner review and merge of `feat/on-device-dev` (matrix 464/470 on the first run, all 6 failures pass alone); then E3 `feather.build`, SSH (D7), debugging, `clangd` (`docs/plans/on-device-dev.md`).
- **Known gaps:** the unit-test binary aborts in a filesystem test in one process (passes per case under ctest). `tools/weekly.sh` ran clean on `main` 2026-12-22.
- **Known hard limits:** `docs/limits.md`. Read it before changing a size, a limit or a filesystem, storage, network or process behaviour.

## Branches

- `main` — default branch; every completed milestone was squash-merged into it from a feature branch.
- `feat/gui` — the GUI integration branch, squash-merged into `main` on 2026-12-08; the desktop design is `docs/design/GUI.md` and `docs/design/gui/`, its plan `docs/plans/gui-plan.md` (M35-M46).
- Do feature work on `feat/<topic>` branches cut from `main`, and squash-merge each one back into `main`.

## Layout

- `src/kernel/` — the kernel: shared code, with CPU and board code in `arch/{x86_64,aarch64}/`.
- `src/fs/core/` — the shared filesystem core (`FeatherDisk`, MIT OR Apache-2.0, self-contained).
- `src/libc/`, `src/libcxx/` — our C and C++ standard libraries.
- `src/user/` — programs and shared user code; the desktop in `desktop/`, `graphics/`, `ui/`, `uitest/` (path finder, guest backend) (`docs/design/desktop-map.md`).
- `tools/` — `smoke_test.py`/`smoke/`, `matrix.py`, `check.sh`, `quality.sh`, `qemu_run.py`, generators. `tests/unit/` — Catch2 host tests (`scene/`: host UI scene harness, `docs/development/gui.md` "Host UI tests"). `toolchains/`, `configs/<arch>/` (Limine).
- Directory by directory: "Source Layout" in `docs/development/build.md`.

## Commands

```sh
./build.sh --arch x86_64 all        # build + ISO + run the desktop in QEMU (SESSION=text: consoles; aarch64 may need QEMU_EFI)
./build.sh --arch <arch> test       # headless serial smoke test
./build.sh test-all                 # full QEMU matrix, both arches (tools/matrix.py, 3 at a time)
./build.sh unit-test                # host Catch2 tests (FULL_UNIT_TESTS=1 adds the slow fs.core.page-cache suites)
./build.sh unit-test-tsan           # the [concurrency] host tests under ThreadSanitizer
./build.sh --arch <arch> benchmark  # cppbench, swiftbench and fullswiftbench in QEMU (~1 min)
SCALE=200 SCREEN=1920x1080 ./build.sh --arch <arch> all  # the desktop at 200%
BUILD_TYPE=Release ./build.sh --arch <arch> test  # -O2 instead of the default -O0 -g
bash tools/quality.sh --fix         # clang-format/tidy, ruff, shellcheck/shfmt
```

You must always pass an architecture (`--arch` or `ARCH=`). Builds go to `build/<arch>/` (Release: `build/<arch>-release/`); `OUT_DIR` moves the ISO, disk and session.
Feature tests are env toggles (`SHELL_TEST=ON`, ...) or kernel `test=<mode>`; all of them: "Test toggles" in `docs/development/testing.md`.

## Change workflow: lint before testing

Get the code lint-clean **before** running any QEMU smoke test or `test-all`. Alternating between smoke runs and lint runs wastes runs, because lint fixes change code that then has to be tested again.

1. Edit the code.
2. Build **both** architectures with the test hooks (`KERNEL_TESTS=ON ./build.sh --arch x86_64 build`, the same for `aarch64`), or `kernel_test.cpp` goes unlinted. clang-tidy reads `build/<arch>/compile_commands.json` and only checks architectures that have been built, so a build that skips one architecture leaves that architecture's `arch/` code unlinted.
3. Run `bash tools/quality.sh --fix`, then fix every remaining diagnostic by hand. Repeat until `bash tools/quality.sh check` passes. The pre-commit hook runs the fast stages only; clang-tidy is manual-stage. `./build.sh unit-test` is unsanitized (`SANITIZE=ON` for ASan+UBSan, in `build/unit-tests-asan`). `tools/weekly.sh` runs clang-tidy, the ASan+UBSan unit tests and the TSan tests once a week (logs in `build/weekly/`); run it before merging to `main` too.
4. Run `./build.sh unit-test`, then the relevant `./build.sh --arch <arch> test` modes. Run `./build.sh test-all` only when the cadence below asks for it.
5. If a test failure forces a code change, write the fix to be lint-clean and run `quality.sh check` before re-running the test.

`tools/check.sh` does steps 2-4 in one command, printing one line per stage and only the relevant lines of a failure (full logs in `build/check/`): `tools/check.sh --modes "SHELL" --arch x86_64`, `--arch both`, `--matrix`. Every smoke test saves its whole session to `smoke-output.txt` in the build folder (`build/<arch>/`), so a failure is read there instead of re-run; each matrix case keeps its log and session in `build/matrix/<case>/`. A shell failure ending in "(stopped at the N s limit)" ran out of time; check how far the session got. Cadence: while working on a step, unit tests plus the affected smoke mode on x86-64; at the end of a step, that mode on both architectures; the full matrix at the end of a part that changes shared code (kernel, libc, the build, the disk image or the test harness), and always at the end of a milestone. A part limited to one program or to docs relies on its affected smoke modes on both architectures.

## Conventions

- Shared code goes in `src/kernel/`. Anything CPU- or board-specific goes under `arch/<arch>/`. Never share GDT/TSS/IDT concepts with AArch64. Full rules: "Architecture Boundaries" in `docs/roadmap.md`.
- Put implementations in `.cpp` files and only declarations in headers; templates are the exception.
- Keep comments minimal: only for education (hardware quirks, non-obvious invariants) or when the code can't be understood without them. Never describe what a function does; that goes stale when the code changes.
- Shared state names its lock: `GUARDED_BY(lock)` on the data and `REQUIRES(lock)` on `...Locked` helpers, from `src/user/thread_safety.h`; clang-tidy's thread-safety analysis rejects unlocked access ("Lock annotations" in `docs/development/build.md`). clang-tidy warnings are errors.
- Namespaces are `FeatherOS::<Subsystem>`, with PascalCase functions. clang-format uses LLVM style, 4-space indent, 100 columns.
- Early logging and panic must not allocate. Physical addresses use explicit 64-bit types, and code must not hard-code physical memory addresses (obtain them from the Limine memory map).
- Every feature should land with tests on **both** architectures: a QEMU case in `tools/matrix.py` and, where logic is host-testable, a unit test.
- To add a user program, create `src/user/<name>.cpp` with a `main` and add `<name>:<name>` to `FEATHEROS_PROGRAMS` in `src/user/CMakeLists.txt` (a Swift one: `src/user/<name>.swift` with top-level code, in `FEATHEROS_SWIFT_PROGRAMS`, or `FEATHEROS_SWIFT_FULL_PROGRAMS` for full Swift). Use libc, not raw syscalls, unless the program tests the kernel ABI itself. Code shared between programs goes in a header with declarations and a `.cpp` listed in `featheros_user_support` (and in `tests/unit/CMakeLists.txt` when host-tested). A missing POSIX call belongs in `src/libc/`, documented in `docs/posix.md`.
- At the end of a step or milestone, update the docs with the `finish-step` skill (`.claude/skills/finish-step/`). Adding a program is the `add-program` skill, a desktop protocol message the `add-protocol-request` skill. Working through a plan with one subagent per step is the global `autopilot` skill, with the settings below.

## Autopilot

Settings for the global `autopilot` skill. The plan of the milestone in progress is in `docs/plans/`, its quality log is `docs/quality-log.md`.

- **Git:** commit on `feat/*` (the current milestone's branch). Never push, and never merge into `main`; that is the user's job.
- **Parallel:** integration branch `feat/gui` (GUI milestones only; owner, 2026-11-28): create and remove lane worktrees (`../FeatherOS-<topic>`), squash-merge finished lanes. Queue: `docs/plans/gui-status.md`, "Queue"; repo rules in its "Coordination".
- **Full verification:** `tools/check.sh --arch both --matrix`, run through `test-runner`. It prints one line per stage and, for each failed case, its FAIL lines with `build/matrix/<case>/`; one case re-runs with `python3 tools/matrix.py --no-build -k <name>`. After a fully green run, `rm -rf build/matrix` (about 13 GB); keep it while a failure is diagnosed.
- **Filtered tests:** `build/unit-tests-ninja/featheros_unit_tests "<tag or name>"` (built by `./build.sh unit-test`, which runs once in full at the end), `./build.sh unit-test-tsan` for `[concurrency]`, and `tools/check.sh --arch x86_64 --modes "<MODES>"` while iterating, `--arch both` once at the end, after the lint steps in "Change workflow" pass.
- **Verification cadence:** tiered, with one override: the matrix runs only after a plan part that changes shared code (kernel, libc, the build, the disk image or the test harness) and at the end of the milestone, without asking. Otherwise a task's unit tests, `quality.sh check` and affected smoke modes on both architectures are its verification, also when an invocation stops.
- **Worker tests:** Workers run unit tests and at most one end-to-end mode, in the foreground, never polling; stage-end checks are the coordinator's.
- **Worker docs:** workers do not update docs per task (design "As built" notes aside). At each stage end one docs worker updates the roadmap, CLAUDE.md Status and `docs/development/`/`docs/posix.md` per the `finish-step` skill. Run-log entries in a plan are at most two lines.
- **Mutations:** at most two per risky task, none for other tasks.
- **Cleanup:** when a lane or run ends, the coordinator stops its own leftover shells (by PID or task id, never by name) and idle subagents, and removes the worktrees and local branches it created once they are merged into `main` and clean. Never touch worktrees, branches or processes another session made. Workers never start wait loops (`while pgrep ...`, `until grep ...`); such loops can outlive them for hours.
- **Plans:** frozen; fix only what a task finds wrong.
- **Protected paths:** `build/`, `deps/`, `.claude/settings.local.json`.
- **Risky tasks, also:** device register and DMA protocols (bring-up, reset, recovery), the boot order, the syscall ABI, filesystem writes.
- **Failure logs:** `build/check/<stage>.log`, `build/<arch>/smoke-output.txt`, `build/matrix/<case>/`. "(stopped at the N s limit)" is a timeout; kernel failures show `PANIC`, `KERN/E`, fault lines and register dumps.
- **Helpers** (`tools/autopilot/`): `outline.py <file>...` (definitions with line numbers), `review-diff.sh` (review summary of the uncommitted tree), `resume.sh` (checkpoint, lanes, night summary), `record.py` (tick, run log, quality row, budget line).
- **Outline first:** workers use `tools/autopilot/outline.py` before reading a large file.

## Deeper docs

- `docs/roadmap.md` — index of milestones (one line each) and Architecture Boundaries; plans and completion records in `docs/milestones/M<N>.md`.
- `docs/status.md` — per-milestone summaries; `docs/limits.md` — known hard limits.
- `docs/ideas.md` — unscheduled ideas; one moves to the roadmap with the next milestone number when planned.
- `docs/posix.md` — the C library: every header and function, differences from POSIX, and what is left out.
- `docs/development.md` — index of section names; text in `docs/development/`: `build`, `testing`, `storage`, `userspace` (syscalls, libc, libcxx), `kernel`, `shell`, `swift`, `gui` (large: `grep`, then read the section).
- `docs/design/desktop-map.md` — what each desktop and toolkit source file is.
