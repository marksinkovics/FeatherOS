# Rights: users, permissions, setuid

Branch `feat/rights` (worktree `../FeatherOS-rights`), cut from `feat/gui`. Design: `docs/design/security.md` (Q = its owner question, I and T = its invariants and tests, D = its decisions, sections by number). Order (7.4): S0, S1a, S1b, S2a, S2b, S3a, S3b, S3c, S6a, S6c before M43 A1; S6b with M43 A2; S7 with M43 A3 and A4. The owner approved S1 to S3 and S6 before M43, and setuid (Q6, Q2; 2026-11-30). A finished task gets its "done" sentence through the `finish-step` skill and its row in `docs/plans/gui-status.md`.

**Rules for every task:**
- First bring `feat/gui` in. Re-check the lines cited in "Claims to check first" for the step (the design was checked at `665ab3a`).
- D13: uid 0 with every right and no view gets what it got before. An existing expectation changes only if it is listed under "What breaks" below; any other is a stop (I20, T28).
- Derivation and rules are pure functions in `src/kernel/security/`, host-tested. `process.cpp` is not in the host build (`tests/unit/repro/process_lifetime_repro_tests.cpp:22`), so nothing with a rule in it stays there.
- `GUARDED_BY(process_lock)` on the `credentials` pointer. No `Credentials` or `View` is freed under a spinlock (I19). No new lock before S5.
- Nothing architecture-specific (5.0). Both architectures built with `KERNEL_TESTS=ON` before `quality.sh check`.
- New syscall, error and option numbers are the next free ones **at the merge** (after `ReceiveMessage` 82 and `SyscallErrorShuttingDown`). K2b to K2d take some too: the later lane renumbers.
- Each mutation is run, must fail the named test, and is reverted.
- `SpawnSetView` is `EINVAL` until S4. The view parts of T1, T3, T4, T18, T19, T20 and T22 move to S4; `Enter` keeps the place of the test (5.3 steps 1 and 2).

## Models

| Task | Worker | Design |
| --- | --- | --- |
| S2a, S3a-2, S3b, S3c, S6a-3 | **Opus design pass first** (`docs/design/security-<step>.md`, short: signatures, lock order, what is not settled below), then `sonnet`, `effort: "high"`, `sonnet` reviewer. S3b-3, S3b-4 and S3b-5 (every path call; owner, 2026-12-04) get an `opus` reviewer, after the `sonnet` one's fixes. S3c is also reviewed line by line on `opus` against 5.9's table | 5.3, 5.5, 5.9, 5.12 leave the points named in the tasks open |
| S1a-1 to S1a-3, S3a-1, S3a-4, S6c (risky: syscall ABI, terminals, setuid programs) | `sonnet`, `effort: "high"`, `sonnet` reviewer (S6c-2: `opus` reviewer) | 4, 5.2, 5.5, 5.6, 5.9. On a second failed fix round, retry on `opus` |
| S0, S1a-4, S1b, S2b, S3a-3, S3a-5, S6a-1, S6a-2, S6b, S7 | `sonnet`, `effort: "high"`, `sonnet` reviewer. S7-1 and S7-3 (the compositor as a deputy, the lock): `opus` reviewer | 4.6, 4.7, 5.7, 5.10, 7.3 |

## Open owner questions: what waits

| Question | Waits | Can start without it |
| --- | --- | --- |
| – | S0, S1a, S1b, S2a, S3a-1 to -3 and -5, S3b, S3c: none | all of them |
| 4 (removable volumes squashed and `noexec`; FAT16 programs run): **answered 2026-12-04, both yes (as recommended)** | nothing: S2b-2 may start | S2b-1, S2b-3, `MountSetuid`, `MountNoExecute` as flags |
| 9 (consoles while locked; the design lists it at S7): **answered 2026-12-04, the recommended answer (only consoles at a `login` prompt can be shown while locked)** | nothing: S3a-4 and S7-3 may start | – |
| 1 (who is the first user, when sessions stop being uid 0) and 8 (no stored accounts, `recovery`) | answered 2026-12-05, the recommended answers: nothing waits (S6a-3 still needs M38 merged) | all |
| 11 (`sudo`: no `sudoers`, 5 minutes) | answered 2026-12-05, the recommended answer: nothing waits | all |
| 5 (tighten existing disks) | answered 2026-12-05, the recommended answer: nothing waits | all |
| 12 (who draws the password dialog) | S7-4 | S7-1 to S7-3 |
| 7, 10, rest of 3 | later (7 must be settled before S7-2 fixes the apps' rights in 5.10's table) | – |

## S0. Conventions (M41 and M42)

| 7.1's item | State |
| --- | --- |
| Registry with `rights=`, `view=`, parsed and unused | M42 1.1, task A1b. Being written, uncommitted, in `../FeatherOS-shell` (`session/registry.cpp`, `ParseRights`, `ValidView`) |
| Launch API of app ID and descriptors | M42 D9 and 1.2, tasks A1b, A1c (with the documents' display names) |
| Dialogs return a `Document` | M42 1.11, tasks A9a, A9b. M41 A5d and A5e have no file dialog |
| Apps in their own session on `/dev/null` | M42 1.2, task A1c |
| Display socket close-on-exec | done (`client/socket_peer.cpp:92` in `feat/window-management`) |
| Roles as one question | M42 D2, `RoleTable::Of`, tasks A1b, A1c. Force Quit's `SO_PEERCRED` is M40 A1e |

- [x] S0. After M42 A1b is merged: the right names, their bit order and the `view=` grammar in one place, `src/user/security_names.{h,cpp}` (`featheros_user_support`, host-tested), used by the registry now and by init in S6a. Settle two differences: the registry's `uint32_t` rights against the 64-bit mask, `MaxViewEntries` 8 against `MaximumViewEntries` 16. Correct `security.md` 5.10: the launch request carries names of documents too; a gate is descriptor 3 (M42 D3), so the launcher's `SpawnLimitDescriptors` is 3 plus the gate or documents; and the claim about roles (S1b-2). Unit tests `session`.

## S1a. Credentials (risky: the syscall ABI)

"Credentials on every process, three uids and gids, all 0 with every right; `Credentials`, `SpawnWith` (identity, rights, descriptors, directory), `Restrict`, `SetUserIds`, `SetGroupIds`; the dispatch table and the gated operations, `WriteCharacter`; `ResourceChildren`; `/proc` fields; libc's getters and the `setuid` family."

- [x] S1a-1. Pure. New `src/kernel/security/{credentials,derive,rights}.{h,cpp}`: the object with its count, `Derive`, `ChangeIds`, `Restrict`, the `constexpr` rights table with its `static_assert`; a snapshot holder that T1's threads test. `src/user/syscall_abi.h` (4.1's structs with size asserts 64, 72, 16, 32); tests `derive_tests.cpp`, `rights_tests.cpp`; both CMake lists. D1, D2, D14, I1 to I4, 5.2. Tests T1 (without `WithBits`), T6 (the table). Unit tests `security`, TSan `[concurrency]`. Mutations: `Derive` or-ing rights (T1); `Restrict` leaving `permitted` or `base` (T1); `base` not applied after `setuid` (T1); a table entry set to none (T6).
- [x] S1a-2. Every process has credentials. `process.{h,cpp}` (pointer, snapshot per syscall, copied **before** the record is linked), `syscall.{h,cpp}` (`Handlers::rights`, the gate before the handler), `Credentials`, `Restrict`, `SetUserIds`, `SetGroupIds`, `Shutdown` and `WriteCharacter`, `NetworkSettings` in its handler; `syscall_tests.cpp`. `Dispatch` ends the program when `write_character` fails (`syscall.cpp:31`): `EPERM` must be a returned value. Linking takes non-null credentials as an argument, since T5's mutation "`WithBits` after the record is linked" cannot run on the host. I4, I12, T6. Smoke `SHELL POWER USER_PREEMPTION SMP`. Mutation: the check after the handler (T6).
- [x] S1a-3. `SpawnWith`, `SpawnLimitDescriptors`, `SpawnSetDirectory` (the search test comes in S3b), `ResourceChildren`. `process.cpp`, `files.{h,cpp}` (`Inherit` with a bound), `process_arguments.*`; libc `spawn.cpp`, `spawn_request.*`, `resource.cpp`, `<spawn.h>`; tests `process_arguments`, libc spawn (128 children, T15). I3, I23 (groundwork). Smoke `SHELL IPC`. Mutation: the descriptor bound off by one (`pin_tests.cpp` or a new inherit test).
- [x] S1a-4. `/proc/<pid>/status` lines (`procfs.*`, `drivers.cpp`), libc getters, `setuid` family, `issetugid` (arguments page `flags`, `src/user/process.h:17-31`), `<featheros/security.h>`; `hardening.cpp` gains the negative checks of T17 that need no second user (a child that calls `Restrict`), so `limits.py`'s "85 checks" changes; `docs/posix.md`. T10 (status lines), T15. Smoke `SHELL`.

