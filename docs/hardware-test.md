# The hardware run (M45 L2)

Boot FeatherOS from a USB stick on a real x86-64 UEFI machine, from a stick written on a Mac. About an hour when nothing fails. Reference (boot words, log lines, stick layout, record of runs): `docs/hardware.md`.

**Nothing here has been run on real hardware.** What was checked is the stick image in QEMU with the edk2 UEFI firmware, booted from a USB drive: with a Debug build both menu entries, with a Release build the desktop entry; `hwreport --save` wrote its report to the stick from each, and the desktop entry drew a picture at 1920x1080 (the picture was not compared with a reference, and the steps of section 5 other than the report were not driven from the stick). The `dd` and `diskutil` commands and Limine's menu keys below were not tried.

## 0. Before you start

- This is an experimental kernel. Back up anything on the test machine that matters.
- Nothing in the stick's boot configuration mounts an internal disk, and NVMe and AHCI disks are read-only unless the command line has `storage=rw`. **Do not add `storage=rw`.** These drivers were tested only in QEMU.
- You need: a USB stick of 256 MB or more (it is erased), a USB mouse in case the touchpad does not move (touchpads that use I2C do not work), a USB keyboard in case the internal one does not type, and a phone for photographs.

## 1. Build the stick image (on the Mac)

In the repository, on the branch under test; note the commit (`git rev-parse --short HEAD`).

```sh
BUILD_TYPE=Release ./build.sh --arch x86_64 build
BUILD_DIR=build/x86_64-release bash tools/make_usb_stick.sh
```

The image is `build/x86_64-release/featheros-usb.img`. `make_usb_stick.sh` needs mtools (`brew install mtools`) and python3.

The desktop entry asks for 1920x1080. If the panel is something else, set it, up to 2560x1600:

```sh
SCREEN=1366x768 BUILD_DIR=build/x86_64-release bash tools/make_usb_stick.sh
SCREEN=auto BUILD_DIR=build/x86_64-release bash tools/make_usb_stick.sh
```

`auto` leaves the choice to the firmware. On a panel above 2560x1600 that choice can be a mode FeatherOS does not support, and then nothing is shown. What the boot loader does when the asked size does not exist is not known.

On a dense panel, where text at 100% is too small to read, build the desktop at 200%:

```sh
SCALE=200 BUILD_DIR=build/x86_64-release bash tools/make_usb_stick.sh
```

`SCALE` is 100 (the default) or 200, is set when the stick is built, and does not change the text console entry. It combines with `SCREEN`.

## 2. Write the stick

Either let the script do it (it lists external disks, asks for the disk name again, writes, reads back and ejects; `--list`, `--dry-run`, `--image PATH`, or pass `diskN`):

```sh
bash tools/write_usb_stick.sh
```

It was tried only without a stick (its refusals), never on one. Or by hand:

**`dd` overwrites whatever device you name, without asking and with no undo. A wrong number destroys the Mac's disk or another drive.** Unplug other external drives first.

```sh
diskutil list external physical        # without the stick: note what is there
# plug the stick in
diskutil list external physical        # the new /dev/diskN is the stick; check its size
diskutil unmountDisk /dev/diskN
sudo dd if=build/x86_64-release/featheros-usb.img of=/dev/rdiskN bs=4m
diskutil eject /dev/diskN
```

Replace `N` in all three places. If you are not certain which disk is the stick, stop.

## 3. Firmware settings

- UEFI boot; no CSM or legacy boot is needed, and the stick has no BIOS boot.
- Secure Boot off.
- Fast Boot off.
- Write down "USB legacy support" and "xHCI mode". Start with legacy support on.

Boot the stick from the firmware's one-time boot menu. Limine shows its menu for 5 seconds:

- `FeatherOS` (the default): the desktop.
- `FeatherOS (text console)`: a verbose boot (no `boot=splash`, so the kernel log is on the screen) at 1024x768.

No menu means the stick holds `featheros.iso`, which hides it, and not `featheros-usb.img`.

**Choose the text console first.** Press an arrow key to stop the countdown.

## 4. Text console

1. Wait for the shell prompt (the user is root; no login). Photograph the screen if anything in the log looks wrong.
2. Type on the internal keyboard, then on the USB keyboard.
3. Save the report:

   ```sh
   hwreport --save
   ```

   Expected last line: `hwreport: saved logs/report-1.txt on sda2 and ejected sda` (the names may differ). `fbbench` draws on the screen meanwhile. A stick that does not report itself removable ends in `... and unmounted it; sda is not removable, so it was not ejected` instead: the report is written, and step 4 is not needed.
