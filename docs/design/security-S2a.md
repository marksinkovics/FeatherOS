# Security S2a: owners and modes on disk (design)

Step S2a of `docs/plans/rights.md`; `docs/design/security.md` ("5.3") is the parent. Lines checked at `d8ff065`. Core paths are below `src/fs/core/`, kernel paths below `src/kernel/`.

## 1. What is settled

**1. Cleared bits: one new core call and one flag, not `Sync`.** `Filesystem::ClearSetIdBits(node)` clears the two bits and returns once the clear is durable. `Sync` is wrong for it:
- With an aborted journal `Sync` returns success and writes nothing (`ext/write.cpp:1430`). The open would succeed over bits still on the disk.
- On ext2 it writes the groups and a clean superblock with two flushes. The next change marks it dirty again with a third (`write.cpp:213-230`). One flush is enough: the inode block is written through (`transaction.cpp`, `WriteMetadata` without a journal; `common/page_cache.cpp:379`).

**The flag `set_id_unsettled`** (one `bool` per mount) closes a hole in 5.3. "In the change's transaction" does not protect a later write. Root runs `chown u f` or `chmod 0777 f` on a `04755` file. The clear waits in the running transaction for up to 5 s. `u` opens `f` for writing, finds no bits, and its bytes go in place at once (ordered mode, `transaction.cpp` header). A crash then brings back uid 0, `04755` and the new bytes. A failed commit followed by a second open has the same shape. So:
- Any attribute change that drops a bit sets the flag before its `StoreInode`.
- `ClearSetIdBits` makes the mount durable if the node has bits **or** the flag is set.
- Only a finished commit (C8) or a flush after the change resets it.

`ChangeMode` and `ChangeOwner` do not commit. They gain no new failure, and the next write open on that mount pays once. With no bits and no flag a write open costs one inode read.

**2. Reserved blocks.** Who: effective uid 0, taken when the name becomes an object (D3).
- For a descriptor, the opener. The right stays with the open file, also when it is inherited, passed or kept after `seteuid`.
- For a path call, the caller. For the kernel's own calls and `fscli`, yes.
- How: an explicit `Reserve` argument on the six core calls that can allocate (`Create`, `MakeDirectory`, `SymbolicLink`, `Write`, `Rename`, `Link`). A setter would outlive its call. Inside ext a scope object stores it in a member, read by `AllocateBlocks` alone; all nine allocation sites end there (`namespace.cpp:471`, `write.cpp:495`, `extent_write.cpp:191`, `:750`, `:815` and their callers).
- Directory growth and tree or indirect blocks: as the caller, so a user's `mkdir`, `creat`, `rename` or `link` that needs a block can be `ENOSPC` while uid 0's works.
- Journal replay: allocates nothing (`recovery.cpp` writes to homes and the log). The log itself is preallocated.
- Orphan cleanup and split releases: only free. `ShrinkExtents` keeps a node's first entry and never gains one, so `ReplaceExtentNode` stays in place (`extent_write.cpp:304-312`, `:489-552`). The orphan file never grows; a full one falls back to the list. The member is `Use` outside a scope, so recovery can never fail for the reserve.
- Inodes have no reserve. `s_def_resuid` and `s_def_resgid` are ignored (4.7: only uid 0).

**3. The changed virtuals.** The virtual takes a `NewNode`. The mode-only form stays as a non-virtual wrapper (owner 0, group 0, `Reserve::Use`), so the 206 lines stay; the count is confirmed (`grep -E '\b(Create|MakeDirectory)\('` over `tests` and `tools`). `SymbolicLink`, `Write`, `Rename` and `Link` get the same pair. Both concrete classes need `using Filesystem::Create;` and the like, or their overrides hide the wrappers.

