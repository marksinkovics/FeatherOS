# A rename that never replaces (design)

Written 2026-12-11 for the U3 copy engine (`docs/design/files-copy.md`, C3, C5, O4). Owner's decision of the same day: add a rename that refuses to replace an existing name, now. Nothing is built.

## Scope

`renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE)`: moves `from` to `to` as `rename` does, but fails with `EEXIST` and changes nothing when any entry answers to `to`. The U3 job renames its temporary item (`.featheros-copy-<pid>-<n>`) to the final name with it, so the moment between C5's `lstat` and the `rename` (O4) can no longer replace another program's file or empty folder.

Not here: `RENAME_EXCHANGE`, `RENAME_WHITEOUT`, directory descriptors other than `AT_FDCWD`, a no-replace flag in the filesystem core (`src/fs/core`), `mv -n`.

## What exists

- **ABI.** `SyscallNumber::Rename = 45`, `(from, to) -> 0` (`src/user/syscall_abi.h:59`). The dispatcher passes two of the three argument registers (`src/kernel/syscall.cpp:241`). `User::Rename` calls `Syscall(number, from, to)`, whose third argument defaults to 0 (`src/user/syscall.h:11`, `:187`), so every caller already sends 0 there, on both architectures (`rdx`, `x2`). The rights table has `Handler(SyscallNumber::Rename)` (`src/kernel/security/rights.cpp:79`).
- **Kernel.** `RenameSyscall` (`src/kernel/process.cpp:3721`) copies both paths and calls `Files::Rename` (`src/kernel/files.cpp:3292`). That function walks both paths with `Authorized::EnterPair(RemoveFrom, Lookup)`. On one volume, `EnterPair` returns **holding that volume's lock** (`files.cpp:756-789`), and the hold lasts until the function returns. So `Exists(from)`, the rights checks, the target's `VFS::Stat`, and `VFS::Rename` all run in one hold. `VFS::Rename` takes the same lock again through `Use`. The lock is recursive per task (`vfs.cpp:82-90`, `:155-170`), and the driver's `Rename` runs inside the hold.
- **Precedent.** `Open` with `OpenExclusive` decides `EEXIST` the same way: `exclusive && Exists(path)` under the `Authorized` hold (`files.cpp:1840`, about line 1875; `syscall_abi.h:296`, "decided under the volume's lock"). `Exists` is `VFS::Stat`, which follows no link (`vfs.h:241`).
- **Drivers that rename.** The only writable ones are these three:
  - **ext2, ext3, ext4.** `CoreDriver::Rename` (`core_driver.cpp:786`) calls `Ext2Filesystem::Rename` (`ext/namespace.cpp:1139`). It is one journal transaction on ext3/4, and the add-before-remove order of `namespace.cpp:14-27` on ext2.
  - **FAT16.** `Fat16Filesystem::Rename` (`fat/fat16.cpp:1921`). Its name lookup ignores case.
  - **tmpfs.** `Tmpfs::Rename` (`tmpfs.cpp:417`), under `tmpfs_lock` (`drivers.cpp:39`).

  Each mount's `Driver::VolumeLock()` is one `Sync::VolumeMutex` for the whole volume. There is no lock per directory. FeatherDisk has no lock of its own: the kernel serializes its callers, and the host tools (`fscli`, tests) run one thread. `/proc`, `/dev` and `/system` do not rename. They answer `EROFS` through `IsReadOnly`, or fail in `Driver::Rename` (`filesystem.cpp:154`).
- **Other filesystems.** No FAT32, exFAT, NTFS or APFS driver exists (`docs/limits.md`: USB drives carry FAT16 or ext). A future driver gets this flag without any change, because the check is above the drivers (D2).
- **libc.** It has `rename` only (`src/libc/stdio.cpp:764`), and no `renameat`. The `*at` forms take only `AT_FDCWD` or an absolute path (`FromWorkingDirectory`, `src/libc/unistd.cpp:30`; `linkat` at `:335`).
- **Rights.** S3b's rename rule is `EnterPair(RemoveFrom, Lookup)`. Then `to` needs `CreateIn`, plus `RemoveFrom` if something is there. A folder moved to a new parent needs `Write` on that folder (`security-S3b.md`, table row "Rename"). Security I6: the call acts on the checked path, under the same hold. Security I12: every syscall number has one table entry.

