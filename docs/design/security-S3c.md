# Security S3c: setuid programs (design)

Step S3c of `docs/plans/rights.md`; `docs/design/security.md` (5.2, 5.9, D2, D4, D14, I1, I3, I5, I23, I24, T1, T5, T7, T9b, T20) is the parent. Lines checked at `f05192c`. Paths are below `src/kernel/` unless named otherwise. Written by an Opus design pass; the open questions at the end are the owner's. S3c is also reviewed line by line on `opus` against 5.9's table.

**Needs merged first:** S2b-2 (`MountSetuid`; it does not exist yet), S3b-2 to S3b-5 (`ProgramFile::Open` takes a `Caller` and checks `Want::Execute` and `noexec`; the requested directory is checked before the open), S3a-2 (`AccessGroup` by the real uid, `real_root`), S3a-5 (`sectest`, `security.py`).

## 1. What is settled

**1. One node, one hold.** `ProgramFile::Open` (`files.cpp:3027`) keeps, under the one `VolumeHold` that opens the file and after `AddUse`, a `Security::ProgramNode`: mode (type bits included), owner and group from `VFS::StatOpen(handle)` (`vfs.cpp:981`, the node, not the path), and `set_id_volume`. That flag is true for the initramfs driver and for an ext mount whose `MountSetuid` flag is set. It is read under the same hold: S2b-2 must change the flag only under the child's volume lock, as `Remount` does (S3b 1.5). Nothing in `Spawn` looks the path up again. Writers stay out until the destructor (`AddUse(false)`, `files.cpp:196-215`). The initramfs has no writers.

**2. The bits are decided in `security/derive.*`, pure.** `WithBits` takes the credentials `Derive` gave (the "would-be child"), the node and whether the spawner chose ids or rights. It returns the new object and one `reset` flag. Every reset of 5.9's table follows that one flag. Nothing else in `process.cpp` decides about the bits.

**3. `CredentialSetId` already exists** (`syscall_abi.h:142`). It is carried by `FieldsOf`, `ToProcessCredentials`, `ToPeerCredentials` and `ProgramFlags` (`process_arguments.cpp:123`), and cleared by `Derive` with a new identity (`derive.cpp:126`). S3c-1 makes `WithBits` its only setter. Tests pin that `ChangeUserIds`, `ChangeGroupIds`, `Restrict` and `DeriveForSpawn` keep it.

**4. The working directory is judged by `Derive`'s object, never by `WithBits`'.** S3b-5 checks a requested directory before the open. The apply after the link (`process.cpp:4941-4951`) uses the same pre-bits snapshot (`checked`). A setuid child holds its bits only in the linked record.

**5. A missing descriptor 0 to 2 is `/dev/null`, filled by `Files`.** A new `Files::InheritSetId` does the following under `table_lock` and then without it:
- inherits below `min(bound, 3)`;
- sets the limits to `DefaultDescriptorLimit` 256 and `MaximumDescriptorLimit` 1024;
- opens `/dev/null` read-write as `KernelCaller` for each slot of 0 to 2 that is empty, close-on-exec or a framebuffer (not `Inheritable`, `files.cpp:500`). The lowest free slot is the missing one, since 0 to 2 are filled in order.

Any failure returns its error. `Spawn` then runs `CloseAll` and `RemoveProcess` and returns `NoResources`. The program never ran.

**6. The resets come after the link, from the linked iteration's `reset`.** 5.2 allows this: until `CreateTask` nothing of the child runs. The environment buffer keeps the caller's text until the loop ends and is replaced afterwards, so a retry that changes the decision (1.7) cannot leave a stale environment in either direction.

**7. A retry re-derives and re-applies the bits to the same node.** When the parent's credentials changed before the link (`process.cpp:4845-4850`), `DeriveChild` runs again and `WithBits` runs again on the kept `ProgramNode`. There is no second lookup. If the new `checked` object's ids or groups differ from those the open was checked with, see question 2.

