# Security S3b: enforcement of files (design)

Step S3b of `docs/plans/rights.md`; `docs/design/security.md` (5.3, D4, I6 to I8, T2, T4, T5) is the parent. Lines checked at `dd7b64d`. Paths are below `src/kernel/` unless named otherwise. Written by an Opus design pass; the open questions at the end are the owner's.

## 1. What is settled

**1. The count is 19 functions and 21 walks, not 17 and 19.** `ChangeMode` and `ChangeOwner` came in S2a. The functions are: `StatPath` (`Stat` and `LinkStat`, `files.cpp:1010`), `Open` (1176), `Remove` (2191), `ReadDirectory` (2233), `CheckDirectory` (2271), `ChangeDirectory` (2287), `Mount` (2316), `Unmount` (2347), `Remount` (2384), `MakeDirectory` (2422), `RemoveDirectory` (2444), `Rename` (2484, two walks), `ReadLink` (2596), `SymbolicLink` (2623), `Link` (2649, two walks), `ChangeMode` (2698), `ChangeOwner` (2753), `ResolvePath` (2809) and `ProgramFile::Open` (3027). `Eject` walks nothing. Four of them hold no volume lock today: `ReadDirectory`, `ResolvePath`, `Mount` and `Unmount`.

**2. `StatChain` has no buffer: it gives each node to a check object.** A path of 1024 bytes has up to 512 components. 513 `FileInfo`s of 88 bytes are about 45 KiB, nearly three 16 KiB kernel stacks. Even a 12-byte record per node is 6 KiB, which would be allocated and zeroed on every `stat`. The rule needs no more than the node in hand, the one before it, and whether the end was reached. So the driver calls `ChainCheck::Node` for each node, in order, under the volume lock. The check stops the walk at the first refusal and keeps only the last two `ChainNode`s (24 bytes) on the stack. The default `Driver::StatChain` builds its prefixes in a heap `PathText`, like `ParentExists` (`files.cpp:632`), and calls `Stat` for each one.

**3. The walker asks a gate, which `Files` implements.** `VFS::ResolvePath` has one caller, `Resolved::Walk` (`files.cpp:613`). It takes a `WalkGate&` that is never null; the kernel's gate is `Authorized` with `Security::Kernel`. The gate is asked at the two places the walk leaves a directory behind:
- **A link** (`FlushLinks`, `path_walk.cpp:169`). The gate is asked right after `FirstLink`, before the room test at line 184, so `ENAMETOOLONG` cannot show that a link exists behind a refused directory. The gate replaces `Expand`'s `ReadLink` (line 203). Under one hold of the link's volume lock it checks the chain, applies the link rules, and reads the target. Checking the owner and then reading under a second hold would let T21's swap of `/tmp/x` through.
- **`..`** (`LeaveDirectory`, line 151). The gate replaces the `IsDirectory`/`Stat` pair at lines 157-160. It checks the chain under its own hold and returns `NotDirectory` or `NotFound` itself. Nothing is read from the directory being left, so one hold that ends before the walk goes on is enough.

Before either, the outer mounts of the prefix are checked as 5.3's step 3 describes, outermost first, one lock at a time.

**4. Two-path calls (`Rename`, `Link`).** Both walks finish before any lock.
- **Same volume:** one hold of that volume's lock, then both chains under it, `from` first.
- **Two volumes:** each chain is checked under its own hold, one after the other, and no hold is kept. The existing tests then run as they do today (`files.cpp:2507-2525`, `2670-2683`) and end in `EXDEV`. No driver is changed. The error order of today (`ENOENT`, `EBUSY`, `EROFS`, then `EXDEV`) stays, with `EACCES` coming before all of them.

**5. `Mount`, `Unmount`, `Remount`.** The namespace lock is held from before the walk to the end, as today (`files.cpp:2322`, `2353`, `2390`). So no mount appears or goes in between. Only modes can change, which is 5.3's step-3 argument.
- The point is checked with `Want::Search` through the volume that holds its parent directories. That hold ends before `VFS::Mount` or `VFS::Unmount`, because those take `mount_lock` and the child's volume lock (`Detach`).
- `Remount` then takes `VolumeHold(point)` on the child, as today (line 2403). There is never a second volume lock.
- A missing point for `Mount`, which `ParentExists` accepts, is checked as `Want::Lookup` on its parent.