**4. The open publishes too early.** Today `AddUse` and the slot are set under one `table_lock` hold (`files.cpp:1203-1214`) and the truncation follows. Put the clear there, and another thread may already have pinned or duplicated the descriptor. If the clear fails, that thread's `Write` (`files.cpp:1409-1431`) still runs after the volume lock is free, on a file with bits. So `AddUse` and publishing become two holds with the clear between them (section 4).

**5. Read-only mounts of a volume that needs recovery.** They show the homes as they were before the log (`ext/ext2.cpp:1046-1067`), while file data is already in place. A clear that was committed but not checkpointed is undone there: old bits over new bytes, and no write is needed to see it. The core leaves `06000` out of `GetAttributes` while `IncompatibleRecover` is set and `journal == nullptr`. This covers `-o ro` and every fallback without a replay.

## 2. Signatures

**S2a-1.** Core: `include/fs/filesystem.h`, `filesystem.cpp`, `ext/namespace.cpp`, `ext/ext2_filesystem.h`, `fat/fat16.cpp`, tests.

```cpp
enum class Reserve : std::uint8_t { Keep, Use };   // Use: may take the blocks kept for uid 0
struct NewNode { std::uint32_t mode; std::uint32_t owner; std::uint32_t group; Reserve reserve; };

virtual Result<NodeId> Create(NodeId directory, std::string_view name, const NewNode& node);
virtual Result<NodeId> MakeDirectory(NodeId directory, std::string_view name, const NewNode& node);
// node.mode is not used: a link is 0777.
virtual Result<NodeId> SymbolicLink(NodeId directory, std::string_view name,
                                    std::string_view target, const NewNode& node);
Result<NodeId> Create(NodeId directory, std::string_view name, std::uint32_t mode);
Result<NodeId> MakeDirectory(NodeId directory, std::string_view name, std::uint32_t mode);
Result<NodeId> SymbolicLink(NodeId directory, std::string_view name, std::string_view target);

// Ext2Filesystem, private
Inode NewInode(std::uint16_t mode, std::uint32_t owner, std::uint32_t group, Timestamp now) const;
Result<NodeId> CreateNode(NodeId directory, std::string_view name, std::uint16_t type,
                          const NewNode& node, std::string_view target);
```
The core stores `mode & 07777` as today; the kernel cuts to `0777`. FAT ignores owner, group and reserve. `fscli` (`tools/fscli/main.cpp:736`, `:890`) is unchanged.

**S2a-2.** Core: `include/fs/filesystem.h`, `filesystem.cpp`, `ext/write.cpp`, `allocation.cpp`, `transaction.cpp`, `namespace.cpp`, `ext2.cpp`, `ext2_filesystem.h`, `fat/fat16.cpp`; tests `memory_device.*` (gains `FailFlushesAfter(count)`), `crash_helpers.*`, `ext_transaction_crash_tests.cpp`, `ext2_write_tests.cpp`.

```cpp
// The set-ID bits of a regular file are off, on the medium, when it returns. Also settles bits an
// earlier change dropped. Must succeed before the first byte of a write open changes.
virtual Status ClearSetIdBits(NodeId file);        // default: success (nothing stored)
virtual Result<std::size_t> Write(NodeId file, std::uint64_t offset,
                                  std::span<const std::uint8_t> data, Reserve reserve);
virtual Status Rename(NodeId from_directory, std::string_view from_name, NodeId to_directory,
                      std::string_view to_name, Reserve reserve);
virtual Status Link(NodeId node, NodeId directory, std::string_view name, Reserve reserve);
// plus the wrappers without Reserve, which mean Use

// Ext2Filesystem, private
std::uint64_t AllocatableBlocks() const;   // free, less the reserve unless reserve_access is Use
Status SettleSetIdBits();
bool set_id_unsettled = false;
Reserve reserve_access = Reserve::Use;     // set and restored by ReserveScope
```
`AllocateBlocks` tests `AllocatableBlocks()` where it tests `free_blocks_count` (`allocation.cpp:326`, `:400`). A run is cut at it; 0 is `NoSpace`. A volume with a larger reserve than free count gives users nothing.

