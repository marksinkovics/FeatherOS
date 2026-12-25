# Side roadmap: develop on FeatherOS, and a GPU

**Status:** proposal, 2026-12-17, revised the same day. Nothing is scheduled or decided. Sizes: S (about one session), M (two to four), L (five or more), as in `docs/plans/gui-plan.md`; they are estimates.

## Where it stands (2026-12-24)

All of the following lives on `feat/on-device-dev`, not on `main`. Built since 2026-12-18: H2/H3 (SDK, `feather`), L2, L3, L4 stages 0-4, D1, D2, D4 (zlib, git), D5, D8, R4, B1 make, B2 CMake 3.31, binary tools, userland audit tools, the `code` editor E0-E5, D7 stages 1-2 (entropy, TLS, `fetch` https), lazy ELF loading, parallel builds; records in `docs/status.md` and the plans named there. Full matrix 464/470 on the first run, the 6 failures passed alone (flakes 199, 22, 313, 473 on aarch64; 860, 879 on x86-64). Not verified: hardware, `tools/weekly.sh` on the branch. Dev stick (2026-12-25): `DEV_STICK=1 tools/make_usb_stick.sh` builds a laptop stick with the toolchain and the sample projects `hello-cpp` and `hello-swift`; `write_usb_stick.sh --update` refreshes it in seconds; the desktop session mounts `/opt` (matrix 836); the laptop run is pending, and a `LABEL=` miss and a `hwreport` EBUSY seen there are unexplained (mount failures are now logged). `code` has File > Open Folder and follows a file to its project root. Swift limits are set from measured peaks (`PeakPages`, matrix 776/777, `docs/limits.md`). Git over https: `git-remote-https` (our own helper, not libcurl; `docs/development/shell.md` "git over https") clones, fetches, pulls and pushes against a host `git http-backend` (matrix 744/745); real GitHub not yet tried. Open: debugger/ptrace, `clangd`, git over ssh, D7 SSH, E3 `feather.build`, `<ranges>`, `.eh_frame_hdr`, H1 installable apps. The sections below are the original proposal (2026-12-18).

### Original state (2026-12-18)

- **Done, on branch `feat/on-device-prep`** (worktree `../FeatherOS-ondevice`, cut from `main` at e4738e24, four commits, not merged): R1 (per-spawn page limit up to 1 GiB, needs the Identity right, `posix_spawnattr_setpagelimit_np`), 8 MiB stack region per thread, 16 KiB environment and command line with 128 arguments, libc stubs (`wait4`, `getrusage`, `gethostname`, `fcntl` locks, `sigaltstack`, `SA_SIGINFO`, `<dlfcn.h>`, `mprotect` as `ENOSYS`, `RLIMIT_*`, `<endian.h>`, popcount), and the smoke case `HEADROOM_TEST` (matrix 226, 227; number 226 is also `226_x86_64_shell_ui_1080p`, renumber before merging). The commit messages are in `git log` there.
- **Verified:** lint, 6769 unit tests, SECURITY and HEADROOM on both architectures. **Not verified:** the full matrix, SHELL (x86-64 SHELL `dmesg` failed on `main` since 16145bf2 because `FIRST_LINES` lacked the `EC: not used` line; `tools/smoke/cases/shell/dmesg.py` now has the lines per architecture, uncommitted on `main`, not yet run), the Release build, large page limits as a non-root user (capped at half of physical frames). Commits 1 to 3 were not built alone.
- **Next:** run the matrix on that branch (the owner postponed it on 2026-12-18), then merge it. After that: a writable system disk for the tools (R3), then spike L1 (lld on the device). R2 only if L1 shows read-into-heap is too slow or too big. R4 and R5 follow L1.
- **Separate lane:** G0 and G1 (display backend interface, virtio-gpu 2D) are done and squash-merged into `main` on 2026-12-18 (850399ca), with the run-time modes of M46 Part A: `FB_GET_MODES`/`FB_SET_MODE`, the `Resized` event, console and compositor following a mode change, and the Settings resolution menu (wire Version 16). Cases 860-880 (`docs/plans/g0-g1.md`); the security, migration, apps_sound, apps_files and shell_ui_battery cases moved to 881-891. Not run: the full matrix on `main`, SHELL, real hardware. It touches `syscall_abi.h`, `process.cpp`, `ioctl.cpp` and `tests/unit/`, which this lane also edits. G2 and later are not started.
- **Open owner decisions:** D4, D5. Still unchecked: Intel Gen9 command submission without the GuC blob, virgl in QEMU on the Mac, Swift memory on the device.
- **Uncommitted on `main`:** this file, the two spike notes, and the refreshed `docs/roadmap.md`, `docs/deferred.md`, `docs/plans/m51-m54.md`, `docs/ideas.md`. The handover is `docs/handover.md`; the `dmesg.py` fix and a stale Task Manager line in `docs/status.md` are in the same tree.

## Goals

1. Compile apps on FeatherOS in C++ and Swift, later in other languages.
2. Develop FeatherOS, and new apps for it, on FeatherOS.
3. Hardware rendering: better performance, a lower power draw, and a base for other people's apps.