**6. `ReadDirectory` gets a hold, and the mounted child is stated after it.** `VFS::ReadDirectory` takes a child mount's lock for a mount point's entry (`vfs.cpp:1139-1146`). Under the parent's hold that would be two volume locks (`VolumeLockViolation`). Without a hold, a user who can write the parent can rename an unreadable directory over the one just checked and list it. So `VFS::ReadDirectory` splits:
- `ReadDirectoryHeld` fills the entry and returns the child driver instead of stating it.
- `Files` stats the child's root after the hold ends, for the node number only.

**7. Cost per `ReadDirectory` index.** Each call already does 1 walk, `Resolve` (depth lookups) and `index + 1` entry reads (`core_driver.cpp:754-771`). It adds one `StatChain`: depth lookups plus depth `GetAttributes`, from the cache when warm. It adds no allocation; the `PathWalk` is already on the heap. Listing n entries stays O(n²) entry reads plus O(n·depth) more lookups. At depth 8 and 100 entries that is 800 lookups against about 5050 entry reads. No cache across calls: one would break I6.

**8. Cost per walk.** A walk with no links and no `..` asks the gate nothing; its cost moves to the final chain, one per call. Each link (at most 40) and each `..` adds outer-mount holds and one chain of the prefix. The worst case is 1024 bytes of `../a` under a deep prefix: about 200 chains of about 200 lookups, 40 000 lookups from the cache. That is accepted; the walk keeps no checked state, so nothing goes stale.

**9. `Want` and the "also" checks.** `Enter` checks view and search on the chain and then one want. `Also(want)` checks more under the same hold, from the two kept nodes, with no driver call. `Open` needs this: whether it wants `Read`, `Write` or `CreateIn` depends on what the chain found.

**10. View.** `View` is only declared (`security/credentials.h:26`); S4 defines it. `ViewAllows(nullptr, ...)` is true. Any non-null view before S4 is refused (closed), and a test pins that.

## 2. Signatures

**S3b-1.** `security/access.{h,cpp}` (pure), `filesystem/filesystem.{h,cpp}`, `core_driver.{h,cpp}`, `drivers.cpp`, `tests/unit/kernel/security/access_tests.cpp`.
```cpp
namespace FeatherOS::Security {
struct ChainNode { uint32_t mode; uint32_t owner; uint32_t group; };   // mode with type bits
enum Bits : uint32_t { MayRead = 4, MayWrite = 2, MayExecute = 1 };
bool MayAccess(const Credentials&, const ChainNode&, uint32_t bits);   // D4: uid 0 passes all
bool InGroup(const Credentials&, uint32_t group);                       // effective or supplementary
bool MayRemoveEntry(const Credentials&, const ChainNode& directory, const ChainNode& entry);  // sticky
bool MayFollowLink(const Credentials&, const ChainNode& directory, const ChainNode& link);    // uid 0 too
bool MayOpenCreateExisting(const Credentials&, const ChainNode& directory, const ChainNode& file);
bool MayLinkHard(const Credentials&, const ChainNode& file);
bool ViewAllows(const View*, const char* physical, uint32_t view_bits);   // null: true; else false until S4
}
namespace FeatherOS::Filesystem {
class ChainCheck { public: virtual bool Node(const Security::ChainNode& node, bool last) = 0; };  // false: stop
enum class ChainEnd : uint8_t { Whole, Missing, NotDirectory, Stopped, Failed };
// The volume's root ("" path), then each component of path in order; never follows a link.
// Missing: the first absent component, and only if it is the last; one in the middle is NotDirectory or Missing as Stat says.
virtual ChainEnd StatChain(const char* path, ChainCheck& check);       // default: Stat per prefix
}
```