**S2a-3.** Kernel: `filesystem/filesystem.{h,cpp}`, `core_driver.*`, `vfs.*`, `drivers.cpp`, `files.{h,cpp}`, `process.cpp`, `syscall.{h,cpp}`, `security/rights.cpp`, `user/syscall_abi.h`, `user/syscall.h`.

```cpp
// Filesystem
struct Creation { uint32_t mode; uint32_t owner; uint32_t group; bool reserve; };
inline constexpr Creation KernelFile{0644, 0, 0, true}, KernelDirectory{0755, 0, 0, true};
struct AttributeChange { std::optional<uint32_t> mode, owner, group; };
// Driver
virtual bool Create(const char* path, const Creation& creation, Node* node, uint64_t* size);
virtual bool MakeDirectory(const char* path, const Creation& creation);
virtual bool SymbolicLink(const char* path, const char* target, const Creation& creation);
virtual bool Write(Node*, uint64_t* size, uint64_t offset, const void*, uint64_t length,
                   uint64_t* bytes_written, bool reserve);
virtual bool Rename(const char* from, const char* to, bool reserve);
virtual bool Link(const char* from, const char* to, bool reserve);
virtual bool StoresAttributes() const;                       // default false; core: permissions
virtual bool SetAttributes(const char* path, const AttributeChange& change);   // no link followed
virtual bool ClearSetIdBits(const Node& node);               // default true
// VFS: the same with Creation or reserve; the old forms stay for kernel callers (KernelFile,
// KernelDirectory, reserve). FileHandle gains `bool reserve` (true unless Files clears it).
bool ClearSetIdBits(FileHandle* file);
bool StoresAttributes(const char* path);
bool SetAttributes(const char* path, const Filesystem::AttributeChange& change);
// Files
struct Caller { const Security::Credentials* credentials; uint32_t file_mask; };
extern const Caller KernelCaller;                            // Security::Kernel, mask 0
uint64_t Open(Table*, const char* path, uint64_t flags, Terminals::Terminal* = nullptr,
              const Caller& = KernelCaller, uint64_t mode = 0);
uint64_t MakeDirectory(const char* path, const Caller& = KernelCaller, uint64_t mode = 0);
uint64_t SymbolicLink(const char* target, const char* path, const Caller& = KernelCaller);
uint64_t Rename(const char* from, const char* to, const Caller& = KernelCaller);
uint64_t Link(const char* from, const char* to, const Caller& = KernelCaller);
uint64_t ChangeMode(const char* path, uint64_t mode, uint64_t flags, const Caller&);
uint64_t ChangeOwner(const char* path, uint64_t ids, uint64_t flags, const Caller&);
```
- The defaults keep the host tests' 170 `Files::Open` lines as they are. S3b-2 removes them and takes the credentials over.
- ABI: `ChangeMode`, `ChangeOwner`, `SetFileMask` at the next free numbers, each `Handler` in `rights.cpp`; `ModeGiven 0x10000`, `OpenExclusive 1 << 9`, `ChangeNoFollow 1`. Old programs pass 0 in the new argument (`user/syscall.h:12`).
- A handler takes the snapshot and `file_mask` (`process.cpp:139`) in one `process_lock` hold, drops the lock, and keeps the snapshot for the call.
- Stored mode: `(mode & 0777) & ~file_mask`.

**S2a-4.** `src/libc/unistd.cpp`, `stat.cpp`, `spawn.cpp`, headers; `user/file_copy.cpp`, `user/libctest.cpp`, `tools/smoke/cases/shell/ext2.py:97` and `ext4.py:55`, `docs/posix.md` (220, 238, 251, 490).