4. Unplug the stick and plug it in again, then wait a few seconds. It is needed for the next save. Re-plugging after an eject was not tried; it may come back as `sdb`, which `hwreport` handles by itself.
5. Also try `lsusb` and `mousetest 20` (move the USB mouse).
6. `shutdown`. Note whether the machine turns off.

## 5. Desktop

Boot again and let the default entry start.

**Login.** The image has one person, `feather`, with an **empty password** (an administrator). `root` cannot log in. With an empty password the desktop starts at once, with no login screen. Everything is in RAM: a password you set, files and settings are gone after a reboot.

Keys: `Super` is the Windows or Command key. `Super+Space` opens the launcher, `Super+Tab` switches windows, `Super+W` closes a window, `Super+Q` quits an app, `Super+Alt+Esc` opens Force Quit.

Check, and note what fails:

1. **Splash:** whole and centred, the progress bar fills, it hands over to the desktop with no black or text screen in between. Any flicker.
2. **Desktop:** the right size, the mouse moves, a window drags without tearing or lag.
3. **Terminal:** run `ls`; resize the window; open a second window (New Window).
4. **Files:** make a folder (`Super+Shift+N`), move it to the Trash (`Delete`), Empty Trash.
5. **Notes:** write a note, save it, close it, open it again.
6. **Calculator** and **System Settings:** open each; try the Desktop, Dock, Menu Bar, Workspaces and Notifications panes.
7. **Password:** in Terminal run `passwd`. At `Old password:` press Enter, then type the new one twice.
8. **Lock:** `Super+L`. A wrong password is refused, the right one unlocks. Note how long unlocking takes. While locked, try `Alt+F2` and `Alt+F1`: the other console must ask for a login and the desktop must still be locked afterwards.
9. **Log out:** Feather menu, `Log Out…`. The login screen appears; log in again. On the login and lock screens Restart and Shut Down work with the pointer only, and Caps Lock is not shown.
10. **Report:** press `Alt+F2` (with `Fn` if the keyboard needs it), log in as `feather`, run

    ```sh
    sudo hwreport --save
    ```

    and give the password again (Enter if you did not set one). Wait for the `hwreport: saved` line, then `Alt+F1` returns to the desktop.
11. **Shut Down:** Feather menu, `Shut Down…`. The machine should turn off. A refused power off returns to the login screen with no message. If it stays on, hold the power button; nothing can be lost.

These also close open checks of M43 (an interactive boot, set a password and lock) and M44 (use the five apps). The review of the "Scope" sections of `docs/design/M43.md` and `docs/design/M44.md` is yours too.

Known defect, do not report it again: a document handed to an app running as uid 0 can be saved over even when it was passed read-only (`docs/deferred.md`, "Known defects").

## 6. If it hangs or shows nothing

| What happens | Do |
|---|---|
| The firmware does not offer or start the stick | Check section 3; try another port (USB 2 and USB 3); write the stick again. Record the firmware version |
| The menu appears, then nothing, on both entries | Photograph. At the menu press `e`, add the words below one at a time, boot with `F10` |
| The text console works, the desktop does not | Boot the text entry and `hwreport --save`. Rebuild the stick with another `SCREEN` |
| The splash stays | `Esc` shows the kernel log, `Alt+F2` goes to a login console. Without boot progress the splash ends by itself after 15 s |
| No keyboard | Use the USB keyboard; try `ps2=off`, then `usb=off` |
| The touchpad or TrackPoint misbehaves (jumps, wrong or stuck buttons, no motion) | Add `ps2=relative`: the pad is then a plain relative mouse without two-finger scrolling. Record the `Mouse:` lines of `dmesg` from both boots |
| The mouse or the stick is not seen | `usb=poll`, other port, legacy support off |
| Wrong keys from a USB keyboard | `usbhid=report` (the layout is US only) |
| The log stops after the `PCI:` lines | On the text console entry press `e`, add `calibrate=pit`, `calibrate=hpet`, `calibrate=pmtimer` or `apic=x2apic` to `cmdline:`, one at a time, and record the last line of each |
| A panic | Photograph the whole screen, including the registers |
| The panic is `IPI target APIC id does not fit the xAPIC` | Boot with `apic=x2apic` |
| The clock runs clearly fast or slow | Record the `Timer` lines of `dmesg` |

The words to add after `cmdline:` (add the line if the text entry has none), one at a time: `usb=poll`, `ps2=off`, `ps2=relative`, `usb=off`, `usbhid=report`. They can also be built in: `KERNEL_CMDLINE=usb=poll BUILD_DIR=build/x86_64-release bash tools/make_usb_stick.sh`.

