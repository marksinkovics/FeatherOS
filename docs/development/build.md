# Development: Tools, builds and boot

## Code Quality Tools

The repository uses clang-format and clang-tidy for C/C++, Ruff for Python, and ShellCheck and shfmt for Bash.

On macOS with Homebrew:

```sh
brew install llvm ruff shellcheck shfmt pre-commit
brew install ninja
export PATH="$(brew --prefix llvm)/bin:$PATH"
```

On Ubuntu:

```sh
sudo apt-get install clang-format clang-tidy shellcheck shfmt pre-commit pipx ninja-build
pipx install ruff
```

Run `bash tools/quality.sh --fix` to apply available formatting and lint fixes, then install the pre-commit hook with `pre-commit install` once per clone. Each check is its own hook (clang-format, clang-tidy per architecture, the filesystem core's include check, Ruff, ShellCheck, shfmt) that runs only when the commit touches files it covers, prints its duration, and prints diagnostics on failure. The clang-tidy hooks check only the sources the staged files affect: the staged sources and every source whose last build included a staged header, from Ninja's dependency log (`ninja -t deps`); a staged `.clang-tidy` or CMake file, or a missing log, checks everything. `bash tools/quality.sh check` runs every stage with one timed line each; `bash tools/quality.sh check clang-tidy-x86_64` runs one (`bash tools/quality.sh stages` lists them). Build at least one architecture first so clang-tidy can use `build/<arch>/compile_commands.json`; issues without automatic fixes are reported for manual repair.

The `fs-core` stage keeps `src/fs/core/` ready to leave the repository: every source, CMake file and script there must start with `// SPDX-License-Identifier: MIT OR Apache-2.0` (`#` in CMake and scripts), every quoted include must name a file inside the folder (without `..`), and the library's angle-bracket includes must be one of `<cstdint>`, `<cstddef>`, `<array>`, `<span>`, `<string_view>`, `<optional>`, `<expected>`, `<bit>`, `<type_traits>` and `<utility>`. Only `tests/`, `host/` and `tools/`, which run on a host, may include other standard and system headers and Catch2. clang-tidy checks the core's library through the kernel builds, which compile it; its tests, `host/` and `tools/` are not in a kernel's compile database and, like `tests/unit/`, are not tidied.

### clang-tidy checks

`.clang-tidy` turns every warning into an error, so a commit with one fails. It enables `bugprone-*`, `clang-analyzer-*` and `performance-*`, minus the checks that flag what a kernel and its C library do on purpose: integers made into pointers for MMIO and physical memory (`performance-no-int-to-ptr`), enum widths set by hardware and the ABI (`performance-enum-size`), flag enums that combine bits (`EnumCastOutOfRange`), layouts that follow hardware (`Padding`), libc's own `strcpy` and `malloc(0)`, and case-by-case `if` ladders (`bugprone-branch-clone`). Multiplications of constants are not flagged as widening; any other `uint32_t` product that becomes a 64-bit address or offset is computed in 64 bits (`static_cast<uint64_t>(index) * PageSize`), since sector, page and cluster numbers are where 32-bit overflow hides. A finding the analyzer gets wrong takes a `NOLINT(<check>)` with the reason on the line above; `libctest` misuses functions on purpose and turns those checks off for the whole file.

### Lock annotations

clang-tidy runs Clang's thread-safety analysis (`-Wthread-safety`, passed through `ExtraArgsBefore`; GCC builds the code and ignores the annotations). The macros are in `src/user/thread_safety.h`, shared by the kernel and libc:

- `Sync::SpinLock`, `Sync::Mutex` and `Sync::VolumeMutex` in the kernel, and `LibC::Lock`/`RecursiveLock` in libc, are capabilities; their guards (`SpinLockGuard`, `MutexGuard`, `LibC::Guard`) take and release them for a scope.
- Data a lock protects is declared `GUARDED_BY(lock)` (`PT_GUARDED_BY` for what a pointer points at), with the lock declared first. Reading or writing it without the lock is an error.
- A function that expects its caller to hold a lock says `REQUIRES(lock)`; by convention its name ends in `Locked`. `Scheduler::WaitOn` requires the lock it sleeps on.
- `NO_THREAD_SAFETY_ANALYSIS`, with a comment saying why, marks the few places that are right but cannot be expressed: the lock primitives themselves, a panic breaking the serial lock, `Files::Quiesce` holding the namespace lock, every volume lock and the table lock until shutdown, objects set up before any other CPU can see them or freed after none can, a process reading its own group and session, and stdio's `flockfile` family.
- Data that each CPU writes for itself and others read, or that is set once at boot, is read and written with `__atomic` builtins instead of a lock, and says so where it is declared.
- `Sync::VolumeMutex` is a `Mutex` that records its owner (`HeldByCurrentTask`); a task holds at most one volume lock (`Scheduler::CurrentLocal().held_volume`), except the one that quiesces every mount (`LockWithOthers`), and taking a second panics `VFS: two volume locks`. Planned order for the per-volume locking of M30 Part 5 (design `docs/design/M30-P5.md`, D15): the namespace mutex, one volume lock, the descriptor-table lock, `mount_lock`, then leaf spinlocks; nothing takes an earlier one while holding a later one.
- `Memory::ReleaseMappings` (`user_mappings.cpp`) runs in `RunProcess` after the last thread has ended and before the descriptors close, so a zombie holds no object frame and `DestroyAddressSpace`, which frees every leaf frame it finds, never sees one; `ReleaseUserProgram` panics if an object region is still there. It allocates nothing and cannot fail: one region at a time, from its top in chunks of 4096 pages, each chunk one hold of `memory_lock`, then the shootdown, then the reference's release with no lock held. A process's `memory_lock` is near a leaf: `futex_lock`, `process_lock`, `table_lock` or an object's lock may be held when it is taken, under it only the page-table lock and then the page allocator, and no holder of it takes the futex, process, table or scheduler lock or a volume lock. User copies hold it one page at a time (see "Threads"). The memory-object lock (`object_lock`, `memory/memory_object.cpp`) guards only the transition to sized and is a leaf: the owner hooks (`ChargeObjectPages`, `UnchargeObjectPages`, which take `process_lock` and then `memory_lock`) run with no lock of that module held. The system total of object pages (`Shared`) and an object's reference count are atomic, and an object's size and frames are read lock-free once it is sized, so `memory_lock` holders and `DescribeMaps` read them without a lock; the last `ReleaseObject` frees the frames with no lock held.

New shared state gets a lock and `GUARDED_BY` when it is added.

## Prerequisite for the GCC + Binutils

- sudo apt-get install libgmp3-dev
- sudo apt-get install libmpc-dev

## Prerequisite for Running

On macOS:

```sh
brew install xorriso qemu mtools e2fsprogs
```

Homebrew installs `e2fsprogs` keg-only, outside `PATH`; the core's CMake looks for `mke2fs` and `debugfs` in `/opt/homebrew/opt/e2fsprogs/sbin` and `/usr/local/opt/e2fsprogs/sbin` first, then on `PATH`. The core's tests use them for its ext2 images and skip those tests without them. `tools/create_test_disk.py` needs `mke2fs` for every QEMU run, since the test disk has ext2, ext3 and ext4 partitions; it looks in the same Homebrew directories, then on `PATH`, `/usr/sbin` and `/sbin`, and stops with an install hint when it finds none.

Reading a laptop's ACPI tables (the `logs/acpi-N/*.dat` files `hwreport --save` writes; design in `docs/design/M53-M54.md`) needs Intel's ACPICA tools, which are not part of the build:

```sh
brew install acpica
iasl -e ssdt*.dat -d dsdt.dat   # disassemble the DSDT; -e resolves its references into the SSDTs
```

Install Ninja and CMake 3.20 or newer as well; kernel and unit-test CMake builds use the Ninja generator. GNU Make is still used to build Limine. Every target, the kernel, libc, the programs and the host tests, is C++ built as `gnu++23`.

- sudo apt-get install -y xorriso
- sudo apt-get install -y qemu-system-x86-64
- sudo apt-get install -y qemu-system-arm
- sudo apt-get install -y mtools
- sudo apt-get install -y e2fsprogs
- sudo apt-get install -y python3

Swift programs (optional) need a swift.org toolchain, installed with [swiftly](https://www.swift.org/install/). `swiftly install` in the checkout installs the version `.swift-version` pins, and `build.sh` asks swiftly for its location, or uses `SWIFTC=/path/to/swiftc` when set. Xcode's `swiftc` is not used, since it does not reliably target ELF. Without a usable toolchain the build says so and skips the Swift programs, and the shell smoke test skips their checks. With one, `build.sh` also fetches the Swift and libc++ sources that the concurrency runtime is built from, and that build needs `python3` (see "Swift concurrency").

## Boot Menu And USB Stick

Limine's menu is hidden by default (`timeout: 0` in `configs/<arch>/limine.conf`). `LIMINE_TIMEOUT=N ./build.sh --arch x86_64 iso` writes a copy of the config with `timeout: N` into the ISO, so the menu shows for N seconds and `e` edits the kernel command line (`usb=poll`, `usb=off`, `ps2=off`, `usbhid=report`, `root=vdaN`, `storage=ro|rw`); the number must be a non-negative integer.
`SCREEN=WxH ./build.sh --arch <arch> iso` (default `1024x768`) writes that size into both resolution lines of the ISO's `limine.conf`; each number must be 320 to 16384 and `build.sh` refuses anything else before it builds. The kernel's console and `/dev/fb0` take the size the firmware grants and the kernel logs it as `Display: WxH, console CxR`. QEMU's x86-64 VGA grants any size up to 16 MiB of pixels. On AArch64 the firmware's `ramfb` lists only 640x480, 800x600 and 1024x768 and Limine falls back to 800x600 for any other request, so `build.sh` also puts `screen=WxH` on the kernel command line and the kernel sets the mode itself by writing `etc/ramfb` through `fw_cfg` (`Display: mode set through ramfb` in the log); a size it cannot set (above QEMU's limits, no memory, no `ramfb` device) keeps the firmware's screen with `KERN/W: Display: WxH not available (size|memory|device), keeping W2xH2`. x86-64 only logs that warning for a size Limine did not grant. `tools/smoke_test.py --screen WxH` tells the harness the size the guest has (`build.sh` passes it); `SCREEN_GRANTED=WxH` (tests only) names the size the guest is expected to have when `SCREEN` is refused, and `build.sh` then passes `--screen WxH --screen-requested $SCREEN` so that `SCREEN_SIZE` also requires the warning; the modes that compare the screen with fixed 1024x768 layouts (`GRAPHICS`, `DUNGEON`, `FONTS`) refuse any other. `fbdemo` draws its pattern for the screen's size.

`boot=splash` on the kernel command line plays the boot animation (M38, `docs/design/M38.md`) on the screen instead of the text console: the kernel puts console 0 into graphics mode, fills the screen with the background and draws `/system/gui/boot.ffbp` from CPU 0's timer tick, so everything logged meanwhile waits in the console's cells and the serial log is unchanged. It ends, with `KERN/I: Splash: <why>, <n> frames drawn, <k> skipped, longest <us> us`, when a program waits for input on `tty1` (`console`, the shell) once the animation has played its 2.3 s and the bar is full, when `init` exits, or after 15 s without a new boot stage; the console is then repainted whole. A missing or damaged file, or a machine without a framebuffer, gives `KERN/W: Splash: <reason>; showing the console` (or nothing) and a text boot. `boot=verbose`, or no `boot=`, is the text console, which is what a command line without the word gets; the last `boot=` wins and any other value counts as absent. `build.sh` writes `boot=splash`, and `quiet: yes` into Limine's config when `LIMINE_TIMEOUT` is 0 (it hides Limine's two "Loading executable/module" lines on x86-64 BIOS and UEFI and on AArch64; the firmware's own logo and text stay), when `SPLASH=ON`; the default is ON for `iso`, `run`, `debug` and `all` and OFF where a test runs (`test`, `smoke`, `test-all`, `benchmark`, or any `*_TEST` toggle on), so no test's command line changes. `SPLASH=OFF ./build.sh --arch <arch> iso` gives a text-console ISO. Any `*_TEST` toggle counts as a test for this, `POWER_TEST=shutdown|reboot|race` too (it takes those words, not `ON`), and `SPLASH_TEST=ON` is the one test that plays it. `./build.sh command-line` (and `command-line-smoke`, as `smoke` would run) prints the kernel command line and `quiet` that `iso` writes, which CTest `build.command_lines` (`tools/check_command_lines.py`) checks for every matrix case: only the splash cases carry `boot=splash` or `quiet: yes` (M38 T13). **Esc** (once the keyboard is up) opens a log under the picture, the newest lines of the kernel log (a static 8 KiB snapshot, wrapped to the screen, `src/kernel/splash/log_view.cpp`) in `#8e99a9` in the rows between the picture and 44 px above the bottom, redrawn every 100 ms when it changed; Esc again fills the rectangle with the background, and a screen too low for three rows ends the splash instead (`End::Switch`). Every Esc transition is swallowed while the splash is up, so none reaches `tty1`. The status task draws it, one text row per hold of `display_lock`; the animation goes on under it. `Alt+F2` to `Alt+F4` end the splash first (`Show`, `KERN/I: Splash: switch`): console 0 leaves graphics mode while hidden and is repainted when `Alt+F1` shows it again. **A program that takes console 0 during the splash** (`FB_ACQUIRE`, M38 1.7 and A4a) succeeds at once and its first event is `Hidden` (`ShownToOwnerLocked` in `console.cpp`: console 0 is not shown to its owner while `splash_up`): `FB_PRESENT` changes nothing (`PresentRowDirect` and `PresentRow` drop it), every key is swallowed for it and for `tty1`'s terminal, `Ctrl+C` included (`TakeKey`; Esc still toggles the log), and releasing or exiting before `Shown` leaves the splash playing (`Player::OwnerGone`; `ReleaseDisplay` does not repaint the console). `FB_GET_INFO` from `tty1` moves the stage to Desktop (`Console::BootStage` in `ReportFramebufferInfo`). At the end the owner gets, in `FinishSplashLocked`, the log's rectangle filled with the background if Esc had opened it and the last picture (`FinalState`) drawn, or a black screen if it did not ask to keep it, then `Shown` and a wakeup of its readers: not before 2.3 s after the timer's start and 260 ms after the later of that and its arrival. An end that finds the owner gone is `Console` instead, and `Alt+F2` to `Alt+F4` leave it `Hidden` until `Alt+F1`. **A panic is always on the screen** (M38 1.8), splash or not, once `InitializeDisplay` has run (`Console::SetPanicScreen`): `Panic` masks interrupts, writes the serial line as before, and `Console::RevealForPanic` takes `panic_cpu` by compare-exchange (a panic on another CPU parks that CPU, a second one on this CPU goes on from where the first stopped or halts, so the reveal runs once), stops the other CPUs for good (`Smp::StopOtherCpus(PanicSpinLimit)`: 1,000,000 `CpuRelax`, which took 150 ms under x86-64 TCG and 12 ms under AArch64 TCG, against `HaltSpinLimit`, 100 million, for shutdown; `OnIpi` parks with `HaltCpu`, interrupts masked, never `WaitForInterrupt`), then, with no lock, hides every `Term`, takes console 0 out of graphics mode, resets its modes (`Term::ResetModes`: the main screen, normal video, a visible cursor, no half-written escape or UTF-8 sequence, so a program's state cannot hide or eat the reason), shows it and draws the panic screen over a cleared console (M51): a red rule, `FeatherOS stopped`, the reason, what to do, a grey rule and the newest lines of the kernel log that fit (`LogRing::SnapshotForPanic`, no lock). Serial still gets `KERN/PANIC: <reason>`. A CPU that never enables interrupts again (it waits for a lock the panicking CPU holds) is left after the limit, and once `panic_cpu` is set `PresentRow`, `PresentRowDirect`, `DrawStatus`, `Show` and the console's text output draw nothing, so it cannot paint over the reason (`KLogger`'s own writes to `Term` 0 are not covered); a CPU still starting (`SecondaryCpuEntry`) checks the halt request after it is counted online and parks, or the IPI that follows finds it online; `HaltCpu` on AArch64 disables the physical timer (`CNTP_CTL_EL0`) first, since `WFI` returns at once on a pending masked interrupt and a parked CPU would spin (the QEMU process used 157 percent of a host core after a panic without it, 0 with it); the x86-64 `SendIpi` spins on the APIC's delivery bit without a limit of its own. **Debug speed:** `src/kernel/CMakeLists.txt` compiles `boot_picture/{painter,frame_file,layout}.cpp` and `string/copy_forward.cpp` with `-O2` in the Debug kernel (not in Release, not for user programs), which brings the longest draw from about 8 ms to 2.4 to 3 ms and the frames drawn from 80 to 99 percent of 116 (M38 section 8).

`bash tools/make_usb_stick.sh [image]` builds `build/x86_64/featheros-usb.img` from the artifacts of `./build.sh --arch x86_64 build`: a GPT disk (protective MBR, both headers with CRCs, written by an inline python3 script) with one FAT32 EFI system partition at 1 MiB, made with mtools (`mformat`, `mmd`, `mcopy`; the partition is sized from the kernel and initramfs, at least 64 MiB, about 100 MiB in a Debug build) holding `EFI/BOOT/BOOTX64.EFI` (Limine's), `limine.conf` (the x86-64 config with `LIMINE_TIMEOUT`, default 5 here, and `KERNEL_CMDLINE` as `cmdline:`), `kernel.elf` and `initramfs.tar`. `TOOLS_MIB=<n>` (0, the default, or at least 16; 2048 for the real toolchain) adds a third partition after the log partition: an ext4 volume labelled `FEATHERTOOLS` built by `tools/create_toolchain_disk.py --volume-only` (`/bin`, `/lib`, `/sysroot`, and a world-writable `/work`), which init mounts at `/opt` (a `later` line that waits for it, so a USB stick works too; matrix case 601, `USB_STICK_PART=tools`). `DEV_STICK=1` makes it a development stick: `TOOLS_MIB` defaults to 3072, the ESP is at least 256 MiB (`ESP_MIB` overrides) so a rebuilt image keeps the layout, `/opt` gets make, ninja, cmake, git (with `git-remote-https`) and `swift-frontend` with the full-Swift runtime, the `cc`/`c++`/`swiftc` launchers, and `/opt/work/hello-cpp` and `hello-swift` from `tools/usb_projects/` owned by uid 1000; matrix 836 (`USB_STICK_PART=devdesktop`). `tools/write_usb_stick.sh --update` rewrites only the changed ESP files on a stick with the same layout, `--update --tools` also the changed 1 MiB chunks of `/opt` (`docs/hardware-test.md` section 9). Write it with `dd` to a stick (`docs/hardware.md`, which also has the laptop checklist and the QEMU command that rehearses the stick under OVMF).

The stick's `limine.conf` has two entries: `FeatherOS` (`session=desktop boot=splash`, at `SCREEN=WxH|auto`, 1920x1080 by default) and `FeatherOS (text console)` at 1024x768. The desktop entry runs on the RAM root, so nothing it changes is kept. `SCALE=100|200` stages `/etc/session` in the stick's initramfs.

## Remote probe

**Warning: it runs what the Mac sends as administrator; anyone holding the stick can read the secret; reformat the stick afterwards; never ship an ON image.**

The remote probe lets a Mac run shell commands on a test machine, for driver work on hardware without a serial port. It exists only in a `PROBE_BUILD=ON` build (CMake `FEATHEROS_PROBE`, OFF by default), which goes to `build/<arch>-probe` (`-release-probe` for Release). Only that build has `probe`, `nicdbg` and the kernel's `/proc/nicdbg` (e1000e registers, PHY and counters, the one write `/proc` accepts), the boot-log warning `remote probe active`, the `REMOTE PROBE` prefix on the desktop bar's clock and `respawn probe` in both `/system/init*.conf`. Every OFF build checks its `initramfs.tar` and `kernel.elf` for `probe_server`, `nicdbg` and `probe.conf` (`tools/probe_config.py check-absent`) and fails if one is there.

- **Connection.** `probe` connects out only, to the address in `/system/probe.conf` (`address=<ipv4>:<port>`, `secret=<64 hex>`, mode 0600, readable by root only), retrying every 1 to 10 s until the network is up and after every drop; it listens on no port. An image without the file idles. Commands and results carry an HMAC-SHA256 under the secret over a nonce the probe picks per connection and a sequence number, so a wrong signature or a replayed command ends the connection (`src/user/probe_protocol.cpp`).
- **Stick.** `PROBE_BUILD=ON ./build.sh --arch x86_64 build`, then `PROBE=<mac-ip>:<port> bash tools/make_usb_stick.sh`: it refuses a build without the probe, writes a new secret to `build/probe/secret` (gitignored) for each stick, and fixes that address in the stick's `/system/probe.conf`. `PROBE_ADDRESS=<ipv4>:<port>` does the same for an ISO.
- **Mac.** `python3 tools/probe_server.py --listen <ip>:<port>` waits for the probe with `build/probe/secret`; `python3 tools/probe.py <command>` runs one through it.
- **Test.** `PROBE_BUILD=ON NETWORK_TEST=ON NETWORK_PART=probe NIC=e1000e ./build.sh --arch <arch> test`: `build.sh` picks a free port and a secret in the output folder, the harness serves them on 127.0.0.1 and the probe init started runs `nicdbg stats` (matrix cases 572 and 573, build `Probe`). Unit tests: `[probe]` and the e1000e debug requests.

## Interface Scale

`SCALE=100|200 ./build.sh ...` (default 100) stages `/etc/session` with `scale=` in the ISO's initramfs and on the test disk. `desktop` reads it (`session/session_config`: a regular file of uid 0, at most 1 KiB, the last `scale=` line, only `200` gives 200%) and starts the compositor with `--scale 2000`, so the login screen and every session have that one scale and nothing changes it while the system runs. Settings shows it read only. Use 200% with a large screen, e.g. `SCALE=200 SCREEN=1920x1080`.

## Desktop Session

`./build.sh --arch <arch> all` (also `iso`, `run`, `debug`) boots into the desktop: `SESSION=desktop` puts `session=desktop` on the kernel command line, and `init` reads `/system/init.desktop.conf` (`initramfs/init.desktop.conf`) instead of `init.conf`. `SESSION` defaults to `desktop` for those actions and to `text`, which writes nothing, wherever a test runs (the rule of `SPLASH`; `tools/check_command_lines.py` checks it). `SESSION=text` gives the text consoles back; `recovery` wins over `session=desktop`.

- **Consoles.** tty1 runs `desktop --shell "/system/deskshell --dock --icons"`; tty2 to tty4 run `login` and are held while the screen is closed. Alt+F2 to Alt+F4 switch to them, Alt+F1 comes back.
- **Login and lock.** The greeter asks for the password of the account (`feather`, password `feather` on the test disk; uid 0 has none), `passwd` changes it, Super+L locks. A greeter that ends is started again after 1 s; five ends within 10 s while locked end the session, so a broken greeter does not lock the machine up (`docs/design/security.md` S7-3). At the login screen there is no session to end and the greeter is only started again, without limit. A disk whose account has no password starts the session at once.
- **Sessions.** `desktop` runs the shell and apps as the account; Log Out returns to the login screen, Restart and Shut Down end the session, `sync` and `reboot`. `feather-session` closes the connection of any process that has no role and is neither uid 0 nor the session's user.
- **Handover from the splash.** The first compositor of a boot gets `--boot-veil`: its first frame is the splash's last picture (`/system/gui/boot.ffbp`), which fades out over 240 ms once the login or lock screen, or the shell's bar, is mapped, or 3 s after the screen is shown. Test hooks of the compositor: `--boot-veil`, and `--hold-veil N` (0 to 255, with `--dev`) holds it at that opacity; `guirender session --name handover --alpha N` draws the same picture on the host. A `desktop --user` run has no veil.
- **QEMU.** `run` adds an xHCI controller with a USB keyboard and tablet (`tools/qemu_run.py --usb-input`; on x86-64 without the PS/2 keyboard and mouse). On a Mac host, which keeps Command for itself, `iso` adds `/etc/init.d/desktop` to the disk so that Ctrl+Alt counts as Super (`create_test_disk.py --mac-super-key`); tests never do.
- **Tests.** `SESSION_TEST=ON` with `SESSION_PART=lock` (default; the account has a password; it also boots with the splash and checks the handover) `session` (no password, the shell, log out, restart, shut down) or `autologin` (`autologin=` logs the person in once per boot); matrix cases 244 to 248, one lock run at 1920x1080, and 403 and 404 for `autologin`. It adds the service `sessiontest` (`src/user/sessiontest.cpp`, uid 0), which reads commands from the serial console: `ps`, `kill NAME`, `cat PATH`, `unread`, `echo TEXT`.

## Architecture Builds

An architecture must be specified for `build`, `iso`, `run`, `test`, `debug`, and `all`; there is no implicit architecture default. Select it with `--arch <x86_64|aarch64>` or the `ARCH` environment variable. The command-line option takes precedence if both are supplied.

```sh
./build.sh --arch x86_64 test
ARCH=x86_64 ./build.sh test
./build.sh test-all
```

`BUILD_TYPE` chooses how the kernel, the C library and the programs are compiled:
- **Debug** (the default) builds at `-O0 -g`, and Swift at `-Onone` with `-g` for the programs. The `FeatherSupport` module is built without `-g`, because swiftc cannot combine `-g` with `-emit-module` for ELF, and the programs compile in its code anyway.
- **Release** builds at `-O2`, and Swift at `-O`. It keeps `assert`, which the tests rely on.

`build/<arch>/programs` keeps each program with its debug information and symbols for gdb. The copies in the initramfs are stripped with `--strip-all`, which keeps the initramfs small: debug information alone is most of a program's file, and Embedded Swift's mangled names take about a quarter of what is left of a Swift program (`hello` at `-Onone` is 1.2 MB with symbols and 0.9 MB without). Each build starts with `cmake --fresh`, so switching types rebuilds everything:

```sh
BUILD_TYPE=Release ./build.sh --arch aarch64 test
```

Optimization brought two fixes:
- GCC turns the loops inside `memset` and `memcpy` into calls to themselves. `src/kernel/string/memory_functions.cpp` and `src/libc/string.cpp` turn that off with `#pragma GCC optimize("no-tree-loop-distribute-patterns")`. It is a pragma rather than a flag, because clang-tidy reads the compile commands and does not know the flag.
- AArch64 shifts `unsigned __int128` values right through libgcc's `__lshrti3`, which the C library provides in `src/libc/compiler_runtime.cpp`.

## LLVM's C++ runtime

`tools/llvm/` builds LLVM's libc++, libc++abi and compiler-rt builtins for user space, next to (not instead of) `src/libcxx`. Programs in `FEATHEROS_LLVM_PROGRAMS` (`src/user/CMakeLists.txt`; today `l1test`, matrix 604 and 605 `llvm_libcxx`, `LLVM_LIBCXX_TEST=ON`) link them. They need the pinned Swift toolchain's clang and ld.lld, so they are skipped when `build.sh` finds no Swift toolchain, like the Swift programs.

- **Sources:** `build.sh` clones `swiftlang/llvm-project` at the `swift-<.swift-version>-RELEASE` tag, shallow and sparse, into `deps/llvm` (git-ignored), and applies `tools/llvm/llvm.patch` the way it applies `swift.patch`: `deps/llvm.patch.applied` holds the copy last applied, and a different patch is applied again from a clean tree.
- **Runtime:** `./build.sh --arch <arch> llvm-runtime` (CMake runs the same script before a program that links it) calls `tools/llvm/build_runtime.sh`, which writes `libc++.a`, `libc++abi.a` and `libclang_rt.builtins.a` to `build/<arch>/llvm-runtime/`. libc++abi lacks `cxa_guard`, `cxa_virtual` and `stdlib_new_delete`, which `src/libc` provides. CMake configures again only when a stamp of the patch, the scripts and `clang --version` changes; ninja then rebuilds what a libc header change touches, and a second run takes about a second. Localization, wide characters, exceptions, RTTI (except libc++abi's `private_typeinfo`), the filesystem library and the unwinder are off.
- **Programs:** `tools/llvm/build_program.sh` compiles with `-nostdinc++` and libc++'s headers ahead of `src/libc/include`, and links `crt0`, the program, libc++, libc++abi, `libfeatheros_c.a` and the builtins with ld.lld, because the GCC targets cannot read LLVM's headers.
- **Not wired yet:** `llvm.patch` also holds the edits lld needs (`stubs-inc/`, `featheros_compat.cpp`, `cfg-lld.sh`, `ldwrap.py`); `docs/plans/spike-l1-libs.md` records that spike.

## Host SDK

`./build.sh --arch <arch> sdk` (H2, `docs/plans/on-device-dev.md`) builds the tree and assembles `build/<arch>/sdk/` with `tools/sdk/make_sdk.py`:

- `include/c`, `include/c++`: the C and C++ library headers (`-isystem`); `include/user/...`: the desktop toolkit's headers (`ui`, `graphics`, `image`, `text`, `desktop/client`, `desktop/wire`, `command_line.h`) and what they include, found by following the quoted includes, so `#include "user/ui/application.h"` works with `-I include`.
- `lib/`: `libfeatheros_c.a`, `libfeatheros_cxx.a`, `libfeatheros_user.a` (the toolkit and shared program code), `crt0.o`, `linker.ld`.
- `cmake/featheros-toolchain.cmake`: with `-DCMAKE_TOOLCHAIN_FILE=...` a plain `add_executable(name main.cpp)` builds `name.elf` with the system's flags (no `-Werror`) and links crt0 and the libraries in the right order. The `<arch>-elf-gcc` cross compiler must be on `PATH`.

The libraries are built with the build type of `build/<arch>` (Debug by default). `tests/sdk/hello` is an out-of-tree C and C++ project; `SDK_TEST=ON` (matrix case 620) builds it against the SDK alone and runs it from the FEATHERTOOLS disk.

`tools/feather` (H3) wraps this: `feather new NAME [--template c|cpp|gui] [--arch A]` writes a project (`CMakeLists.txt`, `main.c|cpp`, `feather.conf` with the SDK version and `expect=` lines; templates in `tools/sdk/templates/`, the GUI one is a window with a label and a button) and stops with an error if the SDK for the architecture is not built; `feather build [--arch A]`, `feather run [args]` (QEMU through `./build.sh --arch A smoke` with `APP_TEST=ON`: `FEATHER_APP_PROGRAMS`, `FEATHER_APP_COMMANDS`, `FEATHER_APP_EXPECT`) and `feather test` (run, then match the `expect=` regexes of `feather.conf`). `FEATHEROS_SDK=<dir>` with an `<arch>/` folder per architecture replaces `build/<arch>/sdk`. A GUI project runs under the compositor (`FEATHER_APP_GUI`): `uitest --script` waits for its button, dumps the tree, presses the button and dumps again, and the `expect=` lines match those dumps. `run` and `test` need a prior `./build.sh --arch A build` for the kernel image. `tools/check_feather_templates.py` checks the generator against a stand-in SDK, with no build.

## Ninja on the device

`./build.sh --arch <arch> ninja` (D2, `docs/plans/d2-ninja.md`) builds the `sdk` action, fetches Ninja's pinned release tag (`NINJA_TAG` in `build.sh`) shallow into `deps/ninja`, applies `tools/ninja/ninja.patch` (applied again from a clean tree when it changes; `deps/ninja.patch.applied` is the stamp) and runs `tools/ninja/build_ninja.sh`, which compiles Ninja's POSIX sources with `<arch>-elf-g++` against the SDK and writes a stripped `build/<arch>/ninja` (about 0.5 MiB). It is on no image by default; `NINJA_TEST=ON` puts it on the FEATHERTOOLS disk (`/opt/bin`, on the `PATH`). Ninja runs each command as `/bin/sh -c` (`/system/shell -c` has no `&&`, which CMake's generated rules use) and needs `ppoll` (`POLLPRI`, `ppoll` are in the C library); the patch drops what FeatherOS lacks (`sigpending`, `posix_spawnattr_setsigmask`, `sys/select.h`, `getloadavg`, `truncate`) and `src/getopt.c` supplies `getopt`.

Every build fetches mbedTLS v3.6.8 (`MBEDTLS_TAG`, commit `MBEDTLS_COMMIT` in `build.sh`, shallow, unpatched) into `deps/mbedtls` and curl's CA bundle into `deps/cacert.pem` (checked against `CACERT_SHA256`; a mismatch stops the build, a failed download builds without https). `src/user/CMakeLists.txt` builds `featheros_mbedtls` from `deps/mbedtls/library` at `-O2` with `tools/tls/mbedtls_featheros_config.h`, and `build.sh` copies the bundle to `/system/etc/ssl/cert.pem` in the initramfs. `tools/tls/tls_compile_check.sh` is the older compile-only check.

`./build.sh --arch <arch> zlib` (D4, `docs/plans/d4-git.md`) fetches zlib's pinned release tag (`ZLIB_TAG` in `build.sh`, v1.3.1) shallow into `deps/zlib` (unpatched), runs `tools/zlib/build_zlib.sh <arch> <build-dir> lib` (the 15 library sources with `<arch>-elf-gcc` against `src/libc/include`, `-DZ_HAVE_UNISTD_H`, into `build/<arch>/zlib/libz.a`, about 124 KiB), regenerates the SDK (`make_sdk.py --zlib-dir`: `lib/libz.a` and `zlib.h`, `zconf.h` in `include/c`, so `sdk` carries zlib once the action has run) and builds `src/user/ztest.cpp` against it into `build/<arch>/ztest` (about 225 KiB, on no image by default). The toolchain disk (`create_toolchain_disk.py --sdk-dir`) then holds `/include/zlib.h`, `/include/zconf.h` and `/lib/libz.a`, so clang on the device can compile and link against zlib with `-lz`. zlib needs nothing the libc lacks: `gzopen` uses `open`, `read`, `write`, `lseek` and `close`.

`./build.sh --arch <arch> git` (D4 G2-G4, `docs/plans/d4-git.md`) fetches git's pinned tag (`GIT_TAG`, v2.56.1) shallow into `deps/git`, applies `tools/git/git.patch` (again from a clean tree when it changes; `deps/git.patch.applied` is the stamp), runs the zlib action, then `tools/git/build_git.sh`: the generated headers come from the host `make`, about 410 sources are globbed (not read from the Makefile) and compiled in parallel with `<arch>-elf-gcc` at `-O2` against the SDK, and linked with `libz.a` into a stripped `build/<arch>/git` (4.4 MiB x86-64, 3.8 MiB AArch64; built-ins only, no dashed `git-*` programs). `GIT_TEST=ON` (matrix 742/743) puts it on the FEATHERTOOLS disk.

`./build.sh --arch <arch> make` (B1, `docs/plans/d3-editor.md`) downloads GNU make 4.4.1 (`MAKE_VERSION`, sha256 `MAKE_SHA256`) into `deps/make-4.4.1.tar.gz`, unpacks it into `deps/make` (a local git repository), applies `tools/make/make.patch` (stamp `deps/make.patch.applied`), then `tools/make/build_make.sh` compiles the sources with `<arch>-elf-gcc` against the SDK from a hand-written `config.h` (`USE_POSIX_SPAWN`, no jobserver) into a stripped `build/<arch>/make` (about 420 KB). `MAKE_TEST=ON` (matrix 804/805) puts it on the FEATHERTOOLS disk. GNU make is GPL-3.0-or-later: it stays a separate program, is linked into nothing and is not part of the default image; the SDK and the kernel never include its sources or libraries.

`./build.sh --arch <arch> cmake` (B2, `docs/plans/d3-editor.md`) downloads CMake 3.31.12 (`CMAKE_VERSION`, sha256 `CMAKE_SHA256`) into `deps/cmake-3.31.12.tar.gz`, unpacks it into `deps/cmake-src` (a local git repository; `deps/cmake` holds `Catch2.cmake`) and applies `tools/cmake/cmake.patch` (stamp `deps/cmake-src.patch.applied`; after editing the tree, `tools/cmake/refresh_patch.sh` rewrites the patch). `tools/cmake/build_cmake.sh` cross-builds it with the host cmake and ninja: `tools/cmake/cross-toolchain.cmake` (system name `FeatherOS`, `Platform/FeatherOS.cmake`, `<arch>-elf-gcc`, a forced `featheros_cmake_compat.h`) with `tools/cmake/compat/compat.c` for what libc lacks (`wchar`, `semaphore.h`, `scandir`, ...); C++23 with exceptions, no curl or OpenSSL TLS, no Qt, no ccmake, no server, no debugger. The patch makes libuv spawn through `posix_spawn` (`process.c`), kwsys `ProcessUNIX.c` too (no `fork`), skips the `std::codecvt` imbue, loads `featheros-device.cmake` as the default toolchain file (compilers are the `/opt/dev` launchers) and takes `/opt/bin` as the executable directory. The result is a stripped `build/<arch>/cmake` and `build/<arch>/cmake-share/cmake-3.31/` (Modules, Templates, the platform file and the default toolchain file), which go to `/opt/bin` and `/opt/share` on the toolchain disk. `CMAKE_TEST=ON` (matrix 806/807, C++) and `CMAKE_C_TEST=ON` (808/809, C) write a `CMakeLists.txt` project with a static library, an executable and a custom command, run `cmake -G Ninja -S . -B build` and `ninja -C build` on the device, run the program and check that a second ninja has no work.

## Clang and Swift on the device

The on-device compilers are built for FeatherOS from `deps/llvm` and `deps/swift-compiler` (git-ignored, pinned to `SWIFT_SOURCE_TAG`, patched by `tools/llvm/llvm.patch` and the Swift patches) with the pinned host clang; plans in `docs/plans/l2-clang.md`, `l3-clangxx.md`, `l4-swift.md`. Every action takes `--arch <arch>`, writes into `build/<arch>/` and is run by the matching matrix cases ("Test toggles" in `testing.md`). They go on the FEATHERTOOLS disk (`tools/create_toolchain_disk.py`, `/opt`) and run under `withpages`; ceilings in `docs/limits.md`.

- `llvm-runtime`, `lld`, `llvm-tools`: libc++ and friends, `ld.lld`, `llvm-ar`, `llvm-mc` and the binary utilities `llvm-nm`, `llvm-objdump`, `llvm-objcopy` (also `llvm-strip`), `llvm-size`, `llvm-readobj` (also `llvm-readelf`), `llvm-symbolizer` (also `llvm-addr2line`) and `llvm-cxxfilt` (above). The aliases are symlinks created on the toolchain disk, because these tools take their mode from `argv[0]`; `llvm-ranlib` is `llvm-ar` under that name. `BINTOOLS_TEST=ON` (matrix 830/831) runs them on the device.
- `clang`: `tools/llvm/build_clang.sh`, a clang that compiles C and C++ (`clang++` is a link to it with its own `.cfg`); `libfeatheros_eh.a` (libc++abi and libunwind for exceptions and RTTI, `docs/plans/l3-eh.md`) comes with `llvm-runtime`.
- `swift-compiler-fetch`: the Swift compiler sources into `deps/swift-compiler`. `swift-in-swift`: the Swift-in-Swift compiler modules (needs `clang` run first for the generated headers). `swift-frontend`: the whole compiler, stripped (`swift-frontend.unstripped` beside it). `swift-syntax`: the macro-plugin stack and the `macroplugin` program (`SWIFT_SYNTAX_OPT=Onone|O`). All of them need a Swift toolchain (swiftly or `SWIFTC`).
- `sdk`, `ninja`, `zlib`, `git`, `make`: "Host SDK" and "Ninja on the device" above.

## AArch64 Target

The cross-toolchain builder installs under `~/.local` by default and does not need `sudo`. It adds `~/.local/bin` to `PATH` when building. Build the AArch64 cross-compiler, then select that target for each build action:

```sh
./toolchains/build_toolchain.sh --binutils --gcc --arch aarch64-elf
ARCH=aarch64 ./build.sh build
ARCH=aarch64 ./build.sh iso
QEMU_EFI=/path/to/AAVMF_CODE.fd ARCH=aarch64 ./build.sh test
```

The AArch64 ISO is UEFI-only and uses Limine's `BOOTAA64.EFI`. QEMU runs with the `virt` machine. Interactive runs let the guest restart and power off, so the shell's `reboot` boots again and `shutdown` closes QEMU; set `QEMU_NO_REBOOT=1` to make a reset exit QEMU instead, which helps catch a triple fault during boot. The window scales the guest's 1024×768 screen with its size (`-display cocoa,zoom-to-fit=on` on macOS, GTK elsewhere), since pixel for pixel it is small on a Retina display; resize the window or use View → Zoom To Fit. Set `QEMU_ZOOM=0` for the default display at its native size, as on a QEMU built without Cocoa or GTK. They copy serial output to the launching terminal and to `build/<arch>/serial.log` as it arrives, removing the screen-clearing control sequences the firmware and Limine send on every boot. The log covers the whole session, including the boots after a `reboot`, and each new run starts a fresh log. Set `QEMU_EFI` to an AArch64 UEFI firmware image if the script cannot find one in a common system location.

On macOS, the toolchain builder automatically selects Apple Clang, the active Xcode SDK, GNU89 host flags, and system zlib for Binutils. Build each stage separately:

```sh
./toolchains/build_toolchain.sh --binutils --arch aarch64-elf
./toolchains/build_toolchain.sh --gcc --arch aarch64-elf
```

The builder accepts `HOST_CC`, `HOST_CFLAGS`, and `SDKROOT` overrides if needed.

## Source Layout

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