`int chmod(const char*, mode_t); int chown(const char*, uid_t, gid_t); int lchown(const char*, uid_t, gid_t); mode_t umask(mode_t);`
- `open`, `openat`, `creat` and `mkdir` pass `ModeGiven | (mode & 07777)`. `umask` passes `mask & 0777`.
- `O_CREAT | O_EXCL` is `OpenExclusive`; the `lstat` at `unistd.cpp:101-108` goes.
- `posix_spawn_file_actions_addopen` drops its mode today (`spawn.cpp:383`); it keeps it.
- `cp` asks for `st_mode & 0777` of the open source and does not change an existing target's mode.

## 3. Lock order

Unchanged (`docs/development.md`, "Filesystem locking"): namespace lock, one volume lock, `table_lock`, `mount_lock`, leaf locks. `process_lock` is taken and dropped before the walk. `ClearSetIdBits`, `SetAttributes` and their commits run under the volume lock with `table_lock` free. The test for a writer in `ChangeMode` takes `table_lock` under the volume lock; no writer can appear in between, since every open holds the volume lock from its lookup on. No new lock.

## 4. The kernel's order

**`Open`:** flags and mode, free slot, walk (`NotLast` with `OpenExclusive` or `OpenNoFollow`), volume lock, then:
1. `OpenExclusive` and anything at the name: `EEXIST`. Then today's link test, `VFS::Open` or reserve-and-`Create`, and the read-only test (`EROFS`).
2. Device files leave here as today. `NewFile`; `handle.reserve = credentials->user == 0`.
3. `table_lock`: free slot (`EMFILE`), then `AddUse` (`EBUSY`, `ENFILE`). Nothing is published.
4. Tracked and writable, so a truncating open too: `VFS::ClearSetIdBits`. On failure `FinishCloseHeld(file)` and the error. Only here may an existing file change.
5. `table_lock`: free slot again and publish. Only a racing thread can make it fail (`EMFILE`); then `FinishCloseHeld`. The bits are gone, the bytes are not touched.
6. `OpenTruncate` after publishing, as today.

Pause point `"open.used"` between 3 and 4. There is no other way to a byte: `Files::Truncate` is for memory objects only (`files.h:212`). The kernel's own `VFS` writers (`UseRootEtc`) write files they create.

**`ChangeMode`:** arguments, walk, lock, `Stat`, a link with `ChangeNoFollow`, owner or uid 0, read-only, `StoresAttributes`, the `02000` group rule, cut to `07777` (regular file) or `01777`, the writer test if a set-ID bit is added, `SetAttributes`. The cut comes before the group rule on anything but a regular file.

**`ChangeOwner`:** the same to `StoresAttributes`. The user by uid 0, or by the owner naming the present one; the group by the owner to one it is in, or uid 0. On a regular file any named id also sets `mode & 01777`, in the same `SetAttributes`. Both ids kept: 0, nothing written.

## 5. Write order, crashes, failures

**Creation, no journal** (ext2, ext4 without one): superblock not clean and flush (first change only); hash index dropped; inode bitmap; directory or slow link: block bitmap, then the block; `mkdir`: the parent's count; **the new inode with mode, owner and group (`namespace.cpp:553`)**; the entry (`:563`; a new directory block first gets bitmap and contents); the parent's times. A crash before the inode leaves leaked bits; before the entry an unattached inode that already has its owner; after it a whole node. Nothing is ever named with another owner.

**Creation, journal** (ext3, ext4): all of it is one step, so one transaction. Before C6 is durable: no node. After: the whole node.

**`SetAttributes`, without a journal:** (superblock, flush;) one inode-table block. Mode, uid and gid with their high halves and the checksum lie within one 512-byte sector, so a crash leaves the old inode or the new one, never a mix. Not flushed. **With a journal:** one block of the running transaction, committed within 5 s.

**`ClearSetIdBits`:**