**S3b-2.** `files.{h,cpp}`, `process.cpp`, `filesystem/path_walk.cpp`, `vfs.{h,cpp}`, and one test helper `tests/unit/kernel/files_caller.h` (`inline const Files::Caller& Root()` over `Security::Kernel`). It is used by the 8 test files found (`filesystem_tests`, `symbolic_link_tests`, `virtual_files_tests`, `disk_volumes_tests`, `concurrency_tests`, `pseudo_terminal_tests`, `repro/process_lifetime_repro_tests`, `repro/vfs_proc_repro_tests`).
```cpp
// vfs.h
enum class WalkResult : uint8_t { Done, NotFound, NotDirectory, Loop, NameTooLong, Refused /* EACCES */ };
class WalkGate {
public:
    virtual WalkResult Leaving(const char* directory) = 0;     // "..": view, search, is a directory
    virtual WalkResult ReadLink(const char* link, char* target, uint32_t capacity, uint32_t* length) = 0;
};
WalkResult ResolvePath(const char* path, Follow follow, PathWalk* walk, WalkGate& gate);
bool ReadDirectoryHeld(const char* path, uint32_t index, Filesystem::DirectoryEntry*, Filesystem::Driver** child);
// files.h: every path call takes `const Caller&` with no default (the 19 of 1.1; Stat, LinkStat by StatPath)
enum class Want : uint8_t { Lookup, Stat, Search, List, Read, Write, Execute, CreateIn, RemoveFrom, Attributes };
class Authorized final : WalkGate {                  // replaces Resolved + VolumeHold (files.cpp:410, 597)
public:
    uint64_t Enter(const Caller&, const char* path, VFS::Follow, Want);
    uint64_t EnterPair(const Caller&, const char* from, Want, const char* to, Want);
    uint64_t Check(const Caller&, const char* path, VFS::Follow, Want);   // no hold kept: Mount, Unmount
    uint64_t Also(Want) const;                       // under the hold, from the kept nodes
    const char* Path() const; const char* SecondPath() const;
    bool LastPresent() const;
};
```
`Caller`, not a bare `Credentials&`. It is already the S2a type (`files.h:45`), and the creating calls need its `file_mask`. In S3b-2 every `Also` and every chain check passes; only the walls move.

**S3b-3 to S3b-5** add bodies, no new signatures, except `Want::Execute` in `ProgramFile::Open` (S3b-5; S3b-3 passes `Want::Stat`).

**Want per call.**

