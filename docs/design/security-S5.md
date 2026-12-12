# Security S5: accounts and limits (design)

Step S5 of `docs/plans/rights.md`; `docs/design/security.md` (4.3, 4.5, 5.8, 8, D12, I18, I19, T8, T24) is the parent. Lines checked at `7ea095c2`. Paths are below `src/kernel/` unless named otherwise. Written by an Opus design pass; shorter than S4's, and the questions at the end are the owner's.

**Needs merged first:** S4 in full (S4-1 to S4-5; `View`, so that a confined process can be told apart), and S1 to S3c. **Order. Owner decided 2026-12-11:** S4 fully, then S5, then S8. `docs/deferred.md:62` asks for S5 before M44 and S4 after it; that is replaced. S5 reads only `view != nullptr`, so it does not depend on the later S4 steps, but it is built after them.

**What stays unchanged.** uid 0 has no limit (D13, I20): its processes are counted for `/proc/accounts` and never refused. Every limit that exists today stays as it is and is tested first: 16 384 pages per process (`process.cpp:64`), 256 regions (`memory/regions.h:35`), 16 threads, 128 children of `desktop` (S7), the pools' sizes. A single user below its quarter sees no change. The desktop and its apps run as the session's user, so they share that user's limits; the shell, `desktop` and the compositor are uid 0 and are not limited.

## 1. What is settled

**1. One table, one innermost lock.** `src/kernel/accounts.{h,cpp}` (namespace `FeatherOS::Accounts`, host-built): 32 accounts for users other than 0, plus one fixed account for uid 0 that only counts. `accounts_lock` is a spinlock taken innermost everywhere; `Charge` and `Uncharge` call nothing, allocate nothing and log nothing. So they may be called under `process_lock`, `memory_lock`, a pool's lock or a volume's lock.

**2. A payer, not credentials.** 5.8 gives `Charge(const Credentials&, ...)`, but a process is charged to the real uid it was started with, for its whole life, so `setuid` cannot fail for a limit. So the process record keeps a `Payer`, filled at spawn, and every object a process makes copies its `Payer` and gives back to exactly that.

**3. The limits.** Scaled once at boot from the total frames and RAM (`Accounts::Configure`). For a user other than 0: 128 processes; user pages, half the frames; kernel bytes, an eighth of RAM; each pool, a quarter of its size. All users other than 0 together: three quarters of the frames and of each pool. Confined processes of a user (with a view) share half of each of that user's limits, counted beside the whole. A child that uid 0 starts for a user with `SpawnWith` (a login shell, Task Manager, an app `desktop` starts) may pass each limit by a sixteenth; its own children may not.

**4. Pools and their quarters.**

| Resource | Pool today | Quarter | Error when refused |
|---|---|---|---|
| `LocalConnections` | 256 (`docs/limits.md`) | 64 | as the pool's full error today |
| `LocalNames` | 128 names (`local_socket.h:32`) | 32 | as today |
| `InFlight` | 4096 passed descriptors (`docs/limits.md`) | 1024 | as today |
| `PseudoTerminals` | 16 pairs (`User::MaximumPseudoTerminals`) | 4 | as today |
| `TmpBytes` | 4 MiB (`tmpfs.h:39`), all `/tmp` roots together | 1 MiB | `ENOSPC` |
| `TmpEntries` | 128 (`tmpfs.h:37`) | 32 | `ENOSPC` |
| `DiskFiles` | 1024 (`files.cpp:92`) | 256 | `EMFILE` |

"As today" means the error the call already returns when that pool is full, so no caller learns a new one. `Processes` refused is `EAGAIN`; `UserPages` and `KernelBytes` refused are `ENOMEM`, except a TCP ring, which does not grow (the segment is dropped and resent).

