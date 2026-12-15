# Mounting removable disks through `desktop` (M51.1, sec S7-4)

Security design 5.10, I11, I14, I16, I21; tests T26 and T30. The pure plan and judge are `session/removable.{h,cpp}` (As built S7-4 in `docs/design/security.md`); this note adds the wire op, the executor and the buttons.

## Threat

The caller is any program of the session; the volume is a stick someone else wrote. Both are untrusted. The stick's label, names, owners, modes, device nodes and links must not reach a path `desktop` builds, a privilege, or a device. `desktop` runs as uid 0 with `Mount`, so it must act only on a whole request it judged itself, never on text the caller or the disk supplied beyond one disk name that the kernel lists.

## Wire

`SessionOp::Removable` (5), alone on its connection: `{uint32 action; char disk[16]}`, `action` one of `RemovableMount`, `RemovableUnmount`, `RemovableEject`; `disk` NUL-terminated and `ValidDiskName` (else the stream is bad). No path, type, label, flag or owner travels. The answer is the usual `Result`: `Started` when done, `Refused` for a caller that may not ask or a disk that is not a removable one the kernel lists, `Failed` (new, 7) with the errno in `process_low` for a syscall that failed.

## Who

Credentials are the kernel's, taken at accept by `SO_PEERCRED_FEATHER` (never the request): `JudgeMountRequest` needs `Power`, the real uid equal to the session's user (not 0, not `0xFFFFFFFF`), no view (`CredentialConfined`). A set-id start (`CredentialSetId`) loses the connection with no answer. A session of uid 0 gets no mount (consoles use `sudo mount`).

## Executor (`ExecuteRemovable`, over a `RemovableHost`)

1. Re-read `/proc/partitions` at the request. The disk line of the name (eject) or the disk line before the partition's line (mount, unmount) must say `removable` and not `ejected`; the partition's type is the kernel's fourth word, `-` refused. The type never comes from the caller.
2. Mount: `PlanMount` (target `/media/<disk>`, `MS_NOEXEC`, `owner=<session uid>`, never `MS_SETUID`). `/media` and `/media/<disk>` are made `0755` by uid 0 if missing, and then `lstat` must show a real directory (not a link) owned by uid 0, so nothing a user made is mounted over. A target already in `/proc/mounts` is `EBUSY`. Every node then belongs to the user with fixed modes, set-id bits and device nodes count for nothing, and links are not followed by the kernel's mount rules (T4 20, 21; S3b-5 18).
3. Unmount: only `/media/<disk>` whose `/proc/mounts` source is `<disk>`; then the empty directory is removed.
4. Eject: the kernel's `eject` on the whole disk, which refuses a busy one.

The calls are synchronous in `desktop`'s loop, as `EndSession`'s are; a mount takes milliseconds after the stick is enumerated, but a slow or failing stick (or an eject's flush) stalls `desktop`'s loop for as long as the kernel takes. Known and accepted for now; a worker thread would remove it.

`/media` and `/media/<disk>` must also have no group or other write bit (`mode & 022`). An eject is refused while any volume of the disk is mounted anywhere but its own `/media/<volume>`, so it never takes a mount an administrator made.

## Buttons

Settings' Disks pane: Mount on an unmounted partition of a removable disk, Unmount on one mounted at `/media/<disk>`; Eject stays. Files: an unmounted volume of a removable disk is a row with Mount; the eject button unmounts by the same op when the program lacks `Mount`. Each asks `desktop`; a refusal shows the reason.

## Tests

Unit: wire validation, the server's judge and disconnect, the executor's refusals (fixed disk, ejected disk, unknown name, type `-`, a link or user-owned `/media/<disk>`, mounted target, unmount of a point from another source). Smoke T26 (`SESSION_PART=mount`): an ext4 stick labelled `../etc` (a `04755` uid 0 program, a character device, a `0600` uid 0 file, links to `/etc/shadow` and `../../etc/shadow`) mounted by a uid 1000 client with `Power` lands at `/media/sda1`, every node is uid 1000, the program does not run, the device does not open as one, the links do not reach `/etc/shadow`, `/etc` is unchanged; T30's refusals: no `Power`, uid 1001, a set-id start.

## As built (M51.1)

As designed. Files shows an unmounted volume as "<name> (not mounted)" with a Plus button (clicking the row, or Enter on it, mounts it too; moving the keyboard selection onto it does not); Settings' Eject asks `desktop` before the administrator's dialog. The smoke (`sessiontest`'s `mounttest` command, matrix 510/511) passes on both arches, but its set-id case does not start set-id: the root volume does not honour the copy's `04755`, so mounttest prints a note and the set-id disconnect is covered by unit tests only. FAT16 sticks are covered by unit tests only.

## As built (M19, labels)

Owner's change: a volume mounts at `/media/<label>`. The kernel reads the label (FAT32: the root directory's volume ID entry, else the boot sector's; ext and FAT16 report none) and prints it as the last word of the partition's `/proc/partitions` line, with bytes up to space, DEL and `\` as `\ooo`. `PlanMount` decodes it and falls back to the disk name when the label is empty, longer than 32 bytes, starts with `.`, holds `/` or a control byte, or is not valid UTF-8, so T26's `../etc` stick still lands at `/media/sda1`. A point that `/proc/mounts` already lists gets `-2`, `-3`, ... up to `-99`, then the mount is refused. Unmount, eject, Settings and Files find a volume's mount by its source in `/proc/mounts` (points decoded) instead of assuming `/media/<disk>`; any single plain component under `/media` counts as the desktop's, so eject also unmounts a volume of the disk mounted at another disk's `/media` name. Files' unmounted row shows the label and opens the mount it finds after mounting.