## Size and risk

The change is small. It touches the syscall ABI, which CLAUDE.md lists as risky. No filesystem write path changes: no driver, no FeatherDisk code, no on-disk format. The check sits in `Files::Rename` and works for all five drivers at once, under the lock that already guards them.

A no-replace flag inside each driver would be large and risky. That version changes the FeatherDisk `Rename` virtual, ext's journalled `RenameNode` and its split retry, FAT16, tmpfs and the kernel's `Driver` interface, and each of them needs its own tests. It is not needed, because no two changes to one volume's names can interleave (I2). If the owner wants it anyway (D2), the smallest safe part of it is ext2/3/4, FAT16 and tmpfs, which are every driver that exists.

## Decisions

- **R1. One flag on syscall 45, not a new number.** `Rename(from, to, flags)`. `RenameNoReplace = 1U << 0` goes in `syscall_abi.h`, with Linux's value. Old callers already pass 0, so their behaviour does not change. A bit other than `RenameNoReplace` gives `SyscallErrorInvalidArgument` before any walk. The number, the rights entry and the dispatch slot stay the same (security I12).
- **R2. The check is in `Files::Rename`, under the `EnterPair` hold.** It works as `OpenExclusive` does. If `to` is not on the source's volume, the call fails with `EXDEV` before anything is taken. Otherwise one hold covers the check, the driver's lookup and its write.
- **R3. "Exists" means any entry that answers to `to`.** That includes a file, a folder (even an empty one, which plain `rename` would replace), and a link, dangling or not. It also includes another name of the source's node, the source's own path, and on FAT16 a spelling of the name in another case. `Exists` is `VFS::Stat` on the physical path, which follows no link in the last component and uses each driver's own lookup, so it answers as the driver's `Rename` would.
- **R4. Order of the checks.** The existing order stays, with two changes:
  1. Under the flag, `Also(Want::RemoveFrom, true)` on `to` is skipped. Nothing at `to` is ever removed: a target that is present gets `EEXIST` below.
  2. The new check `if (no_replace && Exists(to)) return SyscallErrorExists;` goes after the `EXDEV` test and before `IsWithin`. A `Pause("rename.checked")` follows it for the race test.

  The resulting order is: `EINVAL` (flags), the walks (`ENOENT`, `EACCES`, `ELOOP`), `ENOENT` (source), `EACCES` (`CreateIn` on `to`'s folder), the moved folder's `Write`, `EBUSY` (dot names), `EROFS`, `EBUSY` (mount points), `EXDEV`, **`EEXIST`**, `EINVAL` (a folder into itself), `EBUSY` (open source). `rename_noreplace(a, a)` is therefore `EEXIST`, as on Linux.
- **R5. libc.** `stdio.h` declares `RENAME_NOREPLACE (1 << 0)`, `renameat(int, const char*, int, const char*)` and `renameat2(int, const char*, int, const char*, unsigned int)`, with Linux's names and signatures. Both are implemented in `unistd.cpp` next to `linkat`, so they can share `FromWorkingDirectory`. `rename` is `renameat2(AT_FDCWD, from, AT_FDCWD, to, 0)` in effect, and its code is unchanged. Other flag bits give `EINVAL`.
- **R6. No error for "this driver cannot".** Every driver that can rename supports the flag. A filesystem that cannot rename at all keeps today's error (`EROFS` or `EIO`). Neither `ENOTSUP` nor an `EINVAL` for a driver is used. `RENAME_EXCHANGE` and `RENAME_WHITEOUT` give `EINVAL`, as an unknown bit does.
- **R7. Crash behaviour is the driver's.** A rename to a new name replaces nothing in any driver:
  - **ext3 and ext4.** The rename is one transaction.
  - **ext2.** A crash can leave both names, and e2fsck fixes the count.
  - **FAT16.** A crash can leave both names on one cluster chain (`docs/limits.md`, the screenshot row).

  No crash can lose a file that some other program made under `to`.

## Interactions

- **U3 (files-copy.md).** C5 keeps its `lstat` loop to pick a name, and the final step becomes `renameat2(..., RENAME_NOREPLACE)`. `EEXIST` means "taken since the look": the job tries the next candidate. I1's gap (O4) closes. The temporary file must be closed before the rename, because an open source is `EBUSY`. `HostFiles` (`apps/files/host_files.cpp`) needs a host form of the call: `renamex_np(from, to, RENAME_EXCL)` on macOS, `renameat2` on Linux, or a fake in tests. These are the U3 worker's files. After a crash on FAT16, removing a leftover temporary name by hand can free clusters that the final name also uses (R7). That is unchanged by this design, and O8 already says no sweep runs.
- **Trash.** `Trash::Put` (`desktop/trash/trash.cpp:462`) moves the item to `items/<chosen>` with plain `rename`, after it reserves the info name with `O_EXCL`. Restore's fallback for FAT16 and folders (`trash.cpp:546-559`) runs `stat`, then `rename`, and already treats `Error::Exists` as "next candidate". Both have the same gap as O4, and both close it if `SystemFiles::Rename` takes the flag. That is a later, separate step (D7). Nothing in the trash changes behaviour without it.
- **Sticky folders and rights.** `CreateIn` on `to`'s folder and `RemoveFrom` on `from`'s are checked as today (security I6). The sticky rule for a replaced target does not apply, because the flag never replaces. A target owned by someone else in `/tmp` gives `EEXIST`, not `EPERM`. That tells the caller nothing that `lstat` does not, since the walk already required search on that folder (security I8). uid 0 gets the same answer (security I20 holds: flags 0 are unchanged).

## Invariants

- **I1.** With `RenameNoReplace`, the call never removes, replaces or changes the node that any entry answering to `to` named when the hold was taken. If such an entry exists, the result is `EEXIST` and nothing on the volume changes.
- **I2.** The existence check and the driver's rename run in one hold of the volume's lock, the one `EnterPair` takes. Every change to a volume's names takes that lock (`VFS::Use`), and a volume is mounted at one point at most (`docs/limits.md`). So no create, link, rename or `O_EXCL` open on that volume falls between the check and the write.
- **I3.** With flags 0, every result is the same as today. The existing rename tests (`CheckReplacementRules`, libctest `CheckRenameIn`, kernel tests) pass unchanged.
- **I4.** An unknown flag bit is `EINVAL` before any path is walked, and nothing changes.
- **I5.** The syscall keeps its number and rights entry. The rights checks of S3b run, on the checked paths, before `EEXIST`, except the target's `RemoveFrom`, which no longer applies.

## Tests

The host unit tests use the tag `[rename-noreplace]`.

- **T1.** `syscall_tests.cpp`, the dispatch test. `Rename` passes `arguments[2]` to the handler. The recorder for `.rename` becomes a three-argument one.
- **T2.** `filesystem_tests.cpp`, a new `CheckNoReplaceRules(base, links, hard_links)` run in the same sections as `CheckReplacementRules`: ext4, ext3 and ext2 (mke2fs images), FAT16 (the test image) and tmpfs. Each section checks these cases, and in each failure case both names keep their bytes and kinds:
  - An absent target: a file, a folder and a link move, the source is gone, and the bytes are kept.
  - A target that is a file, an empty folder, a dangling link (links), another name of the source (hard links), or the source's own path gives `EEXIST`.
  - On FAT16, a target that is the existing name in another case gives `EEXIST`.
  - A target that is open gives `EEXIST`, not `EBUSY`.
  - Flags `2` and `1 | 4` give `EINVAL`.
  - A folder moved into itself, with the target absent, gives `EINVAL`.
  - `/mnt` to `/tmp` gives `EXDEV`.
- **T3.** `access_enforcement_tests.cpp`, as uid 1000:
  - A sticky folder with uid 1001's file at `to` gives `EEXIST`. Plain `rename` gives today's error there.
  - With no write on `to`'s folder, the result is `EACCES`, even with the name present.
  - With no search on `to`'s folder, the result is `EACCES`.
  - A move into a free name in a writable folder succeeds.
- **T4.** `concurrency_tests.cpp` `[concurrency]`, the race:
  1. Thread A runs a no-replace rename of `a` to `final` and parks at `"rename.checked"` (the pause hook, as `ParkInOpen` does).
  2. Thread B runs `Open(final, OpenCreate | OpenExclusive)`. The test waits until B reports `"enter.walked"`, then 20 ms more.
  3. The test releases A and joins both threads.
  4. Expected: A returns 0, B returns `EEXIST`, and `final` holds A's bytes.

  The test runs on the ext4 image and on tmpfs, and under `unit-test-tsan`. A second form uses two no-replace renamers. Expected: one gets 0, the other `EEXIST`, and the loser's source is still there.
- **T5.** libctest, in the guest. `CheckRenameNoReplaceIn(base)` runs on `/home/libc-rename-n` (ext4) and `/tmp/libc-rename-n`:
  - `renameat2` with `RENAME_NOREPLACE` moves a file to a free name.
  - It gives `EEXIST` onto a file, an empty folder and a dangling link, and both names stay as they were.
  - Flags `2` give `EINVAL`.
  - `renameat` with `AT_FDCWD` replaces, as `rename` does.
  - A relative path with a directory other than `AT_FDCWD` fails as in `linkat`.

  `LIBCTEST_CHECKS` in `tools/smoke/cases/shell/programs.py` grows by the number of new checks, on both architectures.
- **T6 (optional, D8).** libctest, a guest race. Two forked children do 50 rounds. In each round, each child makes its own file and renames it onto `race-<n>` with no-replace. The parent checks that each round has exactly one 0 and one `EEXIST`, and that the loser's file still exists. This catches a broken I2 only by chance. T4 is the deterministic test.
- **T7.** Smoke: the `SHELL` mode on both architectures, which runs libctest.

No new crash tests are needed. The driver's rename to a new name is the same call as today, and `ext_rename_crash_tests.cpp` covers replacing renames.

## Mutations

- **M1. The existence check is skipped** (the flag is read and then ignored). Expected: caught by T2 (`EEXIST` cases on every driver) and T5.
- **M2. The check runs outside the lock.** The mutation does `Exists(to)` and `Pause("rename.checked")` on the walked path before `EnterPair` takes the hold, and removes the check under it. Expected: caught by T4. In the mutation, B creates `final` while A is parked, and A then replaces it: B gets 0, not `EEXIST`, and B's file is gone.

## Steps

1. **ABI and kernel**:
   - Files: `src/user/syscall_abi.h` (flag and comment on 45), `src/user/syscall.h` (`Rename(from, to, flags = 0)`), `src/kernel/syscall.h`, `src/kernel/syscall.cpp`, `src/kernel/process.cpp`, `src/kernel/files.h`, `src/kernel/files.cpp` (R1, R2, R4, `Pause`), `tests/unit/kernel/syscall/syscall_tests.cpp` (T1), `tests/unit/kernel/filesystem/filesystem_tests.cpp` (T2).
   - Tests: `./build.sh unit-test`, then `build/unit-tests-ninja/featheros_unit_tests "[rename-noreplace]"` and the existing `"*rename*"` cases.
2. **Rights and the race**:
   - Files: `tests/unit/kernel/filesystem/access_enforcement_tests.cpp` (T3), `tests/unit/kernel/filesystem/concurrency_tests.cpp` (T4). Mutations M1 and M2, in a scratch copy.
   - Tests: `featheros_unit_tests "[rename-noreplace]"`, `./build.sh unit-test-tsan`.
3. **libc and guest**:
   - Files: `src/libc/include/stdio.h`, `src/libc/unistd.cpp` (R5), `src/user/libctest.cpp` (T5, and T6 if D8), `tools/smoke/cases/shell/programs.py` (the counts).
   - Tests: `KERNEL_TESTS=ON ./build.sh --arch x86_64 build` and the same for `aarch64`, `bash tools/quality.sh check`, `tools/check.sh --arch x86_64 --modes "SHELL"`. The stage end runs `--arch both`. The change is to the kernel and libc, so the matrix is the coordinator's at the part end.
4. **Docs** (the docs worker): `docs/posix.md` (the Files bullet: `renameat`, `renameat2`, only `RENAME_NOREPLACE`, only `AT_FDCWD` or absolute paths), `docs/development/userspace.md` (row 45: the flags argument, `EEXIST` under the volume's lock), `docs/limits.md` (`renameat2`: `RENAME_EXCHANGE` and `RENAME_WHITEOUT` are `EINVAL`), the `stdio.h` comment, and `docs/design/files-copy.md` C5, I1 and O4 (the U3 worker). If O4 put a row in `docs/deferred.md`, the docs worker removes it.
5. **Trash (D7, later)**: `desktop/trash/system_files.{h,cpp}`, `trash.cpp` and `tests/unit/user/desktop/trash_tests.cpp`. Put and the restore fallback use the flag, and `Error::Exists` moves to the next candidate.

## To verify before building

- That no kernel path changes a volume's names outside `VFS::Use` or `Held`. Check with `grep -n "driver->\(Create\|Rename\|Link\|MakeDirectory\|SymbolicLink\|Remove\)" src/kernel`: every hit should be inside a `Use`.
- That `VFS::Stat` on FAT16 finds a name in another case (C5 says so). If it does not, T2's FAT16 case fails and R3 needs the driver's lookup.
- That `syscall_tests.cpp`'s `AllHandlers` has a three-argument recorder to reuse (`RecordSeekFrom` is one).

## Open decisions for the owner

- **D1. The ABI.** Option (a) adds a flags argument to `Rename` 45. Option (b) adds a new syscall 93, `RenameWith(from, to, flags)`, with its own rights entry, handler and dispatch line. Recommended: (a). Callers already pass 0, it is three fewer kernel edits, and I12 is untouched. *You would notice:* nothing; `rename` behaves as before.
- **D2. Where the check lives.** Option (a) puts it in `Files::Rename` under the volume hold, for all drivers. Option (b) adds a flag to every driver and to FeatherDisk's `Rename`. Option (c) does both. Recommended: (a). It is atomic today for ext2/3/4, FAT16 and tmpfs (I2), and it is small. (b) is the large and risky version, and only helps a multi-threaded user of FeatherDisk, which does not exist.
- **D3. The libc name.** Option (a) is Linux's `renameat2` with `RENAME_NOREPLACE`, plus `renameat`. Option (b) is a FeatherOS `rename_noreplace(from, to)` in `featheros.h`. Recommended: (a). Ported code finds it, and the Linux host build of `HostFiles` uses the same call.
- **D4. A target that is the source itself** (the same path, another hard link, or on FAT16 another case of the same name). Option (a) gives `EEXIST`. Option (b) succeeds and does nothing, as plain `rename` does. Recommended: (a). It matches Linux for the same path and for hard links, and it needs no special case. *You would notice:* nothing in Files; U3's temporary names never alias a final name.
- **D5. A target in a sticky folder owned by someone else.** Option (a) gives `EEXIST`, because the target's `RemoveFrom` check is skipped under the flag. Option (b) gives plain `rename`'s `EPERM` or `EACCES`. Recommended: (a). Nothing is removed, and U3 can read `EEXIST` as "try the next name" in `/tmp` too.
- **D6. A target of `.` or `..`.** Option (a) keeps `EBUSY`, as today. Option (b) gives `EEXIST`, as Linux does with the flag. Recommended: (a). It keeps the existing order, and no caller depends on it.
- **D7. The trash.** Option (a) adopts the flag in `Trash::Put` and the restore fallback, as a separate later step (step 5). Option (b) leaves the trash as it is. Recommended: (a), after U3. The trash has the same gap, and the change is about 10 lines and a fake.
- **D8. The guest race test T6.** Option (a) includes it, with 50 rounds. Option (b) relies on the host race T4 only. Recommended: (b). T4 is deterministic and runs under TSan, while T6 adds smoke time and only catches by chance.

### Owner decisions (2026-12-11)

D1 flags argument on syscall 45; D2 the check in `Files::Rename` under the volume lock; D3 `renameat2` and `renameat`; D4 `EEXIST` when the target is the source itself; D5 `EEXIST` for another user's file in a sticky folder; D6 keep `EBUSY` for `.` and `..`.

D7 differs from the recommendation: the trash's `Put` and the restore fallback adopt the flag in this change. D8 differs: add a guest race test (two renamers in QEMU, both architectures) besides the host test.
