# Security S4: views (design)

Step S4 of `docs/plans/rights.md`; `docs/design/security.md` (4.1, 4.3, 4.5, 4.6, 5.3, 5.4, 5.10, D1, D3, D13, I2, I8, I17, I19, I20, T1, T3, T4, T10, T18 to T22) is the parent. Lines checked at `7ea095c2`. Paths are below `src/kernel/` unless named otherwise. Written by an Opus design pass; the questions at the end are the owner's.

**Needs merged first:** S1 to S3c, S6a, S6b and S7 (all on `main` at `7ea095c2`). Nothing of S5 or S8. The confined half of 5.8 (a confined process gets half its user's limits) moves to S5, because accounts do not exist before S5 (section 8, item 1).

**Order. Owner decided 2026-12-11.** S4 in full (S4-1 to S4-5), then S5, then S8. The compositor, greeter and app views (the old S4-6) move to S8 (S8-0). In S4 only `dhcp` gets a view, from `init`; every other process stays unconfined until S8.

**What stays unchanged.** Every process today has no view, and S4 gives one only to `dhcp` (section 1, item 9; the other rows of its table are built in S8-0). Without a view, `ViewAllows` is true, as now (D13, I20). Nothing changes for uid 0, `login`, `sudo`, `su`, the shells, the desktop shell, `desktop`, and every bundled app: their `.app` files all say `view=` (`initramfs/apps/*.app`), so M44's apps stay unconfined until S8. The desktop's checks that read a view (`removable.cpp:49` mounts only for a peer with no view, M44's launch documents only from a peer without one, and `AppRights` dropping `Elevate` for an entry with a view, `launch_plan.cpp:86`) begin to mean something. No app depends on a view.

## 1. What is settled

**1. One object, shared.** A `View` is immutable and counted, like `Credentials`. It is one heap block: a header, the entries, then their paths. `Credentials::Create` acquires `fields.view`, and the last `Release` of a `Credentials` releases its view. A child that inherits a view shares the pointer, so `SameIds` (`derive.cpp:200`) still compares by pointer. `Security::Kernel` has none.

**2. Entries are resolved by the spawner, once.** Each entry path of a `SpawnWith` is resolved with `Files::ResolvePath` (`files.h:393`) as the caller. This follows every link and checks the caller's own view and search rights on the way. So the entry is the physical path the caller could name. A path the caller cannot name gives its error (`ENOENT`, `EACCES`, `ENAMETOOLONG`). Every entry must exist, so `desktop` makes an app's data folder before it spawns the app (item 11, built in S8-0).

**3. The prefix test is on text and at a `/`.** A physical path `p` is inside entry `e` when `p == e`, or `p` starts with `e` and the next character of `p` is `/`. The entry `/` holds every path. `/home/u` does not hold `/home/user`.

**4. What a path needs.** `ViewAllows(view, p, bits)`:
- No view: true.
- `bits == 0` (look up, stat, search, a directory passed on the walk, `..`, a link read): true when `p` is inside an entry, or `p` is above an entry (an entry is inside `p`). So `cd /home` and `stat /home` work for a process that may see `/home/u/Library/notes`; listing `/home` does not, since `List` needs `r`.
- `bits != 0`: every bit asked must be given by some entry that holds `p`. Entries add up; the longest one does not win. So `/a:r` and `/a/b:w` give `/a/b/c` both bits, and `/a/b:w` alone gives no read. This is the union rule 5.4 implies; OpenBSD's longest-match rule is not used (question 2; Owner decided 2026-12-11).
- The verdict has three values (Owner decided 2026-12-11, question 1): `Allowed`; `Outside` when `p` is neither inside an entry nor above one (`ENOENT`); `Denied` when `p` is inside or above an entry but the bits are not given (`EACCES`). `ViewAllows` is true only for `Allowed`.

**5. Which bits each `Want` needs.** `ViewBitsOf` (`files.cpp:672`) stays: `Read` and `List` need `r`; `Write`, `CreateIn`, `RemoveFrom` and `Attributes` need `w`; `Execute` needs `x`; `Lookup`, `Stat` and `Search` need none.

**6. The view is checked on the right path.** For `CreateIn` and `RemoveFrom`, the path checked is the directory that changes, the walked path without its last component. So a process cannot create, remove or rename the entry itself, only what is inside it. A file entry (`/dev/null:rw`) can be written but not replaced. For every other `Want` it is the walked path, as now.

**7. Every later check also checks the view.** Today `Prepare` (`files.cpp:1071`) checks the view for the `Want` a call enters with. But `Open`, `MakeDirectory`, `SymbolicLink`, `Link`, `Rename`, `ChangeMode` and `ChangeOwner` enter with `Lookup` or `Stat` (0 bits) and ask the real access later through `Also`, `AlsoOpenCreate` and `AlsoLinkHard`, which never look at the view (`files.cpp:793` to `866`). S4 adds the view test to `Also`, ahead of the mode test, on the kept path of that side, with the bits of item 5 and the path of item 6. `ChangeMode` and `ChangeOwner` call `Also(Want::Attributes)`, which today returns 0, so it gets the view test and nothing else. `Link` asks `r` and `w` on the source and `w` on the target's directory (the edge case of 6.2: a file given `r` cannot be linked into a folder given `rw`; S4-2 first built `r` only, fixed in S4-4b).

**8. Two refusals. Owner decided 2026-12-11 (question 1).** A path outside the view (`Outside`) is `ENOENT`, whether it exists or not. A path in the view (inside an entry or above one) without the bits asked (`Denied`) is `EACCES`; 6.2's `ENOENT` for that case is changed. The view test comes before the mode test everywhere, so a name outside the view is never told apart from a missing one, and `EACCES` from the view names only something the process can already see. A relative path whose working directory is no longer in the view is `ENOENT` (the walk is on the physical path). One whose directory is in the view but no longer searchable is `EACCES`, as now.

**9. Who gets a view.** In S4 only `dhcp` (S4-5); the other rows are built in S8-0 (Owner decided 2026-12-11).

| Process | Started by | View (each also gets libc's four devices) |
|---|---|---|
| `dhcp` | init, `view=` of its line | `/system:rx,/sbin:rx,/etc:r,/dev/random:r` |
| greeter | `desktop` | `/system:rx` |
| compositor | `desktop` | `/system:rx,/proc:r,/dev/fb0:rw,/dev/mouse:r` |
| an app whose entry has `view=` | `desktop` | `/system:rx`, `~/Library/<app id>:rw` and the entry's |

The table differs from 5.10 in three places, each checked against the tree (section 8, items 2 to 4; items 2 and 3 are carried into S8-0, item 4 stays here): `x` on `/system` for the greeter and the compositor, `/proc:r` for the compositor, and `/sbin:rx` for `dhcp`. `ntp` and `httpd` have no line in `init.conf` (S6b-2's note), so they get none.

**10. libc's helper and the four devices.** The helper adds `/dev/null:rw`, `/dev/zero:r`, `/dev/random:r` and `/dev/tty:rw` to a view it builds. They count towards the 16. So a registry entry may name at most 16 - 4 - 2 = 10 entries (question 3).

**11. An app's data folder (S8-0, Owner decided 2026-12-11).** Before it spawns an app with a view, `desktop` makes `~/Library` and `~/Library/<app id>` (mode `0700`) as the user: it runs `/system/mkdir` once for each of the two through `SpawnWith` with the user's ids and file mask `077`, and ignores the exit status (`/system/mkdir` has no `-p`, `mkdir.cpp:23`; an existing folder fails harmlessly, and a missing one makes the app's spawn `ENOENT`). It does so because `desktop` is uid 0 and must not create in a directory the user owns (a link at `~/Library` would make a uid 0 directory elsewhere). If the folder is a link the user made, the view follows it; that gives the app nothing the user could not already reach, since modes still apply (D1).

**12. Descriptors are not covered (D3).** Descriptors opened by the spawner (the `/dev/null` at 0 to 2 that `desktop` and init open) work in the child whatever its view. A descriptor passed with `SCM_RIGHTS` is installed and reads as opened.

## 2. Signatures

New `security/view.{h,cpp}` (pure, host-built, in the security library):

```cpp
struct ViewPath
{
    const char* path;      // physical, absolute, no trailing '/' except "/" itself
    uint32_t length;
    uint32_t access;       // User::ViewRead | ViewWrite | ViewExecute, not 0
};

struct View
{
    mutable std::atomic<uint32_t> references;
    uint32_t count;        // 1 to User::MaximumViewEntries
    ViewPath entries[];    // then the path bytes, each with its terminator
};

// One allocation; references 1. Null for count 0 or above 16, an access of 0 or with other bits,
// a path not absolute, or no memory.
const View* MakeView(const ViewPath* entries, uint32_t count);
void Acquire(const View* view);
// The last one frees the block. Never under a spinlock (I19).
void Release(const View* view);
// Section 1, items 3 and 4. Moves here from access.{h,cpp}.
bool ViewAllows(const View* view, const char* physical, uint32_t view_bits);
// Each entry of inner with its access must pass ViewAllows(outer, entry, access). A null outer
// holds everything; a null inner is inside only a null outer.
bool ViewWithin(const View* inner, const View* outer);
// "<rwx> <path>\n" per entry, '-' for a bit not given; the bytes written, or 0 if it does not fit.
uint64_t FormatView(const View* view, char* buffer, uint64_t capacity);
```

`credentials.h`: the forward declaration goes; `Create` acquires `fields.view`; `Release` releases it after freeing the credentials. `ToProcessCredentials` sets `view_count` (today it is always 0, `credentials.cpp`).

`derive.h`: `SpawnChoice` gains `bool set_view; const View* view;`. `Derive` takes the chosen view when `set_view`, else the parent's. It returns `EPERM` when `ViewWithin(chosen, parent.view)` is false. A chosen view replaces an inherited one only if it is within it; a child cannot drop a view.

`spawn_request.h`: `ParseSpawnRequest` accepts `SpawnSetView` with `view` not 0 and `view_count` from 1 to 16; it refuses `SpawnSetView` with either 0, and either field set without the flag (`EINVAL`). `SpawnWithRequest` gains `view` (the user address) and `view_count`.

`process.cpp`: `ApplyBits` sets `chosen = set_identity || set_rights || set_view` (S3c's note at line 52 of its design).

Procfs: `/proc/<pid>/view`, mode `0400`, owner the process's uid, readable as `maps` is (I17); a new source callback `process_view(pid, buffer, capacity)`. An unconfined process's file is empty.

libc (`src/libc/include/spawn.h`, `featheros/security.h`, `src/libc/spawn.cpp`):

```c
struct feather_view_entry { const char* path; unsigned int access; };
// Keeps the pointer: the array and its strings must live until the spawn. EINVAL for a count of
// 0 or above 16, an access of 0 or with other bits, or a path not starting with '/'.
int posix_spawnattr_setview_np(posix_spawnattr_t*, const struct feather_view_entry*, int count);
// Copies in to out with the four devices of 1.10 after it; returns the count, or -1 with EINVAL
// when it would pass 16 or capacity.
int feather_view_with_devices(const struct feather_view_entry* in, int count,
                              struct feather_view_entry* out, int capacity);
```

`posix_spawnattr_t` gains a pointer and a count, not 16 paths; `BuildRequest` (`spawn.cpp:242`) turns them into a `User::ViewEntry[16]` on its stack and sets `SpawnSetView`.

`src/user/security_names.{h,cpp}`: `ParseView(text, length, ViewText* out)` beside `ValidView`, which returns up to 16 entries as pointers into a copy. Init and `desktop` use it.

## 3. Order in `SpawnWithSyscall` (`process.cpp:1440`)

1. Copy the request; `ParseSpawnRequest`. Errors: `EFAULT`, `EINVAL`.
2. Copy the `ViewEntry` array (`view_count` x 16 bytes): `EFAULT`. Reserved fields not 0: `EINVAL`.
3. For each entry, in order: copy its path (`CopyPathFromUser`: `EFAULT`, `ENAMETOOLONG`); not starting with `/`: `EINVAL`; `Files::ResolvePath` as the caller into one heap buffer of 16 x 1024 bytes. The first error ends the call.
4. `MakeView`: `ENOMEM`. The syscall holds this reference.
5. `SpawnChild` with `choice.view`; in `DeriveChild` (`process.cpp:4970`), `Derive` applies section 2's rule: `EPERM`. No process is made.
6. After `SpawnChild` returns, success or not, release the syscall's reference. No spinlock is held there.

The resolution is done before anything of the child exists and without `process_lock`, so it needs no new lock. A rename between step 3 and the child's first call changes what the entry names; that is 5.4's rule (the view follows the name).

## 4. Invariants

- **V1** (I2) A child's view is within its spawner's: every entry and every bit. Nothing makes a name given `r` writable: `Link` and `Rename` need `w` on the target's directory and `r` on the source.
- **V2** (I8) Every directory the walk passes and every path a call acts on is tested against the view before any mode, under the same walk (`Leaving`, `ReadLink`, `Prepare`, `Also`). `Outside` is `ENOENT` and `Denied` is `EACCES` (Owner decided 2026-12-11).
- **V3** (I19) A `View` is freed only by the last `Credentials` release or by the syscall's own release, never under `process_lock` or another spinlock.
- **V4** A view never changes after `MakeView`. No call shrinks or grows it.
- **V5** (I20) A process without a view behaves exactly as before S4: `ViewAllows(nullptr, ...)` is true and is the first test.
- **V6** (I17) `/proc/<pid>/view` of another user is unreadable except by uid 0.

## 5. Lock order

No new lock. `ViewAllows` and `ViewWithin` take none. The view is read through `Credentials`, which the caller holds for the whole call (`Files::Caller`). `Release` of a `View` is called only where `Credentials::Release` already is (I19).

## 6. Edge cases

| Case | Result |
|---|---|
| Any path call outside the view, existing or not, also leaving and coming back by `..` or a link | `ENOENT` |
| A path in the view without the bit asked (`open` for writing under `r`, `chmod` under `r`) | `EACCES` |
| Relative path, working directory outside the view; in it but no longer searchable | `ENOENT`; `EACCES` |
| `rmdir`, `rename` or `unlink` of an entry itself; creating a file beside a file entry (the directory changed is above the entry, with bits asked) | `EACCES` |
| `Link` of a file given `r` into a folder given `rw` | `EACCES` |
| `stat` and `cd` of a directory above an entry; `ls` of it | Allowed; `EACCES` |
| `SpawnWith` naming an entry the caller cannot name | That error (`ENOENT`, `EACCES`) |
| `SpawnWith` naming an entry outside the caller's view, or with more bits | `EPERM` |
| `SpawnWith` with 0 or 17 entries, a relative path, access 0 or `8`, reserved not 0 | `EINVAL` |
| `SpawnWith` naming a view without `SpawnSetView`, or the flag with a null pointer | `EINVAL` |
| Two entries for one path, or overlapping | Allowed; the bits add up |
| A confined process spawning without `SpawnSetView` | The child shares its view |
| A program outside the child's view | `ENOENT` (opened as the child, K6) |
| A program in the child's view without `x` | `EACCES` |
| `recvmsg` of a descriptor of a file outside the view; a write on it if opened read-only | Installed, reads; `EBADF` |
| A setuid program run by a confined process | Runs as the caller (`BitsCount` needs no view, `derive.cpp:156`) |
| `/proc/<pid>/view` of an unconfined process | Empty file |
| Entry is a link | Resolved to its target once; the target's later rename is not followed |

## 7. Tests

**T3 and the object, S4-1** (`tests/unit/kernel/security/view_tests.cpp`, new; tag `[security][view]`):
1. Prefix at `/` only: `/home/u` holds `/home/u` and `/home/u/x`, not `/home/user`; `/` holds every path; a trailing `/` never stored.
2. `bits == 0` allows a path above an entry, not a sibling (`Outside`); `bits != 0` refuses above (`Denied`); inside without the bit is `Denied`, outside is `Outside`.
3. Bits add across overlapping entries; the longest path does not win.
4. The `Want` table (`ViewBitsOf`) against item 5, every `Want`.
5. `ViewWithin`: equal, smaller path, fewer bits, more bits (refused), split across two outer entries, null outer and inner.
6. 50 000 random paths and views against a plain model (T3's count).
7. `MakeView` refusals; `FormatView` output and a buffer one byte short.
8. Counting (`[security][credentials]`): a credentials object made with a view and released frees the view once; two children share one view; `LiveCount` of both returns to its start. Under ASan.
9. `Derive` (`[security][derive]`): a set view within is taken; outside is `EPERM`; no choice inherits; `SameIds` equal after inheritance; `BitsCount` false for a confined caller; `access_tests.cpp:247` changes to the real rule.

**T4 and the files, S4-2** (`access_enforcement_tests.cpp`, `symbolic_link_tests.cpp`; tag `[files][security][view]`, on the recording driver and on tmpfs):
10. Each call of 6.2 with a view: `open` read and write, `O_CREAT`, `mkdir`, `symlink`, `link`, `rename` (both ends), `unlink`, `rmdir`, `chmod`, `chown`, `stat`, `access`, `readlink`, `opendir`, `chdir`, spawn of a program. Each outside, inside without the bit, and inside with it.
11. Leaving and coming back: `/a/b/../b/x` with a view of `/a/b`; a link inside pointing out; a link outside pointing in; a link's text read at an ancestor.
12. The entry itself cannot be removed, renamed or replaced; a file entry can be written.
13. Ordering: a path outside the view in a directory the caller may not search is `ENOENT`, not `EACCES`; a path inside the view without the bit is `EACCES` (Owner decided 2026-12-11).

**T1, T18, T19, T22 view parts, S4-3** (`spawn_request_tests.cpp`, `derive_tests.cpp`, procfs beside the `maps` test, `virtual_files_tests.cpp:1184` and `1046`, whose listing gains `view`):
14. Parse: the flag with 1 and 16 entries; 0, 17, null, missing flag (`spawn_request_tests.cpp:111-115` and `266-303` change from refusal to these).
15. T1: 100 000 random `SpawnWith` chains with views against the model of V1.
16. `/proc/<pid>/view`: owner, mode, text, empty for none, refused to another uid (T10's view part).
17. `ProcessCredentials.view_count` and `CredentialConfined` for a confined child (`hardening.cpp:782` keeps 0 for uid 0).

**T4, T18 to T22 on the machine, S4-4** (QEMU, `viewtest`, new program; `tools/smoke/cases/security.py`):
18. A child spawned with `/tmp/v:rw` plus the devices: every case of 6.2's table, printed as `viewtest: tNN ok`.
19. A child of the child with a wider view is `EPERM`; a narrower one works; a setuid program runs as the caller.
20. T21's confined part: two threads, one renaming a directory in and out of the view, one opening below it, 10 000 rounds: never a file outside.
21. T22's confined part: a descriptor of a file outside the view passed over a socket pair reads; a write on a read-only one is `EBADF`.
22. Smoke `SECURITY`.

**Users, S4-5** (host and QEMU; items 25 and 26 move to S8-0, Owner decided 2026-12-11):
23. (S4-5) `init_config_tests.cpp` (`[init]`): `view=` accepted, the devices added, 13 entries plus 4 refused; the shipped `init.conf` line parses.
24. (S4-5) `security_names_tests.cpp`: `ParseView` against `ValidView` on the same strings.
25. (S8-0) `supervisor_tests.cpp`, `session_tests.cpp` (`[session]`): an entry with a view builds `/system:rx`, the data folder and its entries; 11 entries refused at registry load; no view for an entry without one.
26. Smoke. S4-5: `SHELL` and `ROOT_DISK` (`dhcp: leased` with `/sbin/dhcp`); `/proc/<pid>/view` of `dhcp` printed once in `SECURITY`. S8-0: `SESSION`, `COMPOSITOR`, `COMPOSITOR_HOSTILE`, `SHELL_UI`, `APPS` with the greeter and compositor views.

**Mutations** (each must fail the named test, then be reverted; at most two per task):
- S4-1: the prefix test without the `/` (1, 6).
- S4-2: `Link` without the view's `w` on the target's directory (10); the view tested only after the walk, with `Leaving` returning true (11).
- S4-3: `Derive` skipping `ViewWithin` (15, 19).

## 8. Where security.md and the plan are wrong about the code

1. **7.1 gives S4 "the confined half of 5.8".** Accounts are S5's, and the owner's order is S4 first. The half moves to S5, which then reads `view != nullptr`.
2. **5.10's greeter and compositor views lack `x`.** A program is opened as the child's credentials (S3c, K6), so `/system:r` makes `/system/greeter` and `/system/compositor` `ENOENT`. Both get `/system:rx`.
3. **5.10's compositor view lacks `/proc`.** It reads `/proc/self/maps` (`compositor.cpp:468`), `/proc/<pid>/status` (`transport.cpp:467`, Force Quit) and `/proc/meminfo` (`proc_values.cpp`). It gets `/proc:r`.
4. **5.10's `dhcp` view lacks `/sbin`.** `build.sh` moves `dhcp` to the disk's `/sbin`, and `posix_spawnp` picks the first `PATH` match in the parent (`spawn.cpp:344`), so on a disk boot `/sbin/dhcp` is opened as `_dhcp`. With `/system:rx` alone every disk mode fails at `dhcp: leased`. It gets `/sbin:rx`.
5. **The plan says the view is checked by `Enter`.** It is, but only for the entering `Want`. The real access of `Open`, `Link`, `Rename`, `ChangeMode` and `ChangeOwner` is decided in `Also`, which has no view test (item 7). S4 adds it.
6. **6.2 says `EPERM` for an entry outside the caller's view.** 4.3 says `ENOENT` for a path the caller cannot name. Both hold: a name the caller cannot resolve gives the resolution's error, one it can resolve but that is outside its view or wider is `EPERM`.
7. **`ToProcessCredentials` never sets `view_count`.** It sets `CredentialConfined` from the pointer but leaves the count 0.
8. **The run log of S1a-1** says a `View`'s count joins `Release` in S4: as item 1 of section 1.

## 9. Files and steps

Steps are S4-1 to S4-5, in that order, then S5 (Owner decided 2026-12-11).

- **S4-1** (8 files): `security/view.{h,cpp}` (new), `security/credentials.{h,cpp}`, `security/derive.{h,cpp}`, `security/access.{h,cpp}` (move `ViewAllows`), `src/kernel/CMakeLists.txt`, tests `view_tests.cpp` (new), `access_tests.cpp`, `derive_tests.cpp`, `tests/unit/CMakeLists.txt`. Unit: `[security]`. Smoke `SECURITY`.
- **S4-2** (4 files, risky: file system): `files.cpp` (`Also`, `AlsoLinkHard`, item 6's parent path), `files.h` comment, tests `access_enforcement_tests.cpp`, `symbolic_link_tests.cpp`. Unit: `[files]`, `[security]`. Smoke `SECURITY SHELL`.
- **S4-3** (9 files, risky: the syscall ABI): `spawn_request.{h,cpp}`, `process.cpp`, `filesystem/procfs.{h,cpp}`, `src/user/syscall_abi.h` (comment), `src/libc/spawn.cpp`, `src/libc/include/spawn.h`, `src/libc/include/featheros/security.h`; tests `spawn_request_tests.cpp`, `virtual_files_tests.cpp`. Unit: `[security]` and `virtual_files_tests.cpp`'s `/proc` cases. Smoke `SECURITY`.
- **S4-4** (4 files): `src/user/viewtest.cpp` (new), `src/user/CMakeLists.txt`, `build.sh` (image list), `tools/smoke/cases/security.py`. Smoke `SECURITY`.
- **S4-5** (7 files): `src/user/security_names.{h,cpp}`, `src/user/init_config.{h,cpp}`, `src/user/init.cpp`, `initramfs/init.conf`; tests `init_config_tests.cpp`, `security_names_tests.cpp`. Smoke `SHELL ROOT_DISK`. **Verify first:** `dhcp` opens nothing but `/dev/random` (`dhcp.cpp:80`) on both architectures.
- **S4-6** moved to S8 as S8-0 (Owner decided 2026-12-11; `docs/design/security-S8.md`, section 6). There is no S4-6.

## 10. Claims checked against the tree

| Claim | Where | Result |
|---|---|---|
| `View` is only declared | `security/credentials.h` | True; `Fields::view` exists, nothing frees it |
| `ViewAllows` refuses every non-null view | `security/access.cpp`; `access_tests.cpp:247` | True |
| `SpawnSetView` and view fields refused | `spawn_request.cpp:44`; tests `111-115`, `266-303` | True, `EINVAL` |
| `Also` has no view test | `files.cpp:793` | True (item 7) |
| `Prepare` checks the walked path | `files.cpp:1071-1088` | True, `ENOENT` |
| `Leaving` and `ReadLink` check with 0 bits | `files.cpp:915`, `960` | True |
| `ApplyBits` ignores a view | `process.cpp:5002` | True |
| `view_count` never set | `credentials.cpp` `ToProcessCredentials` | True |
| No `.app` has a view | `initramfs/apps/*.app`, `create_test_disk.py:394,402` | True, all empty |
| Greeter's view not applied | `desktop_main.cpp:535` | True, a comment says so |
| `init` refuses `view=` | `init_config.cpp:154` | True |
| Compositor reads `/proc` | `compositor.cpp:468`, `transport.cpp:467` | True |
| `dhcp` runs from `/sbin` on a disk | `build.sh:579`, `spawn.cpp:344` | True |
| A program is opened as the child | `process.cpp:5130` | True |
| `/system/mkdir` has options | `src/user/mkdir.cpp:23` | False: one path, mode `0777` less the mask |
| The greeter reads no file outside `/system` | `greeter_main.cpp`, `desktop/greeter/` | True by grep; to confirm at S8-0 |
| `posix_spawnattr_t` stores the directory inline | `src/libc/include/spawn.h:55` | True; a view inline would be 16 KiB, so a pointer |

## Questions for the owner

1. **A path in the view without the bit: `ENOENT` or `EACCES`?** **Owner decided 2026-12-11: `EACCES`** (a path outside the view stays `ENOENT`). Recommended was: `ENOENT`, as 6.2 says. *You would notice:* a confined Notes saving to a read-only folder hears "not found". *Cost of `EACCES`:* nothing hidden is revealed by it (the name is in the view), but two errors for one refusal is harder to test.
2. **Overlapping entries: union or longest match?** **Owner decided 2026-12-11: union.** Recommended: union (item 4). *You would notice:* nothing; no shipped view overlaps. *Cost of longest match (OpenBSD):* a narrower entry can take bits away, which `ViewWithin` must then model per path, not per entry.
3. **The four devices count towards the 16.** **Owner decided 2026-12-11: yes.** Recommended: yes, and the registry allows 10. *Cost of not counting them:* the kernel's limit is 16, so the helper would have to fail at spawn instead of at registry load.
4. **The data folder is made by `/system/mkdir` as the user.** **Owner decided 2026-12-11: yes** (built in S8-0). Recommended: yes (item 11). *Cost:* two short processes before the first launch of a confined app. *Cost of the portal making it:* the portal comes in S8, after S4. *Cost of `desktop` making it as uid 0:* a link at `~/Library` puts a folder anywhere.
5. **Give the compositor and greeter views in S4 or leave them for S8?** **Owner decided 2026-12-11: S8** (S8-0). Recommended was: in S4-6, as 7.1 says; they are uid 0 programs that need little. *Cost:* every GUI mode runs through them, so S4-6 needs the full matrix.

## As built (S4-1)

Pure object and counting only; no call site behaves differently (a process without a view is as before, and no view is built yet outside tests).

- `security/view.{h,cpp}` as in section 2, plus `ViewResult` and `CheckView` (owner decision of 2026-12-11, question 1): `Allowed`, `Outside` (`ENOENT`), `Denied` (`EACCES`); `ViewAllows` is `CheckView == Allowed`. `files.cpp` still calls `ViewAllows` (the bool) and is untouched; S4-2 switches its refusals to `CheckView`. `LiveViewCount()` added for the counting test.
- `MakeView` strips trailing `/` (never stores one), refuses a path of length 0 or with a NUL. Paths given to `ViewAllows` must be physical and absolute, with no trailing `/`; a relative one is `Outside`. `FormatView` writes no terminator, and returns 0 with nothing written when the text does not fit or the view is null.
- The kernel has no `<string.h>`: `view.cpp` uses `string/memory_functions.h` and two small loops.
- `credentials.{h,cpp}`: the forward declaration is gone, `Create` acquires `fields.view`, the last `Release` releases it after freeing the object, `ToProcessCredentials` sets `view_count`. `Acquire` and `Release` now also overload on `const View*`, so a bare `nullptr` is ambiguous: write `static_cast<const X*>(nullptr)`.
- `Derive`: `SpawnChoice::{set_view, view}`; `ViewWithin(chosen, parent.view)` false is `EPERM`, checked just after the rights check; a null chosen view under a confined parent is `EPERM` (a child cannot drop a view).
- Tests: `view_tests.cpp` cases 1 to 8 of section 7. Item 4 (the `Want` table) reads `ViewBitsOf` out of `files.cpp` as text, because it is in that file's anonymous namespace and S4-1 does not touch `files.cpp`; S4-2's behavioural tests cover it again. Item 9 is in `derive_tests.cpp`. `set_id_tests.cpp` and `set_id_spawn_tests.cpp` used a made-up `View` pointer, which `Create` now counts: they use a real one.

## As built (S4-3)

- `ParseSpawnRequest` takes the flag with `view` not 0 and 1 to 16 entries; `SpawnWithRequest` has `view` and `view_count`, and `choice.view` stays null until the syscall builds it. `ApplyBits` counts `set_view` as chosen.
- `SpawnWithSyscall` builds the view in `BuildSpawnView` (`process.cpp`): copy the entries, `EINVAL` for a reserved field not 0 or an access of 0 or above 7 (before any path is read, so `MakeView` never fails for them), then per entry copy the path (`EFAULT`, `ENAMETOOLONG`), `EINVAL` if it does not start with `/`, and `Files::ResolvePath` as the caller (its `ERANGE` becomes `ENAMETOOLONG`). The syscall releases its reference after `SpawnChild`.
- `/proc/<pid>/view`: `process_view` is the last field of `Procfs::Source`, writes NUL-terminated `FormatView` text under `process_lock` (it frees nothing). Each process now has four serial numbers, not three. File size 17 KiB (`MaximumViewFileSize`).
- libc: `posix_spawnattr_t` gains `view` and `view_count`; `posix_spawn` builds the `ViewEntry[16]` on its stack. `struct feather_view_entry`, `FEATHER_VIEW_*` and `feather_view_with_devices` are in `featheros/security.h`, which `spawn.h` includes. The setter also refuses a null path.
- Tests: `spawn_request_tests.cpp` (parse, and a 100 000-round chain test against a plain model of V1), `virtual_files_tests.cpp` (`/proc/<pid>/view`: text, owner, mode, empty, refused to another uid). The syscall's own path (EFAULT, EPERM, ENOENT) is covered by S4-4's `viewtest`, not here.

## As built (S4-4)

- `viewtest` (`src/user/viewtest.cpp`; `viewtest entries|t18|t19|t20|t21|proc`) runs in the `SECURITY` smoke on both architectures. It covers the syscall's own errors (`EFAULT`, `ENOENT`, `EACCES`, `ENAMETOOLONG`, `EINVAL`, `EPERM`), a real confined child, a symlink swapped by a second thread, a descriptor passed over a socket pair, and `/proc/<pid>/view` of a live child.
- **Creating a name beside a file entry is `ENOENT`, not the table's `EACCES` (6.2).** The directory beside a file entry is above the entry, but the new name is outside the view, so `Outside` wins. The S4-2 unit test (`access_enforcement_tests.cpp`, "S4-2 12") expects `ENOENT` too; `viewtest` follows what is built. Listing a directory above an entry is `EACCES` (at `opendir` or at the first `readdir`; the test accepts either).
- **`Link` of a file given `r` into a folder given `rw` is `EACCES` (S4-4b).** S4-2 asked the view only for `r` on the source (`AlsoView(Want::Read)`), so `link("<ro entry>/file", "<rw entry>/hard")` succeeded and the new name opened for writing, against 6.2 and V1. `AlsoLinkHard` now also asks `Want::Write` of the source. A link needs `r` and `w` on the source and `w` on the target's directory; `access_enforcement_tests.cpp` "S4-2 10" row `{VR, VW}` and `viewtest t18` cover it.
- A set-id program run by a confined caller runs as the caller: the test uses `sudo -S true` (it prints "not set-user-ID root here") against an unconfined control.
- A confined child needs `/system:rx` in its own view to run `/system/viewtest`, since the program is opened as the child.
- Hard links need a file system that supports them: the fixture is `/home/feather/viewtest`, not `/tmp`.

## As built (S4-5)

- `security_names.{h,cpp}`: `ParseView(text, length, ViewText*)` shares one reader with `ValidView`, so they agree on every string; it also refuses text of `MaximumViewTextLength` (256) bytes or more, and leaves `count` 0 when it fails. `ViewText` holds the NUL-ended paths and up to 16 `{path, access}` entries, so it is not copied.
- `init_config`: `view=` is kept as text in `Service::view` and checked at parse time: valid grammar, 1 to `MaximumServiceViewEntries` (12) entries, so libc's four devices fit in 16. A second `view=`, an empty one, a bad one or 13 entries make the line invalid (reported, skipped). `init.cpp` builds the entries with `feather_view_with_devices` and `posix_spawnattr_setview_np` in `Start`; a view that cannot be built (`EINVAL`) means the service is not started unconfined.
- `initramfs/init.conf`: `respawn user=_dhcp rights=net-admin,net-client,net-server view=/system:rx,/sbin:rx,/etc:r,/dev/random:r dhcp`. The device `/dev/random` is then listed twice (libc adds it); the kernel takes duplicates.
- **Verified before the change** that the init-started `dhcp` opens only `/dev/random` (`dhcp.cpp:80`, `RandomTransaction`): the rest is `pipe`, `socket`, `bind`, `poll`, `sendto`, `recvfrom` and `featheros_network_settings`, which take no path; it calls no `getpw*`, `getaddrinfo`, `fopen` or `stat`; `libc/start.cpp` and the arch start code open nothing; init's file actions for `/dev/null` and `/dev/tty1` run in init before the spawn. `dhcp -r` reads `/proc` (`ReadProcessTable`), but that is a separate run from a user's shell, not the confined daemon. So `/etc:r` of the table is not used by the code and could be dropped.
- Tests: `init_config_tests.cpp` ("S4-5": `view=` kept, 12 accepted and 13 refused, bad forms, and the shipped line's four entries), `security_names_tests.cpp` ("S4-5": `ParseView` against `ValidView`, order, length limit). Smoke `viewtest dhcp` in `SECURITY` prints `/proc/<pid>/view` of the running `dhcp` once, and the `dhcp: leased` line of `SHELL` and `ROOT_DISK` shows the confined client works on both boots.