If `hwreport --save` cannot find or write the stick, photograph its message and the output of `cat /proc/partitions` and `dmesg | tail -n 60`.

USB keyboards and mice: `dmesg | grep " hid "` shows, per HID interface, its endpoint and descriptor length, then the mode chosen or why it was skipped, and the first 4 refused resubmits. Report contents are never logged.

## 7. What to record

Add an entry under "Runs" in `docs/hardware.md`: date, commit, machine, CPU, firmware version and settings, entry and added words, panel size, keyboard, mouse, each check of section 5 that failed, and the report file names.

A program that a fault or a fatal signal ends is saved by init without being asked: with the stick plugged in, `logs/crash-N.txt` appears on `FEATHERLOG` within a few seconds (at most five a boot, the stick is not ejected), and the quit notice's Details line names it. It holds `/proc/crashes` (program, signal, pc, fault address, backtrace; subtract the `image` base to symbolise), the kernel log's fault lines and the last 200 log lines. `hwreport --save` has the same two sections, `== crashes` and `== faults`, near the top. Read both from the Mac like the reports.

On the Mac the stick's `FEATHERLOG` volume holds `logs/report-*.txt`. Copy them to `docs/hardware/` after reading them (they list the machine's devices and disks). Keep the photographs with your notes.

## 8. Known limits

- Not supported: Wi-Fi, sound, battery, sleep, the lid, backlight control, I2C-HID keyboards and touchpads, EHCI-only USB ports, panels above 2560x1600.
- Nothing is saved across a reboot (RAM root).
- One person and one session at a time.
- The kernel log keeps 64 KiB; on a long boot or after much use the oldest lines are gone from the report, so save the first report early.
- Frame times of a dragged window are not measured; the report has `fbbench --quick` only.
- More: `docs/limits.md`, `docs/hardware.md` section 6.

## 9. Dev stick

A stick with the on-device toolchain and two sample projects, to edit, build and run C++ and Swift on the laptop. Needs a stick of 8 GB or more (the image is 3.3 GiB, the tools partition 3 GiB). Not run on hardware.

```sh
# Mac: build, then write (the script lists external disks only and asks you to retype the name)
./build.sh --arch x86_64 build        # a Debug build; add BUILD_TYPE=Release and BUILD_DIR=build/x86_64-release for a Release one
DEV_STICK=1 SCREEN=auto LIMINE_TIMEOUT=5 bash tools/make_usb_stick.sh
tools/write_usb_stick.sh --list
tools/write_usb_stick.sh --image build/x86_64/featheros-usb.img diskN
```