| Call | `Enter` | `Also` |
|---|---|---|
| Stat, LinkStat, ReadLink, ResolvePath | `Stat` | |
| Open | `Lookup` | present: `Read` and/or `Write` (truncate too), and the `OpenCreate` rule; missing with create: `CreateIn` |
| Remove, RemoveDirectory | `RemoveFrom` | |
| ReadDirectory | `List` | |
| CheckDirectory, ChangeDirectory | `Search` | |
| Mount, Unmount, Remount | `Search` by `Check` (Remount: `Check`, then today's hold) | |
| MakeDirectory, SymbolicLink | `Lookup` | `CreateIn` after the existing `EEXIST` test |
| Rename | `EnterPair(RemoveFrom, Lookup)` | to: `CreateIn`, plus `RemoveFrom` if present; a directory to a new parent: `Write` on it |
| Link | `EnterPair(Lookup, Lookup)` | from: `MayLinkHard`; to: `CreateIn` |
| ChangeMode, ChangeOwner | `Stat` | the owner rules already in S2a |
| ProgramFile::Open | `Stat`, then `Execute` (S3b-5) | |

## 3. Invariants

- **K1 (I6).** Every `VFS` call that names a path inside one of the 19 functions runs under the hold that `Authorized` took for that path. The exceptions are the stat of a mount's root in 1.6 and the read-only tests of two-volume `Rename` and `Link` (1.4), which change nothing.
- **K2 (I7).** No walk result, and no `ReadLink` target, comes from a link whose chain and link rules were not passed under the hold that read it.
- **K3 (I8).** Every directory the walk leaves by a link or `..` has passed the view and search. Every directory of the final path has passed them under the last hold.
- **K4.** No error other than `ENOENT` and `EACCES` depends on a node behind a directory the subject may not search, or outside its view. Outside the view it is always `ENOENT`.
- **K5.** A task holds at most one volume lock, and none while holding `process_lock`.
- **K6.** A refused call makes no driver call other than `StatChain`, `FindLink` and `Stat` (T4).

## 4. Lock order

Unchanged: namespace lock, one volume lock, `table_lock`, `mount_lock`, leaf locks. `process_lock` is dropped before the walk (S2a 2.3). The gate takes each volume lock with no other volume lock held, and releases it before the walk goes on. `Mount`, `Unmount` and `Remount` take the namespace lock first, as today. `ReadDirectory` takes the child's lock only after the parent's hold ends. No new lock.

## 5. Order in `Enter`

1. A bare name (no `/`) from any subject but `Security::Kernel`: `ENOENT`.
2. Walk with this object as the gate. Each event checks the outer mounts, then one hold: view, search, rules.
3. View of the physical result.
4. Outer mounts.
5. Pause `"enter.walked"`.
6. Hold the last volume. `StatChain`: search on each directory; `want` on the last node, or on the parent for `Lookup`, `CreateIn` and `RemoveFrom`.
7. The caller's existing tests, then the action.

Errors come in this order: walk (`ENAMETOOLONG`, `ELOOP`), `ENOENT` (view), `EACCES` (search), `ENOENT`/`ENOTDIR`, `EACCES` (want), then the call's own errors, such as `EEXIST`, `EROFS` and `EBUSY`. There are two exceptions. `EEXIST` comes before `CreateIn`, as on Linux (`mkdir /etc/passwd`). `EROFS` and `noexec` come after the mode (5.3).

## 6. Edge cases

| Case | Result |
|---|---|
| Search refused at any depth, including `/` | `EACCES`, no driver call past it |
| `/secret/x/../y` with `/secret` 0700 of another user | `EACCES` (checked at `..`) |
| A link under an unsearchable directory, a target that is too long, a loop behind it | `EACCES` in each case (K4) |
| A directory swapped for a link between the walk and the hold | `ENOENT` (no driver follows it) |
| A link swapped for another between `FirstLink` and the gate | The gate reads what it checked, or `ENOENT` |
| `ReadDirectory` on `0311` (search, no read) | `EACCES`; `0511` lists |
| `stat` of a `0000` file in a searchable directory | Works (`Stat` wants nothing) |
| `mkdir` of an existing name in an unwritable directory | `EEXIST` |
| `rename` within a directory the caller cannot write | `EACCES` |
| `rename` of a directory to another parent without write on it | `EACCES` |
| `Rename`/`Link` across volumes, `from` unsearchable | `EACCES` (before `EXDEV`) |
| `Mount` on a point under an unsearchable directory, as uid 0 without `Mount` | `EPERM` from the dispatch; with `Mount` and uid 1000: `EACCES` |
| uid 0 anywhere | Passes every mode (D4), but not the sticky-link, `OpenCreate` or squashed-link rules (S3b-4) |
| A non-null view before S4 | `ENOENT` for every path |
| No memory for the walk | `ENOMEM`, as today |

## 7. Tests

**T2, S3b-1.** `access_tests.cpp`:
1. `MayAccess` for 512 modes × owner, group, supplementary group, other, uid 0 × r/w/x, against a ten-line model.
2. The group class does not fall through to other: `0707` with a group member gives no access.
3. Sticky, link, `OpenCreate` and hard-link rules, each by a table.
4. `StatChain` on the core over `mke2fs` images against the default implementation over the same image: identical node sequences; stop at a refusal; `Missing` only at the last component.

**S3b-2.** Unit tests and smoke `SHELL STORAGE` give identical output. A static grep test finds no `Resolved` and no `VolumeHold(const char*)` left in `files.cpp`.

**T4, T5, S3b-3.** These are the files tests over a recording fake driver, which `RegisterVolume` must be able to take (S2a 8 says it cannot today).
5. For each of the 19 functions as uid 1000: the wants asked, search refused at each depth, across two mounts.
6. At `..` and at a link: refused, with the same error as without the link (K4).
7. No driver call but `StatChain`/`FindLink`/`Stat` before a refusal (K6).
8. `ReadDirectory` with a rename of an unreadable directory over the checked one at `"enter.walked"`: `EACCES` or the old directory's names, never the new one's.
9. T5 at `"enter.walked"` and at `"walk.link"`: a directory swapped for a link out, a rename away, a file replaced. Then fails or acts on the checked node. Run under TSan as well.
10. Lock count: never two volume locks (`VolumeLockViolation` counter 0); `Mount`/`Unmount`/`Remount` under the namespace lock.

**T4, S3b-4.**
11. Sticky remove and rename, by owner, by the directory's owner, by others.
12. A link in `/tmp` of another owner: not followed, by uid 0 too.
13. `OpenCreate` of another user's existing file in `/tmp`.
14. The squashed-link rule (needs S2b-2's `MountOwner`).
15. `OpenNoLinks`.
16. `Link` with an `r` and an `rw` entry; `Link` without write is `EACCES`.
17. A directory moved without write on it.

**S3b-5.**
18. Execute bit and `noexec` in `ProgramFile::Open`.
19. The `SpawnWith` directory.
20. `Access` and libc `access`.
21. `sectest` T16, T21 (4 CPUs, both counters above 0), T22.
22. Smoke `SECURITY SHELL STORAGE ROOT USB_STORAGE NETWORK`, then the full matrix.

**Mutations** (each one must fail the named test):
- The check before the hold: 8, 9.
- One directory skipped: 5.
- No check at `..`: 6.
- The room test before the gate: 6.
- `ReadLink` in a second hold: 9.
- The group falling through: 2.
- The link rule exempting uid 0: 12.
- `Link` without write: 16.
- `ReadDirectory` without a hold: 8.
- Two-volume `Rename` without the chains: 5.

## 8. Where security.md and the plan are wrong about the code

- **5.3 "17 functions, 19 walks", lines 962-2839:** now 19 and 21, at lines 1010-3027.
- **5.3 step 4 "as `VolumeHold` does":** four calls hold nothing today (1.1). `ReadDirectory` cannot hold one without the split (1.6).
- **5.3 "two volumes are `EXDEV` before any lock, as today":** today the read-only tests run first, with no lock (1.4).
- **5.3 step 5 "returns the `FileInfo` of every node":** that does not fit the stack (1.2).
- **Plan S3b-2 "`const Security::Credentials&`":** `Caller` already carries it and the mask.
- **Plan S3b-4 "squashed-link":** needs S2b-2 (unchecked).

## Owner decisions (2026-12-04)

1. `List` wants read and search (5.3 kept).
2. The kernel walks with the full checks, which always pass (one code path).
3. Mount, Unmount and Remount drop the hold before `VFS::Mount`/`Unmount`: accepted.
4. The walk cost of 1.8 is accepted; no checked-prefix cache.
5. The recording fake driver (`VFS::RegisterVolume` taking any `Driver`) is its own step, **S3b-2a**, before S3b-3.
6. The `ReadDirectory` split in `vfs.*` is in scope for S3b-3.

## Questions for the owner (all answered above)

1. **`List` wants read and search** (5.3's table). Linux lists names with read alone. Keep 5.3's rule, or allow read alone?
2. **The kernel's gate.** `Security::Kernel` walks with full checks that always pass (as designed), or with a fast gate that skips the chains (saves lookups at boot; second code path)?
3. **Mount checks drop the hold** before `VFS::Mount` and `VFS::Unmount` (1.5). Accept that a mode changed in between is not seen, as for 5.3's step 3?
4. **Walk cost.** Accept the worst case of 1.8 (about 40 000 cached lookups), or keep a checked-prefix length in the walker, which saves lookups but reuses older checks?
5. **A recording fake driver** needs `VFS::RegisterVolume` to take any `Driver`. Do that in S3b-2 or as a separate step?
6. **The `ReadDirectory` split** changes `vfs.*`, which S3b-3's plan does not list. Is that in scope for S3b-3?
