# Autopilot quality log

One row per committed step (used by the global `autopilot` skill since 2026-11-23). Compare the Opus-implemented steps (before 2026-11-17) with the Sonnet-implemented ones: fix rounds, uncaught invariants, and above all later bugs.

- **Design / Impl:** the models (`-` when there was no design pass).
- **Rounds:** review fix rounds before the commit.
- **Mutations:** invariants caught by tests out of those checked (`-` when none were run).
- **Later bugs:** bugs found after the commit and traced back to this step, with the commit that fixed them.
- **Tokens:** `wtok` per model from the autopilot skill's `scripts/usage.py` (cache reads 0.1, cache writes 1.25/2, output 5, relative to the model's input price). Rows before C2b were backfilled from transcripts on 2026-11-23: they cover the step's workers and the coordinator until the next agent, not the Opus design passes or matrix runs, and are empty where no transcript was left.

| Commit | Step | Design | Impl | Rounds | Mutations | Later bugs | Tokens |
|---|---|---|---|---|---|---|---|
| ea8f728 | M22 P4 s5 ext2 read-write in the OS | - | opus | 0 | - | | |
| 46db5ce | M22 P4b ext2 root | - | opus | 0 | - | | |
| d2f3849 | M22 P5 s1 ext3/ext4 layout | - | opus | 0 | - | | |
| e36c490 | M22 P5 s2 extent read | - | opus | 0 | 2/2 | | |
| 811dfbf | M22 P5 s3 ext3/ext4 in the OS | - | opus | 0 | - | | |
| 1aeda8d | M22 P6 s1 jbd2 replay | - | opus | 1 | - | | |
| facf33f | M22 P6 s2 unjournalled ext4 writes | - | opus | 0 | - | | |
| 4e75e57 | M22 P6 s3 extent writes | - | opus | 0 | 4/4 | | |
| a98a6de | M22 P6 s4a jbd2 encoders and routing | opus | sonnet | 0 | 3/3 | | |
| e3d549f | M22 P6 s4b jbd2 transactions | opus | sonnet | 1 | 18/18 | | |
| 8249ec3 | M22 P6 s4c orphans and split changes | opus | sonnet | 0 | 2/2 | | |
| 49696ba | M22 P6 s4d crash, model and fscli tests, step 4 docs | opus | sonnet | 0 | 3/3 | | |
| d43b5ea | M22 P6 s5 ext3/ext4 read-write in the OS, writeback task | opus | sonnet | 0 | 3/3 (I5 by T13, not host T5) | (older: virtio-blk 10^7-poll timeout aborted journals on slow flushes) | |
| abc862e | M22 P6b s1 root= and ext3/ext4 roots | - | sonnet | 0 | - | | |
| 5caa991 | M22 P6b s2 ext4 root on the test disk, ext2 at vda4 | - | sonnet | 0 | - | | |
| 8bca671 | M29 P1 root without test files | - | sonnet | 0 | - | | |
| 9d7885c | fix: virtio-blk poll timeout (flush flake) | - | opus | 0 | - | | |
| 88ccb3e | fix: smoke top Ctrl+Z race | - | sonnet | 0 | - | | |
| 3a3d8d1 | M29 P2 s1 /etc on the root | - | sonnet | 0 | - | | |
| 5c81254 | M29 P2 s2 /etc/init.conf, HOME, cd | - | sonnet | 0 | - | | |
| c1ad0b4 | M29 P3 programs from /bin, /sbin/init | - | sonnet | 0 | - | | |
| 58e5484 | M29 P4 s1 core MakeReadOnly | opus | sonnet | 0 | 3/3 (I5 only via deeper guards) | | |
| 2a35e93 | M29 P4 s2 kernel VFS remount | opus | sonnet | 0 | 3/3 | test fixture read a freed initramfs (UseRootEtc); null core reachable by remount | |
| 56770ed | M29 P4 s3 MS_REMOUNT, STORAGE/SHELL, docs | opus | sonnet | 0 | 2/2 | | |
| 7b83d66 | fix: failed remount reopen leaves a safe mount | - | sonnet | 0 | 1/1 | (M29 P4 s2: null core reachable by remount) | |
| ef0c7e3 | M30 P1 s1 growable fd and disk tables, ENFILE | opus | sonnet | 0 | 6/6 (2 by tests beyond the design) | | |
| f903174 | M30 P1 s2 RLIMIT_NOFILE, ulimit | opus | sonnet | 0 | 2/2 | | |
| 98e6719 | fix: remount test mounts its own initramfs | - | claude | 0 | - | | |
| 0b14d0a | M30 P2 s1 core rename crash tests | opus | sonnet | 0 | 3/3 | | |
| f1d19e5 | M30 P2 s2 kernel rename, tmpfs replace | opus | sonnet | 0 | 3/3 | | |
| c268c3b | M30 P3 /sbin admin programs | - | sonnet | 0 | - | | |
| b464dd3 | M30 P4 /etc/init.d and init.disabled | - | sonnet | 0 | - | | |
| f63b7ba | M30 P4 follow-up: no-console guard | - | sonnet | 0 | - | | |
| 3ca7e21 | M30 P5 s1 MBR extended partitions, Linux numbering | opus | sonnet | 0 | 3/3 | | |
| 38b3698 | M30 P5 s2 one driver per partition | opus | sonnet | 0 | 4/5 (static last_error only by step 5) | | |
| 1576b6b | M30 P5 s3 test disk vda5/vda6, two ext4 in QEMU | - | sonnet | 0 | 1/1 | | 1.4M wtok: agents sonnet 1.3M; coord opus 153.6k |
| 325454b | M30 P5 s4 VolumeMutex, TaskLocal, unit-test-tsan | opus | sonnet | 0 | 1/1 | | 1.4M wtok: agents sonnet 1.2M; coord opus 163.8k |
| 08bfd9c | M30 P5 s5 per-volume locking in Files and the VFS | opus | sonnet | 1 (CountOpen mutex under process_lock spinlock) | 4/4 | | 8.1M wtok: agents sonnet 7.8M; coord opus 223.2k |
| 34e43c0 | M30 P6 s1 core PageCache, CachedDevice, PageSource | opus | sonnet | 0 | 3/3 | | 1.3M wtok: agents sonnet 1.2M; coord opus 145.0k |
| 8b8aeed | M30 P6 s2 core metadata path over the page cache, pass-through BlockCache | opus | sonnet | 0 | 3/3 | | 3.4M wtok: agents sonnet 3.2M; coord opus 135.8k |
| 5373130 | M30 P6 s3 kernel frames, sizing, reclaim, device counters | opus | sonnet | 0 | 2/2 | | 2.0M wtok: agents sonnet 1.9M; coord opus 117.6k |
| 2436d5d | M30 P6 s4 CoreDriver over CachedDevice, overlap, Cached in meminfo | opus | sonnet | 0 | 4/4 | | 2.9M wtok: agents sonnet 2.7M; coord opus 211.2k |
| 3fb3914 | M30 P6 s5 QEMU page-cache hit and reclaim checks, docs | opus | sonnet | 0 | 2/2 | | 1.1M wtok: agents sonnet 931.3k; coord opus 209.8k |
| 117a4bf | M32 P1 s1 /dev/fb0, syscall 73, graphics mode, fbtest | opus | sonnet | 0 | 3/3 | | |
| 1eaa268 | M32 P1 s2 fbdemo, GRAPHICS_TEST screendumps | - | sonnet | 0 | 1/1 (after widening checks) | | |
| 9d1091c | M32 P2 s1 key events: held keys, queue, read/poll, Ctrl+C | opus | sonnet | 0 | 3/3 | | |
| 87a1cad | M32 P2 s2 fbdemo --keys, QMP key checks | - | sonnet | 0 | 1/1 | | |
| 632727b | M32 P3 graphics library, fbdemo on it, Swift gfxcheck | - | sonnet | 0 | - | | |
| 79e74e6 | M32 P4 featherfall rules, selftest, demo | - | sonnet | 0 | 2/2 | | |
| a764ca4 | M32 P5 playable featherfall, high scores, played GRAPHICS check | - | sonnet | 0 | 1/1 | | |
| 38f5ea4 | M33 P1 tile layer, BlitPart, TileSheet | - | sonnet | 0 | - | | |
| 0bed505 | M33 P2 wickdeep floors, sight, DUNGEON mode | - | sonnet | 0 | 2/2 (connectivity via pinned values) | | |
| e3bd253 | M33 P3 monsters, combat, items, full bot | - | sonnet | 0 | 2/2 | | |
| 432ed22 | M33 P4 saves, hall of runs, --check-save | - | sonnet | 0 | 2/2 | | |
| 0575364 | M33 P5 playable wickdeep, tiles, played DUNGEON check | - | sonnet | 0 | 1/1 | DUNGEON harness walk race, fixed with M34 P3 | |
| 5c41d22 | M34 P1 FFNT format, generator, committed fonts, parser | opus | sonnet | 0 | 4/4 | | |
| 50e8304 | M34 P2 Font, anti-aliased DrawText, sans U+FFFD, gfxcheck | opus | sonnet | 1 | 5/6 (one equivalent) | | |
| d4fad81 | M34 P3 UTF-8 console, anti-aliased mono-16, FONTS mode | opus | sonnet | 1 | 7/8 (one equivalent) | | |
| aaf4ffa | M34 P4 UTF-8 in canonical mode, key decoder, line editor | opus | sonnet | 1 | 3/3 | | |
| 1192924 | M34 P5 programs on the new fonts, scale API and font.c gone | opus | sonnet | 0 | 3/3 (two needed new checks) | | |
| ef163ed | M34 P6 fontview, test card, final docs | opus | sonnet | 0 | 2/2 | | |
| 2c2aea9 | Shell smoke: wait for every pipeline stage before Ctrl+C/Ctrl+Z | - | sonnet | 0 | not run | | |
| 20459bb | M14 P1 s1 PCI layer, x86 port config, AArch64 ECAM, MapDevice ranges | - | sonnet | 0 | 2/2 (I2 step limit caught as a hang) | | 1.9M wtok: agents sonnet 1.8M; coord opus 142.3k |
| be681f8 | M14 P1 s2 DMA, MSI/MSI-X, GICv2m, AArch64 INTx, test=pci with edu | M14.md (opus) | sonnet | 0 | 4/4 (I3, I4 by T3/T4; I5 both arches by T30) | | 3.3M wtok: agents <synthetic> 0, sonnet 3.0M; coord <synthetic> 0, opus 320.5k |
| 0af9637 | M14 P2 s3 xHCI TRBs, rings, contexts, PORTSC mask, fake controller (host) | M14.md (opus) | sonnet | 0 | 3/3 (I6 T6, I7 T5, I14 T12) | | 1.6M wtok: agents sonnet 1.4M; coord opus 138.8k |
| b3d7599 | M14 P2 s4 xHCI bring-up, UsbEvents/UsbManager, interrupt choice, root-port Address Device, USB_TEST | M14.md (opus) | sonnet | 0 | 3/3 (I10 T9 after test fix, I11 T13, I12 T14) | | 3.9M wtok: agents sonnet 3.7M; coord opus 234.7k |
| bb77cee | M14 P2 s5a HostController, descriptor parser, control/interrupt transfers, stall and error recovery | M14.md (opus) | sonnet | 0 | 3/3 (I16 T18 after test fix, I17 T15, I19 T16) | | 4.7M wtok: agents sonnet 4.5M; coord opus 150.3k |
| 507b749 | M14 P2 s5b Device tree, driver binding, root hot-plug, /proc/usb, lsusb | M14.md (opus) | sonnet | 0 | 2/2 (I20 T28 and I20 tests, I21 lock test) | | 3.7M wtok: agents sonnet 3.3M; coord opus 428.8k |
| 55bcf46 | M14 P3 s6 HID report parser, key map, diff, repeater, global locks (host) | M14.md (opus) | sonnet | 0 | 3/3 (I22 T19/T20, I23 T21, I24 T23) | | 1.6M wtok: agents sonnet 1.5M; coord opus 94.9k |
| 7dac9c9 | M14 P3 s7 HID driver, LEDs, usbhid=, ps2=off, USB keys into the shell | M14.md (opus) | sonnet | 0 | 3/3 (I21, I25 hid test; I23 after test fix) — I21 relaxed: detach releases keys into Input under topology_lock, documented | | 4.9M wtok: agents sonnet 4.8M; coord opus 177.3k |
| 5a66ca0 | M14 P3 s8 pointer queue, /dev/mouse, featheros/input.h, mousetest | M14.md (opus) | sonnet | 0 | 2/2 (I27, I28 by T25) | | 3.6M wtok: agents sonnet 3.3M; coord opus 245.5k |
| fb12ce9 | M14 P3 follow-up: mice use report protocol, boot fallback (user decision) | - | sonnet (medium) | 0 | - | | 409.5k wtok: agents sonnet 353.5k; coord opus 56.0k |
| 0deaa8d | M14 P4 s9 hubs: state machine, hub driver, TT, recursive detach, USB_HUB_TEST | M14.md (opus) | sonnet | 0 | 3/3 (I29 T26, I30 T27, I20 T28) | | 3.8M wtok: agents sonnet 3.2M; coord opus 569.7k |
| e686dd9 | M14 P5 s10a i8042 after handoff, ACPI FindTable, FADT flag, OVMF usb case | M14.md (opus) | sonnet | 0 | I32 bits by [i8042]; I32 order not caught (laptop only); I31 by INPUT with usb=off | | 1.9M wtok: agents sonnet 1.8M; coord opus 105.0k |
| 4623da9 | M14 P5 s10b boot without a disk: tmpfs root with /home, nodisk case | M14.md (opus) | sonnet | 0 (agent ran out of turns; coordinator finished verification) | I33 by NODISK case (2 mutations) | | 1.4M wtok: agents sonnet 1.2M; coord opus 126.9k |
| c931dda | M14 P5 s10c log ring, /proc/kmsg, dmesg, LIMINE_TIMEOUT, USB stick image, docs/hardware.md | M14.md (opus) | sonnet | 0 | 2/2 (wrap by [logring], lock by TSan) | | 2.3M wtok: agents sonnet 2.1M; coord opus 135.3k |
| 7a08c5a | M19 P2 s1a xHCI bulk TDs, residue, CancelEndpoint, ClearHalt | M19-P2.md (opus) | sonnet | 0 | 3/3 (I1 by T1, I4 by T6, I5 by T7) | | 2.8M wtok: agents sonnet 2.5M; coord opus 271.6k |
| aaf571c | M19 P2 s1b driver service hook, stalls_are_protocol, device work dispatch | M19-P2.md (opus) | sonnet | 0 | 3/4 (stall count by T23, hub branch by [hub], generation by [service]; detaching check not testable single-threaded) | | 1.8M wtok: agents sonnet 1.3M; coord opus 448.4k |
| a54e4cc | M19 P2 s2a SCSI encoders/parsers, sense table, BOT Execute over a model pipe | M19-P2.md (opus) | sonnet | 0 | 2/2 (I7 by T10/T11, I8 by T11) | | 1.1M wtok: agents sonnet 979.6k; coord opus 114.5k |
| 1307480 | M19 P2 s2b mass-storage drive, driver, TaskPipe, worker, probe, USB_STORAGE_TEST | M19-P2.md (opus) | sonnet | 0 (resumed once after a session restart) | 3/3 (I5 by I5 pipe test, I14 by I14 test/T12/T22, I15 by I15 replug test) | fake device sent the CSW as data on a failed IN command (test fake only; fixed in s2c) | 6.2M wtok: agents sonnet 6.0M; coord opus 292.3k |
| a2ab688 | M19 P2 s2c port reset and re-enumeration, drive retries, media change | M19-P2.md (opus) | sonnet | 0 | 3/3 (I8 by T12, retries by T14, I18 by T24/T12/T15) | | 2.4M wtok: agents sonnet 2.3M; coord opus 150.7k |
| 70f5dea | M19 P2 s3a Storage::Disk, disk registry, virtio as vda, USB drive as sda | M19-P2.md (opus) | sonnet (high) | 0 | 4/4 (I16 x2 by T16, I19 by T16, chunking by T17) | | 3.1M wtok: agents sonnet 2.1M; coord opus 974.0k |
| e777096 | M19 P2 s3b volumes per disk, dead volumes, core Discard, /proc/partitions | M19-P2.md (opus) | sonnet (high) | 0 | 4/4 (I20, I21 by T18; I22 by filesystem_tests boot numbering; Discard by T19) | | 5.9M wtok: agents sonnet 5.7M; coord opus 140.0k |
| 2d597d1 | M19 P2 s4a USB writes, host checks, write protect, FAT16 dirty bits, flush rules | M19-P2.md (opus) | sonnet (high) | 1 (tolerated poweroff panic in the case; DATA PROTECT on flush) | 4/4 (I24 by T20, I27 by T33, I13 by USB I13, I23 by T17) | | 5.0M wtok: agents sonnet 4.7M; coord opus 257.1k |
| 25d50a2 | M19 P2 s4b hot-unplug in QEMU, EIO on dead volumes, cp short writes, sync EIO | M19-P2.md (opus) | sonnet (high) | 0 | 2/2 (I21 by T28 round 4, I19 by T28 round 5) | hotplug checked the FAT copies of the drive pulled mid-copy (flaky under matrix load; fixed 6731359) | 3.3M wtok: agents sonnet 3.0M; coord opus 254.7k |
| 4e0bf26 | M19 P2 s4c eject: syscall 74, libc, /sbin/eject, all-or-nothing unmount | M19-P2.md (opus) | sonnet (high) | 0 | 2/2 (I25 by T21, I24 by T21) | | 3.3M wtok: agents sonnet 3.1M; coord opus 159.8k |
| 603df33 | M19 P2 s4d drives above 2 TiB, 4096-byte sectors, behind a hub | M19-P2.md (opus) | sonnet (high) | 0 | 2/2 (I12 by T8/T30, sector size by partition host test and T30) | | 1.6M wtok: agents sonnet 1.4M; coord opus 144.8k |
| 9af0e78 | M19 P2 s5a stick log partition, boot-from-stick harness, USB_STICK_TEST | M19-P2.md (opus) | sonnet (medium) | 0 | 1/1 (I26 by T32) | | 682.0k wtok: agents sonnet 602.8k; coord opus 79.3k |
| 3ec8ee8 | M16 A1 disk kinds, nvme names, read-only reason, flush skip, 16 disks | M16.md (opus) | sonnet (high) | 0 | 2/2 (I1 Disk half by T2, I15 by T1) | | 997.2k wtok: agents sonnet 723.8k; coord opus 273.5k |
| eed52ef | M16 A2 storage start, environment move, storage=, write policy, shutdown hook | M16.md (opus) | sonnet (high) | 0 | 1/1 (I2 by T4) | | 1.1M wtok: agents sonnet 962.0k; coord opus 149.2k |
| c2a80ad | M16 A3 ControllerHardware, PciHardware, test support (PhysicalMemory, ModelDisk, rigs) | M16.md (opus) | sonnet (high) | 0 | - (no invariant yet; ModelDisk power-loss mutation caught) | | 951.2k wtok: agents sonnet 857.0k; coord opus 94.2k |
| be088fe | M16 B1 NVMe registers, SQE/CQE, PRPs, status map, identify parsing | M16.md (opus) | sonnet (high) | 0 | 3/3 (I13 x2 by T5, I11 by T6) | | 845.8k wtok: agents sonnet 688.3k; coord opus 157.4k |
| 5be2ce2 | M16 B2a NVMe queue pair, controller, namespaces, fake controller | M16.md (opus) | sonnet (high) | 0 | 3/3 (I1 by T12, I4 by T8, I6 by T7) | | 2.9M wtok: agents sonnet 2.8M; coord opus 106.8k |
| 5fb5794 | M16 B2b NVMe recovery ladder (CSTS, abort, reset, dead), T23 concurrency | M16.md (opus) | sonnet (high) | 0 | 3/3 (I3 by T9, I10 by T9, I14 by T23) | | 1.7M wtok: agents sonnet 1.5M; coord opus 159.4k |
| 99cb311 | M16 B3 NVMe probe, test=nvme, storage-controller image, NVME_TEST | M16.md (opus) | sonnet (high) | 0 | 1/2 (I16 by T24; I8 not caught in QEMU, covered by host T10) | image built under build/<arch>, shared by nvme and nvme_without_usb running concurrently (fixed 6731359) | 1.7M wtok: agents sonnet 1.5M; coord opus 207.7k |
| 5391e59 | M16 B4 NVMe namespaces, storage-policy case, test=storage-policy, command counters | M16.md (opus) | sonnet (medium) | 0 | 2/2 (I1 by T27, I11 by T25) | | 1.4M wtok: agents sonnet 1.3M; coord opus 105.0k |
| 62fea08 | M16 C1 AHCI registers, FIS, PRD, signatures, ATA identify | M16.md (opus) | sonnet (high) | 0 | 2/2 (I12 by T16, I13 PRD by T15) | | 911.0k wtok: agents sonnet 742.4k; coord opus 168.7k |
| 01f22c8 | M16 C2a AHCI HBA, ports, I/O, flush, policy, standby, fake HBA | M16.md (opus) | sonnet (high) | 0 | 3/3 (I6 by T17, I17 by T21, I1 driver half by T22) | | 2.8M wtok: agents sonnet 2.6M; coord opus 209.5k |
| b251320 | M16 C2b AHCI TFES/COMRESET recovery, dead rules, T20, AHCI T23 | M16.md (opus) | sonnet (high) | 0 | 4/4 (I3 by T20, I10 by T20 x2, I14 by T20/T23) | | 1.5M wtok: agents sonnet 1.4M; coord opus 98.2k |
| f3f3325 | M16 C3 AHCI probe, test=ahci, AHCI_TEST, policy case for both controllers | M16.md (opus) | sonnet (high) | 0 | - | | 1.9M wtok: agents sonnet 1.9M; coord opus 90.1k |
| 0ec06e7 | M16 D1 root= grammar, boot disk, boot-slot names, deferred scans, boot-disk removal | M16.md (opus) | sonnet (high) | 0 | - | | 3.2M wtok: agents sonnet 3.0M; coord opus 160.3k |
| c3a2c2e | M16 D2 timer first, controllers probed and waited for before the root | M16.md (opus) | sonnet (high) | 0 | 3/4 (I21 by T35, I19 by T32, I23 MayWait by T35; I23 call site not caught) | | 1.6M wtok: agents sonnet 1.4M; coord opus 144.2k |
| 0c7b0b7 | M16 D3 DISK_BUS, 4K root image, ROOT_DISK_TEST cases T36-T42, T29 | M16.md (opus) | sonnet (high) | 0 | - | | 1.5M wtok: agents sonnet 1.3M; coord opus 196.5k |
| d6994c3 | M16 E1 docs, roadmap summary, Complete-when check | - | sonnet | 0 | - | | 408.9k wtok: agents sonnet 341.1k; coord opus 67.8k |
| b25283e | Review F1 FAT16 rename keeps source and target (R1-06, R1-07) | review-F1.md (opus) | sonnet (high) | 0 | 3/3 (I1 by T2, I3 by T5, I4 by T4) | | 3.4M wtok: agents opus 293.4k, sonnet 2.8M; coord opus 286.6k |
| 922d2eb | Review F2 FAT16 end marker and linear scans (R1-08, R1-09) | - | sonnet (high) | 0 | - | | 1.1M wtok: agents sonnet 611.9k; coord opus 484.7k |
| ab65465 | Review A1 pin open files for a call (R2-02, R2-03, R5-01) | review-A1.md (opus) | sonnet (high) | 0 | 3/3 (I4 by T9/T10, I5 by T6, I1/I3 by T1/T4/T5) | | 2.8M wtok: agents opus 604.2k, sonnet 1.9M; coord opus 245.4k |
| c2757ae | Review A2 user copies one page per memory-lock hold (R2-01, R3-01) | review-A2.md (opus) | sonnet (high) | 0 | 3/3 after adding T5b (I6 by T2/T5, I1 by T5b, I7 by T4) | | 3.3M wtok: agents opus 504.3k, sonnet 2.3M; coord opus 531.8k |
| 6305e0f | Review A3 signal handler checks, masked user entry, zeroed frames (R3-02, R3-03, R3-08, R3-09) | review-A3.md (opus) | sonnet (high) | 0 | 4/4 (I1 by T1/T2/T5, I6 by T7, I2 by T6) | | 4.6M wtok: agents opus 679.2k, sonnet 3.1M; coord opus 841.7k |
| cf09e59 | Review B1 ext journal keeps a block re-written after its free (R1-01) | review-E1.md (existing) | sonnet (high) | 0 | 3/3 | | 2.8M wtok: agents sonnet 2.6M; coord opus 176.2k |
| 590ea91 | Review B2 ext extent commit keeps mapped blocks after a later failure (R1-03) | - | sonnet (high) | 0 | 2/2 | | 1.5M wtok: agents sonnet 1.3M; coord opus 218.1k |
| 07d9572 | Review B3 ext truncate zeroes the tail only once durable (R1-04) | - | sonnet (high) | 1 | 3/3 | | 2.0M wtok: agents sonnet 1.5M; coord opus 521.4k |
| 60d89f0 | Review B4+B5 ext rename link count, EndStep reserves distinct blocks (R1-05, R1-02) | - | sonnet (high) | 0 | 2/2 | | 1.4M wtok: agents sonnet 1.2M; coord opus 179.3k (B4 and B5 share one worker) |
| 1032d63 | Review C1 scheduler keeps a wake-up posted before the block (R2-07, R3-04, R3-06) | review-C1.md (opus) | sonnet (high) | 0 | 3/3 | | 2.8M wtok: agents opus 880.6k, sonnet 1.5M; coord opus 409.0k |
| 2635631 | Review C2 per-CPU current task in one read, kernel stack slots returned (R3-05, R3-07) | - | sonnet (high) | 0 | 2/2 | | 1.7M wtok: agents sonnet 1.5M; coord opus 239.5k |
| 3e0c32b | Review C3 process pins, joinable threads after pthread_exit, stack growth for buffers (R2-04, R2-05, R2-06) | - | sonnet (high) | 1 | 4/5 | | 6.3M wtok: agents sonnet 5.0M; coord opus 1.2M |
| 9e1f217 | Review D1 mount listed once, rename over mounts, /proc/mounts size (R2-08, R2-09, R2-10) | - | sonnet (high) | 0 | 3/3 | | 5.1M wtok: agents sonnet 4.7M; coord opus 383.6k (D1 and D3 share one worker) |
| f8fa183 | Review D3 virtio queue size, virtio read-only, NVMe disk pointer (R4-05, R4-06, R4-07) | - | sonnet (high) | 0 | 2/3 | | 1.8M wtok: agents sonnet 1.5M; coord opus 339.7k |
| 4dbe0ef | Review D2 USB 3 hot reset, recovery mask, CRCR abort, HID transfer length (R4-01..R4-04) | - | sonnet (high) | 0 | 4/4 | | 2.8M wtok: agents sonnet 2.2M; coord opus 581.7k |
| c407b29 | Review D4 TCP closed-window ACK, probe limit, SYN by state, IPv4 sources, DNS deadline (R5-02..R5-06) | - | sonnet (high) | 0 | 5/5 | | 1.5M wtok: agents sonnet 1.1M; coord opus 416.5k |
| 4467b38 | Review E1 pty slave holds and revoke (R6-01) | review-A1.md (extended) | sonnet (high) | 1 | 2/2 | | 7.0M wtok: agents <synthetic> 0, opus 263.0k, sonnet 1.4M; coord <synthetic> 0, opus 5.3M |
| 1a3c924 | Review E2 ELF segments outside the thread stack regions (R6-02) | - | sonnet (high) | 0 | 2/2 | | 1.2M wtok: agents sonnet 918.1k; coord opus 237.2k |
| 79f71f4 | Review E3 counted st_ino and zeroed entry registers (R6-03, R6-04) | - | sonnet (high) | 0 | 4/6 | | 1.5M wtok: agents sonnet 1.4M; coord opus 185.7k |
| 909f970 | Review E4 TCP sends without waiting for neighbor resolution (R6-05) | - | sonnet (high) | 0 | 2/2 | | 1.5M wtok: agents sonnet 803.8k; coord opus 701.8k |
| A1 | M37 A1 tokens.json, tokens.py, check.py, generated UI tokens, CTest gui.tokens | - | sonnet (high) | 0 | - | | 1.1M wtok: agents sonnet 1.1M; coord opus 11.3k |
| B1 | M37 B1 Graphics::Region, banded canonical form | - | sonnet (high) | 0 | 1/1 (I7 by T3) | GCC Release -Werror false positive in region.cpp (fixed in D1) | 362.3k wtok: agents sonnet 333.0k; coord opus 29.3k |
| B2 | M37 B2 pixel formats, blend rules, Mask, Canvas with clip stack | - | sonnet (high) | 0 | 2/2 (I2 by T4, I4 by T5) | | 1.1M wtok: agents sonnet 1.0M; coord opus 48.0k |
| B3 | M37 B3 rounded rectangles, strokes, pills, lines, corner masks | - | sonnet (high) | 0 | 1/1 (mirror by T7) | | 916.3k wtok: agents sonnet 901.0k; coord opus 15.3k |
| B4 | M37 B4 outlines file, loader, integer renderer, LRU cache | M37.md 1.5 | sonnet (high) | 1 | 4/4 (I8 by T8, winding and stroke width by T9, I9 by T10) | | 3.0M wtok: agents sonnet 2.9M; coord opus 131.8k |
| B5 | M37 B5 shadows, 9-slice, scaled surfaces, canvas text with ellipsis | - | sonnet (high) | 0 | 1/1 (I2 by T13) | | 1.3M wtok: agents sonnet 1.3M; coord opus 36.2k |
| C1 | M37 C1 art sources, outlines.py, fvol.py, outlines.fvo, DrawGlyph | - | sonnet (high) | 0 | 1/1 (I11/I12 by T14) | | 1.8M wtok: agents sonnet 1.7M; coord opus 89.2k |
| C2 | M37 C2 app tiles: full, small, plain, high contrast | - | sonnet (high) | 0 | 1/1 (fold by T16) | | 887.8k wtok: agents sonnet 817.2k; coord opus 70.5k |
| C3 | M37 C3 pointers, SVG subset, DrawPointer, guirender pointer, gui.pointers | - | sonnet (high) | 0 | 1/1 (hotspot by T17) | | 1.3M wtok: agents sonnet 1.2M; coord opus 23.8k |
| C4 | M37 C4 wallpaper and shadows by role | - | sonnet (high) | 0 | 1/1 (cover by T19) | | 899.2k wtok: agents sonnet 876.3k; coord opus 22.9k |
| D1 | M37 D1 DrawCard, uicard, guirender card, PIXELS_TEST | - | sonnet (high) | 0 | 1/1 (accent by T20) | | 3.2M wtok: agents sonnet 3.1M; coord opus 155.5k |
| D2 | M37 D2 docs, roadmap summary, final matrix | - | sonnet | 0 | - | | 863.6k wtok: agents <synthetic> 0, haiku 102.1k, sonnet 197.0k; coord <synthetic> 0, opus 564.6k |
| A1 | M35 A1 back buffer and console grid sized from the bootloader | M35.md | sonnet (high) | 0 | 1/1 (I1 by T1) | | 1.8M wtok: agents sonnet 1.7M; coord opus 152.0k |
| A2 | M35 A2 SCREEN=WxH, harness --screen, SCREEN_SIZE_TEST, cases 100-101 | - | sonnet (high) | 1 | - | | 2.8M wtok: agents opus 146.6k, sonnet 2.0M; coord opus 714.7k |
| B1 | M35 B1 Super modifier, Meta key codes, PS/2 E0 5B/5C | - | sonnet (high) | 0 | - | | 1.2M wtok: agents <synthetic> 0, sonnet 843.0k; coord <synthetic> 0, opus 336.4k |
| b359bc9 | M35 B2 FB_ACQUIRE raw-keys and keep-screen flags | - | sonnet (high) | 0 | 2/2 (I4 by T16, I7 by T17) | | counted in B1's row (same worker) |
| B3 | M35 B3 absolute pointers, EV_ABS, USB_TABLET_TEST | - | sonnet (high) | 0 | 1/1 (I8 by T7) | | 1.4M wtok: agents sonnet 1.2M; coord opus 189.1k |
| C1 | M35 C1 fine monotonic clock, syscall 75, libc sleeps to their deadline | M35.md | sonnet (high) | 1 | 2/2 (I10 by T9, I11 by T10) | | 2.5M wtok: agents sonnet 2.3M; coord opus 211.2k |
| C2 | M35 C2 fbbench, present cost before C3 | - | sonnet | 0 | - | | 552.8k wtok: agents sonnet 432.5k; coord opus 120.3k |
| C3 | M35 C3/C3b span-only present, direct XRGB8888 copy | - | sonnet (high) | 0 | 1/1 (I12 by T11) | | 2.0M wtok: agents sonnet 1.6M; coord opus 406.5k |
| D1 | M35 D1 docs, roadmap summary, Complete-when check | - | sonnet | 0 | - | | 383.9k wtok: agents sonnet 159.6k; coord opus 224.3k |
| m39-A1 | M39 A1 wire library | M39.md | sonnet (high) | 0 | 1/1 (T1) | | 762.8k wtok: agents sonnet 762.8k |
| m39-B1 | M39 B1 scene, `Surface::View` | M39.md | sonnet (high) | 0 | 8/8 (T3, T4) | | 1.2M wtok: agents sonnet 1.2M; coord - |
| m39-B2a | M39 B2a seat, cursor, frame clock, region present | M39.md | sonnet (high) | 0 | 2/2 (T5, T6) | | 2.7M wtok: agents sonnet 2.7M; coord - |
| m39-B2b | M39 B2b compositor program without clients | M39.md | sonnet (high) | 0 | 2/2 (sabotage, T10 and `[stage]`) | | 4.7M wtok: agents sonnet 4.7M; coord - |
| m35d-D1 | M35 D1 ramfb spike | M35-D.md | sonnet (high) | 0 | - | | 850.0k wtok: agents sonnet 850.0k; coord - |
| m35d-D2a | M35 D2a fw_cfg, ramfb, lookup, `screen=` | M35-D.md | sonnet (high) | 1 | 7/7 (T1-T5) | | 2.3M wtok: agents sonnet 2.3M; coord - |
| m35d-D2b | M35 D2b screen, backend, boot | M35-D.md | sonnet (high) | 1 | 4/4 (T6) | | 2.6M wtok: agents sonnet 2.6M; coord - |
| m35d-D2c | M35 D2c harness, cases, numbers, docs | M35-D.md | sonnet | 0 | 1/1 (T8) | | 652.3k wtok: agents haiku 190.1k, sonnet 462.2k; coord - |
| m36-A1 | M36 A1 region list, mapping window, `/proc/<pid>/maps` | M36.md | sonnet (high) | 0 | 1/1 (T1) | | 2.0M wtok: agents sonnet 2.0M; coord - |
| m36-A2 | M36 A2 anonymous `mmap` and `munmap` | M36.md | sonnet (high) | 1 | 2/2 (T3, T4, T5) | | 6.7M wtok: agents sonnet 6.7M; coord - |
| m36-B1 | M36 B1 memory objects | M36.md | sonnet (high) | 1 | 4/4 (T6, T7) | | 4.4M wtok: agents sonnet 4.4M; coord - |
| m36-B2 | M36 B2 shared mappings, exit order, `shmtest` | M36.md | sonnet (high) | 0 | 4/4 (T8, T9, T18) | | 4.5M wtok: agents sonnet 4.5M; coord - |
| m36-C1 | M36 C1 local stream sockets, `socketpair`, `unixtest` | M36.md | sonnet (high) | 0 | 8/9 (T10-T12; I9 by smoke) | | 6.6M wtok: agents sonnet 6.6M; coord - |
| m36-C2 | M36 C2 descriptor passing | M36.md | sonnet (high) | 1 | 4/4 (T13-T15) | | 9.6M wtok: agents sonnet 9.6M; coord - |
| m36-C3 | M36 C3 matrix cases, docs | M36.md | sonnet | 0 | - | | 435.6k wtok: agents sonnet 435.6k; coord - |
| m41-A1a | M41 A1a widget tree, layout, painting | M41.md | sonnet (high) | 0 | 4/4 (T2, ownership, rectangles) | | 2.7M wtok: agents sonnet 2.7M; coord - |
| m41-A1b | M41 A1b events, focus, timers, animation | M41.md | sonnet (high) | 1 | 7/7 (T4-T6) | | 4.7M wtok: agents sonnet 4.7M; coord - |
| m41-A2a | M41 A2a keymap, fonts, text buffer | M41.md | sonnet (high) | 0 | 5/5 (T7-T9) | | 1.9M wtok: agents sonnet 1.9M; coord - |
| m41-A2b | M41 A2b label, text field, clipboard, sheet helper | M41.md | sonnet (high) | 0 | 5/5 (T10) | | 2.9M wtok: agents sonnet 2.9M; coord - |
| m41-A3a | M41 A3a button, badge, views, fade | M41.md | sonnet | 0 | 3/3 (T11) | | 2.7M wtok: agents sonnet 2.7M; coord - |
| m41-A3b | M41 A3b checks, radios, switch, segments, slider, progress | M41.md | sonnet | 0 | 3/3 (T12) | | 3.4M wtok: agents sonnet 3.4M; coord - |
| m41-A4a | M41 A4a scroll view, tabs, list | M41.md | sonnet (high) | 0 | 3/3 (T13) | | 6.2M wtok: agents <synthetic> 0, sonnet 6.2M; coord - |
| m41-A3c | M41 A3c high-contrast states | M41.md | sonnet | 0 | 2/2 | | 937.4k wtok: agents sonnet 937.4k; coord - |
| m41-T21 | M37 T21 the card at 1920x1080 | M37.md | sonnet | 0 | - | | 175.3k wtok: agents sonnet 175.3k; coord - |
| m41-A4b | M41 A4b table, icon grid, text area | M41.md | sonnet (high) | 1 | 6/6 | | 13.3M wtok: agents sonnet 13.3M; coord - |
| m39-B3a | M39 B3a the window server | M39.md | sonnet (high) | 1 | 10/10 (T7-T9) | | 7.5M wtok: agents <synthetic> 0, sonnet 7.5M; coord - |
| m39-K1 | K1 shutdown and stack-slot races | - | sonnet (high) | 1 | 3/3 | | 3.9M wtok: agents sonnet 3.9M; coord - |
| m39-B3b | M39 B3b sockets, client windows | M39.md | sonnet (high) | 1 | 3/3 | | 8.5M wtok: agents sonnet 8.5M; coord - |
| m39-C1 | M39 C1 the client library | M39.md | sonnet (high) | 1 | 4/4 | | 8.4M wtok: agents sonnet 8.4M; coord - |
| m39-C2 | M39 C2 hostile clients | M39.md | sonnet (high) | 1 | 7/7 (T8, T14) | | 14.1M wtok: agents sonnet 14.1M; coord - |
| m41b-A5a | M41 A5a popup surfaces | M41.md | sonnet (high) | 1 | 3/3 | | 8.9M wtok: agents sonnet 8.9M; coord - |
| m41b-A5b | M41 A5b client popups, acknowledge | M41.md | sonnet (high) | 1 | 7/7 (T16, T26) | | 4.5M wtok: agents sonnet 4.5M; coord - |
| text-X1a | X1a the text library | ui-text-accessibility.md | sonnet (high) | 0 | 6/6 | | 5.1M wtok: agents sonnet 5.1M; coord - |
| text-X1b | X1b controls on the text library | ui-text-accessibility.md | sonnet (high) | 0 | 2/2 | | 5.6M wtok: agents sonnet 5.6M; coord - |
| text-Y1 | Y1a and Y1b semantic tree | ui-text-accessibility.md | sonnet (high) | 0 | 3/3 | | 5.9M wtok: agents sonnet 5.9M; coord - |
| m41b-A5c | M41 A5c WindowHost, Application, elements | M41.md | sonnet (high) | 0 | 2/2 (T17) | | 6.1M wtok: agents sonnet 6.1M; coord - |
| m41b-A5d | M41 A5d menus and tooltips | M41.md | sonnet (high) | 1 | 11/13 | | 7.9M wtok: agents sonnet 7.9M; coord - |
| m41b-A5e | M41 A5e dialogs, alerts, toasts | M41.md | sonnet (high) | 0 | 1/1 (T19) | | 3.9M wtok: agents sonnet 3.9M; coord - |
| m41b-A6a | M41 A6a the gallery | M41.md | sonnet (high) | 0 | 6/6 | | 7.7M wtok: agents sonnet 7.7M; coord - |
| m41b-A6b | M41 A6b measurements, docs, review page | M41.md | sonnet | 0 | - | `SHELL` expectation stale after the help was rewrapped, found by the final matrix | 983.8k wtok: agents sonnet 983.8k; coord - |
| m38-A1a | M38 A1a boot animation generator | M38.md | sonnet (high) | 0 | 2/2 | | 843.0k wtok: agents sonnet 843.0k; coord - |
| m38-A1b | M38 A1b boot frame file and parser | M38.md | sonnet (high) | 1 | 4/4 | | 3.5M wtok: agents sonnet 3.5M; coord - |
| m38-A3a | M38 A3a boot painter and player | M38.md | sonnet (high) | 0 | 4/4 | | 2.7M wtok: agents sonnet 2.7M; coord - |
| m38-A2 | M38 A2 boot check in a browser | M38.md | sonnet | 0 | 1/1 | | 664.8k wtok: agents sonnet 664.8k; coord - |
| m38-A3b | M38 A3b kernel splash player | M38.md | sonnet (high) | 0 | 4/4 (2 by experiment) | | 6.5M wtok: agents sonnet 6.5M; coord - |
| m38-A3c | M38 A3c splash tests and harness | M38.md | sonnet (high) | 1 | 4/4 (T7, T8, T13) | | 3.0M wtok: agents sonnet 3.0M; coord - |
| m38-A3d | M38 A3d panic, Esc, switches | M38.md | sonnet (high) | 1 | 10/10 | | 8.5M wtok: agents sonnet 8.5M; coord - |
| m38-A4a | M38 A4a handover to a screen owner | M38.md | sonnet (high) | 1 | 5/6 | | 6.0M wtok: agents sonnet 6.0M; coord - |
| m38-A4b | M38 A4b measurements and docs | M38.md | sonnet | 0 | - | | 1.2M wtok: agents sonnet 1.2M; coord - |
| m38-A4c | M38 A4c splash painter -O2 in Debug | M38.md | sonnet | 0 | - | | 783.4k wtok: agents sonnet 783.4k; coord - |
| m39-K2a | M39 K2a compositor rounding, sleeptest | M39-K2.md | sonnet (high) | 0 | 1/1 (T1) | | 1.7M wtok: agents sonnet 1.7M; coord - |
| m39-K4 | M39 K4 virtio-blk stall | M39.md | sonnet (high) | 0 | 2/2 | | 1.4M wtok: agents sonnet 1.4M; coord - |
| m39-K3 | M39 K3 frame gap from the start | M39-K2.md | sonnet (high) | 0 | 2/2 | | 1.1M wtok: agents sonnet 1.1M; coord - |
| m40-A1a | M40 A1a scene layers and shapes | M40.md | sonnet (high) | 0 | 3/3 | | 3.0M wtok: agents sonnet 3.0M; coord - |
| m40-A1b | M40 A1b and A1c window policy and decorations | M40.md | sonnet (high) | 0 | 5/5 | | 5.3M wtok: agents sonnet 5.3M; coord - |
| m40-A1d | M40 A1d decorated windows, the desk | M40.md | sonnet (high) | 1 | 10/10 | | 23.3M wtok: agents sonnet 23.3M; coord - |
| m40-A1e | M40 A1e window menu and Force Quit | M40.md | sonnet (high) | 1 | 21/22 | | 22.8M wtok: agents sonnet 22.8M; coord - |
| m40-merge | M40 merge of feat/gui, smoke cases adapted | M40.md | sonnet (high) | 0 | - | | 3.6M wtok: agents sonnet 3.6M; coord - |
| m40-A1f | M40 A1f drag cost, -O2 painting, memcpy | M40.md | sonnet (high) | 1 | 5/5 | | 3.2M wtok: agents sonnet 3.2M; coord - |
| m40-A2a | M40 A2a title-bar drag | M40.md | sonnet (high) | 0 | 9/9 | | 2.6M wtok: agents sonnet 2.6M; coord - |
| m40-A2b | M40 A2b resize by handles, configure states | M40.md | sonnet (high) | 1 | 7/7 | client pointer shapes never shown (owner, fixed with A7a) | 19.5M wtok: agents sonnet 19.5M; coord - |
| m40-A3 | M40 A3 snapping | M40.md | sonnet (high) | 0 | 7/7 | | 4.7M wtok: agents sonnet 4.7M; coord - |
| m40-A4a | M40 A4a animation engine, fades, holds | M40.md | sonnet (high) | 0 | 2/2 | | 3.4M wtok: agents sonnet 3.4M; coord - |
| m40-A4b | M40 A4b transitions (tokens in A4a's row) | M40.md | sonnet (high) | 0 | - | | 4.4M wtok: agents sonnet 4.4M (A4a and A4b together 7.8M); coord - |
| m40-A5 | M40 A5 workspaces | M40.md | sonnet (high) | 0 | 4/6 | | 3.1M wtok: agents sonnet 3.1M; coord - |
| m40-A6a | M40 A6a thumbnails | M40.md | sonnet (high) | 1 | 8/8 | | 5.1M wtok: agents sonnet 5.1M; coord - |
| m40-A6b | M40 A6b the switcher | M40.md | sonnet (high) | 0 | 3/3 | | 8.0M wtok: agents sonnet 8.0M; coord - |
| m40-A7a | M40 A7a overview view, client pointer shapes | M40.md | sonnet (high) | 0 | 4/4 | | 9.1M wtok: agents sonnet 9.1M; coord - |
| m40-A7b | M40 A7b overview pointer and keyboard | M40.md | sonnet (high) | 1 | 3/3 | | 8.2M wtok: agents sonnet 8.2M; coord - |
| m40-A7c-1 | M40 A7c-1 robustness part, per-activity stats | M40.md | sonnet (high) | 0 | 4/4 | | 8.9M wtok: agents sonnet 8.9M; coord - |
| m40-A7c-3 | M40 A7c-3 faster fades and overview | M40.md | sonnet (high) | 0 | 3/3 | | 2.3M wtok: agents sonnet 2.3M; coord - |
| m40-A7c-2 | M40 A7c-2 measurements, docs, final matrix, held-pump fix | M40.md | sonnet | 0 | - | robust held check raced the pump (fixed 1679088) | 2.8M wtok: agents sonnet 2.8M; coord - |
| text-X3a | text X3a shaping with pair kerning | text.md | sonnet (high) | 0 | |  | 1.7M wtok: agents sonnet 1.7M; coord - |
| text-X3b | text X3b combining marks and tabular forms | text.md | sonnet (high) | 0 | |  | 721.1k wtok: agents sonnet 721.1k; coord - |
| text-X3c | text X3c wrap/cut and picture-dump hook | text.md | sonnet (high) | 0 | |  | 1.2M wtok: agents sonnet 1.2M; coord - |
| text-X3d | text X3d repin tool | text.md | sonnet (high) | 0 | |  | 1.5M wtok: agents sonnet 1.5M; coord - |
| text-X3e | text X3e kerning matrices and the one re-pin | text.md | sonnet (high) | 0 | | stale gfxcheck smoke pin (fixed 7a4e116) | 1.2M wtok: agents sonnet 1.2M; coord - |
| ui-T1 | ui-testing T1 shared loop order | - | sonnet (high) | 0 | 2/2 | | 1.6M wtok: agents sonnet 1.3M; coord sonnet 268.2k |
| ui-T2 | ui-testing T2 menus and tooltips in the semantic tree | - | sonnet (high) | 0 | - | | 982.3k wtok: agents sonnet 966.2k; coord sonnet 16.1k |
| ui-T3 | ui-testing T3 element paths and positions | - | sonnet (high) | 0 | - | | 750.0k wtok: agents sonnet 732.4k; coord sonnet 17.6k |
| ui-T4 | ui-testing T4 input and waiting | - | sonnet (high) | 0 | - | | 699.5k wtok: agents sonnet 699.5k; coord - |
| ui-T5a | ui-testing T5a tree asserts and golden diffs | - | sonnet (high) | 0 | - | | 427.2k wtok: agents sonnet 427.2k; coord - |
| ui-T5b | ui-testing T5b host twins of ELEMENTS sessions | - | sonnet (high) | 0 | - | | 1.3M wtok: agents sonnet 1.3M; coord sonnet 43.1k |
| ui-T6 | ui-testing T6 pictures | - | sonnet (high) | 0 | - | | 969.5k wtok: agents sonnet 930.8k; coord sonnet 38.7k |
| ui-T7 | ui-testing T7 test ids | - | sonnet (high) | 0 | - | | 639.8k wtok: agents sonnet 590.6k; coord sonnet 49.1k |
| ui-R2 | ui-testing R2 backend-neutral finder | - | sonnet (high) | 0 | 2/2 | | 845.5k wtok: agents sonnet 584.9k; coord sonnet 260.5k |
| ui-C1 | ui-testing C1 clock seam | - | sonnet (high) | 0 | - | | 659.2k wtok: agents sonnet 433.1k; coord sonnet 226.1k |
| ui-C2a-pacer | ui-testing C2a Pacer class | design C0 (opus) | sonnet (high) | 0 | 8/8 | | 338.6k wtok: agents sonnet 304.6k; coord sonnet 34.0k |
| ui-C4a | ui-testing C4a access relay and identifier on the wire (lane) | M42 1.15 (opus, earlier) | sonnet (high) | 1 | 2/2 | | 6.2M wtok: agents sonnet 4.9M; coord sonnet 1.3M |
| ui-C2a | ui-testing C2a compositor time wire, server, client library | C0 (opus) | sonnet (high) | 1 | 2/2 | | 5.3M wtok: agents sonnet 3.8M; coord sonnet 1.5M |
| ui-C2b | ui-testing C2b Round pace and ui time | C0 (opus) | sonnet (high) | 1 | 2/2 | | 3.1M wtok: agents sonnet 2.7M; coord sonnet 483.2k |
| ui-C4b | ui-testing C4b access provider and static tree (lane) | M42 1.15 (opus, earlier) | sonnet (high) | 1 | 2/2 | | 5.2M wtok: agents sonnet 4.2M; coord sonnet 998.1k |
| ui-C3a | ui-testing C3a toolkit on compositor time | C0 (opus) | sonnet (high) | 0 | 1/1 | | 881.1k wtok: agents sonnet 841.5k; coord sonnet 39.6k |
| ui-C3b | ui-testing C3b harness on compositor time | C0 (opus) | sonnet (high) | 0 | 2/2 | | 1.6M wtok: agents sonnet 1.6M; coord - |
| ui-C5a | ui-testing C5a guest uitest program and backend (lane) | - | sonnet (high) | 1 | 2/2 | | 4.3M wtok: agents sonnet 3.7M; coord sonnet 648.6k |
| ui-C5b | ui-testing C5b grants, uitest script/advance, ACCESS_TEST | C0 (opus) | sonnet (high) | 1 | 1/1 | | 4.6M wtok: agents sonnet 3.9M; coord sonnet 625.3k |
| M49-P2a | screenshot program, saver and capture grant | M49 P0 (opus) | sonnet (high) | 0 | 2/2 | | 1.7M wtok: agents sonnet 1.5M; coord sonnet 127.4k |
| M49-P2b | workspace keys | M49 P0 (opus) | sonnet (high) | 0 | - | | 1.8M wtok: agents sonnet 1.5M; coord sonnet 317.8k |
| M49-P2c | folder setting and Show | M49 P0 (opus) | sonnet (high) | 0 | - | | 863.4k wtok: agents sonnet 818.4k; coord sonnet 45.0k |
| M49-P2d | screenshot keys and selection | M49 P0 (opus) | sonnet (high) | 0 | - | | 2.8M wtok: agents haiku 115.9k, sonnet 2.5M; coord sonnet 205.5k |
| M49-P3 | uitest screenshot | M49 P0 (opus) | sonnet (high) | 0 | - | | 979.5k wtok: agents sonnet 859.7k; coord sonnet 119.8k |
| M49-P4a | injection server side | M49 P0 (opus) | sonnet (high) | 1 | 2/2 | | 3.1M wtok: agents sonnet 2.7M; coord sonnet 391.0k |
| M49-P4b | uitest key, click, drag | M49 P0 (opus) | sonnet (high) | 0 | - | | 1.5M wtok: agents sonnet 896.3k; coord sonnet 573.1k |
| TM-A-D1 | /proc counters | M44 1.7 | sonnet (high) | 1 | 2/2 | | 1.7M wtok: agents sonnet |
| TM-A-D2a | tasks model | M44 1.7 | sonnet (high) | 0 | - | | 1.1M wtok: agents sonnet |
| TM-A-D2b | sparkline, tasks app | M44 1.7 | sonnet (high) | 0 | 1/1 | | 2.2M wtok: agents sonnet |
| TM-A-D2c | End Task, Tasks role, Services | M44 1.7 | sonnet (high) | 1 | 3/3 | | 4.2M wtok: agents sonnet (incl. merge and T46) |
| TM-B-B1 | clock calendar | M42 | sonnet (high) | 0 | - | | 1.8M wtok: agents sonnet |
| TM-B-B2 | dock.position | M42 | sonnet (high) | 0 | - | | 1.5M wtok: agents sonnet |
| TM-C-F1a | SetFullscreen, layer | M44 1.8 | sonnet (high) | 0 | 2/2 | | 2.0M wtok: agents sonnet |
| TM-C-F1b | windowed Display | M44 1.8 | sonnet (high) | 0 | 1/1 | | 1.4M wtok: agents sonnet |
| TM-C-F1c | games registry, smoke | M44 1.8 | sonnet (high) | 0 | - | | 1.9M wtok: agents sonnet |
