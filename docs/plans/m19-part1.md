# M19 Part 1: foreign filesystems (plan)

Goal (owner): the T480 reads a FAT32 or exFAT USB stick, or an old drive, in Files. Branch `feat/m19-foreign-fs`. Milestone text: `docs/milestones/M19.md`; mounting through the desktop: `docs/design/removable-mount.md`.

## Shape

- Each filesystem is a `FeatherDisk::FilesystemType` in `src/fs/core/` (self-contained, no kernel headers), registered in the kernel's `Kinds` table (`src/kernel/filesystem/drivers.cpp`). Probing, `/proc/partitions`' type word, `mount -t <type>`, the desktop's Mount button and Files' volume rows then work unchanged.
- Read-only first. A read-only driver refuses `MountOptions{.read_only = false}` with `Error::ReadOnly`; the kernel's `OpenForMount` then mounts it read-only, so `mount` without `-o ro` and the desktop both succeed and writes give `EROFS`.
- Untrusted input: every on-disk number is bounds-checked against the geometry before use, every walk (cluster chains, directory runs, B-trees, runs lists) has a fixed cap, and a bad value gives `Error::Corrupt`, never a hang or an out-of-bounds read.
- Rights: mounting stays behind the kernel's `Mount` right (`mount` from a console needs `sudo`); the desktop mounts for the session user as today.
- Tests: host Catch2 suites in `src/fs/core/tests/` over images a small builder in the tests writes (no external library). Images made by `mformat`/`mkfs.vfat`/`newfs_msdos`/`mkfs.exfat`/`mkntfs` are an extra suite only when the tool is installed, like the FAT16 mtools tests. Corruption tests flip fields of a good image (FAT entries, sizes, sequence numbers, truncation) and require an error or a bounded result. One QEMU case per filesystem on both architectures.

## Steps

| # | Step | Size | Tests |
|---|------|------|-------|
| 0 | This plan | S | - |
| 1 | FAT32 read-only (`fat32`): BPB, active FAT, cluster chains, 8.3 and VFAT long names (UTF-16 to UTF-8, 255 characters), times, FSInfo free count; MBR types 0x0B/0x0C | M | host: long names, deep trees, fragmented chains, corrupted FAT, loops, truncated images, 4096-byte sectors; QEMU 420/421 `fat32` on a USB drive (400 was taken) |
| 2 | exFAT read-only (`exfat`): boot region checksum, allocation bitmap, up-case table, file/stream/name entry sets, `NoFatChain` contiguous files, entry-set checksums; MBR type 0x07 probed by OEM name | M | host builder; corrupted sets, bad checksums, `ValidDataLength` < size (zeros past it); QEMU 422/423 `exfat` on a USB drive |
| 3 | Files and desktop polish: volume kind for FAT32/exFAT in Files (`host_files.cpp` `KindOfType`), label shown, read-only badge | S | apps/shell UI case |
| 4 | NTFS read-only (`ntfs`): boot sector, `$MFT` with update sequence fixups, attribute lists, resident and non-resident `$DATA` run lists, `$INDEX_ROOT`/`$INDEX_ALLOCATION` B+ trees, `$UpCase`; compressed, encrypted and sparse-beyond-reason files refused per file | L | host builder for a minimal volume; `mkntfs` suite when installed; QEMU case |
| 5 | Write support for FAT32 (allocation through FSInfo, both FATs, long names, dirty bit) | L | crash tests like FAT16's; fsck.fat on images |
| 6 | Write support for exFAT (bitmap, entry-set checksums, `VolumeDirty`) | L | as 5 with fsck.exfat when installed |

Write support is only for FAT32 and exFAT; NTFS stays read-only. APFS, btrfs and XFS stay ideas (`docs/deferred.md`).

As built, step 2: the main boot region is used, else the backup at sector 12; the entry sets with a bad checksum or an out-of-range stream are left out of listings (a node of one gives `Corrupt`); a name over 255 bytes of UTF-8 is not listed. Node IDs pack the cluster and index of the file entry, so they stay stable only while the volume is unchanged (read-only). Builders: `tests/exfat_image.cpp` (host) and `BuildExFat` in `tools/create_usb_disks.py` (QEMU), both byte by byte.

## Risks

- Parsing untrusted disks in the kernel: a missed bound is a kernel read out of bounds. Mitigation: geometry checked once at mount, every index checked against it, fuzz-style host tests that mutate fields of good images.
- Large volumes: walking a 2 TB FAT for free space or a long chain to an offset is slow. Mitigation: FSInfo's free count when sane, a per-volume chain position hint for sequential reads.
- 4096-byte-sector drives: the sector size comes from the device; the BPB must agree.
- Desktop stalls: a slow stick stalls `desktop`'s loop during mount (known, `removable-mount.md`).

## Owner decisions

1. Mount point: decided (owner, 2026-12-15): `/media/<label>`, with a suffix such as `-2` on a duplicate; an unlabelled volume falls back to the disk name.
2. Case: decided (owner): case-insensitive; lookups ignore ASCII case (exFAT: its up-case table), listings show the stored case.
3. Unix modes: decided (owner): none are stored; files `0444`, directories `0555` while read-only (`0644`/`0755` once writable), owner from the desktop's `owner=` mount option, the FAT read-only/hidden/system bits ignored.
4. Short names with bytes above 0x7F (OEM code page): decided (owner): `_`, since the code page is unknown; long names are exact.
5. NTFS compression, encryption (EFS) and alternate data streams: proposed skipped, such files fail with `EOPNOTSUPP`-like errors and are listed; reparse points (links, OneDrive placeholders) listed as files that cannot be read.
6. Timestamps: FAT stores local time with no zone. Proposed: read as UTC (as Linux with no `tz=` option); exFAT and NTFS carry UTC.
7. Whether a volume whose dirty bit is set mounts read-only with a notice once writes exist (as FAT16 today) - proposed yes.