## S1b. Peer credentials and names

- [x] S1b-1. `ipc/local_socket.{h,cpp}`, `local_socket_calls.{h,cpp}`, libc `socket.cpp` and headers, `unixtest.cpp`, `local_socket_tests.cpp`. "Peer credentials, the reserved names, `Ipc`"; D11, 5.7, I15, I16, T9. **Verify first:** `SO_PEERCRED` of a pair's end keeps the process ID (`unixtest.cpp:535`); a local socket cannot be passed over `SCM_RIGHTS` (`files.cpp:1829`), which M42's "nothing can pass a role on" needs too. Smoke `IPC COMPOSITOR`. Mutation: the copy read at `getsockopt` (T9).
- [x] S1b-2. After M42 A1c, in M42's lane: the role test. **Not as M42 D2 says** ("replaces its inside by the `Service` right and nothing else changes"): by D13 every uid 0 program has `Service`, so any console program would become the shell. The grant by process ID stays and says which role; `Service` is required beside it; `desktop` starts apps with `SpawnWith` without `Service`. `roles.*`, `compositor/transport`, `desktop_main.cpp`, M42's T5. Smoke `COMPOSITOR SHELL_UI`. Then the **full matrix** for S1.

## S2a. Owners and modes on disk (risky: filesystem writes)

Opus pass (`security-S2a.md`) settles: (1) the commit of cleared bits. The core has only `Sync()` (`write.cpp:1422`): `CommitTransaction` with a journal, groups plus a clean superblock on ext2; and `ChangeAttributes` ends at `StoreInode` (`write.cpp:1380`). The design wants the inode flushed on ext2: use `Sync` after such an open, or a new per-node call; say what a failed flush leaves. (2) Reserved blocks: the core's `Write` has no caller, and the writer is the opener of a descriptor; who may take them, and what orphan cleanup, journal replay and directory growth may take. (3) 206 lines in the core's tests and `fscli` call `Create` and `MakeDirectory`: the virtual gains owner and group, the mode-only form stays as a wrapper.