**8. Children 16 needs nothing:** `child_limit` is set to the default for every child (`process.cpp:4882`). **Umask:** `file_mask = 022` when `reset`, overriding a `SpawnWith` `set_file_mask`.

**9. The initramfs** reports owner 0 and group 0 for every entry, whatever uid the archive has. `ReportedMode` (`initramfs.cpp:67-76`) keeps `04000` today. S3c-2 makes it keep `02000` too (question 6), so the rule is one. The mode still comes only from type `0` entries (S2b-1's bsdtar note).

**10. Signals and terminals.** `MaySignal` already judges a target by `Owner` of its three uids (`signal_rule.cpp:8-11`). S3a-2 makes `AccessGroup` use the real uid. S3c-2 changes neither rule. It adds T7 and T9b cases whose subjects are made by `WithBits`, and it runs the mutation of the other uid.

## 2. Signatures

**S3c-1**, `security/derive.{h,cpp}`, `tests/unit/kernel/security/{derive,set_id}_tests.cpp`:
```cpp
namespace FeatherOS::Security {
struct ProgramNode { uint32_t mode; uint32_t owner; uint32_t group; bool set_id_volume; };
struct SetIdResult { Derived derived; bool reset; };
// All of 5.9's conditions: S_IFREG, set_id_volume, 04000 or (02000 and 0010),
// child.rights has RightElevate, child.view == nullptr, !chosen.
bool BitsCount(const Credentials& child, const ProgramNode& node, bool chosen);
// Not counted: Share(child), reset false. Counted: effective and saved uid = owner (04000),
// gid = group (02000); real ids and groups kept; permitted = RightsAll if child.user != 0 and
// the new user is 0, else child.permitted & ~(Service|Identity) (see question 1);
// base = child.rights; reset = real_user != user || real_group != group;
// flags |= CredentialSetId when reset. Error: SyscallErrorNoMemory.
SetIdResult WithBits(const Credentials& child, const ProgramNode& node, bool chosen);
}
```
`chosen` = `options && (choice.set_identity || choice.set_rights)`; S4 adds the view. The flag decides, not the result: a `SpawnWith` that names the parent's own ids still chose.

**S3c-2**, `files.{h,cpp}`, `process.cpp`, `signals.*`, `filesystem/initramfs.cpp`, `process_arguments.*`:
```cpp
class ProgramFile {                                  // files.h:335
    uint64_t Open(const Caller& caller, const char* path);   // S3b-5's form
    const Security::ProgramNode& Program() const;    // valid after Open returned 0
};
// Inherit below min(bound, 3), reset limits, /dev/null at missing 0..2. 0 or an error.
uint64_t InheritSetId(Table* child, const Table* parent, uint32_t bound);
bool VFS::HonoursSetId(const FileHandle&);           // under the handle's volume hold
constexpr char SetIdEnvironment[] = "PATH=/bin:/sbin:/system";   // process_arguments.h
```
`Signals::Reset` (`signals.cpp:30`) is used as it is.

## 3. Order in `Process::Spawn` (before and after the link)

1. Shutdown shortcut, buffers, arguments and the caller's environment, as today (`4718-4747`).
2. Under `process_lock`: the parent's snapshot and directory (`4753-4771`).
3. `DeriveChild`, giving `checked`. A refusal touches no disk.
4. S3b-5: a requested directory checked with `Want::Search` as `checked`. `EACCES` means no file is opened.
5. `file.Open(Caller{checked, mask}, path)`: walk, `Want::Execute`, `noexec`, then under one hold open, `AddUse`, `StatOpen` and `HonoursSetId`. The hold ends, then `Pause("program.opened")`.
6. `ELF::Parse` from the handle.
7. `WithBits(*checked, file.Program(), chosen)`, giving `child` and `reset`.
8. Allocate the record. Loop under `process_lock`:
   - On a changed parent: re-take the snapshot, then steps 3 and 7 again with the same node.
   - Otherwise: `file_mask` = `reset ? 022 : …`, `set_id_flags = child->flags`, `LinkLocked(process, child)`, and keep `reset`.
9. After the link, outside locks:
   - The directory is applied as `checked`.
   - Descriptors: `reset ? InheritSetId : Inherit`.
   - `AcquireTerminal` for a leader.
   - Signals: `reset ? Reset : Inherit`.
   - If `reset`: `CopyEnvironment(SetIdEnvironment)`.
   - `arguments.flags = ProgramFlags(set_id_flags)`, then load.
10. The `ProgramFile` destructor drops the use after the load (`3012-3025`).

## 4. Invariants

- **K1 (I5).** The mode, owner, group and volume flag the bits are judged by, and the bytes loaded, belong to the one node `ProgramFile::Open` opened, read under its one hold, with no writer from that hold to the load.
- **K2 (I1, I4).** The record is linked only with the object `WithBits` returned in the linking iteration. No credential change of the child happens after `LinkLocked`.
- **K3 (I23).** `reset` and the linked credentials come from the same `WithBits` call. When `reset` is true, the environment is `SetIdEnvironment` and the signal mask is empty with every disposition default. Descriptors 3 and up are gone, and 0 to 2 are the caller's or `/dev/null`. The limits are 256/1024, the umask `022`, and the child limit 16. If `/dev/null` cannot be had, no program runs.
- **K4.** The bits count only when `BitsCount` holds. Otherwise `WithBits` shares `child` unchanged.
- **K5 (I1).** `permitted` grows only when the effective uid goes from not 0 to 0. `base` is always the spawner's `rights`.
- **K6.** The directory search and the execute check are made with `Derive`'s object, never with `WithBits'`.
- **K7 (I24).** Terminals judge a setuid child by its real uid, signals by `Owner`. Peer credentials carry `CredentialSetId`.
- **K8.** No lock is added. `WithBits` and `InheritSetId` run with no spinlock held (I19).

## 5. Lock order

Unchanged. `process_lock` is never held across steps 3 to 7 or step 9. The one volume hold of step 5 ends before the pause hook. `InheritSetId` takes `table_lock`, and drops it for the `/dev/null` walk (a normal `Files::Open`).

## 6. Edge cases

| Case | Result |
|---|---|
| uid 0 starts a `04755` file of uid 0 | `reset` false; rights per question 1 |
| A setuid-root child (real 1000) starts another | Bits change no id; `reset` true (the ids differ); `permitted` not `RightsAll` |
| 1000 starts a `04755` file of 1000 | No reset, no new flag |
| A plain child of a setuid process | `Spawn` passes on the flag; nothing is reset |
| A `02755` file whose group lacks `x` (`02745`) | The gid is not changed |
| `SpawnLimitDescriptors` 1 with the bits | 0 kept, 1 and 2 are `/dev/null` |
| A caller with `ulimit -n 3`, umask 0, `SIG_IGN` everywhere, all signals blocked | Child at 256/1024, `022`, defaults, mask empty |
| A chmod, a rename over the file, or a write open after the open | Bits and bytes of the opened node; the write open is `EBUSY` |
| Remount dropping `MountSetuid` during the spawn | Seen or not, never half (one hold) |
| A parent restricted during the spawn | Re-derived; `WithBits` again on the same node |

## 7. Tests

**T1, S3c-1** (`derive_tests.cpp`, `set_id_tests.cpp`):
1. `BitsCount` over each condition alone.
2. `WithBits` tables: became 0; already 0 with real 1000; already 0 with real 0; 1000 to 1001; gid with and without `0010`.
3. Reset by difference, not by change.
4. The flag is kept by `ChangeIds`, `Restrict` and `DeriveForSpawn`, and cleared by a new identity.
5. T1's 100 000 random sequences of `WithBits`, `ChangeIds`, `SpawnWith` and `Restrict`, against the three-uid model, including `Restrict` between two `ChangeIds`.
6. After `seteuid(getuid())`, `Restrict` and `seteuid(0)`, the cut rights stay cut.

**T5 second point, T7, T9b, S3c-2** (host):
7. **T5's second point on the host.** `filesystem_tests.cpp` (it already builds `mke2fs` images) mounts an ext2 image with `MountSetuid` and holds a `04755` file of uid 0. As uid 1000, the test runs `ProgramFile::Open`. At `"program.opened"` a second thread chmods the bits away and back, renames another file over the path, and tries a write open (`EBUSY`). The test then applies `WithBits(child, file.Program(), false)` and reads the whole file with `ReadAt`. The result has the opened node's bits, owner and bytes. The test runs under TSan too.
8. A static grep test: in `process.cpp`, nothing in `Spawn` names `Stat`, `StatPath` or `VFS::` for the program path. The mode comes only from `Program()`.
9. `InheritSetId`: 0 to 2 present, some missing, close-on-exec, bound 1, and no `/dev` mounted (error, table left for `CloseAll`).
10. The initramfs: `02000` and `04000` are kept, and owner and group are 0 for an archive entry of uid 1000.
11. T7: a `WithBits` child of 1000 is refused by 1000, also after `seteuid(getuid())`; `SIGCONT` in the session works. T9b: an effective 0 with real 1000 reading another session's terminal gets `EIO`.

**T20, S3c-3** (QEMU, `settest`, `sectest.cpp`, `security.py`):
12. The caller of T20 (0 to 2 closed, 9 open, every signal ignored and blocked, `ulimit -n 3`, umask 0, 32 variables). `settest` prints ids, rights, environment, descriptors, mask, dispositions, limits, umask and `issetugid`.
13. Copies on the root, FAT16, `/tmp`, a squashed ext2 and a plain ext2; a caller without `Elevate`; `SpawnWith` with rights. Each runs as the caller.
14. `maps` and `kill` of a setuid child are `EPERM`; another session's pty at 0 gives `EIO`; an unsearchable directory makes no process; `settest` started by `settest` is reset, and a plain child of it has `issetugid`.
15. `/dev/null` not to be had: the spawn fails (question 4).
16. Smoke `SECURITY SHELL`, then the full matrix. **Verify first:** `settest` stripped fits vda6 (8 MiB).

**Mutations** (each must fail the named test, then be reverted; at most three per task):
- S3c-1: no `Elevate` test (1, 5); an effective 0 taken as "became 0" (2); reset by change instead of by difference (3).
- S3c-2: the mode taken from a second lookup, a `VFS::Stat(path)` after the hold in `ProgramFile::Open` (7); the terminal rule using the effective uid (11).
- S3c-3: the mount's flag ignored (13); the environment not reset (12); the directory checked with `WithBits'` object (14).

## 8. Where security.md and the plan are wrong about the code

- **5.2 "`process.cpp:4376-4377`, 4384-4406":** now the link is at 4909 and the rest at 4941-4982.
- **5.9 "`files.cpp:2833-2871`":** now 3027-3066. Mode and owner are not read there today; `StatOpen` exists for it.
- **5.9 "limits ... children 16":** this is already never inherited (4882).
- **5.9 directory "checked ... before any bits":** today it is checked only after the link (4941). S3b-5 moves the check, and the apply must use `checked` (1.4).
- **Plan S3c-1 "`CredentialSetId`":** the flag and its carriers exist (1.3). Only the setter is new.
- **Plan S3c-2 "`AccessGroup` ... by the real uid":** this is S3a-2's design (`real_root`). S3c-2 only tests it.
- **Plan S3c "MountSetuid":** this is in S2b-2, which is not done.

## Owner decisions (2026-12-04)

1. Rights when the bits change no id: **unchanged** (`Share`; option b). `WithBits`'s `permitted` rule in 2 follows: only an effective uid going from not 0 to 0 grants `RightsAll`; otherwise the child's rights stay as `Derive` gave them.
2. A retry whose ids differ: **start over from the open, three times at most, then `EAGAIN`**.
3. The bits without any execute bit (`04644`): **an execute bit is required**, as on Linux; `BitsCount` needs `04000` with `0100`, or `02000` with `0010`.
4. T20 without `/dev/null`: **host test only** (test 9).
5. S3c-3's mutations: **three** as listed in 7; T20's assertions cover the rest.
6. `02000` on the initramfs: **kept** (one rule with `04000`).

## 9. Questions for the owner (all answered above)

1. **Rights when the bits change no effective uid to 0.** Read literally, 5.9 gives uid 0 starting a `04755` program of uid 0 (`sudo` by root) a `permitted` without `Identity` and `Service`, so root's `sudo -u` cannot change user. Options: (a) literal; (b) when the bits change no id, the child's rights are unchanged (`Share`); (c) drop the two only when the real uid is not 0. Recommended: (b).
2. **A retry whose ids differ.** If another thread's `setuid` changes the spawner's ids between the open and the link, the execute and search checks were made as the old ids. Options: start over from the open (bounded, then `EAGAIN`); refuse with `EAGAIN`; re-check only the execute bit on the kept node. Recommended: start over, three times at most.
3. **The bits without any execute bit** (`04644`, run by uid 0, which D4 lets execute). Count them as 5.9 says, or require one `x` bit as Linux does?
4. **How T20 makes `/dev/null` impossible to have.** Unmount `/dev` in `sectest` (if not busy), or keep that case host-only (test 9)?
5. **S3c-3's mutations.** The plan asks one per reset and per condition (about 12 runs). This design keeps three and covers the rest by T20's assertions. Run all 12?
6. **`02000` on the initramfs.** None of ours is setgid (5.9). Keep `02000` for one rule, or keep only `04000` as today?

## As built (S3c-3)

`sectest t20` (`CheckT20`) and `src/user/settest.cpp`. `settest` is 146776 bytes stripped, which fits vda6 (8 MiB). `sectest` copies it as uid 0 with `04755` (owner 0) to vda6 mounted with `MountSetuid`, and runs it through a user-1000 caller (`sectest child t20 <variant> <path>`) that closed 0 to 2, holds 9, ignores and blocks every signal it can, has `ulimit -n 3`, umask 0 and 32 variables, and passes its environment explicitly (a raw `Spawn` with no block gives an empty one). `settest` writes its ids, rights, environment, descriptors, signals, limits, umask and `issetugid` to `/tmp/settest.out`, which `sectest` checks. On the `MountSetuid` ext2: a plain caller is reset (ids 1000,0,0, rights all, `PATH` only, 0 to 2 on `/dev/null`, mask and dispositions clear, limits 256/1024, umask 022); a caller without `Elevate` and a `SpawnWith` with rights run as the caller; `settest` by `settest` is reset again with rights minus `Service` and `Identity`, and a plain child of it has `issetugid`; the caller's `kill` of it is `EPERM`; a spawn into an unsearchable directory is `EACCES` and makes no process, while the same spawn into `/tmp` runs reset; after `setuid(getuid())` the rights are the caller's and `seteuid(0)` is `EPERM`; after `Restrict` and `seteuid(0)` the cut rights stay cut. The same vda6 copy mounted plainly or squashed (`owner=1000`), and copies on the root, FAT16 (the bits may be refused there), and `/tmp`, run as the caller. The nested copy is started by a `settest` made dirty first (umask 0, ignored signals and a full mask, descriptor 9, soft limit 3, 31 variables), and its report goes through the full reset check, so it proves each reset and not inheritance. The restrict variant also checks ids `1000,0,0`, which proves `seteuid(0)`. FAT16 reports `0755` and cannot store the bit, so its copy is a no-op for elevation and only proves it runs as the caller. Mutations caught by T20: `HonoursSetId` ignoring the mount's flag (plain ext2, `ids`), the environment not reset (`env`), the requested directory searched as the credentials after the bits instead of before them (`a directory the caller cannot search`).

Accepted limits, not covered: a view (S4), another session's pty at descriptor 0 giving `EIO` (T9b, host), `/proc/<pid>/maps` (not implemented, I17 later), no `/dev/null` to be had (host test 9), a kill by a uid 0 process after `seteuid(1000)`.