| | Order | A crash leaves |
|---|---|---|
| ext2, ext4 without a journal | (superblock, flush;) flag on; inode block; `volume.Flush`; flag off | Before the inode block: bits. Before the flush: either. After: no bits. File bytes are untouched throughout |
| ext3, ext4 | flag on; step into running; C0 to C5 (data and copies, flush); C6 commit block; C7 flush; C8 flag off; maybe C9 | Before C6: bits. C6 to C7: either, as the replay finds it. After: no bits once replayed; unreplayed and read-only, point 1.5 |

The bytes of the new writer follow step 5 of section 4, so they always come after "no bits".

**Failures.** The open fails, nothing is written to the file, `AddUse` is undone.

| What failed | Returned | Left |
|---|---|---|
| Inode write or flush, no journal | `EIO` | Bits off or on the medium, unknown. Flag stays: every write open on the mount flushes again and fails until a flush succeeds. Still `rw`, as ext2 is today (question 1) |
| Log write, C5 or C7 | `EIO` | `AbortJournal`; `RefreshMode` shows `ro`; later write opens `EROFS`. The next replay finds either state |
| C9 (checkpoint) | `EIO` | Clear durable in the log, journal aborted |
| No memory for the commit | `ENOMEM` | Cleared in the running layer, flag on; the next write open commits first |
| The step or transaction does not fit | `ENOSPC` | Bits as before, or cleared in memory with the flag on |
| Journal already aborted | `EROFS` | `SettleSetIdBits` tests `aborted` **after** `CommitTransaction`, which returns success then (`transaction.cpp:947`) |

A device that fails one flush and later reports success for writes it lost is believed, as `Sync` does. Without a journal, writes in a drive's volatile cache may still be reordered between flushes (`write.cpp` header). For the bits the flush excludes it. For a removed setuid file whose block is reused it does not; accepted, as for any file today. With a journal, frozen groups exclude that too.

## 6. Invariants

- **I5, I9** (security.md). Here I5 holds up to what `GetAttributes` reports.
- **J1.** No byte or size of a tracked file changes through a descriptor unless `ClearSetIdBits` on it succeeded after its `AddUse` and before the descriptor existed.
- **J2.** While a dropped set-ID bit may still be on the medium, `set_id_unsettled` is set, and no `ClearSetIdBits` on that mount returns success.
- **J3.** A refused open (`EBUSY`, `EMFILE`, `ENFILE`, `EROFS`, `EEXIST`) of an existing file writes nothing to the device.
- **J4.** With `Reserve::Keep`, `free_blocks_count` never drops below `s_r_blocks_count`; freeing, replay, orphan cleanup and shrinking need no free block.
- **J5.** A mount that did not replay a journal it needs reports no set-ID bits.
- **J6.** Owner, group and cleared bits of one `ChangeOwner` reach the medium together.

## 7. Edge cases

| Case | Result |
|---|---|
| `Open` mode not 0 without `ModeGiven`, or above `07777`; `ChangeMode` above `07777`; unknown flags; `OpenExclusive` without `OpenCreate`; `SetFileMask` above `0777` | `EINVAL` |
| `OpenExclusive` on a file, directory, device or link, dangling too, also with `OpenNoFollow` | `EEXIST` |
| `open(..., 04755)`; `mkdir(..., 01777)` | `0755`, `0755` under mask 022 |
| Create on FAT16 or (until S2b-1) tmpfs with any mode | Works; reports as today |
| `ChangeMode`, `ChangeOwner`: neither owner nor uid 0; the user by the owner; the group to one it is not in; `02000` likewise | `EPERM` |
| The same on writable FAT16, tmpfs (until S2b-1) or a device | `EPERM` |
| The same on `/system`, `/proc`, a read-only mount | `EROFS` |
| `ChangeMode` of a link with `ChangeNoFollow`; `ChangeOwner` of one | `EOPNOTSUPP`; the link's owner changes |
| A set-ID bit added under a writer; other bits; under readers | `EBUSY`; works; works |
| `06000` on a directory or special node | Cut without an error |
| `ChangeOwner` with both ids kept; naming the present ids | 0, nothing changes; 0, the bits go |
| `chown` of a file with a writer | Works; it has no bits |
| Write open by uid 0; `O_RDWR` without a write; `O_TRUNC` | The bits go |
| A user's write past the reserve, some bytes landed; none | The short count; `ENOSPC` |
| A user overwrites existing blocks, or truncates, on a full volume | Works |
| A user's `rename` or `link` that grows a directory into the reserve | `ENOSPC`, nothing changes |
| uid 0 opens, passes the descriptor to a user | Writes may take the reserve (D3) |
| Dead volume; volume that needs recovery, mounted `ro` | `EIO`; modes without `06000` |