## Findings that shape the plan

- **TCC is dropped.** The first draft proposed TCC plus a C interface to the toolkit. With C++ and Swift as goals it is a detour that costs an outside-code exception and gets thrown away. The first compiler is Clang with lld.
- **Outside code is unavoidable for goal 1.** LLVM, Clang, lld and the Swift frontend are not rewritable in any useful time. The Swift sources already set a precedent. This needs your decision (D1 below).
- **The C++ library is the main fork.** LLVM needs more of the C++ library than `src/libcxx` has. Either extend ours, or take LLVM's libc++, which reverses the M26 Part 6 decision.
- **Swift is the long pole.** The Swift compiler is C++ plus code written in Swift, and upstream does not build it for a system like ours. Use `swift-frontend` directly through our own driver script, since `swift-driver` needs Foundation.
- **Process limits block everything.** A process may hold 64 MiB and has no file-backed `mmap` or `mprotect`. A Clang compile of one toolkit source file is expected to need hundreds of MB; the swift frontend more. Unchecked until measured.
- **A GPU does not by itself save battery.** Software rendering with damage rectangles is already cheap. The battery comes from idle states, frequency control, the backlight and device power states, so power is its own track (P). The GPU buys speed, high resolutions, effects and a platform for apps.
- **Intel graphics can only be developed on the laptop.** QEMU does not emulate an Intel GPU, so that loop is slow and can hang the machine. QEMU's virtio-gpu gives a faster loop for the shared parts, but whether virgl works in QEMU on the Mac is unchecked.
- **The OS cannot test itself in QEMU on itself.** For kernel work on the device, the safe loop is install a kernel and reboot, with a fallback entry.

## Tracks

| Track | Purpose |
|---|---|
| **H** Host SDK | Build and test apps from the Mac with no outside code |
| **R** Runtime | Make the kernel and libc able to run big programs |
| **L** Languages | Compilers on the device |
| **D** Development environment | Shell, build tool, editor, git, self-hosting |
| **G** Graphics | Display, GPU memory and commands, GPU compositing, an app API |
| **P** Power | Idle, frequency, backlight, device power states |

### H. Host SDK (starts now; no outside code)

| Step | Content | Size |
|---|---|---|
| H1 | Installable apps: a writable app folder beside `/system/apps`, confined by default, with a version check on the wire protocol | M |
| H2 | `build.sh sdk`: per architecture, headers, static libraries, startup objects, linker script, CMake toolchain file | M |
| H3 | `feather new\|build\|test\|run`; console templates in C, C++, Swift; a GUI template in C++ (Swift GUI through C++ interop until a toolkit binding exists) | M |
| H4 | The scene harness (`tests/unit/scene/`) usable from an app's own repository | M |
| H5 | A macOS preview window over `UI::Host`; the first step of other host backends | M |

### R. Runtime for big programs

| Step | Content | Size |
|---|---|---|
| R1 | A per-process memory limit above 64 MiB, set by rights; an out-of-memory policy | M |
| R2 | File-backed private read-only `mmap`, `mprotect`; no `PROT_EXEC` yet | M |
| R3 | Larger files (the 4 MiB font file limit, to be checked for programs), page cache sizing, large writable volumes | S to M |
| R4 | Libc and C++ library gaps that L1 to L3 find: `readv`, `writev`, `fsync`, `chmod`, `mkstemp`, `getrusage`, locale basics, `<filesystem>` | M |
| R5 | Spawn and pipe speed measured on a compile of many files | S |

### L. Languages

| Step | Content | Size |
|---|---|---|
| L0 | **Spikes, before anything else:** cross-build lld for FeatherOS and link a program; build a small LLVM tool against our libc to list the library gaps; size a `swift-frontend` cross build | M |
| L1 | `ld.lld`, `llvm-ar`, `llvm-mc` on the device, linking objects built on the host | M |
| L2 | `clang` compiles C on the device, both architectures, -O0 first | M |
| L3 | `clang++` compiles an in-tree console program, then the calculator, from the SDK on the disk | L |
| L4 | `swift-frontend`: Embedded Swift console program, then full Swift, then a GUI app through C++ interop | L |
| L5 | Other languages: interpreters that compile with L3 (Lua, QuickJS, a Python); Rust and Go separately, later | M each |

Depends: L1 needs R1, R2. L3 needs R4 and H2. L4 needs L3.

### D. Development environment

| Step | Content | Size |
|---|---|---|
| D1 | The `sh` subset (M18 Part 1) | M |
| D2 | A build tool: port Ninja and run an exported `build.ninja`, or write our own. CMake itself is not ported at first | M |
| D3 | A code editor app: syntax colours, search, build output; later `clangd` from the L3 build | L |
| D4 | git, local only: zlib, `posix_spawn` in place of `fork` | M |
| D5 | Build the user programs of `src/user/` from source on the device | M |
| D6 | Build the kernel on the device, install it, reboot into it, keep a fallback boot entry | L |
| D7 | TLS and an HTTP client, so sources and git remotes can be fetched | L |
| D8 | Debug aids: symbolised backtraces on panic and crash, a crash report; a debugger is later | M |