**5. Charge sites** (5.8's table, with the files): `Processes` and the record's `KernelBytes` in `SpawnChild` (`process.cpp:1397`), returned in `RemoveProcess` (`process.cpp:592`); `UserPages` beside `mapped_page_count` (`memory/user_mappings.cpp:244`) and `object_pages` (`process.cpp:4780`); a mapped region's page tables as an upper bound (one frame per 2 MiB it touches, plus three) in `memory/regions.cpp`; the pools where each takes an entry today. An object whose process is gone still gives back: `UnchargeObjectPages` (`process.cpp:4783`) returns early when the owner is gone today, which would leak, so the object keeps its `Payer`.

**6. The 33rd user.** A `SpawnWith` that gives a child a 33rd user with something charged is `EAGAIN`; no process is made. An account is free again when every count is 0.

**7. `/proc/accounts`.** Mode `0444`; one line per account with something charged: `<uid> <processes> <pages> <kernel bytes>`. M44's Task Manager reads it.

## 2. Signatures

```cpp
namespace FeatherOS::Accounts
{
enum class Resource : uint8_t { Processes, UserPages, KernelBytes, LocalConnections, LocalNames,
                                InFlight, PseudoTerminals, TmpBytes, TmpEntries, DiskFiles, Count };
struct Payer
{
    uint32_t user;
    bool confined;   // the process had a view when it was made
    bool helped;     // started by uid 0 through SpawnWith for this user: a sixteenth more
};
struct Limits { uint64_t each[static_cast<size_t>(Resource::Count)]; };
void Configure(uint64_t total_frames, uint64_t ram_bytes, const uint64_t* pool_sizes);
// False when a limit would be passed. uid 0 always true.
bool Charge(const Payer& payer, Resource resource, uint64_t amount);
void Uncharge(const Payer& payer, Resource resource, uint64_t amount);
// For SpawnWith: false when the user has no account and all 32 are in use.
bool Open(uint32_t user);
// Lines of /proc/accounts; the bytes written.
uint64_t Format(char* buffer, uint64_t capacity);
}
```

`ProcessRecord` gains `Accounts::Payer payer`, set before the record is published. Memory objects, local endpoints and names, pty pairs, tmpfs nodes, disk files and TCP connections gain a `Payer` copy.

## 3. Order

- **Spawn.** After `Derive` and before the record is published: `Open(user)` (`EAGAIN`), then `Charge(Processes, 1)` (`EAGAIN`), then the record's `KernelBytes` (`ENOMEM`). A later failure of the spawn gives each back in reverse order.
- **Exit.** In `RemoveProcess`, after the record is unlinked: the record's charges back. Nothing is freed under `accounts_lock`.
- **A map.** `ChargeLocked` (`user_mappings.cpp:238`) keeps its per-process test first, then `Charge(UserPages)`; on a refusal of the second, the first is undone in the same lock hold.

## 4. Invariants

- **A1** (I18) Every charge is given back exactly once, to the `Payer` that made it.
- **A2** A user's count never passes its limit, except by a sixteenth for a helped process.
- **A3** The sum over users other than 0 never passes three quarters of a pool or of the frames.
- **A4** (I19) Nothing is freed or allocated under `accounts_lock`.
- **A5** (I20) uid 0 is never refused by an account.

## 5. Edge cases

| Case | Result |
|---|---|
| A user's 129th process; a confined process past half of 128 | `EAGAIN`; `EAGAIN` |
| A uid 0 shell when a user is full | Starts |
| A new login of a full user | Starts (a sixteenth) |
| A 33rd user | `EAGAIN` at `SpawnWith` |
| A pool at its quarter | The pool's own error |
| A TCP ring that cannot be charged | Does not grow; the segment is dropped |
| An accepted network connection | Charged to the listener's user |
| An object outliving its process | Given back to the recorded payer |
| `setuid` of a process at its user's limit | Succeeds; nothing moves |

## 6. Tests

**T8, S5-1** (`tests/unit/kernel/accounts_tests.cpp`, new; tag `[accounts]`):
1. 200 000 random charges and returns against a model; each limit; the quarter, three quarters, the sixteenth and the confined half.
2. The 33rd account; an account freed at 0 and reused.
3. `[accounts][concurrency]`: four threads charging and returning, under TSan; totals 0 at the end (I18).

**S5-2** (host where it builds, else QEMU):
4. The page-table bound against the frames `MapObject` takes for 1, 2 and 256 regions.
5. A memory object freed after its process is reaped gives back its pages.

**T24, S5-4** (QEMU, `limittest`, new program; `tools/smoke/cases/security.py`), as uid 1000:
6. A spawn tree, waiting `sudo`s included, stops at 128 with `EAGAIN`; a uid 0 shell still starts; a login of the same user starts.
7. The same for local connections, names, ptys, `/tmp` bytes and entries, memory objects, 256 object regions, TCP sockets never read.
8. A second user is not affected; after a kill, its `/proc/accounts` line is gone and `MemFree` is back (I18).

**Mutations** (at most two per task): S5-1: the confined half not applied (1). S5-2: an uncharge skipped on one path, `RemoveProcess` (8, 5).

## 7. Files and steps

- **S5-1** (5 files): `accounts.{h,cpp}` (new), `src/kernel/CMakeLists.txt`, `tests/unit/kernel/accounts_tests.cpp` (new), `tests/unit/CMakeLists.txt`. Unit `[accounts]`.
- **S5-2** (8 files, risky: spawn and memory): `process.{h,cpp}`, `memory/user_mappings.cpp`, `memory/memory_object.{h,cpp}`, `memory/regions.cpp`, `kernel.cpp` (`Configure`); tests in `tests/unit/kernel/process/`. Smoke `MEMORY SHELL`.
  As built: the `Payer` lives in `UserProgram` (memory code sees only the program), set at link time. `Accounts::Open` runs early in `Spawn` and `Processes` then `KernelBytes` are charged at link; `RemoveProcess` gives back through `GiveBackProcess`. The page-table charge is `RegionList::TableFrames()` (distinct 2 MiB, 1 GiB and 512 GiB windows of the regions), kept in `UserProgram::table_pages` and synced after every region change; it never rises on an unmap, and image, heap and stack tables are not charged. Tables are not freed on unmap, so after map and unmap history the charge can be below the frames still held. `Configure` is called from `kernel_runtime.cpp` (where `Process::Initialize` is) with zero pool sizes until S5-3. process.cpp is not host-built, so test 5's process side is a source scan (`process_accounts_source_tests.cpp`).
- **S5-3** (9 files): `ipc/local_socket.{h,cpp}`, `ipc/local_socket_calls.cpp`, `terminal/pseudo_terminal.cpp`, `filesystem/tmpfs.cpp`, `files.cpp` (disk files), `network/tcp_connection.cpp`, `pipe.cpp`; their unit tests. Smoke `IPC NETWORK SHELL`.
  As built: pool sizes are set in `ConfigureAccounts()`. `LocalConnections` counts rings, not connections (a connection or socketpair is 2), so its pool is `MaximumBuffers` (512) and a user's quarter is 128 rings = 64 connections. The connector pays for both rings and the server endpoint; each endpoint keeps three payers (struct, ring, name) and gives each back to the one that was charged. `InFlight` is charged in `Send` when the files go into the queue and given back in `Read` (taken) or `Discard` (released or closed), by the payer the record keeps. Disk files: the first opener pays, the entry gives it back when its last use goes; the refusal is `ENFILE` as today, and the check before a create looks at the pool only, so a created file can still be refused at `AddUse`. tmpfs: the node's creator pays for its entry and for every byte of its capacity, whoever writes; a write the account cannot afford is short at the file's capacity (no partial fill of the account's last bytes). Pty and pipe pay from the opener (`Files::Caller::payer`, `Calls::Caller::payer`). TCP: `Sockets::Create` keeps the payer, `Connect` passes it to the connection and `DeliverTcp` passes the listener's to an accepted one; IP socket structs and datagram queues are not charged.