## 8. Tests

Core tests run over `mke2fs` images (`FEATHERDISK_EXT_IMAGES`). Variants: `1k`, `ext4-csum`, `ext4-nojournal` without a journal, `ext3`, `ext4` with one. Oracle: `debugfs stat` (User, Group, Mode) and `e2fsck -fn` (`CheckClean`), after the unmount or on a crash copy. Cut copies without a journal use `OnlyRoutineRepairs`; cut copies with one replay both ways (`ReplayBothWays`: this core and `debugfs jr`).

**T12, S2a-1**
1. `Create`, `MakeDirectory`, fast and slow `SymbolicLink` with owner 70000, group 70001 and mode 0640: both oracles. The high halves count.
2. Creation stopped after every write (`FailWritesAfter`): each name present in the copy has the owner, group and mode by `debugfs`. With a journal `LimitJournal` commits every step, and `RequireLossyRecovery` too. I9.
3. `SetAttributes` of mode, owner and group together, each alone and none; stopped after every write: the old three or the new three. J6.
4. The wrappers give 0:0; FAT takes a `NewNode` and reports as before (`fsck.fat` through the existing mtools tests).

**T12, S2a-2**

5. Set `04755`, `06755`; `debugfs` shows them; kept by `Rename` and `Link`, also after a remount.
6. `ClearSetIdBits`, then `CopyKeeping` none of the unflushed writes: no bits by `debugfs` (after the replay with a journal). Directories and links: refused, unchanged. I5.
7. Clear, then overwrite in place: every cut, and lossy copies: never bits together with a new byte. I5.
8. `chown`, then (separately) `chmod 0777`, `ClearSetIdBits`, overwrite: as 7. J2.
9. `FailFlushesAfter`, `FailWritesAfter` and a limited journal memory: the error of section 5; a second call does not succeed before the device does; after an abort it is `ReadOnly`, not success. J2.
10. Clear committed but not checkpointed, data overwritten, crash, read-only mount: the mode has no `06000`, though `debugfs stat` without a replay shows it; mounted `rw` both agree. J5.
11. Reserve: fill with `Keep` until `NoSpace`; `debugfs` "Free blocks" from `stats` equals "Reserved block count"; `mkdir`, a directory's growth, a slow link, an extent split and an indirect block with `Keep` are `NoSpace` and change nothing; with `Use` they work down to 0 (the existing fill test, `ext2_write_tests.cpp:654`, unchanged). J4.
12. With 0 free blocks: truncate, remove, orphan processing and replay at mount succeed. J4.

**T4, S2a-3.** Host tests `filesystem`, `files` over the real core on a disk that counts writes and flushes and fails them on demand. `VFS` cannot mount another driver today (`RegisterVolume` takes a `CoreDriver`, `vfs.h`); security.md's fake driver waits for S3b.

