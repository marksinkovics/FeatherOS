# Booting FeatherOS on a laptop

Reference for booting an x86-64 UEFI laptop from a USB stick. The step-by-step run for the owner is `docs/hardware-test.md`; this file holds the stick's layout, the boot words, the log lines and the record of runs. Design background: `docs/design/M14.md`, `docs/design/M45.md` 1.14.

This checklist boots from the USB stick and uses no internal disk for the root, so it runs without one: a tmpfs root with `/home`, programs from the initramfs's `/system`, `/etc` as a RAM copy. Nothing is saved across a reboot. The NVMe and AHCI drivers (M16) were tested only in QEMU; on real hardware their disks show `ro` in `/proc/partitions` and mount read-only unless the kernel command line has `storage=rw`.

## 1. Firmware setup

- Secure Boot off.
- Note the "USB legacy support" and "xHCI mode" options; test with legacy support on, then off.
- Fast Boot off.
- No CSM is needed.

## 2. Build the stick

Either of these, after `./build.sh --arch x86_64 build`:

- `LIMINE_TIMEOUT=5 ./build.sh --arch x86_64 iso` writes `build/x86_64/featheros.iso`, a hybrid image with Limine's BIOS install and an EFI partition. Without the timeout Limine's `timeout: 0` hides the menu where the command line is edited. Write it with `sudo dd if=build/x86_64/featheros.iso of=/dev/rdiskN bs=4m` on macOS (find N with `diskutil list`, unmount the stick first) or `of=/dev/sdX` on Linux.
- `bash tools/make_usb_stick.sh [image]` writes `build/x86_64/featheros-usb.img` (`BUILD_DIR=build/x86_64-release` takes a Release build): a GPT disk with a FAT32 EFI system partition (entry 1) holding `EFI/BOOT/BOOTX64.EFI` (Limine's), `limine.conf`, `kernel.elf` and `initramfs.tar`, then a 32 MiB FAT16 partition named `FeatherOS log` (entry 2, volume `FEATHERLOG`, a `logs/` directory and the marker file `featheros-log`). It needs mtools (`mformat`, `mcopy`, `mmd`) and python3 and writes to a stick with the same `dd` command. The stick also carries the branch, commit and last 100 commit subjects: `cat /etc/changes.txt` on the machine, or `changes.txt` on the log partition.

The stick's menu:

| Entry | Command line | Resolution |
|---|---|---|
| `FeatherOS` (default) | `session=desktop boot=splash` | `SCREEN` |
| `FeatherOS (text console)` | none | 1024x768 |

| Variable | Default | Meaning |
|---|---|---|
| `SCREEN` | `1920x1080` | the desktop entry's `resolution:`; `WIDTHxHEIGHT` up to 2560x1600, or `auto` for no line (the firmware's choice) |
| `LIMINE_TIMEOUT` | 5 | menu delay in seconds |
| `LIMINE_DEFAULT_ENTRY` | 1 | 1 the desktop, 2 the text console |
| `KERNEL_CMDLINE` | none | words added to every entry |
| `LOG_MIB` | 32 | the log partition, 16 to 127 MiB |

Both entries run from a RAM root: nothing is kept across a reboot. `TOOLS_MIB=2048 bash tools/make_usb_stick.sh` adds a third, ext4 partition labelled `FEATHERTOOLS` for the on-device toolchain (not checked on hardware); init mounts it at `/opt` once the stick appears (`dmesg` shows `Storage: sda3: ext4`).

