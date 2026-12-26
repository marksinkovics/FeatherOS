# Plan: hardware for daily laptop use, Wi-Fi first

**Status:** draft for the owner, 2026-12-26. Written from reading the tree, `docs/` and one web page (OpenBSD `iwm(4)`). Nothing was built or run. Hardware IDs, firmware names, sizes and licences not read from a machine or a file are marked "verify". Sizes: S 1-3 steps, M 4-10, L 11-30, XL more. Lanes are named `HW<n>`; milestone numbers are the owner's to assign.

| ID | Item | State | Size | Blocks daily use |
|---|---|---|---|---|
| HW0 | Inventory: `lspci`, SMBIOS, survey tables | planned | S | no, but first |
| HW1 | USB network class drivers (CDC-ECM/NCM, RNDIS, vendor Ethernet, iPhone) | planned | M | yes: first internet on the T480 without Wi-Fi |
| HW2 | Network core: several interfaces, one uplink, hot-plug | planned | M | yes (needed by HW1 and HW3) |
| HW3 | 802.11 core, WPA2 supplicant, `wifi`, Settings, saved networks | planned | L | yes |
| HW4 | Intel 8265 PCIe driver | planned, go/no-go | XL | yes (the T480's own radio) |
| HW5 | USB Wi-Fi dongle driver | optional | M-L | no |
| HW6 | Input: I2C-HID touchpad, hotkeys, media keys | planned | M-L | other laptop only (I2C) |
| HW7 | Power: AML, EC events, lid, backlight, CPU frequency | M54.3, P1-P3 | L | partly |
| HW8 | Audio: Intel HDA (M53.3) | planned | L | no |
| HW9 | Bluetooth (USB HCI) | later | L | no |
| HW10 | SD card reader | later | M | no |
| HW11 | Webcam (UVC) | later | M-L | no |
| HW12 | Intel GPU mode setting (G2) | non-goal for now | L | no |
| HW13 | NVMe/AHCI on real disks | verify on hardware | S | yes, for a daily root |
| HW14 | USB-C dock, Thunderbolt | partly free | S | no |
| HW15 | Sleep (S3), hibernate | not recommended | L | no |

## 1. What exists (read in the tree)

- **Network stack:** one interface. `src/kernel/network/device.cpp` picks virtio-net, then e1000e, once, by a static switch (`Backend`), with `Initialize`, `Stop`, `Restart`, `Transmit`, `Receive` (1514-byte Ethernet frames, `ethernet.h`). `src/kernel/network/interface.cpp` holds one MAC, one IPv4 configuration, `SetLink`. `docs/limits.md`: `/proc/netstat` has `eth0` only. No raw or packet sockets (no `AF_PACKET` or `SOCK_RAW` in `socket.cpp`). Above that: ARP, IPv4/IPv6, ICMP, ND, UDP, TCP, sockets, DHCP client `src/user/dhcp.cpp`, DNS in libc, `fetch` with TLS 1.2/1.3 (`docs/development/kernel.md` "Networking").
- **e1000e** `src/kernel/network/e1000e/`: 82574 (QEMU) and I217/218/219. T480 I219-LM `8086:15d7` links at 1000 Mb/s, 225 Mb/s measured, 2026-12-14 (`docs/hardware.md` 6a). DHCP at boot on the stick was fixed in init; not re-checked on hardware.
- **PCI** `src/kernel/pci/`: enumeration walks bridges (`pci.cpp` `VisitBus`), BARs, capabilities, MSI and MSI-X (`msi.h`). The boot log prints `PCI: bb:dd.f vvvv:dddd class cccccc` for every function (`kernel_runtime.cpp` `LogPciFunction`); `hwreport` includes `dmesg`, so IDs already come back. There is no `lspci`, no `/proc/pci`, no subsystem IDs, no record of which driver claimed which function. Each driver enumerates for itself.
- **USB** `src/kernel/usb/`: xHCI only (EHCI logged "not supported", `docs/hardware.md` section 4), hubs, control, bulk and interrupt transfers (`host_controller.h`). Drivers (`usb/driver.cpp`): hub, HID keyboard, HID mouse, generic HID, mass storage (BOT). Limits found in `usb/`:
  - `Driver::matches` sees only an `InterfaceView` (class, subclass, protocol, endpoints), not the vendor and product IDs (`driver.h`); vendor-specific NIC drivers need the `DeviceDescriptor`.
  - Only configuration index 0 is read (`manager.cpp` `GetDescriptor(... Configuration, 0, ...)`) and only alternate setting 0 of each interface is listed (`descriptors.h`). CDC data interfaces have bulk endpoints only in alternate setting 1; devices that offer ECM only as a second configuration are not seen.
  - Isochronous endpoints are configured (`xhci/context.cpp`) but no isochronous transfer is built (no hit in `xhci/transfer.cpp`): UVC webcams and USB audio need it.
- **Crypto:** the kernel has BLAKE2s and ChaCha20 (`src/kernel/entropy/`) only. mbedTLS 3.6.8 is pinned and fetched by `build.sh` into `deps/mbedtls` and linked into user programs only (`src/user/CMakeLists.txt` lines 82-95, 507); `tools/tls/mbedtls_featheros_config.h` removes DTLS, legacy ciphers and small curves but not SHA-1, AES, CCM, CMAC, NIST key wrap or PKCS#5 (verify these are in the built library: default-on in 3.6). The note "No SHA-1, AES or ECC exists yet" in `docs/design/M53-M54.md` section C predates D7 and is out of date.
- **Firmware decision (2026-12-17, `docs/plans/on-device-dev.md` decision 3):** vendor blobs ship in the image like Linux: the build fetches only the needed files from `linux-firmware` at a pinned commit into `deps/` (never committed), the image carries them with their licence files in `/system/firmware`; check each file's licence. Imported code is allowed when pinned in `deps/` with patch files (decision 1, same file). Own libc stays.
- **Input:** i8042 keyboard and Synaptics PS/2 touchpad with TrackPoint work on the T480 (`docs/hardware.md` Runs 2026-12-07/08; `src/kernel/arch/x86_64/synaptics.cpp`). I2C-HID is not supported (`docs/hardware.md` section 6; `docs/hardware-test.md` section 0). No I2C code in `src/kernel`. No media, brightness or other Fn-key handling found (no hit for volume/mute/brightness in `input/` and `arch/x86_64/keyboard.cpp`). Layouts `us`, `gb`, `hu` with AltGr and dead keys exist (`docs/design/keymaps.md`).
- **Power:** power button without AML, EC battery and AC reader for the T480 (`docs/design/t480-ec.md`, `/proc/battery`), screen-off by black pixels (backlight stays on), no AML, no lid, no EC events (`docs/status.md` M54 gaps; `docs/hardware.md` 6b). S3 not recommended (`docs/design/M53-M54.md` section B). No SMBIOS use: Limine offers `LIMINE_SMBIOS_REQUEST` (`deps/limine/limine.h`), the kernel does not request it. CPU brand string is not logged (no hit).
- **Audio:** virtio-sound only (`src/kernel/audio/`); HDA open (`docs/plans/m51-m54.md` 53.3).
- **Display:** GOP framebuffer from Limine, virtio-gpu and ramfb backends (`src/kernel/display/`); `arch/x86_64/display.cpp` only looks for virtio-gpu. Native mode setting is G2 in `docs/plans/on-device-dev.md`.
- **Storage:** NVMe, AHCI, USB mass storage; real NVMe/AHCI disks mount read-only without `storage=rw` and were never run on hardware (`docs/hardware.md` intro).
- **Settings and bar:** a Network pane (DHCP switch, DNS) and a `bar.network` item exist (`src/user/desktop/settings/panes.cpp` `NetworkRows`, `bar_model.h` `SetNetworkUp`).

## 2. Hardware survey

### 2.1 ThinkPad T480 (20L6S6WQ00): expected parts

Everything not marked "seen" is from general knowledge of the model and must be confirmed by the first `lspci` report (HW0).

| Function | Expected part | Seen in tree | Driver today |
|---|---|---|---|
| CPU, PCH | Intel 8th gen (Kaby Lake-R), Sunrise Point-LP PCH | host bridge `8086:5914` in a 2026-12-07 run (`hardware.md`) | boot only |
| Wi-Fi | Intel Dual Band Wireless-AC 8265 `8086:24fd` or 8260 `8086:24f3` (verify; a Realtek or a Wi-Fi-less config is possible) | no | none |
| Bluetooth | on the Intel module, USB (`8087:0a2b` for 8265, verify) | no | none |
| Ethernet | Intel I219-LM `8086:15d7` | yes | e1000e |
| Touchpad, TrackPoint | Synaptics PS/2, identity `10 47 18` | yes | PS/2 |
| Keyboard | i8042 | yes | PS/2 |
| Audio | Sunrise Point-LP HDA `8086:9d71`, codec Realtek ALC257 (verify) | `M53-M54.md` | none for HDA |
| GPU | Intel UHD 620 `8086:5917` (verify); some units add NVIDIA MX150 | no | framebuffer only |
| Display | eDP 14", 1920x1080 or 2560x1440 (verify) | no | GOP |
| Card reader | Realtek PCIe reader, RTS522A `10ec:522a` (verify) | no | none |
| Webcam | integrated UVC on USB (verify ID) | no | none |
| Fingerprint | Synaptics USB sensor, optional (verify) | no | none, skip |
| NVMe | M.2 2280 NVMe, vendor varies | no | NVMe driver, read-only |
| WWAN | optional USB modem (verify) | no | none, skip |
| USB | xHCI `8086:9d2f` (verify), USB-C ports with Thunderbolt 3 controller (verify) | xHCI works | xHCI |
| EC | ECDT: ports 0x66/0x62, GPE 0x16 | `t480-ec.md` | battery reader |

### 2.2 The owner's other laptop (16 GiB, model unknown)

The plan cannot assume its parts. Identify it in this order:
1. Look at the underside label and the firmware setup's system page: model, BIOS version. Write them in `docs/hardware.md` Runs.
2. Boot the stick, run `sudo hwreport --save` (`docs/hardware.md` section 5). The report already holds the PCI lines (`PCI: bb:dd.f vvvv:dddd class cccccc`), `lsusb`, partitions, network state and the ACPI tables in `logs/acpi-N/`. The OEM ID and table ID fields of the ACPI table headers in `acpi-N/` usually name the vendor and board even before HW0.
3. After HW0 lands, run `lspci -v` (subsystem IDs, driver column) and read the SMBIOS lines. Until then the PCI class codes tell the function: `0280` network (Wi-Fi), `0403` audio, `0300` display, `0108` NVMe, `0c03` USB, `0805` SD host; Intel LPSS I2C controllers have a class of their own (verify, `0c80` or `1180`).
4. The owner sends: the `report-N.txt` and `acpi-N/` folder, the three answers in section 9 (Q5, Q6, Q7), and whether the internal keyboard and touchpad worked on the stick (`hardware-test.md`).
Decisions that wait for that report: whether the second laptop's Wi-Fi is Intel (then HW4 serves both), Realtek or MediaTek (then HW4 serves one machine), and whether its touchpad is I2C-HID (then HW6 and the AML decision become urgent).

## 3. HW0 Inventory (S)

- **Scope:** `lspci` and a kernel table behind it; SMBIOS and CPU brand in the report; survey tables in `docs/hardware.md`.
- **Targets:** every x86-64 machine; AArch64 lists the ECAM bus (QEMU).
- **Approach:** kernel keeps the list the boot walk already produces (vendor, device, subsystem, class, revision, BARs, capability IDs, `claimed_by`); `/proc/pci` serves it as text. A small `Pci::Claim(function, name)` call in each driver fills `claimed_by`. `lspci [-v] [-n]` formats it with a built-in name table: class names plus about 30 vendors and the device IDs this plan names (no copy of `pci.ids`). Request `LIMINE_SMBIOS_REQUEST` and parse tables 0 (BIOS), 1 (system: manufacturer, product, version, serial left out), 2 (board) into `/proc/dmi`; log the CPU brand string (CPUID 0x80000002-4). `hwreport` prints `lspci -v`, `/proc/dmi`, the CPU line and `/proc/usb` detail (`lsusb` already) into `report-N.txt`.
- **Firmware/licence:** none. The serial number stays out of the report because the report is shared.
- **Dependencies:** none. **Risks:** low; ECAM versus port-I/O config access on the other laptop (`Arch::Pci` handles both for QEMU only; check).
- **QEMU part:** all of it: `/proc/pci` text for q35 devices (the e1000e, xHCI, virtio ones), a unit test of the formatter and the SMBIOS parser (QEMU provides SMBIOS under edk2 and, with `-smbios`, under others). **Hardware-only:** that the T480's list matches section 2.1.
- **Tests:** unit tests on recorded SMBIOS blobs (T480 once captured by `hwreport --save`, which should also dump the raw SMBIOS table beside the ACPI tables); a matrix case `lspci` (x86-64) expecting the xHCI and NIC lines; AArch64 expects the ECAM list.
- **Stages:** 0.1 `/proc/pci` and `Pci::Claim`; 0.2 `lspci`; 0.3 SMBIOS and CPU brand, `/proc/dmi`; 0.4 `hwreport` additions, raw SMBIOS dump; 0.5 survey rows and the checklist in `docs/hardware.md`.

## 4. The cheapest path to the internet

### 4.1 HW1 USB network drivers (M)

- **Scope:** a class driver for CDC-ECM, CDC-NCM and RNDIS; one vendor driver for the common USB 3 Ethernet adapters; phone tethering for Android and iPhone.
- **Targets (verify each ID and mode):**
  - Android USB tethering: RNDIS on older and many current phones, NCM or ECM on newer (Android 11+ lists an Ethernet-style mode; per phone).
  - iPhone Personal Hotspot over USB: vendor protocol `ipheth` (Apple `05ac:12xx`), tiny bulk framing; the phone asks the user to trust the computer once.
  - USB-C Ethernet dongles: Realtek RTL8153 `0bda:8153` and ASIX AX88179 `0b95:1790` chips; many also offer a CDC-ECM or NCM configuration besides the vendor one (Linux has a configuration selector for both; verify per model), which makes the class driver enough.
- **Approach:** USB core first (`src/kernel/usb/`): pass the `DeviceDescriptor` to `matches`; read all configurations and let a driver ask for one; list and select alternate settings (`SetInterface`, and endpoints of alternate 1). Then a `UsbNic` backend in `network/` that satisfies the `Device` contract (frames in 1514-byte units, which fits ECM; NCM and RNDIS wrap frames in headers: NTB16, `RNDIS_PACKET_MSG`), with bulk-in re-submission and a transmit queue like mass storage's (`usb/storage/bot.cpp`). Link state from the CDC notification endpoint (interrupt-in). Order: ECM, RNDIS (QEMU tests both), NCM, then vendor chips only if the owner's dongle needs one.
- **Firmware/licence:** none for ECM, NCM, RNDIS, ipheth. RTL8153 may take an optional firmware patch in Linux; not needed to pass frames (verify).
- **Dependencies:** HW2 for coexistence; the USB core change is inside HW1. xHCI errors on a bulk-heavy device are the unknown (mass storage already moves bulk data).
- **Size:** M (core change 2 steps, ECM 2, RNDIS 2, NCM 2, hot-unplug and tests 2). **Risks:** the T480's xHCI with USB-C and hubs (`hardware.md`: some devices did not attach on the T480); RNDIS control sequence per phone; the Keychron receiver case shows quirks happen.
- **QEMU part:** `-device usb-net` (it offers RNDIS and CDC-ECM; verify which configuration comes first and whether both appear) on x86-64 and AArch64 (`qemu-xhci` is used already, `tools/qemu_run.py`): ECM and RNDIS up to DHCP and `ping` on slirp. NCM, ipheth and vendor chips have no QEMU device: unit tests with recorded descriptor sets and framing vectors; hardware-only the rest. QEMU `usb-host` passthrough of a real dongle is possible on a Linux host (not a plan dependency).
- **Matrix:** a case per arch with `NIC=usbnet` (the `NIC=` toggle exists: `tools/matrix.py` cases 540/541 use `NIC="e1000e"`); numbers are taken when implemented. Unit tests: descriptor parser for several configurations and alternate settings, NTB16 parse/build, RNDIS message codec.
- **Stages:** 1.1 descriptor and `matches` change, host tests; 1.2 configuration and alternate selection; 1.3 `UsbNic` over the `Device` contract, ECM; 1.4 QEMU `usb-net` case; 1.5 RNDIS; 1.6 NCM; 1.7 hot-unplug and `net` output; 1.8 owner hardware: Android tether, one dongle; 1.9 iPhone `ipheth` if the owner has one (Q4); 1.10 vendor chip only if needed.

### 4.2 HW2 Network core: one uplink, several devices (M)

- **Scope:** replace the static `Backend` switch in `device.cpp` with a registry of devices that appear and disappear, a chosen uplink, link events to user space, and `net` showing every interface.
- **Approach:** step 1: several devices registered, exactly one active at a time; policy wired, then Wi-Fi, then USB; the stack above stays single-interface (the least change: `interface.cpp` keeps one MAC and one IPv4 configuration, and `SetLink` plus a device swap resets them as it does today). Step 2, only if the owner wants two links at once: real interfaces with routes (touches `ip.cpp`, `neighbor_cache`, `socket.cpp`, `settings.cpp`; L). DHCP: `dhcp` needs a trigger on link-up; init's `respawn dhcp` (`kernel.md` "Networking") restarts it, and `dhcp -r` renews, so step 1 can use a kernel link event that the `dhcp` service reads (poll `/proc/netstat` or a new event file). `/proc/netstat` shows one block per device.
- **Dependencies:** none; blocks HW1 hot-plug and HW3. **Size:** M for step 1. **Risks:** `Receive` assumes one receiving task per device (`device.h`); a swap while TCP is open drops connections (already the `SetLink` rule). **QEMU:** virtio-net plus `usb-net` plus e1000e in one VM, unplug and replug (`device_del` via QMP). **Tests:** unit tests of the selection policy; matrix case with two NICs switching.
- **Stages:** 2.1 abstract device interface and registry with the existing two backends, no behaviour change (existing 540/541 and network cases must still pass); 2.2 hot-plug add/remove and active-uplink policy; 2.3 link event for `dhcp`; 2.4 `net` and `/proc/netstat` per device; 2.5 Network pane and bar item show the active device.

## 5. Wi-Fi

### 5.1 Options, honestly

| Option | What it gives | Size | Firmware | Testable in QEMU | Verdict |
|---|---|---|---|---|---|
| (c) Phone USB tether (HW1) | internet on every laptop with a phone | M | none | yes (`usb-net`) | first, cheap |
| (c2) Wi-Fi to Ethernet bridge or travel router into the I219 | internet today, no code (the I219 works) | none | none | n/a | works now; mention to the owner |
| (b) USB Wi-Fi dongle driver (HW5) | radio on any machine; needs the 802.11 and WPA layers anyway | M-L on top of HW3 | yes, small to medium | no (only the layers above, via HW3's simulator) | stepping stone only if (a) is no-go |
| (a) Intel 8265 driver (HW4) | the T480's own radio | XL, dominated by hardware loops | yes, 1.3 MB class | no; hardware only | the real goal, with a go/no-go gate |

All real Wi-Fi paths need HW3. Whichever radio is first, HW3 is the same work and the radio driver is a thin lower layer under it.

### 5.2 Layering

```
wifi (CLI), Settings pane, bar item        user space
wpad: supplicant, scan policy, saved networks, PSK/WPA2 (mbedTLS)   user space daemon
-------- /dev/wlan0 control: scan, connect, key install, EAPOL in/out, events --------
wlan core: 802.11 frames, scan list, auth/assoc state, 802.11<->Ethernet, regulatory   kernel
Wlan::Radio interface (the fake, the iwm and the dongle drivers)    kernel
Network::Device registry (HW2): the station appears as an Ethernet-like device
```

Reasons: the kernel has no AES/SHA-1/PBKDF2 and mbedTLS is user-space only, so the supplicant belongs in user space. The 8265's firmware (and typical dongles' hardware) does CCMP in hardware with keys the host installs, so the kernel needs no cipher; only the simulator in tests does software CCMP. EAPOL frames (ethertype 0x888E) go to `/dev/wlan0` instead of the IP stack (the stack has no packet sockets, so a control device is the smallest way). The core presents decrypted Ethernet frames upward, so TCP/IP, DHCP and DNS stay as they are.

### 5.3 HW3 802.11 core, supplicant, UI (L, 12 to 16 steps)

- **Scope:** station mode only: scan, join open and WPA2-PSK (CCMP) networks, roam none, no AP, no ad hoc, no WEP/TKIP. WPA3-SAE and 802.11w (protected management) later (stage 3.10).
- **Approach (design points):**
  - `Wlan::Radio` interface: `Scan(request)`, `Authenticate`, `Associate`, `SetKey`, `SendFrame`, rx callback with 802.11 header, `SetChannel`, `Capabilities` (bands, channel flags, HT/VHT bits). The iwm driver maps these to firmware commands; a test fake maps them to an in-memory medium.
  - 802.11 core: management frame build and parse (probe, auth open-system, assoc, deauth, disassoc), information elements (SSID, rates, RSN, HT/VHT capabilities), 802.11 data header and LLC/SNAP to Ethernet II, sequence numbers, a 10 s scan cache, connection state machine with timeouts and reconnect.
  - `wpad` (user space daemon under init `respawn`, rights limited to `/dev/wlan0`): PSK = PBKDF2-HMAC-SHA1(passphrase, SSID, 4096, 32); 4-way handshake: ANonce/SNonce, PTK by PRF-SHA1 (PTK 48 bytes, CCMP), MIC with HMAC-SHA1 (WPA2 key descriptor version 2), GTK unwrapped with AES key unwrap (RFC 3394), install PTK and GTK, replay counter checks, group rekey; EAPOL retransmit timers. Primitives from mbedTLS 3.6: `mbedtls_pkcs5_pbkdf2_hmac_ext`, `mbedtls_md` HMAC-SHA1, `mbedtls_nist_kw`, AES-CCM for the simulator, AES-CMAC and ECP/bignum for later SAE (SAE's hash-to-curve is own code over `mbedtls_mpi`/`ecp`; verify each is built). Entropy from `getrandom`.
  - `wifi` command: `wifi scan`, `wifi connect <ssid> [passphrase]`, `wifi status`, `wifi forget <ssid>`, `wifi list`. The passphrase is read from a terminal prompt, not an argument.
  - Saved networks: `/etc/wifi/networks` (or the settings store), mode 0600 root, the derived PSK and SSID, not the passphrase; writable only by `wpad`; Settings asks for the administrator's password like the DHCP row (`panes.cpp`). A `Wlan` right in `rights.h` style limits who may open `/dev/wlan0` (same model as the `Sound` right in `docs/design/M53-M54.md`).
  - Regulatory: a country setting (default world-safe, Hungary `HU` offered); 2.4 GHz channels 1-11 active, 12-13 passive-first; 5 GHz DFS channels passive scan only, no transmit before an AP is heard; honour the channel flags the firmware's NVM reports (verify for the 8265); never exceed what the radio reports; no AP mode removes most DFS duty.
  - Power saving: off (constantly awake) first; firmware-managed power save as a later S step, measured with `/proc/battery`.
  - Settings pane: Wi-Fi switch, list of scanned networks with signal, password sheet, saved list; bar item shows the signal.
- **Firmware/licence:** none in HW3.
- **Dependencies:** HW2. HW1 not required but its USB tether is the fallback while this is built.
- **Risks:** real APs behave unlike the simulator (RSN IE variants, WPA2/WPA3 transition mode, odd group-key timing); mitigated by test vectors and by capturing real beacons into unit tests once hardware returns them.
- **QEMU part (everything above the radio):**
  1. Unit tests on the IEEE 802.11i annex test vectors (PBKDF2 passphrase "password" SSID "IEEE", PTK PRF, MIC, CCMP examples; verify the exact numbers against the standard when writing them), a host AP written in the test (4-way from the authenticator side).
  2. A `wlan-sim` radio in test kernels (`KERNEL_TESTS`) plus a user program `simap` that plays an AP over a kernel-internal medium: beacons, probe response, open auth, association, EAPOL 4-way, then a minimal ARP/DHCP/ICMP responder. Same mbedTLS on both sides can hide a shared bug: the unit vectors above are the independent check.
  3. Matrix case per arch: scan shows `simap`, `wifi connect` with a right and a wrong passphrase, DHCP lease, `ping`, deauth from the AP then reconnect, forget.
- **Hardware-only:** everything about real APs and the real radio (HW4).
- **Stages:** 3.1 `Wlan::Radio` and the fake radio; 3.2 802.11 frame and IE codec with fuzz-style host tests; 3.3 scan and the scan cache; 3.4 auth/assoc state machine; 3.5 data path and EAPOL to `/dev/wlan0`; 3.6 `wpad` PSK and 4-way handshake with the vectors; 3.7 `simap` and the QEMU case; 3.8 `wifi` command and the saved store; 3.9 Settings pane, bar item, DHCP on association; 3.10 regulatory table and channel rules; 3.11 power-save hooks (stub); 3.12 WPA3-SAE and PMF (later, after a real radio works).

### 5.4 HW4 Intel 8265 driver (XL; go/no-go gate)

- **Scope:** PCIe station driver for the 8000-family (8260/8265, `iwlwifi` "8000" device family) in station mode with firmware-handled MAC ("MVM"-style firmware). Bluetooth on the module is HW9.
- **Hardware targets:** `8086:24fd` (8265), `8086:24f3` (8260) (verify against the T480 report); the second laptop if it carries an Intel radio. Other Intel generations (9000, AX2xx) use different firmware APIs and context info: not in scope.
- **Firmware:** the 8265 needs `iwlwifi-8265-<n>.ucode` from `linux-firmware`; OpenBSD's `iwm(4)` names `iwm-8265-36` as the file it loads, so API 36 is current (man.openbsd.org/iwm.4, read 2026-12-26; verify the exact Linux file name and the size, about 1.3 MB per the owner). It is fetched at build into `deps/` and shipped in `/system/firmware` under decision 3. Licence: `LICENCE.iwlwifi_firmware` in `linux-firmware`. I could not read it (the pages I tried returned 403 or 404), and OpenBSD's page says these files are not free "because Intel refuses to grant distribution rights without contractual obligations". Read the file before shipping; likely fine for the owner's own sticks, a different question for published images. Keep the licence file next to the blob (decision 3).
- **Approach:** the protocol is not documented by Intel. References, in order of fit: (1) OpenBSD `if_iwm.c` (`iwm(4)`, ISC/BSD-style licence, one driver for 7260 to 9260, about ten thousand lines in total, verify); FreeBSD `iwm` is a port of the same; (2) Linux `iwlwifi` (large; many files are dual BSD-3/GPL-2, verify per file; the whole is far bigger than we need). Our driver takes the PCIe transport (BAR0 MMIO, MSI or MSI-X: `pci/msi.h` has both), firmware load (secure boot sections through the flow handler, then alive notification), host command queue and the TX/RX rings (all DMA through `Memory::Dma`, `memory/dma.h`; 8000 family DMA mask: verify 36-bit versus 64-bit against the 16 GiB machine), NVM read (MAC address, channel flags, SKU), MAC/PHY context, scan, add station, key install, TX command with 802.11 frame, RX with PHY info (RSSI). Skip first: 802.11n/ac aggregation (so throughput is below the radio's rating, expect tens of Mb/s), Bluetooth coexistence commands beyond the mandatory ones, D3 power states, RF-kill GPIO beyond a status read, offloads.
- **Estimate:** 9 to 14 thousand lines of kernel C++ plus about 1 thousand lines of host tests, 25 to 40 steps, at least 10 owner runs of the stick (a firmware load or command that fails looks like silence). This is the same order as M16 plus M14 combined. It is also where the code can hang the machine (DMA with no IOMMU: a wrong address in a ring lets the device write anywhere; `docs/design/security.md` has no mention of DMA or an IOMMU, and no IOMMU driver exists).
- **Dependencies:** HW0 (confirm the ID), HW2, HW3 up to stage 3.7 (so the radio plugs into a tested stack), a firmware loader (read `/system/firmware/<name>` from the initramfs at `wifi up`, after the VFS is up, not at early boot), the `deps/` fetch of the blob in `build.sh`.
- **QEMU part:** register-level fakes in unit tests (as `tests/unit/kernel/storage/` does for NVMe) for ring handling, command encoding and the firmware loader (against a made-up blob); nothing in QEMU runs the real firmware. **Hardware-only:** firmware boot, scan, association, throughput, resets, MSI-X, suspend.
- **Test loop on hardware:** a debug build with `/proc/wlandbg` (like `/proc/nicdbg`, `network/e1000e/debug_request.cpp`) so the owner can issue one request per boot run and send the log; `hwreport` gets a Wi-Fi block (state, last 50 firmware error lines).
- **Stages:** 4.1 PCI claim, BAR map, reset, read hardware revision and log it (hardware run 1: proves the device is the expected one); 4.2 firmware file loader and `deps/` fetch, parse the TLV sections (host tests); 4.3 DMA rings, host command queue, interrupts; 4.4 load firmware, receive "alive" (hardware run 2: the first real go/no-go point); 4.5 NVM read and MAC address; 4.6 scan with results (run 3); 4.7 associate to an open AP; 4.8 key install and data path with `wpad` WPA2 (run 4 and later); 4.9 stability: reset on firmware error, rf-kill, unplug of power; 4.10 throughput measure with `speedtest`; 4.11 power save.
- **Go/no-go:** after 4.4 the owner decides whether to continue. Stop criterion: stage 4.4 not reached in 6 hardware runs, or the firmware licence not acceptable, then switch to HW5.

### 5.5 HW5 USB Wi-Fi dongle (optional, M-L)

- **Targets (verify availability and chip IDs before buying):** MediaTek MT7612U/MT7610U (Linux `mt76`, ISC-licensed code, firmware in `linux-firmware`, 2.4 and 5 GHz), or Ralink RT3070/RT5370 (OpenBSD `run(4)`, firmware about 8 KB, 2.4 GHz 11n only, old and cheap). Realtek dongles: Linux code is GPL or dual; OpenBSD `urtwn` exists for some; check licences.
- **Approach:** bulk-endpoint driver on the HW1 USB core, same `Wlan::Radio`; the radio is host-managed (SoftMAC: the host sends auth and assoc frames and loads keys into a hardware key table), so HW3 serves it unchanged. Firmware as for HW4.
- **Why it is optional:** it costs another driver and a purchase to prove the same HW3 layer, but each hardware run is cheaper (USB can be reattached, errors are logged by the host kernel and the dongle works on both laptops). It is the fallback if HW4 hits no-go and is the right first radio if the owner would rather buy a dongle than loop on the 8265.
- **QEMU:** unit tests only, plus `usb-host` passthrough on a Linux host.
- **Stages:** 5.1 pick a chip (Q3); 5.2 firmware load over control transfers; 5.3 register and queue access; 5.4 scan; 5.5 associate and keys; 5.6 hardware runs.

### 5.6 Recommended order and checkpoint

1. HW0 (S), then HW1 and HW2 (M each): the T480 gets internet through a phone or a USB Ethernet adapter, and the stack becomes ready for a second device. **Checkpoint A:** the owner confirms internet on the T480 and the other laptop through USB. If yes, nothing blocks daily use except the cable.
2. HW3 steps 3.1-3.9 on the simulator (QEMU only, no hardware loops). **Checkpoint B (go/no-go):** the simulator suite passes on both architectures, the IEEE vectors pass, `wifi connect` works against `simap`. Owner picks: HW4 directly, or HW5 first (Q3).
3. HW4 stages 4.1-4.4 (hardware runs 1-2), then the gate in 5.4.
4. Rest of HW4 and HW3 3.10-3.12.

## 6. Other laptop essentials

Order is by how much they block daily use, then cost. "QEMU part" is what a matrix or unit test can show; the hardware-only part needs the stick.

| Item | Targets and facts | Approach | Firmware | Depends | Size | QEMU part | Hardware-only | Risks |
|---|---|---|---|---|---|---|---|---|
| **HW6a Touchpad, I2C-HID** | T480 is PS/2 and works; many laptops use I2C-HID (HID over I2C, an Intel LPSS I2C controller (DesignWare), ACPI device `PNP0C50`/vendor ID, GPIO interrupt) | LPSS I2C controller driver, HID-over-I2C protocol (descriptor register read via ACPI `_DSM` GUID `3cdff6f7-4267-4555-ad05-b30a3d8938de`), reuse the HID report parser (`usb/hid/report.cpp` is USB-side: check what is reusable), GPIO/IRQ via ACPI `_CRS` | none | AML (HW7) or a table-only shortcut; owner's report | M-L | QEMU has no I2C-HID device on x86 (verify; `-device i2c-hid`? not known): unit tests with recorded descriptors | everything real | needs `_CRS`, `_DSM` and GPIO pinctrl from AML: decide with HW7; skip if the other laptop has PS/2 |
| **HW6b Gestures** | Synaptics PS/2 pad already: two-finger scroll, tap, right click, `docs/limits.md` | pinch, three-finger swipes, palm rejection, more settings; client-side first (desktop policy) | none | none | S-M | the PS/2 protocol fake (unit) | feel, thresholds | features of macOS-like desktop: owner decides which |
| **HW6c Fn and media keys** | none handled today. Volume/mute on ThinkPads are normally ordinary key codes; brightness, lid and others come through ACPI/EC events (verify per key) | log unknown scancodes first (a `keytest`), map volume to `sound.volume`, brightness to HW7 | none | HW7 for brightness | S | scancode injection (QMP `send-key`) | which keys exist | EC events need AML or EC polling |
| **HW7a EC events, lid, AC** | T480 EC reader polls every 3 s (`status.md`); no lid | EC `SCI_EVT` query (0x84) on GPE 0x16 gives events; lid state from an EC register or `_LID` (verify) | none | AML or `t480-ec.md` extension (T480-only shortcut: S) | S (T480) / L (general) | `POWER_TEST` cases; QEMU has no EC, ACPI battery is absent (`850`, `854`) | all | owner decision already: full AML interpreter (`M53-M54.md`); see Q2 for importing ACPICA instead of writing it |
| **HW7b AML interpreter** | needed for I2C-HID, hotkeys, thermal zones, generic battery, S3 | own (design estimate 6-10 thousand lines plus EC driver) or ACPICA pinned in `deps/` with an OS layer of about 1-2 thousand lines (licence: dual BSD-style, verify; allowed under decision 1 if the owner agrees) | none | none | L (own) / M (ACPICA) | q35 firmware's AML (QEMU ships a DSDT with PCI hotplug, power button): evaluate `_STA`, `_CRS`; host tests on dumped DSDTs from `hwreport` | EC regions, GPE storms | GPE enabling broke power-off once (`hardware.md` section 6): keep GPEs off until a consumer exists |
| **HW7c Backlight, display off** | screen-off is black pixels, panel backlight stays on | Intel PCH backlight PWM registers in the GPU's MMIO (needs the display BAR only, not a mode set; verify per generation) or ACPI `_BCM`, or EC | none | HW0 (GPU BAR), HW7b optional | S | none (QEMU panel has no backlight) | all | writing the wrong register on another laptop; ship T480 only first |
| **HW7d CPU frequency, idle** | `on-device-dev.md` P1 (tickless, deep idle), P2 (P-states) | HWP enable via MSRs (Kaby Lake-R has HWP, verify), `MWAIT` idle by model | none | none | M | none (TCG ignores MSRs); `rdmsr` unit with a fake | battery runtime, heat | measure with `/proc/battery` first (P0) |
| **HW7e Thermals, fans** | EC fan control exists on ThinkPads (verify) | read-only first: `/proc/thermal` from the EC or `IA32_THERM_STATUS`; no fan write | none | HW7b or EC offsets | S | none | all | writing fan registers wrongly overheats; read-only until measured |
| **HW8 Audio, HDA** | `8086:9d71`, Realtek ALC257 (verify) | plan already in `docs/design/M53-M54.md` section A steps 6-8 (controller, CORB/RIRB, codec parser, jack sense) | none | M53 done | L | QEMU `intel-hda` + `hda-output` + `-audiodev wav` (exists per `M53-M54.md`) | codec routing, jack sense, speaker amp enable | pin routing bugs show only on the laptop |
| **HW9 Bluetooth** | USB HCI, `8087:0a2b`-style ID on the Intel module (verify); needs the HW1 USB core and a firmware patch for Intel (verify) | HCI over USB (bulk + interrupt + isochronous for audio, not needed for HID), L2CAP, HID over GATT/classic; start: keyboards and mice | Intel BT firmware (verify) | HW1 core | L | QEMU `-device usb-bt-dongle` (verify) can exercise HCI framing | pairing with real devices | big surface (security: pairing, key store); keep after Wi-Fi |
| **HW10 SD card reader** | Realtek PCIe RTS522A (verify) | proprietary register protocol (Linux `rtsx_pci`, GPL); SDHCI-class hosts (`0805`) are simpler | none | none | M | QEMU `sdhci-pci` + `sd-card` for an SDHCI-class host only | the Realtek chip | the T480's reader is not standard SDHCI; low value, do last. A USB card reader already works as mass storage |
| **HW11 Webcam** | USB UVC; isochronous or bulk streaming | UVC probe/commit, isochronous TRB support in xHCI (not built), MJPEG decode in an app | none | HW1 core, isochronous | M-L | QEMU has no UVC device (verify) | all | low priority; no app wants it yet |
| **HW12 GPU / mode setting** | GOP framebuffer only; native modes, brightness, hot-plug external monitors, HiDPI by panel size | `docs/plans/on-device-dev.md` G2 (L): non-goal for this plan; external monitors work only if the firmware left them enabled | DMC blob for power saving (`on-device-dev.md` decision 3) | G2 | L | none | all | S3 needs it (HW15). The framebuffer path stays: measure `fbbench` on the T480 |
| **HW13 NVMe/AHCI** | T480 internal NVMe; code tested in QEMU only (`hardware.md`) | boot a stick with the NVMe attached: read-only first, then the owner's call on `storage=rw` on a scratch disk | none | none | S | existing | real controller quirks, 4 KiB sectors, power states | never write to the owner's disk unasked |
| **HW14 Dock, USB-C, Thunderbolt** | USB 3 over USB-C works as xHCI; Thunderbolt PCIe tunnelling needs controller setup and authorisation | USB-C docks that use USB 3 only: free after HW1 (docks carry Ethernet, often Realtek 8153/ASIX/other: HW1 vendor chip); DisplayPort alt mode and Thunderbolt: out | Thunderbolt NVM: skip | HW1 | S | none | the dock | DP alt mode needs GPU outputs: out |
| **HW15 Sleep, hibernate** | not recommended in `M53-M54.md` | lid close locks and blanks instead | none | all drivers need suspend | L | none | all | revisit after HW7b and G2 |
| Fingerprint, WWAN | skip | skip | | | | | | |
| Keyboard layouts | `us`, `gb`, `hu` done (`docs/design/keymaps.md`): the Hungarian layout exists with AltGr and dead keys | verify on the T480's physical keyboard (the T480 ships with ISO layouts per country; the Hungarian one has `í` and a second `ö`/`ü` area) and add `hu` to the owner's `/etc/session` | none | none | S | `KEYMAP_TEST` cases 370-373 | key positions on the real keyboard | the owner types in Hungarian daily: check dead keys on the laptop |

HiDPI: interface scales 100/125/150/200% exist (`docs/limits.md`); the T480 2560x1440 panel works with the framebuffer. External monitors: unverified, depends on what the firmware enables.

## 7. Roadmap: daily driver on the T480

What blocks daily use, in this order:
1. **Internet** (HW0, HW1, HW2): the I219 works with a cable; a USB Ethernet dongle or a phone gives the same without a cable at the desk. Cheapest path today: a Wi-Fi-to-Ethernet bridge or travel router into the I219 (zero code, works now), then the USB class drivers.
2. **A writable internal disk** (HW13): the root today is a RAM root on a stick, nothing is kept (`hardware.md`). Daily use needs a verified NVMe boot or at least a persistent partition. Owner decision (Q8).
3. **Power behaviour** (HW7a, 7c, 7d): lid close, brightness, battery runtime. Battery and AC already work; a lid with no action and a backlight that stays on empty the battery.
4. **Wi-Fi** (HW3, HW4): the long path. It does not block if USB tethering and Ethernet are acceptable.
5. **Audio** (HW8), **Bluetooth** (HW9), card reader and webcam (HW10, HW11): after the above; a USB sound dongle and USB card reader work with existing classes only if the USB audio class exists (it does not: no audio class driver found; mass storage does work).

## 8. Test strategy and how hardware logs come back

- **Rule:** every item lands with a unit test for logic and a QEMU matrix case on both architectures where a device exists (`CLAUDE.md` Conventions). Matrix numbers are taken at implementation (none used twice).
- **QEMU devices to use:** `usb-net` (HW1), `e1000e` and `virtio-net` (HW2, in one VM), `intel-hda` + `hda-output` (HW8), `sdhci-pci` + `sd-card` (HW10 SDHCI only), `usb-bt-dongle` (HW9, verify), `-smbios` and the default q35 tables (HW0, HW7b). No QEMU device exists for Wi-Fi, I2C-HID, UVC or the Realtek reader.
- **Wi-Fi without a QEMU device:** the in-kernel `wlan-sim` radio and the `simap` program (section 5.3) cover scan, association, WPA2, data path and recovery; unit vectors from the IEEE test annexes are the independent check; real beacon and EAPOL captures from the owner's APs become unit fixtures (`hwreport` can dump a scan list and the last 20 frames when a debug build is used). `mac80211_hwsim` is Linux-only and not usable here.
- **Hardware checklist:** each item adds a section to `docs/hardware.md` in the style of 6a/6b: what was confirmed, date, machine, what was not. New "Runs" entries per attempt (existing format).
- **Hardware logs:** the owner runs `sudo hwreport --save` (`hardware.md` section 5); the report grows with `lspci -v`, `/proc/dmi`, the network block per device, the Wi-Fi block (HW4), raw SMBIOS beside `acpi-N/`. The owner copies `logs/` into `docs/hardware/`. A validate script `tools/check_hwreport.py <report>` (S, with HW0) parses a report and prints: machine, PCI functions with a "known / no driver" mark, USB devices, missing sections, so a bad stick run is caught on the Mac in seconds and the owner can send exact deltas. The stick also carries `changes.txt` (branch, commit, last 100 subjects; `hardware.md` section 2), so a report can be tied to a commit.
- **Test loop for the 8265:** debug requests through `/proc/wlandbg`, one boot per hypothesis; keep each run's command and result in a table in `docs/hardware.md`.

## 9. Open questions for the owner

1. **Q1** Is a BSD- or ISC-licensed driver (OpenBSD `iwm`) allowed as a pinned reference or ported with its licence header into `src/kernel/`, or must the driver be written from the protocol alone? (Written alone raises the 8265 estimate by a third.) Yes (port or follow with attribution) / No (alone).
2. **Q2** For ACPI: write the AML interpreter ourselves (your 2026-12-13 decision) or import ACPICA pinned in `deps/` with patches? Own / ACPICA.
3. **Q3** After the simulator is done (checkpoint B): go straight to the 8265, or buy a USB Wi-Fi dongle first (a MediaTek MT7612U-class one, about 20 to 30 EUR, verify) so the Wi-Fi layers meet real access points before the PCIe loops start? 8265 first / dongle first.
4. **Q4** Do you have an Android phone, an iPhone, or both, and a USB-C Ethernet adapter at hand? (Decides RNDIS/NCM/ipheth test priority.) Answer: which.
5. **Q5** The other laptop: model, and does `sudo hwreport --save` run on the stick (keyboard, touchpad)? Please send the first report.
6. **Q6** Does the other laptop's touchpad work on the stick? Yes (PS/2 or USB) / No (I2C-HID likely).
7. **Q7** Which routers do you use for daily Wi-Fi: WPA2-PSK only, or WPA3 or enterprise (802.1X)? (Enterprise is out of scope.) Answer: which.
8. **Q8** For daily use, may a scratch internal disk or partition be written (`storage=rw`) on the T480, or must the stick stay the only writable disk? Yes (name the disk) / No.

## 10. Recommended next three milestones

1. **HW0 inventory plus the survey** (S): `lspci`, SMBIOS, report validator, a first report from both laptops. Prerequisite for every decision above; cheap, no risk.
2. **HW2 then HW1: network core and USB class drivers** (M + M): ECM and RNDIS first in QEMU, then the owner's phone and dongle on the T480. Result: internet on both laptops without a cable to the router, and the USB core ready for later devices.
3. **HW3 steps 3.1-3.9: the 802.11 core, supplicant and `wifi` on the simulator** (L, QEMU only): reaches checkpoint B and removes the largest unknown (the layers) before any hardware loop. The 8265 driver (HW4) or the dongle (HW5) follows by the owner's answer to Q3.

Parallel, small: HW6c (Fn keys log), HW13 (read-only NVMe check on the T480) and the `hu` layout check on the T480 need only a stick run each and can ride with any of the above.

Ideas this plan leaves out on purpose: Wi-Fi AP mode, 802.1X enterprise, 802.11 roaming, Wi-Fi Direct, WWAN, fingerprint, DisplayPort alt mode, Thunderbolt tunnelling, Bluetooth audio.
