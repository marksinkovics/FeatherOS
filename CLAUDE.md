# FeatherOS — agent quick start

Hobby kernel for **x86-64 and AArch64**, booted by Limine, freestanding C/C++ + ASM, built with CMake/Ninja via `build.sh`, run and tested in QEMU. Read this first; open the docs below only when the task needs them.

## Status (keep this section current)

One short line per item; summaries in `docs/status.md`, full records in `docs/roadmap.md`.

- **On `main`:** M1–M16, M19 Part 2, M20–M30 (M28 Part 3 optional), M32–M34, the 2026-11 review fixes.
- **On `feat/gui`, not yet on `main`:** M35–M41 (screen/input, IPC, pixels, splash, compositor, window management, toolkit).
- **In progress:** M42 desktop shell (`feat/desktop-shell-keys`), rights (`feat/rights`, `docs/plans/rights.md`); state in `docs/plans/gui-status.md`.
- **Planned:** M19 Part 1, M31, GUI M43–M46 (`docs/plans/gui-plan.md`), M47 deferred.
- **Known hard limits:** `docs/limits.md`. Read it before changing a size, a limit or a filesystem, storage, network or process behaviour.

## Branches

- `main` — default branch; every completed milestone was squash-merged into it from a feature branch.
- `feat/storage-drivers` — M16, squash-merged into `main` as `97ba63a`.
- `feat/gui` — the GUI integration branch: the desktop design (`docs/design/GUI.md`, `docs/design/gui/`), its plan `docs/plans/gui-plan.md` (M35-M46), and the finished M37 (from `feat/gui-pixels`) and M35 (from `feat/screen-input`), each squashed in; cut later GUI milestones from it, and squash-merge it into `main` when the owner chooses.
- Do feature work on `feat/<topic>` branches cut from `main`, and squash-merge each one back into `main`.

## Layout

