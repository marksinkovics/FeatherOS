# FeatherOS Ideas

These are directions that are not scheduled yet. The planned milestones are in [roadmap.md](roadmap.md). An idea moves to the roadmap, with the next milestone number, when work on it is planned. As with the roadmap, everything is written from scratch: Limine is the only outside code.

## Long-Term Goals

- **Develop FeatherOS on FeatherOS.** This builds on the M17 toolchain plus our own replacements for each host build tool:
  - a `make`-style build tool, in place of CMake, Ninja and the Python scripts
  - a disk and ISO image tool, in place of mtools and xorriso
  - a version-control tool
  - a way to install a newly built kernel and reboot into it
  - first steps, towards building GUI apps on the OS: [plans/on-device-dev.md](plans/on-device-dev.md) (proposal)
- **Claude on FeatherOS:** a `claude` chat program that calls the Claude API over HTTPS. Later, an agent that reads files and runs shell tools on the OS. Needs M10, TLS, an HTTP client and a JSON parser.
- **A basic browser and 3D graphics** (see the sections below). The windowed GUI is planned: M35 to M46 in the roadmap.

## System Tools

Moved out of M11 to keep it focused; each can come back as a milestone of its own.
- **A `cron` service.** A `crond` program that init runs as a `respawn` service. It reads a `/system/crontab`, or `cron` lines in `init.conf`, in the five-field form `minute hour day month weekday command`, with `*`, lists, ranges and steps (`*/5`) and `@hourly`-style shortcuts, all in UTC. It sleeps until the next due minute, starts each job in the background with `posix_spawn` and logs its exit status as init does; missed runs are not caught up. The parser and the next-run calculation are host-testable, and a QEMU test needs a seconds field or a test clock, since it cannot wait whole minutes.
- **Packaging programs.** A package format on the USTAR reader the initramfs already uses, a host tool that builds packages, and `pkg install`, `remove` and `list`, which unpack into `/bin` and record what each package installed. Needs programs on the disk (M11 Part 10).
- **Setting the clock at boot.** init runs `ntp -q` (M10 Part 8) after `dhcp` through a new `background` policy: it starts once after the `once` services, does not hold the console and is not restarted. A plain `once ntp` would hold up the shell when nothing answers, for about 16 s while `getaddrinfo` asks both name servers twice for A and AAAA, or 6 s per address when DNS works but NTP does not. A new `-q` makes `ntp` silent so its lines never land on the prompt, leaving only its exit status; `ntp -n` and `date` show the result later. QEMU test builds leave the line out of `init.conf`, so the tests never reach the real `pool.ntp.org` and offline boots do not wait. Saving the time to the RTC (CMOS on x86-64, the PL031's load register on AArch64), so it survives a reboot, fits here too.
- **A more capable `calc`.**
  - **Operators:** `^`, `%`, factorial and bitwise integer operations.
  - **Functions and constants:** `sqrt`, `sin`, `cos`, `tan`, `log`, `exp` and `abs`, from `math.h`, with `pi` and `e`. These switch to floating point, while plain arithmetic stays exact.
  - **Variables:** `x = 3`, then `x * 2`, and `ans` for the last result.
  - **Number formats:** hexadecimal and binary input and output.

  The work is almost all in the host-tested `calculator.cpp`.
- **A fuller `life`** (M21 Part 5's Swift program). An editor that moves a cursor over the paused grid and toggles cells, keys for faster and slower generations and for one step at a time, a grid that follows `SIGWINCH` (keeping the cells that still fit), and redraws after Ctrl+Z through a caught `SIGTSTP`, as `vi` and `top` do with `RawTerminal::Suspend`. More shapes (a glider gun, the R-pentomino) and reading patterns in the RLE format from a file fit here too.
- **`ppoll` and `pselect`.** The shell, `vi` and `top` check the `SIGWINCH` flag from `src/user/window_size.h` and then read a key. A signal that lands between the check and the read only sets the flag, and the read blocks until the next key, so the redraw comes late. `ppoll(fds, count, timeout, mask)` closes that gap: the program keeps `SIGWINCH` blocked and checks the flag, and the kernel swaps in `mask` for the wait alone, so a pending signal ends the wait with `EINTR` as soon as it is unblocked. The kernel side is a mask argument for the poll syscall (`src/kernel/poll.cpp`), set before the check for pending signals and restored on return. libc adds `ppoll` to `poll.h` (and, if wanted, a new `sys/select.h` with `select` and `pselect` over the same syscall), and `RawTerminal` waits with `ppoll` before each read. A `libctest` check sends the signal while it is blocked and sees the wait return at once. `sigsuspend` fits here too, for waits on no descriptor.

## Networking Applications

- **TLS 1.3:** our own SHA-256, HMAC/HKDF, ChaCha20-Poly1305 and AES-GCM, X25519, and certificate-chain checks with a built-in root-certificate list. Fine for a hobby OS, but not trusted with real secrets.
- **HTTP/1.1 client and JSON parser,** shared by `fetch`, the Claude client and the browser.
- **Remote shell** (was M10 Part 9; needs M23's pseudo-terminals): `telnetd -p port` accepts a TCP connection, opens a pty, starts a shell on its slave side in a new session, and relays between the socket and the master with `poll`, a thread per connection. It speaks enough Telnet for the host's `telnet` to work: ECHO and SUPPRESS-GO-AHEAD for character-at-a-time input, and NAWS, which turns the client's window size into `TIOCSWINSZ` on the master. The test reaches it from the harness through `hostfwd`, runs commands, interrupts a `sleep` with Ctrl+C and resizes the window. There is no encryption or authentication, which is fine while the only way in is `hostfwd` to the host's loopback; a password file would be a cheap guard, and SSH needs the TLS-era cryptography first.
- **Browser, in stages:**
  1. a text browser like lynx (HTML to text, links, forms)
  2. a graphical browser with an HTML subset, CSS block and inline layout, and images
  3. JavaScript, building on the M18 interpreter work

## 3D Graphics

- **Software rasterizer:** a small OpenGL-like API ("FeatherGL") running on the CPU, with SIMD and work split across CPUs. It needs the floating-point state saved in M11 Part 3.
- **virtio-gpu with 3D:** QEMU hands 3D commands to the host GPU (virgl, or Venus for Vulkan). We implement the protocol, not import code.
- **Shaders:** a shader language compiler, reusing the M17 compiler work.
- **Not planned:** drivers for real NVIDIA or AMD GPUs. They need closed firmware blobs, which break the no-outside-code rule, and the hardware is enormous. Intel (an old i5's GPU, Arc) is reopened: the owner wants to run on both, with software rendering first (2026-11-29).

## Other Languages

- **Swift (Embedded Swift):** usable for experimental host-built apps through its C++ interop.
  - Embedded Swift compiles Swift's standard library into each binary, which is outside code.
  - The Swift compiler is built on LLVM, so Swift code could never be built on FeatherOS itself.
  - So keep the kernel and core programs in C++, and use Swift only as a deliberate exception.

## Executable Formats

- **Loaders behind one interface,** like filesystems behind the VFS, each producing the same in-memory process image.
- **PE (Windows `.exe`) and Mach-O:** load our own programs built in these formats. Clang can emit both with `-nostdlib`, for both architectures.
  - The useful work is the relocation formats: PE base relocations, and Mach-O rebase opcodes or chained fixups.
  - Running real Windows or macOS programs is not a goal. Both systems hide their kernel behind dynamic system libraries (`kernel32.dll`/`ntdll.dll`, `libSystem`), and their syscall numbers change between releases. Running those programs means re-implementing those libraries, which is Wine-sized work.
- **Mac-built programs (Mach-O):** run an ordinary console program built on the Mac (`clang hello.c`, no special flags) unchanged on FeatherOS, so the same file runs on both systems. Considered after M11 and deferred.
  - **Why not a static build:** a Mach-O linked against the FeatherOS libc makes FeatherOS syscalls, and macOS refuses static executables anyway (every program goes through `dyld` and `libSystem`). That only makes the Mac a build machine, which cross-compiling to ELF already does.
  - **Loader:** a small `dyld` stand-in. Map the `LC_SEGMENT_64` segments with their protections, leaving `__PAGEZERO` unmapped; take the entry point from `LC_MAIN`; apply chained fixups (rebases and binds) for ASLR and imports; ignore the code signature, UUID and build-version commands.
  - **`libSystem.B.dylib` stand-in:** exports the symbols Mac programs import (`_printf`, `_malloc`, `_open`, `___stack_chk_guard`, ...), implemented over the FeatherOS libc. It covers a documented subset: stdio, files, memory, `posix_spawn`. Darwin export variants (`$INODE64`, `$UNIX2003`) and Darwin's calling convention (arm64 variadic arguments on the stack, `x18` reserved) must match.
  - **Limits:** console C programs only. No Apple frameworks; C++ would also need a stand-in for `libc++.1.dylib`.
  - **Tests:** `ld64.lld` linking against a stub `libSystem.tbd` builds test binaries on Linux too, so the matrix does not require a Mac.
- **Linux compatibility:** the realistic way to run outside programs. Linux has a stable syscall interface, and statically linked Linux ELF programs exist. A Linux-syscall personality for a subset of calls could run static Linux tools unmodified. They are programs run on the OS, not code built into it.

## Platforms

- **RISC-V port:** add `riscv64` as a third architecture (Limine supports it). Building it would test how well the architecture boundaries hold up.
- **Real hardware:** boot a Raspberry Pi 4/5 and a real PC from a USB stick. This builds on M14 (USB) and M16 (physical storage) and needs drivers for each board's interrupt controller, timer and UART.
- **Broader hardware support:** devices beyond the QEMU targets, such as network adapters other than virtio-net, behind shared driver interfaces. Plan for laptops (Wi-Fi, USB network adapters, I2C touchpads, power, audio): [plans/hardware-support.md](plans/hardware-support.md).

## Debugging And Observability

- **Stack traces with symbol names on panic:** walk frame pointers and look addresses up in a symbol table built into the kernel image.
- **`dmesg` (done in M14 Part 5):** a 64 KiB ring read through `/proc/kmsg`. Left over: a consuming reader with blocking reads and log levels, `dmesg -w`, and timestamps on each line.
- **GDB stub over serial:** our own implementation of GDB's remote protocol, for breakpoints and memory inspection on both architectures.
- **Sampling profiler:** record the interrupted address on timer ticks and report the busiest functions, like `perf top`.

## Storage

- **File timestamps** set from the RTC, and shown by `ls`.

## Graphics And Sound

- **Tooltips in a window without the focus:** none for now, maybe later (owner, 2026-11-29). M41 A5a's rules end a tooltip with its window's focus.
- **Image viewer:** BMP first, then PNG with our own DEFLATE decompressor.
- **Games:** snake and a raycaster (a falling-block puzzle is M32), and a port of doomgeneric once M32's framebuffer API exists.
- **A virtio-gpu driver for AArch64 screens above 1024x768** Planned 2026-11-28 as the conditional M46 Part A; AArch64's screen size itself is M35 Part D, through `ramfb`. QEMU's AArch64 firmware (edk2 `QemuRamfbDxe`) lists only 640x480, 800x600 and 1024x768 for `ramfb`, and its `VirtioGpuDxe` gives Limine a copy-only output with no linear framebuffer, so M35 Part D sets the mode from the kernel by writing `etc/ramfb` through `fw_cfg` instead (any size QEMU accepts, 1920x1080 tested), and this driver is no longer needed for the size. A 2D virtio-gpu driver on the shared virtqueue code (a resource at the EDID or `SCREEN` size, the back buffer attached as its backing, scanout set, then transfer and flush per presented rectangle) would give any size, and its flush rectangles suit the compositor. Deferred by the user on 2026-11-26.
- **A console font that scales with the screen.** Since M35 the console grid follows the screen size, but its cell is always the 8x16 `mono-16` font compiled into the kernel (`console_font.c`, `ConsoleFontCellWidth` and `Height`), so a 2560x1440 screen shows more, smaller text rather than sharper text. `Term::Init` could pick the cell from the screen instead: `mono-16` up to about 1920 wide, `mono-24` or `mono-32` above (both already in `initramfs/fonts/`), compiled in the same way so panic and early logging still need no allocation, with a `console_font=` kernel option to force one. The cell size becomes a `Term` member in place of `TermConfig::CellWidth` and `CellHeight`, and the 320x100 grid maximum stays. Checked by `SCREEN_SIZE_TEST` at 2560x1440 against `ffnt.py` renderings of the larger font. Raised by the user on 2026-11-26 after trying M35 at 1440p.
- **Sound:** Intel HDA or virtio-sound, a WAV player, and a `beep` command.

## Security

- **Users and permissions:**
  - `login` and file ownership
  - permission checks in the VFS
  - a `sudo`-like rule for administrative commands such as `shutdown`

## Scalability

These remove the known limits listed in `CLAUDE.md`:
- per-CPU run queues with load balancing
- swapping pages out to disk

## Project Infrastructure

- **Continuous integration:** a GitHub Actions job that builds both architectures, runs lint and unit tests, and runs `./build.sh test-all` on every push.
- **Installation and updates:** produce an installable image and define a reliable system update and recovery workflow.

- **Frame pacing for every program:** the compositor tells each program when to draw (Wayland frame callbacks, macOS display links), so animations stay in step with presentation, an idle desktop stays idle, hidden windows stop getting frames. The machinery exists in test builds (compositor time, `Wait` with a deadline, `Time`, `docs/design/compositor-time.md`); production use needs a design for cost, wire compatibility and power. Owner, 2026-12-09: write the design later, no code until the owner decides after reading it. Planned as M50, design only.

- **Image viewer.** A desktop program that opens pictures from Files and from the screenshot notice. It needs a PNG reader with a full inflate (M49 only writes PNG); files come from anywhere, so the reader is untrusted-input code with host tests and hostile cases. Owner, 2026-12-09: an idea, not part of M49.

## Known Bugs

- **AArch64 kernel jumps to a user address (intermittent).** Seen once, on 2026-11-08 on `feat/swift`, in the matrix case `test_26_aarch64_shell_with_cpu_protections` (Debug, QEMU `-cpu max`, so PAN and PXN are on). While the shell session started `life -p glider -s 6x6 -n 4`, right after the `json` checks, the kernel panicked with `ESR 0x8600000F` (an instruction abort at EL1, a level-3 permission fault) and `FAR` = `ELR` = `0x000010BC9D7E5DC0`. That is an address in a user program's randomized image, so EL1 branched or returned to user code instead of dropping to EL0. Two reruns of the same case passed. Likely R3-08 (IRQs unmasked in `aarch64_enter_user`, or SP on the user stack there), fixed by review task A3; not seen since. Suspects: a context switch or exception return that restores a user `ELR_EL1` with EL1 in `SPSR_EL1` (for example when a task is preempted or switched during `Spawn` or signal delivery on another CPU), or a kernel stack that holds a user frame. To chase it, run the case in a loop and print `SPSR_EL1`, `SP` and the current task in the panic.
