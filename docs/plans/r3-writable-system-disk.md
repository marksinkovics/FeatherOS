# R3: a writable system disk for the toolchain

**Status:** 2026-12-18. R3 done (R3a to R3d); the toolchain itself is L1. Track R3 of `docs/plans/on-device-dev.md`. Sizes S, M, L as there.

## Problem

The tools do not fit where programs live today.

| Where | Limit | Toolchain need |
|---|---|---|
| Initramfs `/system` | read-only USTAR module in RAM, loaded by Limine | lld 54 MB, clang 82 MB, later `swift-frontend` 171 MiB, plus a sysroot (headers, libraries, startup objects) |
| RAM root (no disk, the laptop stick) | tmpfs: 128 entries and 4 MiB for `/tmp`, `/etc` and the root together (`src/kernel/filesystem/tmpfs.h`) | compiler output and temporary files of several MB each |
| Test disk root `vda1` | 127 MiB ext4, full of the user programs (about 75 MB in Debug) | about 300 MB of tools |
| Real NVMe or AHCI disk | mounted read-only unless `storage=rw` | a place to write objects and updates |

## Checked limits

- **Font and outline files, 4 MiB** (`FontView::MaximumFileSize`, `Outlines::MaximumFileSize`): the shipped fonts are 0.27 to 0.42 MB. A toolchain never reads them. No change.
- **ELF loading** streams through a read callback (`src/kernel/elf/elf_loader.h`), so an 82 MB binary needs no buffer. The image is populated eagerly, so each run costs its full size in frames; the per-spawn page limit of `feat/on-device-prep` covers it.
- **ext4 files:** no per-file limit that matters (ext2 revision 0 is capped at 2 GiB; ext4 is not). A volume mounted read-write is bounded by the disk.
- **Page cache:** at most a quarter of free frames, never below the 1/32-of-RAM watermark, write-through. A 300 MB toolchain is read through it. It speeds repeat reads only, and does not need a change.
- **Disk throughput:** NVMe and AHCI do one command in flight and 128 KiB transfers. A read of 82 MB is about 650 commands. Acceptable; measure in L1.
- **`/tmp` is 4 MiB and 128 entries.** A clang `-c` of a toolkit source can write more than that. Decision: leave tmpfs alone (it lives in kernel heap RAM) and point `TMPDIR` at a directory on the writable volume.
- **Open disk files:** 1024 system-wide, 256 per non-root user. A link of many objects is below that.

No code change is needed for the disk itself. Every limit found is either already raised on `feat/on-device-prep` or avoided by putting temporary files on the volume.

## Design

One extra volume, `FEATHERTOOLS`, ext4, mounted read-write at `/opt` (decision O1: `/opt` or `/usr`).

```
/opt/bin        lld, clang, llvm-ar, llvm-mc, later swift-frontend
/opt/lib        LLVM and C++ runtime libraries
/opt/sysroot    FeatherOS headers, libc, libcxx, startup objects, linker script (the H2 SDK)
/opt/work       tmp/ (TMPDIR), build output; owned by the user who builds
```

- **QEMU:** a second disk `build/<arch>/toolchain.img`, attached as an NVMe disk (`nvme0n1`, writable by default in QEMU, both architectures), created by `tools/create_toolchain_disk.py`: a GPT with one ext4 partition (`nvme0n1p1`) built with `mke2fs -d` from a staging directory. The virtio-blk driver handles one device per architecture and the kernel mounts partitions only, so a second virtio disk or a bare filesystem does not work. Default size 1 GiB, sparse. Reproducible: fixed UUID, hash seed and file times. Built only on request (`TOOLCHAIN_DISK=ON`) because the LLVM and Swift builds are slow and live in `deps/`.
- **Laptop stick:** a third GPT partition on the USB stick (ext4, 2 GiB), added by `tools/make_usb_stick.sh`. A USB disk is writable; only NVMe and AHCI default to read-only. An internal NVMe needs `storage=rw` and is not used.
- **Mounting:** `init` mounts the volume at `/opt` by partition name, `mount -t ext4 nvme0n1p1 /opt` (`sda3` on the stick), from a line in `init.conf` that is skipped when the disk is absent. A boot option `toolchain=<disk>` names it. The disk numbers are not stable across machines, so the mount step looks for the ext4 label `FEATHERTOOLS` among the volumes the storage worker opened. This needs a label lookup that does not exist yet (S). A RAM root has no `/opt`, so `init` creates the mount point on tmpfs first.
- **Rights:** the tools run in a confined view: `view=/opt:rx,/opt/work:rwx,/tmp:rwx`. A process that links with more than 64 MiB needs the Identity right for its page limit (R1). Compiling as an unprivileged user needs the right granted to a `build` role. Decision O2.
- **Updating:**
  - From the host: write a new `toolchain.img`, or `dd` the stick's partition.
  - On the device: copy a file next to the old one and `rename` over it. Rename onto an existing ext4 file is atomic, and a running binary keeps its frames, so replacing a running tool is safe.
  - Later, with D7 (TLS and HTTP), fetch the tree from a pinned URL.
  - A version file `/opt/VERSION` carries the build's commit; a mismatch with `/etc/changes.txt` is printed by the build tool, not enforced.