- `src/kernel/` — architecture-neutral kernel: `kernel.cpp` (startup), `scheduler.*`, `process.*`, `syscall.*`, `console.*`, `exception.*`, `panic.*`, `klogger.*`, `smp.*` (secondary CPU startup), `cpu.*` (per-CPU index), `kernel_test.*` (in-kernel QEMU test hooks), plus `memory/`, `filesystem/` (USTAR, VFS, tmpfs, `core_driver.*` for the shared core's filesystems), `network/` (virtio-net, Ethernet, ARP, IPv4, IPv6, ICMP, ICMPv6, neighbor discovery, UDP, sockets, settings and name servers), `virtio/` (shared virtqueue), `elf/`, `framebuffer/`, `input/`, `storage/`, `sync/` (spinlocks), `time/`, `string/`.
- `src/kernel/ipc/` — local sockets and descriptor passing (M36); memory objects and mappings are in `src/kernel/memory/`.
- `src/kernel/arch/{x86_64,aarch64}/` — entry, GDT/IDT/TSS or vectors/GIC, paging, context switch, syscall entry, UART, RTC, PIC/PIT or Generic Timer, virtio PCI/MMIO.
- `src/fs/core/` — the shared filesystem core (M22, namespace `FeatherDisk`, MIT OR Apache-2.0): self-contained, with its own `CMakeLists.txt` and `tests/`, built into the kernel and `unit-test`; `fat/` is the FAT16 driver, `ext/` the ext2 driver, `partition/` MBR/GPT, `tools/fscli/` the host command-line tool.
- `src/libcxx/` — the C++ standard library (M26), in `std`: headers in `include/`, the compiled part `featheros_cxx` in `src/`, the Clang module `std` for Swift in `swift/`; `cxxtest` checks them.
- `src/libc/` — the C library: C headers in `include/`, freestanding C++ implementation, `start.cpp` (`_start` → `main`), `arch/<arch>/setjmp.cpp`.
- `src/user/graphics/`, `src/user/ui/` — the pixel library (`Canvas`, outlines) and the desktop's tokens, artwork, test card (M37) and toolkit (M41: widgets, `controls/`, `Application`, the `elements` gallery), no floating point; `tools/gui/` — their generators and checks, `initramfs/gui/outlines.fvo` (`docs/development.md`, "Desktop pixels and artwork").
- `src/user/desktop/` — the desktop (M39, M40): `wire/`, `scene/`, `compositor/` (the window server, `Desk`, decorations, switcher and overview views), `wm/` (the pure window policy: geometry, manager, resize, menu, shortcuts, animation, switcher, overview), `client/` (the window library).
- `src/user/` — userspace programs (`shell`, `calc`, `date`, `echo`, `upper`, `uptime`, `ls`, `cat`, `write`, `rm`, `test_program`, …) the shared `command_line.h`, and the ABI the C library and kernel tests use (`syscall_abi.h`, `syscall.h`).
- `tools/matrix.py` — QEMU integration matrix (cases run side by side, `-j N`, `-k <name>`). `tests/unit/` — Catch2 host tests.
- `tools/` — `smoke_test.py` (entry point; the harness, one file per mode and per shell feature, in `tools/smoke/`), `qemu_run.py`, `create_test_disk.py`, `quality.sh`, font generation. `toolchains/` — cross-compiler builder. `configs/<arch>/` — Limine configs.

## Commands

```sh
./build.sh --arch x86_64 all        # build + ISO + run in QEMU (aarch64 also needs QEMU_EFI if not auto-found)
./build.sh --arch <arch> test       # headless serial smoke test
./build.sh test-all                 # full QEMU matrix, both arches (tools/matrix.py, 3 at a time)
./build.sh unit-test                # host Catch2 tests (FULL_UNIT_TESTS=1 adds the slow fs.core.page-cache suites)
./build.sh unit-test-tsan           # the [concurrency] host tests under ThreadSanitizer
./build.sh --arch <arch> benchmark  # cppbench, swiftbench and fullswiftbench in QEMU (~1 min)
BUILD_TYPE=Release ./build.sh --arch <arch> test  # -O2 instead of the default -O0 -g
bash tools/quality.sh --fix         # clang-format/tidy, ruff, shellcheck/shfmt
```

You must always pass an architecture (`--arch` or `ARCH=`). Feature tests are env toggles, e.g. `SHELL_TEST=ON`, `SCHEDULER_TEST=ON`, `SMP_TEST=ON`, `STORAGE_TEST=ON`, `NETWORK_TEST=ON`, `INPUT_TEST=ON`, `GRAPHICS_TEST=ON` (`fbdemo` checked with QMP `screendump`), `DUNGEON_TEST=ON` (`wickdeep --selftest`, demo runs, saves and a played game against `screendump`), `PIXELS_TEST=ON` (`uicard`'s test card against the host's `guirender`, needs `./build.sh unit-test` first), `COMPOSITOR_TEST=ON` (the compositor against `guirender desktop`, the same need), `FONTS_TEST=ON` (UTF-8 text on the console, typed UTF-8 and `fontview`'s test card against `ffnt.py` renderings, `fontview --check` of every font file), `POWER_TEST=shutdown|reboot`, `KERNEL_ROOT=vdaN` (`root=` on the kernel command line, any run) with `ROOT_TEST=ON` (boots it and checks the root), `PANIC_TEST=ON` (add `QEMU_CPU=max` for the hardware-protection CPU model; `QEMU_NO_REBOOT=1` makes interactive runs exit on reset; the window scales with its size by default, `QEMU_ZOOM=0` shows the guest's 1024x768 unscaled), the kernel ones (`PANIC`, `EXCEPTION`, `INTERRUPT`, `MEMORY`, `TIMER`, `SCHEDULER`, `USER_PREEMPTION`, `SMP`, `STORAGE`, `NETWORK`, `INPUT`) as `test=<mode>` on the Limine kernel command line, in a kernel built with `KERNEL_TESTS=ON` (off by default; `test`, `smoke`, `test-all` and `check.sh` turn it on), so switching modes needs no rebuild. Builds go to `build/<arch>/` (Release: `build/<arch>-release/`); `OUT_DIR` moves the ISO, disk and session elsewhere.

## Change workflow: lint before testing

Get the code lint-clean **before** running any QEMU smoke test or `test-all`. Alternating between smoke runs and lint runs wastes runs, because lint fixes change code that then has to be tested again.

1. Edit the code.
2. Build **both** architectures with the test hooks (`KERNEL_TESTS=ON ./build.sh --arch x86_64 build`, the same for `aarch64`), or `kernel_test.cpp` goes unlinted. clang-tidy reads `build/<arch>/compile_commands.json` and only checks architectures that have been built, so a build that skips one architecture leaves that architecture's `arch/` code unlinted.
3. Run `bash tools/quality.sh --fix`, then fix every remaining diagnostic by hand. Repeat until `bash tools/quality.sh check` passes. The pre-commit hook runs this same check.
4. Run `./build.sh unit-test`, then the relevant `./build.sh --arch <arch> test` modes, then `./build.sh test-all`.
5. If a test failure forces a code change, write the fix to be lint-clean and run `quality.sh check` before re-running the test.

`tools/check.sh` does steps 2-4 in one command, printing one line per stage and only the relevant lines of a failure (full logs in `build/check/`): `tools/check.sh --modes "SHELL" --arch x86_64`, `--arch both`, `--matrix`. Every smoke test saves its whole session to `smoke-output.txt` in the build folder (`build/<arch>/`), so a failure is read there instead of re-run; each matrix case keeps its log and session in `build/matrix/<case>/`. A shell failure ending in "(stopped at the N s limit)" ran out of time; check how far the session got. Cadence: while working on a step, unit tests plus the affected smoke mode on x86-64; at the end of a step, that mode on both architectures; the full matrix at the end of a part that changes shared code (kernel, libc, the build, the disk image or the test harness), and always at the end of a milestone. A part limited to one program or to docs relies on its affected smoke modes on both architectures.

## Conventions

- Shared code goes in `src/kernel/`. Anything CPU- or board-specific goes under `arch/<arch>/`. Never share GDT/TSS/IDT concepts with AArch64. Full rules: "Architecture Boundaries" in `docs/roadmap.md`.
- Put implementations in `.cpp` files and only declarations in headers; templates are the exception.
- Keep comments minimal: only for education (hardware quirks, non-obvious invariants) or when the code can't be understood without them. Never describe what a function does; that goes stale when the code changes.
- Shared state names its lock: `GUARDED_BY(lock)` on the data and `REQUIRES(lock)` on `...Locked` helpers, from `src/user/thread_safety.h`; clang-tidy's thread-safety analysis rejects unlocked access ("Lock annotations" in `docs/development.md`). clang-tidy warnings are errors.
- Namespaces are `FeatherOS::<Subsystem>`, with PascalCase functions. clang-format uses LLVM style, 4-space indent, 100 columns.
- Early logging and panic must not allocate. Physical addresses use explicit 64-bit types, and code must not hard-code physical memory addresses (obtain them from the Limine memory map).
- Every feature should land with tests on **both** architectures: a QEMU case in `tools/matrix.py` and, where logic is host-testable, a unit test.
- To add a user program, create `src/user/<name>.cpp` with a `main` and add `<name>:<name>` to `FEATHEROS_PROGRAMS` in `src/user/CMakeLists.txt` (a Swift one: `src/user/<name>.swift` with top-level code, in `FEATHEROS_SWIFT_PROGRAMS`, or `FEATHEROS_SWIFT_FULL_PROGRAMS` for full Swift). Use libc, not raw syscalls, unless the program tests the kernel ABI itself. Code shared between programs goes in a header with declarations and a `.cpp` listed in `featheros_user_support` (and in `tests/unit/CMakeLists.txt` when host-tested). A missing POSIX call belongs in `src/libc/`, documented in `docs/posix.md`.
- At the end of a step or milestone, update the docs with the `finish-step` skill (`.claude/skills/finish-step/`). Adding a program is the `add-program` skill. Working through a plan with one subagent per step is the global `autopilot` skill, with the settings below.

## Autopilot

Settings for the global `autopilot` skill. The plan of the milestone in progress is in `docs/plans/` (running: `docs/plans/m40.md` on `feat/window-management`, `docs/plans/m42.md` on `feat/desktop-shell`, `docs/plans/rights.md` on `feat/rights`; M35's was `docs/plans/m35.md`, M37's `docs/plans/m37.md`; the review fixes' was `docs/plans/review-fixes.md`, M16's `docs/plans/m16.md`), its quality log is `docs/quality-log.md`.

- **Git:** commit on `feat/*` (the current milestone's branch). Never push, and never merge into `main`; that is the user's job.
- **Parallel:** integration branch `feat/gui` (GUI milestones only; owner, 2026-11-28): create and remove lane worktrees (`../FeatherOS-<topic>`), squash-merge finished lanes. Queue: `docs/plans/gui-status.md`, "Queue"; repo rules in its "Coordination".
- **Full verification:** `tools/check.sh --arch both --matrix`, run through `test-runner`. It prints one line per stage and, for each failed case, its FAIL lines with `build/matrix/<case>/`; one case re-runs with `python3 tools/matrix.py --no-build -k <name>`. After a fully green run, `rm -rf build/matrix` (about 13 GB); keep it while a failure is diagnosed.
- **Filtered tests:** `build/unit-tests-ninja/featheros_unit_tests "<tag or name>"` (built by `./build.sh unit-test`, which runs once in full at the end), `./build.sh unit-test-tsan` for `[concurrency]`, and `tools/check.sh --arch x86_64 --modes "<MODES>"` while iterating, `--arch both` once at the end, after the lint steps in "Change workflow" pass.
- **Verification cadence:** tiered, with one override: the matrix runs only after a plan part that changes shared code (kernel, libc, the build, the disk image or the test harness) and at the end of the milestone, without asking. Otherwise a task's unit tests, `quality.sh check` and affected smoke modes on both architectures are its verification, also when an invocation stops.
- **Worker docs:** workers do not update docs per task (design "As built" notes aside). At each stage end one docs worker updates the roadmap, CLAUDE.md Status and `docs/development.md`/`docs/posix.md` per the `finish-step` skill. Run-log entries in a plan are at most two lines.
- **Mutations:** at most two per risky task, none for other tasks.
- **Plans:** frozen; fix only what a task finds wrong.
- **Protected paths:** `build/`, `deps/`, `.claude/settings.local.json`.
- **Risky tasks, also:** device register and DMA protocols (bring-up, reset, recovery), the boot order, the syscall ABI, filesystem writes.
- **Failure logs:** `build/check/<stage>.log`, `build/<arch>/smoke-output.txt`, `build/matrix/<case>/`. "(stopped at the N s limit)" is a timeout; kernel failures show `PANIC`, `KERN/E`, fault lines and register dumps.

## Deeper docs

- `docs/roadmap.md` — planned and completed milestones, with completion summaries (large: `grep` for the milestone, never read it whole).
- `docs/status.md` — per-milestone summaries; `docs/limits.md` — known hard limits.
- `docs/ideas.md` — unscheduled ideas; one moves to the roadmap with the next milestone number when planned.
- `docs/posix.md` — the C library: every header and function, differences from POSIX, and what is left out.
- `docs/development.md` — tool setup, every test mode, syscall table, scheduler/process/shell/RTC details, and AArch64 toolchain notes.