`DEV_STICK=1` sets `TOOLS_MIB=3072` and puts on `/opt` (the FEATHERTOOLS partition, which keeps what you write across reboots): clang and `c++`, ld.lld, the SDK and libc++, llvm-ar/mc and the binary tools, make, ninja, cmake, git, swift-frontend with the full-Swift modules and runtime (`swiftc`), the toolkit (`/opt/include/user`, `/opt/lib/libfeatheros_user.a`, debug info stripped), and `/opt/work/hello-cpp`, `hello-swift`, `hello-cmake`, `hello-ui-cpp` and `hello-ui-swift` from `tools/usb_projects/`, owned by uid 1000. `write_usb_stick.sh` verifies by reading the stick back (a few minutes for 3.3 GiB); `--no-verify` skips that (the image's hash is computed while `dd` writes, so the read-back is the only wait left; unmeasured on a real stick).

Update instead of a full flash, in seconds:

```sh
tools/write_usb_stick.sh --update --image build/x86_64/featheros-usb.img diskN   # --dry-run first shows what would change
```

It compares the GPT of the stick and the image (partition types, first and last sector) and the ESP label, and refuses with "run the full flash" on any difference (a stick written by an older image layout). Then it mounts both ESPs, copies only the files that differ in size or SHA-256 (`kernel.elf`, `initramfs.tar`, `limine.conf`, `EFI/BOOT/BOOTX64.EFI`, ...), prints `updated`/`unchanged` per file, lists files only the stick has as `extra (kept)` (nothing is deleted), unmounts and ejects. It keeps partition 2 (logs) and partition 3 (`/opt`, your `/opt/work` projects and settings) untouched; the same disk checks and retyped disk name apply. `--update --tools` also block-diffs partition 3 against the image in 1 MiB chunks and overwrites the differing chunks after the typed answer `overwrite tools`: use it only to roll out a new toolchain, it replaces edits in `/opt/work`. Not run on a real stick; tested on an `hdiutil`-attached copy of the image (`--tools` only its read-only compare). Without the script: `diskutil list`, `diskutil unmountDisk /dev/diskN`, `sudo dd if=build/x86_64/featheros-usb.img of=/dev/rdiskN bs=4m`.

On the laptop, in order:

0. First thing to run, in a terminal (desktop or text console): `/opt/work/validate` (`validate quick` is the short health check, about 20 s, under 60 s on a slow stick: tools, `cc --version`, a syntax check of a tiny file, `fdb` on `fdbtarget`, `ssh-keygen`, `clangd --version`, `git init`, 20 s per step, a running total on every start line, and the cold-read cost of the toolchain at the end; the full C++ build is in the full run; the C++ exception, `<ranges>`, window and cmake builds are in the full run and Swift in `validate swift`; an optional second argument sets the per-step limit in seconds, default 300). One command, no typing of scripts: each step prints `[n/N] name ...` when it starts and a `still running, Ns` line every 10 s, then a `PASS`/`FAIL`/`SKIP`/`TIMEOUT` line with the seconds the check took (a step over its limit is killed and reported `TIMEOUT`; the report file grows after each step, so a hung run leaves a partial one) (usable RAM, xHCI polling or interrupts, the `/opt` mount, every tool on `PATH`, hello-cpp, hello-cmake, hello-swift, the two window projects built only, a C++ exception, C++20 `<ranges>`, `fdb` on hello-cpp, `ssh-keygen`, `clangd --version`, `git`), then the totals and the three slowest checks. The full log is `/opt/work/validate-report.txt`; it is copied to `logs/` on the FEATHERLOG partition when that is mounted, else run `sudo hwreport --save`. Send the report. The window projects need the desktop: run `./hello` by hand in `/opt/work/hello-ui-cpp` and `/opt/work/hello-ui-swift` from a desktop terminal. `dmesg` needs uid 0 for the xHCI check, so `sudo validate` fills it in; without it that check is `SKIP`.
1. Boot the default (desktop) entry. If USB, the keyboard or the screen fail, try the words of `docs/hardware.md` section 3 (`usb=poll`, `ps2=off`, `usb=off`, `usbhid=report`) or the text entry; `SCREEN=1366x768` at build time if `auto` shows nothing.
2. Open `code` (Quill, Super+Space), open `/opt/work/hello-cpp/main.cpp`, press Build, then Run: prints `hello from FeatherOS C++` and `sum of squares 1..10 = 385`.
3. The same with `/opt/work/hello-swift/main.swift`: the Swift build takes about a minute and prints `hello from FeatherOS Swift`.
4. CMake: open the folder `/opt/work/hello-cmake` (File > Open Folder) or `app/main.cpp`, Build (configures `build/`, then ninja), Run starts `build/hello_cmake`: `hello from FeatherOS CMake`, three `... area N` lines (9, 10, 8), `total area 27`, `largest strip`. Clean removes `build/`. In a terminal: `cmake -G Ninja -S . -B build && ninja -C build && ./build/hello_cmake`.
5. Windows: open `/opt/work/hello-ui-cpp/main.cpp` (a few minutes to build) and `/opt/work/hello-ui-swift/main.swift` (several minutes, up to about 400 MB), Build, Run. A window opens with the label `Hello from FeatherOS C++` or `... Swift` and a Click button; each click shows `Clicked N times`. In a text console `./hello` says it cannot connect to the compositor. The Swift project calls `swift-frontend @compile.rsp` and `ld.lld @link.rsp` itself (`swiftc` has no C++ interoperability), and names the x86-64 target.
6. In a terminal: `cd /opt/work/hello-cpp; make; ./hello`, `cc`, `c++`, `swiftc main.swift -o hello`, `git init`, `ninja`, `cmake -G Ninja -S . -B build`.
7. `sudo hwreport --save` writes the logs to the FEATHERLOG partition; send `logs/`.

QEMU check (it runs `/opt/work/validate` and requires `, 0 failed`; matrix 910 runs `validate quick` on a stick throttled to 8 MB/s reads and 1.5 MB/s writes with about 7 ms per I/O and requires 60 s, `PERF_STICK_IMAGE=<dev stick image>` reuses a built one and writes this tree's script into it): `USB_STICK_TEST=ON X86_UEFI=ON USB_STICK_PART=dev QEMU_MEMORY=4G ./build.sh --arch x86_64 test` (builds all five projects; runs hello-cpp, hello-swift and hello-cmake; the two window projects are built and started without a desktop, where they say they found no compositor: the stick's compositor has no `uitest` role, so the windows are only tested by matrix 622, 756 and 772).