13. A write open, truncating open, `ChangeOwner`, as uid 0 and 1000: bits gone. A read open: kept. I5.
14. `EBUSY` (reader, writer, running program), `EMFILE`, `EROFS`, `EEXIST`: write count unchanged, mode still `04755`. J3.
15. Device fails in the clear: the open fails, the use is gone (a read open then works), bytes unchanged. J1.
16. Pause at `"open.used"`: a second thread of the same table writes to, duplicates and pins the coming descriptor: `EBADF` each. Also under ThreadSanitizer. J1.
17. `ChangeMode` adding a bit under a writer, by its own and by a hard-linked name: `EBUSY`; the rest of section 7. I5.
18. Creation as uid 1000, mask 027: owner, group and mode by `Stat` and by `debugfs` on the image. I9.
19. A uid 1000 descriptor stops at the reserve, a uid 0 one does not; one opened by uid 0 and used through a user's table does not. J4.

**T15, S2a-4.** Host libc tests of the encoding (0, `ModeGiven`, variadic without `O_CREAT`), `umask`, `addopen`'s mode, `cp`'s mode; `libctest` in QEMU for `chmod`, `chown`, `lchown`, `O_EXCL` on a dangling link; after `ROOT_DISK` the host's `debugfs` and `e2fsck -fn` on the image.

**By invariant:** I5: 6, 7, 13, 17. I9: 1, 2, 18. J1: 15, 16. J2: 8, 9. J3: 14. J4: 11, 12, 19. J5: 10. J6: 3.

**Mutations** (each run, fails the named test, reverted): owner set in a second step (2); `SymbolicLink` without the owner (1); clear without the commit, and without the flush (6); `Sync` instead of `SettleSetIdBits` (9); no flag on `SetAttributes` (8); flag reset before the commit (9); `aborted` not tested (9); `GetAttributes` unmasked (10); reserve tested only at the first block of a run (11); the scope left `Keep` after a call (12); bits kept on a write open (13); cleared before `AddUse` (14); published before the clear (16); `ChangeMode` under a writer (17); `ChangeOwner` in two calls, stopped between (3 at the `Files` level); file mask ignored (18); reserve from the writer instead of the opener (19).

## 9. Where security.md and the plan are wrong about the code

- **5.3 "Clearing the bits":** "in the change's transaction" is not enough for I5 (1.1), and "clears them after `AddUse`" is not either: publishing must come after the clear (1.4).
- **5.3, 5.0, plan (3):** `SymbolicLink` needs the owner in the core too (`namespace.cpp:93` makes every node 0:0). The sticky-directory link rule of S3b depends on it.
- **5.3 "on ext2 the inode is flushed":** there is no per-inode flush; the write is immediate and `volume.Flush` covers the device.
- **I5 "a crash included":** false for a read-only mount without a replay (1.5).
- **Plan "`Sync` is the only commit call":** the only public one for callers; commits also happen in `BeginStep`, `FailStep`, `NoteError`, `ZeroTailAfterTruncate` and `CloseJournal`. And `Sync` reports success on an aborted journal.
- **4.7, FAT16 "`ChangeMode` is `EPERM`":** on a read-only FAT16 mount it is `EROFS`, as 5.3's order says.
- **7.2:** the third pattern is now `libctest.cpp:889`. The kernel's own files in a root's `/etc` (`vfs.cpp`, `UseRootEtc`) become `0644`, the directory `0755`; nothing pins them.
- **Plan S2a-2's files** lack `namespace.cpp`, `ext2.cpp`, `fat16.cpp` and `memory_device.*`; `MemoryDevice` cannot fail a flush today. S2a-3's lack `drivers.cpp` and `security/rights.cpp`; S2a-4's lack `spawn.cpp`.
- **T4 "a fake driver":** not possible before S3b (section 8).

## Questions for the owner

Answered by the owner on 2026-12-01: stay `rw`.

1. **A failed flush on ext2 without a journal:** stay `rw` and refuse every write open with `EIO` until a flush succeeds (as designed; keeps "ext2 without a journal stays `rw` after an I/O error"), or go read-only as a journalled volume does? Recommended: stay `rw`. Going read-only is one line, if wanted.