- [x] S2a-1. Core: creation with owner and group in the same transaction. `fs/core/include/fs/filesystem.h`, `ext/namespace.cpp`, `ext2_filesystem.h`, `fat/` (ignores), `fscli/main.cpp` (as today: 0), tests. I9, T12 (creation, `SetAttributes`, a crash image). ctest `fs.core:*`. Mutation: owner in a second step (T12).
- [x] S2a-2. Core: the bits (stored; cleared on the disk when the call returns, journal and ext2), reserved blocks. `write.cpp`, `allocation.cpp`, `transaction.cpp`, `ext_transaction_crash_tests.cpp`, `ext2_write_tests.cpp`. I5, T12 (`debugfs`, `e2fsck -fn`). Mutation: the clearing not committed (T12).
- [x] S2a-3. Kernel: `core_driver.*`, `filesystem.h`, `vfs.*`, `files.{h,cpp}`, `process.cpp`, `syscall*`: `Open`'s mode, `OpenExclusive`, the file mask, `ChangeMode`, `ChangeOwner`, clearing after `AddUse` (not enforced yet, "Attributes" by owner or uid 0). 4.1, 4.2, 5.3 "Clearing the bits". T4 (clearing), T12. Unit tests `filesystem`, `files`. Mutations: bits kept on a write open, or cleared before `AddUse` (T4); `ChangeMode` under a writer (T4).
- [x] S2a-4. libc `chmod`, `chown`, `lchown`, `umask`, modes of `open`, `creat`, `mkdir`, `O_EXCL` (`unistd.cpp`, `stat.cpp`, headers), `file_copy.cpp` (`cp` takes the source's mode), the changed patterns below, `docs/posix.md`. T15. Smoke `SHELL STORAGE ROOT ROOT_DISK USB_STORAGE AHCI`. Then the **full matrix** (ext writes, libc).

## S2b. Owners and modes elsewhere

- [x] S2b-1. tmpfs (owner, group, mode; `/tmp` `1777`), devfs (4.7's table), procfs (D8, `kmsg` `0440`), initramfs (modes of the archive). `tmpfs.*`, `devices.*`, `drivers.cpp`, `procfs.*`, `initramfs.{h,cpp}`, `virtual_files_tests.cpp` (pins at 511-545), `filesystem_tests.cpp` (its archives use `0644`, line 188). **Verified 2026-11-30:** the x86-64 archive has `0755` on all 92 programs; macOS bsdtar keeps `04555` on the file's own entry but writes a PAX `x` header without it, so modes come from type `0` entries only. Still to verify: GNU tar, and the owner's execute bit on a Linux build host. I17, T10, T11.
- [x] S2b-2. **Q4.** Mounts: `MountNoExecute`, `MountSetuid`, `MountOwner` with the 24-byte request, squash, `/proc/mounts`, `mount -o suid,noexec`. `vfs.*`, `mount_table.*`, `core_driver.*`, `process.cpp` (3262), libc `mount.cpp`, `user/mount.cpp`. D9, I11, T12 (squashed), T4. Both "to verify in S2" items that remain are answered: no smoke case pins `-r--r--r--`, and the FAT16 parts of `ext2.py` and `storage.py` start no program from it; check the USB cases once more. Mutation: the mount's flag ignored on a remount (T4).
- [x] S2b-3. Programs `chmod`, `chown`, `id`, `whoami` (`add-program` skill; numbers until S6a), `ls -l` unchanged. Smoke `SHELL STORAGE USB_STORAGE`. Then the **full matrix**.

## S3a. Enforcement beside files (risky: terminals, lifetimes)

- [x] S3a-1. Signals: `security/signal_rule.{h,cpp}` (pure: owner, id, group, session, descends, init), `KillSyscall`. 5.6, D2, I13, T7. Smoke `SHELL`. Mutations: no uid test for the group (T7); the owner rule by the effective uid (T7).
- [x] S3a-2. Devices and terminals: `OpenDeviceLocked`, `AccessGroup`, the hang-up generation, `AcquireTerminal`. `files.*`, `terminal/*`, `console.*`, `process.cpp`, `devices.*`, tests `terminal`, `pseudo_terminal`. 5.5, D3, I14, T9b, T11. Opus pass first: a service with `user=` holds `/dev/tty1` open for writing (4.6, "so its messages stay"), but 5.5's generation kills every older console descriptor when tty1's shell exits (`restart.py` does that), so `dhcp` would fall silent: only init's static console file is exempt (`files.cpp:1012`). Decide which descriptors are exempt. Also: which lock guards the generation beside `terminal.lock` and `process_lock`. Needs M38 merged (`terminal.cpp`, `console.cpp`). Smoke `SHELL GRAPHICS INPUT COMPOSITOR`. Mutations: `AnyGroup` for all (T9b); no generation in the open file (a new T9b case until T25).
- [x] S3a-3. `MayUseAddress` in `Connect`, `SendTo`, `Bind`, `Listen`; `network/socket*`, `process.cpp`, `rights_tests.cpp`. T6 (ports). Smoke `NETWORK`.
- [x] S3a-4. **Q9.** `TerminalControlHoldSwitch`. `console.*`, `terminal/*`, `syscall_abi.h`. I21, T9b.
- [x] S3a-5. `sectest` and the mode `SECURITY_TEST` (cases as uid 1000 by `SpawnWith`): T17, T18, T19, T23 without Force Quit and views. New `src/user/sectest.cpp`, `tools/smoke/cases/security.py`, `smoke/cases/__init__.py`, `matrix.py` (new variable and its clearing), `build.sh`. Smoke `SECURITY` on both. Then the **full matrix**.

## S3b. Enforcement of files (risky: every path call)

Opus pass (`security-S3b.md`): `Authorized`'s signatures for the 17 functions and 19 walks, the two-path calls, `Mount`/`Unmount`/remount with the namespace lock, where the walker takes a volume's lock at a link and at `..`, `StatChain`'s buffer (the 16 KiB kernel stack), the cost per `ReadDirectory` index.

- [x] S3b-1. `security/access.{h,cpp}` (`MayAccess`, sticky, owner rules, pure) and `Driver::StatChain` with its default and the core's (`filesystem.*`, `core_driver.*`, `drivers.cpp`); tests. D4, T2. Mutation: the group class falling through (T2).
- [x] S3b-2. Mechanical: `Files::` path calls take `const Security::Credentials&`; `Authorized` replaces `Resolved` and `VolumeHold` with no check yet. `files.{h,cpp}`, `process.cpp`, about 10 host test files through one helper with `Security::Kernel`. No behaviour change: unit tests and smoke `SHELL STORAGE` identical.
- [x] S3b-2a. (owner, 2026-12-04) A recording fake driver: `VFS::RegisterVolume` takes any `Driver`; `vfs.*`, a test fake under `tests/unit/kernel/`. Before S3b-3; see `docs/design/security-S3b.md` 7 (T4/T5 tests).
- [x] S3b-3. (also `vfs.*`: the `ReadDirectory` split, owner 2026-12-04) The checks in `Enter` and in `path_walk.cpp`. 5.3 steps 1 to 6, I6, I7, I8, T4, T5. TSan. Mutations: checking before the lock (T5); skipping one directory (T4).
- [x] S3b-4. Sticky, link, `OpenCreate`, squashed-link and hard-link rules, `OpenNoLinks`, moving a directory. T4. Mutations: the link rule exempting uid 0 (T4, T21); `Link` without write (T4).
- [x] S3b-5. The execute bit and `noexec` in `ProgramFile::Open`, the `SpawnWith` directory, `Access` and libc `access`; `sectest` T16, T21, T22; the test stays uid 0 for everything else. Smoke `SECURITY SHELL STORAGE ROOT USB_STORAGE NETWORK`. Then the **full matrix**.

## S3c. Setuid (risky: the only way to uid 0)

The bit is on no shipped file until S6c. Opus pass: what `ProgramFile::Open` hands on of the one node (mode, owner, mount), the order in `Process::Spawn` before the record is linked, a missing descriptor 0 to 2, and how T5's second point is reached on the host.

- [x] S3c-1. `WithBits` (pure), `CredentialSetId`, T1's remaining sequences. Mutations (T1): no `Elevate` test, an effective 0 as "became 0", resetting by change instead of by difference.
- [x] S3c-2. `Process::Spawn`, the resets of 5.9's table (environment, descriptors, mask, dispositions, limits, umask), the initramfs's bits, `AccessGroup` and `MaySignal` by the real uid and the owner. `process.cpp`, `files.*`, `signals.*`, `initramfs.*`, `process_arguments.*`. I1, I5, I23, I24, T5, T7, T9b. Mutations: the mode taken from a second lookup (T5); the terminal rule using the other uid (T9b).
- [x] S3c-3. `settest` and T20 on an ext2 mounted with `MountSetuid`; the copies on the root, FAT16, `/tmp`, a squashed and a plain ext2. `sectest.cpp`, `settest.cpp`, `security.py`. **Verify first:** `settest`'s stripped size fits vda6 (8 MiB). Mutations: one per reset and per condition (T20), the directory checked after the bits (T20). Smoke `SECURITY SHELL`. Then the **full matrix**.

## S6a. Accounts and boot (risky: the boot order)

- [x] S6a-1. Pure: `src/user/auth/` (SHA-256, PBKDF2, `passwd`/`group`/`shadow` parsing, attempts; tickets wait for **Q11**), libc `getpwnam`, `getpwuid`, `getgrnam`, `getgrgid`, names in `ls -l` and `id`. This is M43 A1's hash and file: M43 A1 shrinks to nothing but Settings' use, correct `gui-plan.md` and the roadmap. T14 (RFC 7914, `hashlib`), T15. Unit tests `auth`.
- [x] S6a-2. Init: `key=value` options, `login`, `restart=keep`, descriptors of a service with `user=`; `/tmp/.auth`; the first accounts and `security-version` 1 (**Q1**), `useradd`. `init.cpp`, `init_config.*`, `useradd.cpp`, `security_names`. Users are looked up after the accounts exist. 4.6, I22, T13. Smoke `SHELL STORAGE ROOT`.
- [x] S6a-3. **Q8.** `VFS::LoadRootAccounts` and the word `recovery`. `vfs.*`, `kernel_runtime.cpp`, `boot_options.*`, `init.cpp`, `boot_options_tests.cpp`. 5.12, I22, part of T29. Needs M38 merged. Opus pass: a crash between the files and `security-version`; init restarted by the kernel; a FAT16 root. Smoke `ROOT ROOT_DISK NODISK SHELL` (read-only, ext2, ext3, empty, unusable root, RAM).

## S6c. `sudo`, `su`, `passwd` (risky: setuid programs). Needs S3c, S6a, not S6b

- [x] S6c-1. `passwd`, `TerminalControlFlush`, libc `tcflush` (missing today). 5.9 "passwd", rename only. Mutation: writing in place (T20b).
- [x] S6c-2. `su`; `sudo` and its tickets (**Q11**). Signals, terminal stops, `WUNTRACED`. Mutations (T20b): `SIG_IGN` in `sudo`; no `WUNTRACED`; a stop signal left open with a lock held.
- [x] S6c-3. `build.sh`: the bit on the three after the strip and before the `tar` (line 373), not in the disk's `/bin` (362-365); a check script over the archive and the image that fails on any other bit; T20b in `SECURITY`. `debugfs` and `create_test_disk.py` keep writing `0755`. Smoke `SECURITY SHELL ROOT`. Then the **full matrix** for S6a and S6c (the build, the image).

## S6b. `login`, daemons, migration (with M43 A2)

- [x] S6b-1. `login` and the policy in use. 5.10, T25. Mutation: falling back to a shell (T29).
- [x] S6b-2. The daemons' users in `initramfs/init.conf` (`_dhcp`; `ntp` and `httpd` where started): `dhcp` opens only `/dev/random` (`dhcp.cpp:80`), so `_dhcp` needs no file right. **Every** mode runs it: `boot.py:49` waits for `dhcp: leased`, and a root without accounts must not make the line invalid. Smoke `NETWORK ROOT NODISK SHELL`.
- [x] S6b-3. **Q5.** Migration of 7.3. T27 (an image made by `debugfs`). The list and the key (7.3): the key is never asked in tests, whose disks carry `security-version` 2.
- [x] S6b-4. `create_test_disk.py`: `/etc/{passwd,group,shadow,security-version}` with owners and modes by `debugfs`, `/home/feather` as 1000; `tools/smoke` and `fscli` need nothing else (`fscli` writes uid 0). T29. Smoke `SECURITY SHELL STORAGE ROOT ROOT_DISK`. Then the **full matrix**.

## S7. The desktop's wiring (with M43 A3 and A4, after M42)

- [x] S7-1. Roles and Force Quit by `PeerCredentials` (5.10, T31). Under D13 every client of `WM`, `COMPOSITOR` and `SHELL_UI` is uid 0, and "never to a peer that is uid 0" would end their Force Quit checks: start those clients as uid 1000 with `SpawnWith`. Mutation: the number a client supplied.
- [x] S7-2. `desktop` as launcher (rights per entry, `ResourceChildren` 128 instead of M42's 14, `issetugid` in the client library); settle Q7's rights of unconfined apps. T31.
- [x] S7-3. The lock and the switch hold, the greeter through `desktop` (**Q9**; after S3a-4). I21, T30.
- [x] S7-4. Removable disks (T26; its plain-mount half may run in S3c) and Settings' password path (**Q12**). Mutation: the mount point from the label (T26). Then the **full matrix**.

**Later, listed only:** S5 (accounts and limits, T8, T24; until then a user can fill `/tmp`, also against `sudo`), S4 (views, T3), S8 (portal, T32).

## What breaks, and how it stays uid 0

- The tests and the default `init.conf` consoles stay uid 0 (D13, Q1): `console`, not `login`. Cases that want a user get it from `sectest` by `SpawnWith`, or a `login` line written into `/etc/init.d` in the first boot, as M42 does for `desktop`.
- **Would break if the shell were not uid 0, so must not change:** `mount`, `eject`, `net`, `date -s`, `cp` to `/bin`, writes to `/etc` (parts `mounts`, `ext2`, `ext4`, `remount`, `root_programs`, `limits`), `/proc/<pid>/maps` (`aslr`), `dmesg`, `/dev/ttyN`, all `hardening` checks.
- **Expectations that change:** `ext2.py:97` and `ext4.py:55` (design 7.2), **and `libctest.cpp:887`** (`0666` of an `fopen` in `/home`, not in 7.2), `limits.py` ("85 checks"), `virtual_files_tests.cpp:511-545` (devices, `/tmp`), `docs/posix.md` 230 to 251.
- `cp` of a program (`limits.py:12-16`, `root_programs.py:22-25`) runs as uid 0 and passes either way (D4).

## Smoke and matrix

`SECURITY_TEST` cases: both architectures in Debug, x86-64 in Release (three, the next free numbers; `feat/boot-splash` uses up to 147), clearing the new variables elsewhere. Full matrix after S1b-2, S2a, S2b, S3a, S3b, S3c, S6c, S6b, S7: nine runs, all needed (kernel, libc, ext writes, the build and image). Between them: unit tests, `quality.sh check`, the named modes on both.

## Order and lanes

- **One lane,** in the order above; `process.cpp`, `files.cpp` and `syscall*` change in nearly every task, so no second rights lane for the kernel. A second worker may take S0, S2a-1, S2a-2 (core), S6a-1 (pure), S2b-3 and S3b-1 in parallel.
- **M40 and M42:** `src/user/desktop/`, `src/user/ui/`, `wintest`, `compositor.py`; S1a to S3c and S6a touch none of these (S1b-1 shares `unixtest.cpp`). Shared lists, merge at the end: `build.sh`, `src/user/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `matrix.py`, `smoke/cases/__init__.py`, `shell.cpp`. S1b-2 waits for M42 A1c, S7 for M42's end.
- **M38** edits `process.cpp`, `kernel_runtime.cpp`, `console.*`, `terminal.*`, `boot_options.*`: merge it before S3a-2, S3a-4 and S6a-3; S1a may start before. **K2b to K2d** edit the scheduler and syscalls: not together with S1a-2 or S1a-3.

## Claims to check first

| Claim | Where, and what the code says |
| --- | --- |
| A spawned record is linked before its credentials and load | `process.cpp:4376-4406`: linked at 4376, so credentials must precede it |
| `EPERM` from `WriteCharacter` | `syscall.cpp:22-32`: `false` is `Action::Invalid`, which ends the program |
| 17 functions and 19 walks | `files.cpp:962-2839`, confirmed; also `ResolvePath` (2615) and `ProgramFile::Open` (2833) |
| One writer excludes everyone | `files.cpp:194-213`, confirmed |
| A rename onto an open file is `EBUSY` | `files.cpp:2437-2459` |
| `SCM_RIGHTS` refuses only local sockets and the framebuffer | `files.cpp:1819-1845`, confirmed; terminals travel with their generation (S3a-2) |
| ext owners: created as 0 | `ext/namespace.cpp:91-93`; changed at `ext/write.cpp:1365-1390` |
| Reserved blocks | `ext/allocation.cpp:307` |
| `Sync` is the only commit call | `ext/write.cpp:1422` |
| Initramfs modes are not read today | `initramfs.cpp:13-31` (header field unused) |
| Walker checks at a link and at `..` | `path_walk.cpp:196`, `151` |
| `AnyGroup` for any other session | `terminal.cpp:516-519` |
| `SpawnRequest` flags 8 to 128 are free | `syscall_abi.h:108-111` (group from bit 32); `OpenExclusive` 1<<9, mount flag 8: free (`:152-185`) |
| PATH puts `/system` last | `initramfs/init.conf` |
| tmpfs has 128 entries for all roots | `tmpfs.h:26`: the account files and `/tmp/.auth` count in it |

## Conflicts to settle (from the plan's writing, 2026-11-30)

- M42 D2 (a role replaced by the peer's `Service` right) against D13 (every uid 0 program has `Service`): S1b-2 keeps the grant.
- Force Quit "never to a peer that is uid 0" against uid 0 test clients: S7-1 starts them as uid 1000.
- `security.md` 4.6 against the console generation of 5.5 (a service's descriptor on tty1): S3a-2.
- `libctest.cpp:887` is a third changed pattern beside 7.2's two.
- M43 A1 is covered by S6a-1 and S6c-1.
- T5's second case and T7 cannot run on the host as written (`process.cpp` is not host-built); the tasks name what replaces them.
- Reserved blocks have no mechanism in the core (S2a).

## Run log

- S1a-1 (2026-11-30, sonnet high, 2 fix rounds, the second one rule): done; `[security]` 22 cases, full unit tests 3356 after the last edit, `quality.sh check`; TSan and KERNEL_TESTS builds of both before the last rule (groups). The reviewer found a lost update (two threads changing credentials at once could bring back a right one had cut): `Slot::ReplaceIf` swaps only what its caller saw, with tests that fail on the old swap. Also fixed: `KeepId` in a spawn's ids, the kernel's own object could be freed, the table's `ReadLine` and terminal calls (Handler, as 5.5), the test that parses the syscall header. Decided: groups go too when the real uid leaves 0 (design I1, 5.5 and 5.9 changed). Mutations caught: 10 of 10. For S1a-2: `Slot::Detach()` under `process_lock`, release after it; a View's count joins `Release` in S4.
- S1a-2 (2026-11-30, sonnet high, 1 fix round): done; 3388 unit tests after the last edit, `unit-test-tsan`, `quality.sh check`, KERNEL_TESTS builds of both, Release x86-64; `SHELL`, `POWER` shutdown and reboot, `USER_PREEMPTION`, `SMP` on both, `MEMORY` on x86-64 (the first three also after the fix round on x86-64, in part). Syscalls 83 Credentials, 84 Restrict, 85 SetUserIds, 86 SetGroupIds. The reviewer found no exploitable defect; the gate follows the table (it had a list that would have failed open), and a gated call without a handler is `EPERM`. Departures: each syscall decides on one snapshot, not one for its whole time (I4 per decision); `WriteCharacter` is `EPERM` for a real uid other than 0 until S3a's terminal rule; a plain `Spawn` by a parent that is gone is `NoResources` (it used to start as init). Mutations: gate after the handler caught; credentials attached after linking not observable on the host (guarded by `LinkLocked`'s signature). Owed to S1a-4: the QEMU checks of Restrict, SetUserIds and the gate (the reviewer's missing tests 1, 2, 4 and the leak count).
- S1a-3 (2026-12-01, sonnet high, 1 fix round): done; `check.sh` with both architectures and the full unit tests after the last edit, `unit-test-tsan`, `SHELL IPC SMP USER_PREEMPTION` on both (POWER and Release x86-64 before the fix round). Syscall 87 `SpawnWith`, `ResourceChildren` (`RLIMIT_NPROC`, default 16, at most 128 with Identity). The reviewer found a race (credentials taken before the disk work: a Restrict by another thread did not reach the child): re-checked before the link; an identity-only spawn to another uid drops Service and Identity (design 5.9); the cap is clamped and full is `EAGAIN` (was `ENOMEM`, also for uid 0). Found beside it: libc's file actions left a close-on-exec descriptor inheritable (fixed). libctest 704 and 692 checks. Mutations: 6 of 7 caught (the re-check's placement in `process.cpp` has no deterministic test). Also for later: S3b's search check of the requested directory goes before the program is opened.
- S1a-4 (2026-12-01, sonnet high): done; 3411 unit tests, `unit-test-tsan`, `quality.sh check`, KERNEL_TESTS builds of both; `SHELL` and `IPC` on both, POWER=shutdown on x86-64 (the x86-64 SHELL run after the last code change; a comment reflow came later). `setuid`/`setgid` decided in one step (`SetIdsPosix`), because libc's two-step form raced between threads; `getlogin` is root or `ENXIO` until accounts exist; `feather_peer` comes with the peer credentials of local sockets (S1b). hardening 94 checks, libctest 714 and 702, with the owed QEMU checks of Restrict, the gate, the drop and a live-credentials count (`/proc/stat` `Credentials:`). Mutations 5/5; `issetugid()` end to end waits for S6c's `settest`. Not run: Release, AArch64 POWER.
- Night matrix (2026-12-01, `5366835`, through S1a-4): 159 of 159 in 1098 s.
- S1b-1 (2026-12-01, sonnet high, 0 fix rounds): done; 3417 unit tests, `unit-test-tsan`, `quality.sh check`, KERNEL_TESTS builds of both, `IPC COMPOSITOR` on both after the last code edit (then two comments only). Verify first: a pair's end keeps the process ID, and a local socket cannot be passed (`EINVAL`), both tested. Socket option 4, no new syscall; `SO_PEERCRED` now gives the effective ids (0 before; nothing here but `unixtest` uses it, and the compositor of the M40 and M42 lanes reads the process ID only), `feather_peer` the whole copy; `unixtest rights` in the IPC smoke. "uid 0" for `feather-` names is real and effective 0 with `Service`. The reviewer found no defect. Accepted: a holder of an inherited listener may `listen` again and replaces the reported credentials by its own (never raises them); 128 ordinary names fill the table so a reserved bind fails (older; for S4's charges). Mutations 3/3. Design 5.7's line numbers are old. Not run: Release.
- S2a design (2026-12-01, Opus): `docs/design/security-S2a.md`, which corrects `security.md` (its section 9); claims on `Sync`, `AddUse` and the 0:0 owner checked in the code. One owner question with a recommended answer taken (a failed flush on ext2 without a journal keeps the mount `rw`).
- S2a-1 (2026-12-01, sonnet high, 1 fix round, tests only): done; 3427 unit tests and `quality.sh check` after the last edit, KERNEL_TESTS builds of both, `STORAGE SHELL` on both (code unchanged since). The owner and group are in the one inode write before the entry; the mode-only forms stay as wrappers, so no caller changed; `Reserve` is declared and read by nothing. The reviewer found no defect; the sweeps ran `debugfs` twice per name (up to 75 s a case), now once per image with every cut kept (most cases under 25 s, `SetAttributes` up to 35 s in a full run), and e2fsck's replayed copy is checked too. Mutations 3/3 (the second-step owner shows without a journal only: with one it is the same transaction).
- S2a-2 (2026-12-01, sonnet high, 0 fix rounds): done; 3445 unit tests and `quality.sh check` after the last edit (1368 s under heavy host load; the new cases take 37 s at most), KERNEL_TESTS builds of both, `STORAGE ROOT SHELL` on both. The reviewer found no defect and no path by which a dropped bit returns. Departures: `ClearSetIdBits` of a directory or link is `InvalidArgument`; the `06000` mask without a replay is for every node type; the flag is set for regular files only. Accepted: a refused write past the reserve leaves an empty indirect block on a block-mapped volume without a journal (e2fsck clean, the reserve untouched). Not tested: out of memory at the commit, the extent split at the reserve, an ext4 orphan file at no free block (no allocation-failure hook). Mutations 7/8: the scope left `Keep` after a call is not observable, since no call outside a scope allocates. For S2a-3: `ChangeOwner` must pass `mode & 01777` in the same `SetAttributes` (an owner-only change keeps the bits and sets no flag).
- S2a-3 (2026-12-01, sonnet high, 0 fix rounds): done; 3456 unit tests, `unit-test-tsan`, KERNEL_TESTS builds of both, `STORAGE ROOT IPC SMP` and POWER=shutdown on both, `SHELL` on both after the last pin edits (the commit's lint covers those). Syscalls 88 `ChangeMode`, 89 `ChangeOwner`, 90 `SetFileMask`; `Open` counts the file, clears the bits, then publishes (J1). The default mask 022 makes new files 0644, so three pins of S2a-4's list changed here (`libctest.cpp:889`, whose check compares the inode and the mode, `ext2.py`, `ext4.py`). The reviewer found no defect. Accepted: a racing thread that takes the last slot after the clear makes the open `EMFILE` with the bits off; a `chown` naming the present ids writes the inode. Mutations 7/7 ("reserve from the writer" has no meaning: `Files::Write` takes no caller; always and never granted were tried). Not tested: `ENFILE` with set-ID bits on ext, the three handlers end to end (`process.cpp` is not host-built; S2a-4's `libctest` covers them). For S3b: created files have no execute bit; check every creator of programs before execute is enforced.
- S2a-4 (2026-12-01, sonnet high, 0 fix rounds; stopped once at the owner's limit on agents and resumed): done; `SHELL STORAGE ROOT ROOT_DISK USB_STORAGE AHCI` on both, and after the last edit `check.sh` with `SHELL` on x86-64 (both builds' lint, full unit tests). libctest 756 and 744 (+42), hardening 94. `touch`, the shell's redirects, `fetch` and `script` ask for 0666 so the mask decides (not in the design). Not here: `fchmod` and `fchown` (no descriptor call in the kernel); M42's saved documents use `chmod` of the temporary before the rename. Accepted: Swift's two-argument `open` with `O_CREAT` makes a file with no permission bits (documented; no Swift program does it). Owner, 2026-12-01: an ext2 mount without a journal stays `rw` after a failed flush. The full matrix is the night's.
- Night matrix (2026-12-02, `b4d32b7`, through S2a-4): 159 of 159 in 1118 s.
- Night matrix (2026-12-04, `b547f98`): skipped, docs only since green `b4d32b7`.
- S2b-1 (2026-12-04, sonnet high, 0 fix rounds, no reviewer): done; full ctest after the last pin fix, KERNEL_TESTS builds of both, `quality.sh check`, `SHELL` on both. Pins changed on purpose: `/tmp` 01777, kernel-caller tmpfs files 0666 and dirs 0777, T4 17 (chmod of `/tmp` succeeds). Now: chmod/chown work on tmpfs (set-ID bits dropped), `/proc/<pid>/maps` 0400, `kmsg` 0440, `/system` programs 0555, `/dev` and `/dev/pts` 0755, pts owner set in `OpenDeviceLocked`, the archive keeps 04000 only. Unverified: GNU tar and the owner execute bit on Linux, pts owner end to end. The unit binary must run through ctest (one process pollutes).
- S2b-3 (2026-12-04, sonnet high, 0 fix rounds, no reviewer): done; `quality.sh check`, KERNEL_TESTS builds, `SHELL STORAGE USB_STORAGE` on both; full matrix 158/159: `154_x86_64_splash_handover_early` is M38's latched `End::Owner` race, fixed by `ffb3004` on `feat/gui` (not in this lane; merged next), not this lane's code. Programs `chmod` (no `-R`), `chown`, `id`, `whoami` print and take numbers only until S6a-1; `file_mode.{h,cpp}` host-tested; smoke part `permissions`.
- S3a-1 (2026-12-04, sonnet high, 0 fix rounds, no reviewer): done; `[security]` 65 cases, `[signal]` 11, `quality.sh check`, KERNEL_TESTS builds of both, `SHELL` on x86-64 (aarch64 `SHELL` with S3a-2). `security/signal_rule.{h,cpp}` pure, `KillSyscall` on a credentials snapshot. Mutations 2/2 (T7). Accepted: a target whose credentials are gone gets owner 0; no QEMU test of `kill` for another uid until S3a-5's `sectest`; uid-0 senders still need descent, group or the Signal right (5.6).
- S3a-3 (2026-12-04, sonnet high, 0 fix rounds, no reviewer): done; `[security]` 67 cases, `quality.sh check`, KERNEL_TESTS builds, `NETWORK` on both. `Security::MayUseAddress` in `rights.{h,cpp}`, wired in Bind, Connect, Listen and `SendIpMessage`; no port rule (5.9: the right alone decides). Mutations: none planned.
- S6a-1 (2026-12-04, sonnet high, rights2 lane): done; 4049 unit tests, `quality.sh check`, KERNEL_TESTS builds, `SHELL` on both. `src/user/auth/` (SHA-256, PBKDF2, passwd/group/shadow parsing, attempts; tickets wait for Q11), libc `getpw*`/`getgr*`, names in `ls -l` and `id`.
- S3b-1 (2026-12-04, sonnet high, 0 fix rounds, no reviewer): done; `[access]` and `[statchain]` 9 cases, 4076 unit tests, `quality.sh check`, KERNEL_TESTS builds of both; no caller yet, so no QEMU. `security/access.{h,cpp}` pure rules, `Driver::StatChain` (default and core). Mutation 1/1 (T2). Reused `InGroup` from `credentials.h`; a missing component before the last gives `NotDirectory`; `MayLinkHard` needs a regular file.
- S3a-2 (2026-12-04, sonnet high, 0 fix rounds, sonnet reviewer: no defects): done; 4084 unit tests, `unit-test-tsan` `[concurrency]`, `quality.sh check`, KERNEL_TESTS builds of both, `SHELL GRAPHICS INPUT COMPOSITOR` on both. Mutations 2/2 (T1, T5). Console hang-up generation, `AccessGroup`/`Outsider`, `OpenDeviceLocked` refusals and stamps, `AcquireTerminal` stamp check; ptys unstamped (owner, 2026-12-04). Accepted: a write-only console/pty open by a session leader no longer becomes its controlling terminal; `Release` also drops a pty's input queue; stale descriptors get `EIO` on `tcgetattr`/`tcgetpgrp`/`TIOCGWINSZ`; poll for an `Outsider` still reports R|W while `HasInput` is false. Added `SyscallErrorAccessDenied` and `EACCES`.
- S3b-2a (2026-12-04, sonnet high, 0 fix rounds, no reviewer): done; 4078 unit tests, `quality.sh check`, KERNEL_TESTS builds of both; no QEMU. `VFS::RegisterVolume(Driver&, type, source)` overload, `RecordingDriver` fake in `tests/unit/kernel/filesystem/` (records calls, hook per driver call). The named pause points `"enter.walked"`/`"walk.link"` are S3b-3's (combine with `Files::Testing::SetPauseHook`).
- S3b-2 (2026-12-04, sonnet high, 0 fix rounds, no reviewer): done; full unit suite, `quality.sh check`, KERNEL_TESTS builds of both, `SHELL STORAGE` on both; no behaviour change. `Authorized` (Enter, EnterPair, Check, Hold; `Also` a stub) replaces `Resolved` and `VolumeHold(const char*)`; `WalkGate` (Leaving, ReadLink) in `vfs.h`/`path_walk.cpp`, the kernel gate always passes; every `Files::` path call takes `const Caller&`; `tests/unit/kernel/files_caller.h` and a static grep test (`files_source_tests.cpp`). The worker saw 61 of 254 `filesystem_tests` cases fail in ONE process (state left by earlier cases; each passes alone, ctest runs per case): not compared with the base.
- S3c-1 (2026-12-04, sonnet high, 0 fix rounds): sonnet high: derive/set_id unit tests (29 cases), lint green; mutations I1, I2 caught. Departure: permitted/base reset only on non-0 to 0 (owner decision 1).
- S3a-5 (2026-12-04, sonnet high, 1 fix round): 3994ecc, sonnet high + sonnet reviewer (fixes applied by coordinator): unit tests, lint, SECURITY on both arches green (run in a separate worktree). Full matrix waits for the end of S3a.
- S3a-4 (2026-12-04, sonnet high, 0 fix rounds): sonnet high: T9b unit tests (11) and terminal/security/devices (93), lint green; no smoke (T30 is S7). Accepted limit: Show reads the target's session before display_lock (lock order), so a login completing at that instant can slip past the hold.
- S6c-1 (2026-12-05, sonnet, 1 fix round): sonnet worker and reviewer; SHELL SECURITY both arches green; accepted: no sync after rename, EBUSY and -S edges untested until S6c-3
- S6b-1 (2026-12-05, sonnet, 1 fix round, partial, not ticked): `login` program, `PromptLine` and fail-closed checks done; SHELL SECURITY both arches green; mutation 1/1. Waiting: init's `login` policy and `restart=keep` (S6a-2, Q1), T25/T29 smoke (S6b-4). Accepted: no delay or counter at login, first-match for duplicate lines.
- S6b-4 (2026-12-05, sonnet high, 1 fix round): sonnet worker and reviewer; SECURITY SHELL STORAGE ROOT ROOT_DISK both arches green; owed: full matrix (before this lane merges)
- S6a-2 (2026-12-05, sonnet high, 1 fix round): sonnet worker and reviewer; SHELL STORAGE ROOT NODISK both arches green; QEMU never runs login, user=, restart=keep or account creation; I22 on a read-only root waits on S6a-3
- S6c-2 (2026-12-05, sonnet high, 1 fix round): sonnet worker, opus review (no escalation); SHELL both arches green; set-id path and tickets untested end to end until S6c-3; SIG_IGN not mutated
- S6b-3 (2026-12-05, sonnet, 1 fix round): SHELL ROOT_DISK ROOT MIGRATION x86-64, MIGRATION AArch64 green; limits: readdir error ends the walk (fixed by M44 B0), permanent failure re-applies each boot, 04755/planted-sudo untested until S3b-5/S3c-2. Owner: link removal and no-/home vs 7.3.
- S3b-3 (2026-12-05, sonnet, 2 fix rounds): opus design, sonnet worker; full check green both arches, TSan green; Opus review gave fix round 2; accepted: none
- S3b-4 (2026-12-05, sonnet, 1 fix round): sonnet worker, opus review; full check SHELL STORAGE both arches green; accepted: squashed-link rule waits for S2b-2, no libc flag for OpenNoLinks
- S2b-2 (2026-12-05, sonnet, 1 fix round): sonnet worker and reviewer; SHELL STORAGE ROOT USB_STORAGE both arches green; accepted: no consumer of the setuid flag until S3c-2, remount can widen per design 4.2
- S3c-2 (2026-12-05, sonnet high, 1 fix round): sonnet worker, opus review; SHELL STORAGE ROOT USB_STORAGE both arches green; K5 contradicts S3c-1 T1/Q1(b): kept T1's behaviour; owed: sectest smoke (needs rights-pure)
- S3b-5 (2026-12-06, sonnet high, 1 fix round): sonnet high + opus review, 1 fix round (t16 fallback, t21 unbounded); unit, lint, SECURITY both arches. Accepted: T22 runs on ext4 root not ext2; T16 debugfs check, T21/T22 confined parts owed to S4.
- S3c-3 (2026-12-06, sonnet high, 1 fix round): sonnet high + opus review, 1 fix round; unit, lint, SECURITY SHELL both arches. Full matrix deferred to after the next rights batch.
- S6a-3 (2026-12-06, sonnet high, 1 fix round): sonnet high + opus review, 1 fix round (4 defects); unit, lint, ROOT ROOT_DISK NODISK SHELL RECOVERY both arches. Matrix deferred. Recovery smoke cannot see /etc writes (disk has accounts).
- S6c-3 (2026-12-06, sonnet high, 0 fix rounds): sonnet high; unit 4771, lint, SECURITY SHELL ROOT both arches. Matrix deferred. sudo/su/passwd no longer in disk /bin (departure). WriteCount ftruncate bug fixed. Rest of T20b owed (stops, tickets, positive su/passwd).
- S6b-1 (2026-12-06, sonnet high, 0 fix rounds): sonnet high; unit 4772, lint, SECURITY SHELL ROOT NODISK LOGIN both arches. ROOT on empty root now logs in as feather. Owed: T25 leftover fds/removed home/5 exits; T29 bad extent/writer/1024 files/removed passwd. Matrix deferred. Opus review pending.
- S6b-2 (2026-12-06, sonnet high, 0 fix rounds): sonnet high; unit 4773, lint, NETWORK ROOT NODISK SHELL both arches. Not verified: dhcp really runs as uid 10; failing user lookup disables the service (read only). Matrix deferred.
- S0 (2026-12-06, sonnet, 0 fix rounds): sonnet high; [session] 54 cases, unit full ok, SHELL both arches, SHELL_UI x86-64 only (aarch64 SHELL_UI owed)
- S1b-2 (2026-12-06, sonnet, 1 fix round): sonnet high; unit 4784 ok, COMPOSITOR SHELL_UI both arches; Opus review 2 untested invariants fixed in 1 round; Force Quit Service check left to S7-1; full matrix for S1 still owed
- S7-1 (2026-12-06, sonnet, 1 fix round): sonnet high; unit 4790 ok, WM COMPOSITOR SHELL_UI both arches; Opus review 1 privilege bug (stale creds, dup2+exec setuid) fixed in 1 round; no e2e test of the kill-time /proc read; desktop apps stay uid 0 (Force Quit no-op until M43)
- S7-2 (2026-12-06, sonnet, 0 fix rounds): sonnet high; unit 4794 ok, SHELL_UI COMPOSITOR both arches; Q7 settled as the table (0x966); issetugid read as client library ignoring FEATHER_DISPLAY; no failing-setrlimit test; no separate review
- S7-3 (2026-12-06, sonnet, 1 fix round): sonnet high; unit 4797, SHELL_UI COMPOSITOR both arches; Opus review 1 high (LockState duplicated Session::Machine, dropped) + 2 medium fixed in 1 round; wiring into Server::LayerPermitted/HoldsLayers, Hold to TerminalControlHoldSwitch, greeter start/restart, T30 kill cases and smoke owed to M43 at the merge (security.md As built S7-3)
- S7-4 (2026-12-06, sonnet, 1 fix round): sonnet high; unit 4807, SHELL_UI USB_STORAGE both arches; Opus review 1 high (MountOwner not set on FAT16) + 2 medium fixed in 1 round; mount SessionOp/executor/mkdir/T26 smoke and Q12 consumer owed (deferred.md); full matrix still owed

## Quality log rows

| rights-S1a1 | Rights S1a-1 credentials, pure | security.md | sonnet (high) | 2 | 10/10 | | 4.2M wtok: agents sonnet 4.2M; coord - |
| rights-S1a2 | Rights S1a-2 credentials on every process | security.md | sonnet (high) | 1 | 2/3 | | 3.3M wtok: agents sonnet 3.3M; coord - |
| rights-S1a3 | Rights S1a-3 SpawnWith, descriptor bound, child cap | security.md | sonnet (high) | 1 | 6/7 | | 7.6M wtok: agents sonnet 7.6M; coord - |
| rights-S1a4 | Rights S1a-4 libc ids, /proc, checks | security.md | sonnet (high) | 0 | 5/5 | | 3.4M wtok: agents sonnet 3.4M; coord - |
| rights-S1b1 | Rights S1b-1 peer credentials, reserved names | security.md | sonnet (high) | 0 | 3/3 | | 2.3M wtok: agents sonnet 2.3M; coord - |
| rights-S2a1 | Rights S2a-1 core creation with owner | security-S2a.md | sonnet (high) | 1 | 3/3 | | 2.8M wtok: agents sonnet 2.8M; coord - |
| rights-S2a2 | Rights S2a-2 set-ID clearing, reserved blocks | security-S2a.md | sonnet (high) | 0 | 7/8 | | 4.3M wtok: agents sonnet 4.3M; coord - |
| rights-S2a3 | Rights S2a-3 kernel modes, owners, set-ID clearing | security-S2a.md | sonnet (high) | 0 | 7/7 | | 9.3M wtok: agents sonnet 9.3M; coord - |
| rights-S2a4 | Rights S2a-4 libc modes and owners | security-S2a.md | sonnet (high) | 0 | - | | 2.1M wtok: agents sonnet 2.1M; coord - |
| rights-S3c-1 | rights S3c-1 S3c-1 WithBits and BitsCount | rights.md | sonnet (high) | 0 | 2/2 | | 993.7k wtok: agents sonnet 993.7k; coord - |
| rights-S3a-5 | rights S3a-5 S3a-5 sectest and the SECURITY smoke | rights.md | sonnet (high) | 1 | - | | 1.5M wtok: agents sonnet 1.5M; coord - |
| rights-S3a-4 | rights S3a-4 S3a-4 terminal switch hold | rights.md | sonnet (high) | 0 | - | | 731.0k wtok: agents sonnet 731.0k; coord - |
| rights-S6c-1 | rights S6c-1 passwd, terminal flush request and libc tcflush | rights.md | sonnet | 1 | 1/1 | | 217.6k wtok: agents sonnet 217.6k; coord - |
| rights-S6b-4 | rights S6b-4 test-disk accounts | rights.md | sonnet (high) | 1 | - | | 1.5M wtok: agents sonnet 1.5M; coord - |
| rights-S6a-2 | rights S6a-2 init options and first accounts | rights.md | sonnet (high) | 1 | 1/1 | | - |
| rights-S6c-2 | rights S6c-2 su and sudo | rights.md | sonnet (high) | 1 | 2/2 | | - |
| rights-S6b-3 | rights S6b-3 old-disk migration | rights.md | sonnet | 1 | 2/2 | | - |
| rights-S3b-3 | rights S3b-3 check search and mode rights in Authorized and the path walker | rights.md | sonnet | 2 | 2/2 | | 705.4k wtok: agents opus 705.4k; coord - |
| rights-S3b-4 | rights S3b-4 sticky, link, creating-open, hard-link and directory-move rules | rights.md | sonnet | 1 | 2/2 | | 1.6M wtok: agents opus 291.6k, sonnet 1.3M; coord - |
| rights-S2b-2 | rights S2b-2 noexec, setuid and owner mount flags, squash, /proc/mounts | rights.md | sonnet | 1 | 1/1 | | 2.1M wtok: agents sonnet 2.1M; coord - |
| rights-S3c-2 | rights S3c-2 Rights S3c-2 spawn set-id bits and resets | rights.md | sonnet (high) | 1 | 2/2 | | 3.0M wtok: agents opus 785.4k, sonnet 2.2M; coord - |
| rights-S3b-5 | rights S3b-5 sectest T16 T21 T22 | rights.md | sonnet (high) | 1 | 2/2 | | 1.4M wtok: agents opus 212.1k, sonnet 1.2M; coord - |
| rights-S3c-3 | rights S3c-3 settest and T20 | rights.md | sonnet (high) | 1 | 3/3 | | 2.1M wtok: agents opus 183.7k, sonnet 2.0M; coord - |
| rights-S6a-3 | rights S6a-3 root accounts, recovery word | rights.md | sonnet (high) | 1 | 2/2 | | 2.9M wtok: agents opus 387.1k, sonnet 2.5M; coord - |
| rights-S6c-3 | rights S6c-3 setuid bits, check_set_id, t20b | rights.md | sonnet (high) | 0 | 2/2 | | 1.2M wtok: agents sonnet 1.2M; coord - |
| rights-S6b-1 | rights S6b-1 login policy, fallbacks, LOGIN smoke | rights.md | sonnet (high) | 0 | 1/1 | | 1.1M wtok: agents sonnet 1.1M; coord - |
| rights-S6b-2 | rights S6b-2 dhcp as _dhcp in init.conf | rights.md | sonnet (high) | 0 | - | | 453.9k wtok: agents sonnet 453.9k; coord - |
| rights-S0 | rights S0 Shared right names and view grammar | rights.md | sonnet | 0 | 1/1 | | 1.3M wtok: agents sonnet 1.3M; coord - |
| rights-S1b-2 | rights S1b-2 Role test needs Service beside the grant | rights.md | sonnet | 1 | 4/4 | | 3.1M wtok: agents opus 316.4k, sonnet 2.8M; coord - |
| rights-S7-1 | rights S7-1 Force Quit and roles by PeerCredentials | rights.md | sonnet | 1 | 3/3 | | 3.4M wtok: agents opus 261.5k, sonnet 3.1M; coord - |
| rights-S7-2 | rights S7-2 desktop as launcher, rights per entry | rights.md | sonnet | 0 | 1/1 | | 771.5k wtok: agents sonnet 771.5k; coord - |
| rights-S7-3 | rights S7-3 lock peer rules and the greeter kind (predicate only) | rights.md | sonnet | 1 | 2/2 | | 1.3M wtok: agents opus 202.7k, sonnet 1.1M; coord - |
| rights-S7-4 | rights S7-4 removable mount plan and password feed (pure parts) | rights.md | sonnet | 1 | 2/2 | | 1.8M wtok: agents opus 334.6k, sonnet 1.5M; coord - |