The repository's Python scripts need porting or rewriting before D5. Depends: D5 needs L3, D2, D1; D6 needs D5.

### G. Graphics

| Step | Content | Size |
|---|---|---|
| G0 | The display backend interface that `ramfb`, virtio-gpu and a real GPU fit, and frame pacing (M46 Part A, M50). **Done**, in `main` | M |
| G1 | virtio-gpu 2D with run-time modes (M46 Part A). **Done**, in `main`, with a Settings resolution menu | M |
| G2 | Native display engine for the T480: mode setting, vblank, page flips, backlight. Hardware-only loop. Also needed by S3 sleep | L |
| G3 | A GPU memory manager and command submission, with a separate address space per client so one cannot read another's memory; virtio-gpu 3D for QEMU, Intel Gen9 on the laptop | L |
| G4 | The compositor draws windows on the GPU, with the CPU path as fallback | L |
| G5 | The toolkit's canvas on the GPU: fixed shaders for rectangles, rounded corners, text, images, blur | L |
| G6 | A public 3D API and a shader compiler for apps and games; Vulkan or OpenGL compatibility is a separate, much larger decision | L |

Intel's display power saving needs a firmware blob (DMC), which the image would carry under decision 3. Drawing and modes do not. Unchecked: whether Gen9 command submission runs without the GuC blob; verify before G3.

### P. Power

| Step | Content | Size |
|---|---|---|
| P0 | Measure: battery discharge rate in `/proc/battery`, a script that logs it at idle and under load | S |
| P1 | A tickless idle loop and deep CPU idle states by CPU model | M |
| P2 | Frequency control (hardware P-states) | M |
| P3 | Backlight control and dimming (needs G2) | S |
| P4 | Device power states: NVMe, USB, SATA | M |
| P5 | S3 sleep (M54.4; needs G2) | L |

## Spike L0 results (2026-12-17)

Notes: `spike-l0-llvm.md`, `spike-l0-swift.md`. Measured on the Mac; nothing ran on FeatherOS.

- **Source and patching.** `swiftlang/llvm-project` at `swift-6.4.2-RELEASE` (LLVM 21.1.6, includes libc++). The `swift.patch` mechanism works unchanged for LLVM: bug fixes, a `featheros` triple, new features.
- **lld and Clang.** 2182 of 2466 sources compile with our flags and GCC. Gaps are small: a few headers in `src/libcxx`, about 25 names in `src/libc`. LLVM's libc++ for the imported tools is the recommended route (S to M); `src/libcxx` stays for our own code and Swift.
- **Memory.** lld links in about 100 MB, `clang -c` needs 81 to 110 MB; stripped binaries 54 MB (lld) and 82 MB (clang). Both exceed the 64 MiB process limit, and Clang wants an 8 MiB main stack (today 252 KiB).
- **Swift.** Verdict unknown, leaning feasible. Highest risk: the compiler's Swift-written parts need C++ interop over its headers against our C++ library. Host compile of our programs: 100 to 234 MiB. Needs a patch for a new host OS, and has no macros or regex literals without `swift-syntax`.
- **OS changes.** R1 memory limit of about 1 GiB (M); main and thread stacks of 8 to 16 MiB (S to M); libc stubs `wait4`, `getrusage`, `F_SETLK`, `gethostname`, `sigaltstack`, `SA_SIGINFO` (S); larger files and page cache (S to M). File-backed `mmap`, `fork` and real signals are not needed (R2 can move later).

## Order

- **Start together:** H1 to H3, R1, R2, L0, P0. All are small or measure first, and none depends on the others.
- **Critical path to goal 1:** L0, R1, R2, L1, L2, L3, then L4.
- **Goal 2:** D1 and D2 beside L3, D3 and D4 after it, D5 then D6.
- **Graphics and power are separate lanes** that run beside the rest: G0 and G1, then G2 with P3; P1 and P2 whenever.
- **Do not start G3 or later until** G2 works on the laptop and the blob question is answered.

## Decisions for the owner

1. **Outside code: decided 2026-12-17.** Imported tools are allowed (LLVM with Clang and lld, the Swift frontend, zlib, Ninja), pinned in `deps/` and patched through patch files as `swift.patch` is. LLVM's libc++ is acceptable for those tools if `src/libcxx` has too many gaps; spike L0 decides. The owner asked whether a found bug can be patched and a feature added: yes, through the patch file (to be confirmed in the spike).
2. **Swift on the device: decided 2026-12-17.** Cross-compile Swift first. No remote build. Validate whether the frontend can run on the device, and list the OS changes it needs (spike L0).
3. **Firmware blobs** (display power saving, later Wi-Fi): **decided 2026-12-17:** follow Linux. The build fetches only the needed files from the `linux-firmware` repository at a pinned commit into `deps/` (never committed), and the image carries them with their licence files in `/system/firmware`. The user installs nothing, and offline machines work. Before shipping, check each file's licence.
4. **Public 3D API:** your own, or a standard one? A standard one means far more outside code.
5. **Self-hosting the kernel (D6):** a goal, or only user programs and apps?