- **S5-4** (6 files): `filesystem/procfs.{h,cpp}` (`/proc/accounts`), `process.cpp` (source), `src/user/limittest.cpp` (new), `src/user/CMakeLists.txt`, `tools/smoke/cases/security.py`. Smoke `SECURITY`, then the full matrix.

## 8. Where security.md and the plan are wrong about the code

1. **`Charge` takes credentials in 5.8,** but 5.8 also charges the real uid at start for life. Credentials change with `setuid`; the `Payer` (item 2) does not.
2. **7.1 gives the confined half to S4.** It needs accounts, so it is here (S4's design, section 8, item 1).
3. **`UnchargeObjectPages` returns early when the owner is gone** (`process.cpp:4783`). With accounts that is a leak; the object must keep its `Payer`.
4. **No accounts code exists** (`accounts_lock` and `Accounts::` appear nowhere). The plan's rule "no new lock before S5" holds.

## Questions for the owner

1. **S5 before or after S4?** **Owner decided 2026-12-11: S4 fully, then S5.** Recommended was: merge S4-1, then S5, then the rest of S4, so M44's Task Manager gets `/proc/accounts` early.
2. **Is `/proc/accounts` readable by every user?** **Owner decided 2026-12-11: yes, counts only.** Recommended: yes, counts only. *You would notice:* a user sees how many processes another runs. *Cost of `0400`:* Task Manager shows only the own line.
3. **Is uid 0 listed in `/proc/accounts`?** **Owner decided 2026-12-11: yes.** Recommended: yes, as a fixed line, never refused.

## As built (S5-4)

- `/proc/accounts` (`filesystem/procfs.{h,cpp}`, source in `process.cpp`) lists one line per user with its charges and pools; a user's line goes when its last process is reaped (I18).
- `limittest` (`src/user/limittest.cpp`; `limittest t24`) runs first in the `SECURITY` smoke (`tools/smoke/cases/security.py`) as uid 1000 and prints `limittest: ` lines: the 128th process is refused with `EAGAIN` while a uid 0 shell and a login still start, then local connections, names, ptys, `/tmp` bytes and entries, memory objects, regions and TCP sockets, and a second user is unaffected.
- Charging as in the S5-2 and S5-3 notes above. Matrix: the S5 change touches shared code, so it needs the full matrix; not run (see `docs/status.md`).