- **Failure:** a missing or damaged volume leaves `/opt` empty. Nothing else depends on it. An unclean unmount mounts it read-only; `fsck` on the host repairs it, as for the root.

## Steps

| Step | Content | Size |
|---|---|---|
| R3a (done) | `tools/create_toolchain_disk.py`, a second NVMe disk on both architectures, the `TOOLCHAIN_TEST` smoke case (matrix 602) that mounts it, runs a program from `/opt/bin` and writes to `/opt/work`. The `TOOLCHAIN_DISK` build switch for a real toolchain waits until there are tools to put on it | S |
| R3b (done) | `LABEL=` sources (ext labels are now read), `mount -s`, the `init.conf` line; no `toolchain=` option and no `/opt` creation: a mount point needs only its parent | S |
| R3c (done) | `TOOLS_MIB` third partition in `make_usb_stick.sh`, case 601; opt-in, not 2 GiB by default; init's new `later` policy and `mount -w` mount a stick that appears after boot | M |
| R3d (done) | Docs: `docs/development/storage.md`, `docs/limits.md`, `docs/hardware.md` | S |

L1 then copies lld in as a file and links a program. It does not need R3 first if the tools are copied to the root disk by hand, but the root has 127 MiB and no room for clang.

## Decisions for the owner

- **O1:** `/opt` or `/usr` for the tools?
- **O2:** who may build: only uid 0, or a `build` role with the Identity right?
- **O3:** stick partition 2 GiB, or the whole remaining stick?
- **O4:** keep tools out of the initramfs for good (recommended), or also ship a small clang there for rescue?

## Decisions taken (revisit if they stop fitting)

Owner decisions O1 to O4 were not answered; these defaults apply until the owner says otherwise.

| Decision | Chosen | Why | Revisit when |
|---|---|---|---|
| O1 mount point | `/opt` | keeps the tools apart from `/usr` that the base system may grow | a package layout is designed |
| O2 who builds | uid 0 only | the Identity right (page limits above 64 MiB) is not grantable to a role yet | a `build` role exists |
| O3 stick partition | 2 GiB | enough for lld and clang, leaves the stick's free space | `swift-frontend` (171 MiB plus sysroot) lands |
| O4 initramfs | tools stay out | the module is RAM-resident and loaded by Limine | a rescue compiler is wanted |
| QEMU second disk | NVMe, GPT with one ext4 partition | virtio-blk driver has one global instance per architecture; the kernel mounts partitions only | virtio-blk gets multiple devices |
| `/tmp` | stays 4 MiB; `TMPDIR` on the volume | tmpfs lives in kernel heap RAM | tmpfs gets a disk backing |
| R2 | deferred | read-into-heap is fast enough (see below) | an input no longer fits in RAM |
| Stick tools partition | opt-in `TOOLS_MIB`, default 0; mounted by init's `later` line (owner, 2026-12-18) | a 2 GiB default makes every stick image 2 GiB; USB storage appears after init's `once` lines | the stick carries real tools |
| `TOOLCHAIN_DISK` switch | not added in R3a | no real tools to ship yet; the smoke case builds its own image | L1 puts lld on the disk |
| Matrix | not run for R3a | owner said no matrix while on-device work is open; case 600 passed alone on both architectures | end of R3 |

## Not covered

Swift's own sysroot and `swift-frontend` module files (L4) and writing the kernel image back to the stick (D6). A disk image of the SDK built on the device is D5.

## R2 measurement

Reading every `/bin` file into heap buffers in QEMU x86-64 TCG (111 MB Debug, 67 MB Release): Release 2.9 s cold, 1.4 s warm, about 49 MB/s. lld's inputs would take about 1 s, clang's 82 MB about 1.7 s. `mmap` populates eagerly, so a file-backed map costs the same frames. R2 (file-backed private read-only `mmap`, `mprotect` without exec) can wait. aarch64 not measured.