Rehearse the stick in QEMU first (Homebrew's edk2 firmware shown):

```sh
qemu-system-x86_64 -machine q35 -m 512 -smp 2 -serial stdio \
    -drive if=pflash,format=raw,readonly=on,file=/opt/homebrew/share/qemu/edk2-x86_64-code.fd \
    -drive file=build/x86_64/featheros-usb.img,format=raw,if=none,id=stick \
    -device qemu-xhci -device usb-storage,drive=stick,bootindex=0
```

In the rehearsal the stick is `sda`: the log shows `USB 1-1: ... usb-storage`, `Storage: sda: USB 1-1, ...` and, for the log partition, `Storage: sda2: fat16, 32768 KiB`; the ESP, `sda1`, is FAT32 and gets `Storage: sda1: no supported filesystem`. `/proc/partitions` lists `sda` and `sda2`.

`USB_TEST=ON X86_UEFI=ON ./build.sh --arch x86_64 test` runs the USB checks under the same firmware, and `USB_STICK_TEST=ON X86_UEFI=ON ./build.sh --arch x86_64 test` boots the stick image's text entry from a USB drive (`USB_STICK_PART=desktop`: the desktop entry, where it also opens Calculator through Quill and checks the process list), saves `dmesg` and a `hwreport` to the log partition and checks the image on the host; with `USB_STICK_PART=desktop` it boots the desktop entry at 1920x1080 and saves a report from `tty2`.

## 3. Boot

Boot from the stick through the firmware's one-time boot menu. At Limine's menu press `e` to edit the entry and add words after `cmdline:`. Try, in order:

1. the default;
2. `usb=poll` (controller events from the timer, not an interrupt);
3. `ps2=off` (USB keyboard only);
4. `usb=off` (PS/2 only);
5. `usbhid=report` if a USB keyboard types wrong keys (boot keyboards through their report descriptor).

## 4. What to look for in the log

Every line has a fixed prefix; `dmesg` prints them again from the kernel's 64 KiB ring.

| Line | Meaning |
|---|---|
| `KERN/I: Limine transferred control to the kernel` | the first line |
| `KERN/I: PCI: bb:dd.f vvvv:dddd class cccccc` | one per function; look for class `0c0330` (xHCI) and any `0c0320` (EHCI) |
| `KERN/I: Storage: no disk; running from the initramfs` | expected: no virtio-blk |
| `KERN/I: SMP: N CPUs online with IPIs and timers` | the timer and the CPU count |
| `KERN/I: USB: xHCI vvvv:dddd at bb:dd.f, N ports, N slots, N-byte contexts, <interrupt mode>` | the controller; `interrupts by polling` follows when no MSI worked |
| `KERN/W: USB: EHCI at bb:dd.f not supported` | an EHCI controller the kernel leaves alone |
| `KERN/I: USB 1-x: <speed> vvvv:dddd "<product>" <drivers>` | one per device, `1-5.2` behind a hub; no driver means `unbound`; a stick shows `USB 1-1: super-speed 46f4:0001 "QEMU USB HARDDRIVE" usb-storage` (QEMU's, yours has its own ids) |
| `KERN/I: Storage: sda: USB 1-1, "<vendor>" "<product>", N KiB, 512-byte sectors, removable` | a USB drive; `sda1: no supported filesystem` is the stick's FAT32 ESP and `sda2: fat16, 32768 KiB` its log partition |
| `KERN/I: ACPI: FADT 8042 flag set\|clear\|unknown` | whether the firmware says a PS/2 controller exists |
| `KERN/I: Keyboard: i8042 config 0xNN, was 0xNN, flushed N bytes` | the PS/2 set-up, or `Keyboard: no i8042 controller` |

Then type on the internal keyboard and on a USB keyboard, and run `lsusb`, `mousetest 20` (move a USB mouse) and `dmesg`.

## 5. Without a serial port

Most laptops have none.

- The framebuffer shows the log as it happens. Photograph each screen.
- `dmesg | head -n 60` and `dmesg | tail -n 60` page through the ring. `/proc/kmsg` is a snapshot of the same text, not Linux's consuming stream: every open starts at the oldest line still in the ring, and a line is dropped whole when the ring is full.
- `hwreport` prints one report: on x86-64 a summary (local APIC mode, framebuffer, the log's hardware lines), `lsusb`, `/proc/partitions`, `fbbench --quick` and `dmesg`. `hwreport --save` (uid 0; `sudo hwreport --save` as `feather`) mounts the stick's log partition, writes `logs/report-N.txt` and ejects the stick (one that does not report itself removable cannot be ejected: the partition is only unmounted, and the last line says so). It takes only a FAT16 partition of a USB disk that holds the marker file `featheros-log`, which it looks for on a read-only mount. An ejected stick is unplugged and plugged in again before the next save.
- By hand, when `hwreport` fails:

```sh
cat /proc/partitions          # the stick is the sd disk with a fat16 sdX2
mkdir /mnt
mount -t fat16 sda2 /mnt
dmesg > /mnt/logs/dmesg-1.txt # pick a new number per boot
eject sda                     # then pull the stick
```

  The files appear under `FEATHERLOG/logs` on the Mac. With a USB card reader holding a card, the stick may be `sdb`: `/proc/partitions` shows which. A stick pulled without `eject` may mount read-only afterwards. Photos remain the fallback when the stick is not recognised.
- The xHCI Debug Capability (a USB 3 A-to-A debug cable) is a possible later serial console.

## 6. Known blockers

Firmware-enabled x2APIC and a gated 8254 PIT, listed here until M45, are handled now (tested in QEMU only): the log says `Local APIC: x2APIC mode ...` and `Timer calibration: ... from ...`. Record which of these appears:

- no mode of the wanted size: the log says `Display: <w>x<h> not available (...), keeping <w>x<h>`, or the entry's resolution is not granted;
- a panel mode above 2560x1600 with `SCREEN=auto`: `Framebuffer mode not supported; using serial console only`, so nothing is shown;
- a firmware that does not start a FAT32 EFI partition of this layout;
- no key from the internal keyboard (I2C-HID is not supported).

**Power-off restarted the machine** (ThinkPad T480, 20L6S6WQ00): Shut Down printed every shutdown line, the machine went silent and powered on again a second later. Likely a pending or enabled wake event. Before entering S5 the kernel now disables every GPE and PM1 enable (setting `PCIEXP_WAKE_DIS`), clears their status bits, and turns off the xHCI ports' wake bits and the controller's PCI PME; confirmed on this machine on 2026-12-08. The power button still turns it on.

## 6a. Wired network (e1000e)

`src/kernel/network/e1000e/` drives Intel e1000e-family NICs (82574 and the I217/I218/I219 PHY-on-chipset parts); virtio-net is taken first when both are present. On an I219 whose firmware is not valid (FWSM bit 15 clear) the driver wakes the PHY from SMBus mode, leaves ULP in the host's order and resets the PHY before autonegotiation (unverified against Intel documentation). The boot log has one `Network: e1000e PHY_CTRL=... phy_resets=...` reset line and `hardware link up, <n> Mb/s` lines with PHY checkpoints after the link comes up. `speedtest` with `tools/speedtest_server.sh` on the host measures throughput.

- ThinkPad T480, I219-LM (`8086:15d7`): links at 1000 Mb/s full duplex, confirmed on 2026-12-14 (225 Mb/s measured with `speedtest`). DHCP got no lease at boot on the text entry: the stick has no disk, the RAM root has no `/sbin`, and the kernel refused the dhcp service's `view=` naming it (`init: cannot start dhcp`). init now leaves missing view paths out; the `nodisk` smoke checks the lease.
- QEMU `NIC=e1000e` (82574): the `NETWORK_TEST` smoke passes on x86-64 and aarch64 (2026-12-15). Earlier aarch64 runs timed out only while the host was loaded; no driver cause was found.

## 6b. ACPI, battery and the power button (ThinkPad T480)

`hwreport --save` writes the ACPI tables to `logs/acpi-N/*.dat` (read with `iasl`, `docs/development/build.md`). The kernel enables only the PM1 power button (no AML, no GPEs); `/proc/power`, `/proc/battery`, `docs/development/kernel.md` "Battery (x86-64)", `docs/design/t480-ec.md`.

Confirmed on 2026-12-15/16: 35 tables dumped; a 1 s press shuts the text session down; the battery reader gave BAT1 2007 of 2405 design, on AC; the battery bar item and its cues work; the `hwreport` and e1000e fixes work (stick log).

Confirmed by the owner on 2026-12-16: plugging and unplugging the charger updates the bar item's cue (bolt, plug, none) and its percentage; with `power.screen_off` at 5 minutes the screen turns off after 5 minutes and wakes; the percentage rises while charging; the physical power button asks what to do, or follows `power.button` as set in Settings.

Not confirmed: the 10 and 15 minute settings, EC events (the reader polls), the percentage over a full discharge, discharge rate.

## 7. The boot splash (M38, manual)

The stick's desktop entry boots with `boot=splash`; the text entry and every test stay verbose. To remove the splash, press `e` at Limine's menu and delete the word. It was measured only in QEMU (`docs/design/M38.md` section 8); on hardware check:

- the picture is centred, the feather lands on the quill tip, the bar fills with the boot stages, and the screen is the panel's native size (a mode the firmware did not grant is not hidden: the console shows instead);
- it ends with the desktop (the console and the prompt without `session=desktop`), never with a black screen; `dmesg` has `Splash: console, <n> frames drawn, <k> skipped, longest <us> us` (QEMU's Release builds draw 115 of 116 frames; many skipped frames or a longest draw above 10 ms on real hardware means a slow framebuffer, which is worth recording);
- Esc shows the kernel log under the picture and Esc again hides it; Alt+F2 leaves the splash for `tty2`;
- a panic shows its reason on the screen (M38 1.8), and a boot that stops moving (try `usb=off ps2=off`, no keyboard) ends the splash by itself 15 s after the last stage, with the console.

Record under "Runs" whether the picture was whole, its frame counts, and any flicker on the panel.

## Runs

One entry per attempt: date, commit, machine and firmware settings, the entry and any added word, whether the internal and a USB keyboard typed, the mouse, which blocker from section 6 appeared, and the names of the report files. Copy the report files to `docs/hardware/` (read them first: they hold the machine's device list and disk sizes).

- 2026-12-07, branch `feat/laptop`, a Lenovo with an Intel 8th-generation CPU (PCI `8086:5914`; model and firmware not recorded), text console entry. A stick written with `dd` or otherwise (method not recorded) ended in Limine's `No volume contained a Limine configuration file`; the one written with balenaEtcher booted. The kernel then hung at the first timer interrupt: with no COM1 the line status reads `0xFF`, and the serial poll never ended. Fixed in `Serial::ReadCharacter`; the fixed stick then ran the text console, `hwreport --save`, shutdown and the desktop with a wired USB keyboard and mouse, while the internal keyboard and touchpad did nothing. Only the boot console's logger writes to the screen: `Local APIC` and `Timer calibration` lines of other files reach serial and `dmesg` only, so a hang cannot be placed by them.
- 2026-12-07, branch `feat/laptop`, the same Lenovo, machine type 20L6S6WQ00. With the second PS/2 port driven the internal keyboard types (also after `lsusb`) and the touchpad moves the pointer. The pad is a Synaptics one (identity `10 47 18`, capabilities `f0 16 a3`) with the TrackPoint behind it; the TrackPoint and its buttons worked only after it was told to report through the pad. Confirmed with the diagnostic build; the final code of that set-up has not been run on the machine. A Keychron Link receiver, one USB keyboard (`USB 1-2.1`) and `USB 1-9` did not attach, and there is no network driver for `8086:15d7`.
- 2026-12-08, branch `feat/initramfs-subdirs` (uncommitted at the time), ThinkPad T480 (20L6S6WQ00). The owner confirmed: the apps open from the desktop, power off stays off, reboot boots again, two-finger scrolling, tap and tap-and-drag on the touchpad, the TrackPoint and its buttons, the Mouse pane's settings, and a mouse on a Keychron Link receiver. Entry, firmware settings and report files not recorded. Not confirmed: two-finger right click, `ps2=relative` and `tools/write_usb_stick.sh`.

### Laptop with 16 GiB of RAM

Not run on the laptop yet. In QEMU with `QEMU_MEMORY=16G` both architectures boot and report the whole RAM (x86-64: "usable RAM: 16236 MiB"). On the laptop, look in the boot log for `Memory map coverage` and `usable RAM` (about 15.5 to 16 GiB; the firmware keeps some below and above 4 GiB), then run `memfill` in the shell: it should end with `memfill: ok, peak ... MiB in use` near the usable size and take a few minutes. A real firmware map has holes and MMIO above 4 GiB, which QEMU does not show; if `memfill` or the boot fails, send the `Memory map` lines of `dmesg`.
