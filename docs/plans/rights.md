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
| S2a, S3a-2, S3b, S3c, S6a-3 | **Opus design pass first** (`docs/design/security-<step>.md`, short: signatures, lock order, what is not settled below), then `sonnet`, `effort: "high"`, `sonnet` reviewer. S3c is also reviewed line by line on `opus` against 5.9's table | 5.3, 5.5, 5.9, 5.12 leave the points named in the tasks open |
| S1a-1 to S1a-3, S3a-1, S3a-4, S6c (risky: syscall ABI, terminals, setuid programs) | `sonnet`, `effort: "high"`, `sonnet` reviewer (S6c-2: `opus` reviewer) | 4, 5.2, 5.5, 5.6, 5.9. On a second failed fix round, retry on `opus` |
| S0, S1a-4, S1b, S2b, S3a-3, S3a-5, S6a-1, S6a-2, S6b, S7 | `sonnet`, `effort: "high"`, `sonnet` reviewer. S7-1 and S7-3 (the compositor as a deputy, the lock): `opus` reviewer | 4.6, 4.7, 5.7, 5.10, 7.3 |

## Open owner questions: what waits

| Question | Waits | Can start without it |
| --- | --- | --- |
| – | S0, S1a, S1b, S2a, S3a-1 to -3 and -5, S3b, S3c: none | all of them |
| 4 (removable volumes squashed and `noexec`; FAT16 programs run) | S2b-2 (`MountOwner`, the FAT16 default) | S2b-1, S2b-3, `MountSetuid`, `MountNoExecute` as flags |
| 9 (consoles while locked; the design lists it at S7) | S3a-4 (the switch hold is the mechanism of its recommended answer), S7-3 | the rest of S3a |
| 1 (who is the first user, when sessions stop being uid 0) and 8 (no stored accounts, `recovery`) | S6a-2's account creation (1), S6a-3 (8) | S6a-1, init's options |
| 11 (`sudo`: no `sudoers`, 5 minutes) | S6c-2's `sudo`, and tickets in S6a-1 | `passwd`, `su`, `tcflush`, the attempts |
| 5 (tighten existing disks) | S6b-3 | S6b-1, S6b-2, S6b-4 |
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

- [ ] S0. After M42 A1b is merged: the right names, their bit order and the `view=` grammar in one place, `src/user/security_names.{h,cpp}` (`featheros_user_support`, host-tested), used by the registry now and by init in S6a. Settle two differences: the registry's `uint32_t` rights against the 64-bit mask, `MaxViewEntries` 8 against `MaximumViewEntries` 16. Correct `security.md` 5.10: the launch request carries names of documents too; a gate is descriptor 3 (M42 D3), so the launcher's `SpawnLimitDescriptors` is 3 plus the gate or documents; and the claim about roles (S1b-2). Unit tests `session`.

## S1a. Credentials (risky: the syscall ABI)

"Credentials on every process, three uids and gids, all 0 with every right; `Credentials`, `SpawnWith` (identity, rights, descriptors, directory), `Restrict`, `SetUserIds`, `SetGroupIds`; the dispatch table and the gated operations, `WriteCharacter`; `ResourceChildren`; `/proc` fields; libc's getters and the `setuid` family."

- [ ] S1a-1. Pure. New `src/kernel/security/{credentials,derive,rights}.{h,cpp}`: the object with its count, `Derive`, `ChangeIds`, `Restrict`, the `constexpr` rights table with its `static_assert`; a snapshot holder that T1's threads test. `src/user/syscall_abi.h` (4.1's structs with size asserts 64, 72, 16, 32); tests `derive_tests.cpp`, `rights_tests.cpp`; both CMake lists. D1, D2, D14, I1 to I4, 5.2. Tests T1 (without `WithBits`), T6 (the table). Unit tests `security`, TSan `[concurrency]`. Mutations: `Derive` or-ing rights (T1); `Restrict` leaving `permitted` or `base` (T1); `base` not applied after `setuid` (T1); a table entry set to none (T6).
- [ ] S1a-2. Every process has credentials. `process.{h,cpp}` (pointer, snapshot per syscall, copied **before** the record is linked), `syscall.{h,cpp}` (`Handlers::rights`, the gate before the handler), `Credentials`, `Restrict`, `SetUserIds`, `SetGroupIds`, `Shutdown` and `WriteCharacter`, `NetworkSettings` in its handler; `syscall_tests.cpp`. `Dispatch` ends the program when `write_character` fails (`syscall.cpp:31`): `EPERM` must be a returned value. Linking takes non-null credentials as an argument, since T5's mutation "`WithBits` after the record is linked" cannot run on the host. I4, I12, T6. Smoke `SHELL POWER USER_PREEMPTION SMP`. Mutation: the check after the handler (T6).
- [ ] S1a-3. `SpawnWith`, `SpawnLimitDescriptors`, `SpawnSetDirectory` (the search test comes in S3b), `ResourceChildren`. `process.cpp`, `files.{h,cpp}` (`Inherit` with a bound), `process_arguments.*`; libc `spawn.cpp`, `spawn_request.*`, `resource.cpp`, `<spawn.h>`; tests `process_arguments`, libc spawn (128 children, T15). I3, I23 (groundwork). Smoke `SHELL IPC`. Mutation: the descriptor bound off by one (`pin_tests.cpp` or a new inherit test).
- [ ] S1a-4. `/proc/<pid>/status` lines (`procfs.*`, `drivers.cpp`), libc getters, `setuid` family, `issetugid` (arguments page `flags`, `src/user/process.h:17-31`), `<featheros/security.h>`; `hardening.cpp` gains the negative checks of T17 that need no second user (a child that calls `Restrict`), so `limits.py`'s "85 checks" changes; `docs/posix.md`. T10 (status lines), T15. Smoke `SHELL`.

## S1b. Peer credentials and names

- [ ] S1b-1. `ipc/local_socket.{h,cpp}`, `local_socket_calls.{h,cpp}`, libc `socket.cpp` and headers, `unixtest.cpp`, `local_socket_tests.cpp`. "Peer credentials, the reserved names, `Ipc`"; D11, 5.7, I15, I16, T9. **Verify first:** `SO_PEERCRED` of a pair's end keeps the process ID (`unixtest.cpp:535`); a local socket cannot be passed over `SCM_RIGHTS` (`files.cpp:1829`), which M42's "nothing can pass a role on" needs too. Smoke `IPC COMPOSITOR`. Mutation: the copy read at `getsockopt` (T9).
- [ ] S1b-2. After M42 A1c, in M42's lane: the role test. **Not as M42 D2 says** ("replaces its inside by the `Service` right and nothing else changes"): by D13 every uid 0 program has `Service`, so any console program would become the shell. The grant by process ID stays and says which role; `Service` is required beside it; `desktop` starts apps with `SpawnWith` without `Service`. `roles.*`, `compositor/transport`, `desktop_main.cpp`, M42's T5. Smoke `COMPOSITOR SHELL_UI`. Then the **full matrix** for S1.

## S2a. Owners and modes on disk (risky: filesystem writes)

Opus pass (`security-S2a.md`) settles: (1) the commit of cleared bits. The core has only `Sync()` (`write.cpp:1422`): `CommitTransaction` with a journal, groups plus a clean superblock on ext2; and `ChangeAttributes` ends at `StoreInode` (`write.cpp:1380`). The design wants the inode flushed on ext2: use `Sync` after such an open, or a new per-node call; say what a failed flush leaves. (2) Reserved blocks: the core's `Write` has no caller, and the writer is the opener of a descriptor; who may take them, and what orphan cleanup, journal replay and directory growth may take. (3) 206 lines in the core's tests and `fscli` call `Create` and `MakeDirectory`: the virtual gains owner and group, the mode-only form stays as a wrapper.

- [ ] S2a-1. Core: creation with owner and group in the same transaction. `fs/core/include/fs/filesystem.h`, `ext/namespace.cpp`, `ext2_filesystem.h`, `fat/` (ignores), `fscli/main.cpp` (as today: 0), tests. I9, T12 (creation, `SetAttributes`, a crash image). ctest `fs.core:*`. Mutation: owner in a second step (T12).
- [ ] S2a-2. Core: the bits (stored; cleared on the disk when the call returns, journal and ext2), reserved blocks. `write.cpp`, `allocation.cpp`, `transaction.cpp`, `ext_transaction_crash_tests.cpp`, `ext2_write_tests.cpp`. I5, T12 (`debugfs`, `e2fsck -fn`). Mutation: the clearing not committed (T12).
- [ ] S2a-3. Kernel: `core_driver.*`, `filesystem.h`, `vfs.*`, `files.{h,cpp}`, `process.cpp`, `syscall*`: `Open`'s mode, `OpenExclusive`, the file mask, `ChangeMode`, `ChangeOwner`, clearing after `AddUse` (not enforced yet, "Attributes" by owner or uid 0). 4.1, 4.2, 5.3 "Clearing the bits". T4 (clearing), T12. Unit tests `filesystem`, `files`. Mutations: bits kept on a write open, or cleared before `AddUse` (T4); `ChangeMode` under a writer (T4).
- [ ] S2a-4. libc `chmod`, `chown`, `lchown`, `umask`, modes of `open`, `creat`, `mkdir`, `O_EXCL` (`unistd.cpp`, `stat.cpp`, headers), `file_copy.cpp` (`cp` takes the source's mode), the changed patterns below, `docs/posix.md`. T15. Smoke `SHELL STORAGE ROOT ROOT_DISK USB_STORAGE AHCI`. Then the **full matrix** (ext writes, libc).

## S2b. Owners and modes elsewhere

- [ ] S2b-1. tmpfs (owner, group, mode; `/tmp` `1777`), devfs (4.7's table), procfs (D8, `kmsg` `0440`), initramfs (modes of the archive). `tmpfs.*`, `devices.*`, `drivers.cpp`, `procfs.*`, `initramfs.{h,cpp}`, `virtual_files_tests.cpp` (pins at 511-545), `filesystem_tests.cpp` (its archives use `0644`, line 188). **Verified 2026-11-30:** the x86-64 archive has `0755` on all 92 programs; macOS bsdtar keeps `04555` on the file's own entry but writes a PAX `x` header without it, so modes come from type `0` entries only. Still to verify: GNU tar, and the owner's execute bit on a Linux build host. I17, T10, T11.
- [ ] S2b-2. **Q4.** Mounts: `MountNoExecute`, `MountSetuid`, `MountOwner` with the 24-byte request, squash, `/proc/mounts`, `mount -o suid,noexec`. `vfs.*`, `mount_table.*`, `core_driver.*`, `process.cpp` (3262), libc `mount.cpp`, `user/mount.cpp`. D9, I11, T12 (squashed), T4. Both "to verify in S2" items that remain are answered: no smoke case pins `-r--r--r--`, and the FAT16 parts of `ext2.py` and `storage.py` start no program from it; check the USB cases once more. Mutation: the mount's flag ignored on a remount (T4).
- [ ] S2b-3. Programs `chmod`, `chown`, `id`, `whoami` (`add-program` skill; numbers until S6a), `ls -l` unchanged. Smoke `SHELL STORAGE USB_STORAGE`. Then the **full matrix**.

## S3a. Enforcement beside files (risky: terminals, lifetimes)

- [ ] S3a-1. Signals: `security/signal_rule.{h,cpp}` (pure: owner, id, group, session, descends, init), `KillSyscall`. 5.6, D2, I13, T7. Smoke `SHELL`. Mutations: no uid test for the group (T7); the owner rule by the effective uid (T7).
- [ ] S3a-2. Devices and terminals: `OpenDeviceLocked`, `AccessGroup`, the hang-up generation, `AcquireTerminal`. `files.*`, `terminal/*`, `console.*`, `process.cpp`, `devices.*`, tests `terminal`, `pseudo_terminal`. 5.5, D3, I14, T9b, T11. Opus pass first: a service with `user=` holds `/dev/tty1` open for writing (4.6, "so its messages stay"), but 5.5's generation kills every older console descriptor when tty1's shell exits (`restart.py` does that), so `dhcp` would fall silent: only init's static console file is exempt (`files.cpp:1012`). Decide which descriptors are exempt. Also: which lock guards the generation beside `terminal.lock` and `process_lock`. Needs M38 merged (`terminal.cpp`, `console.cpp`). Smoke `SHELL GRAPHICS INPUT COMPOSITOR`. Mutations: `AnyGroup` for all (T9b); no generation in the open file (a new T9b case until T25).
- [ ] S3a-3. `MayUseAddress` in `Connect`, `SendTo`, `Bind`, `Listen`; `network/socket*`, `process.cpp`, `rights_tests.cpp`. T6 (ports). Smoke `NETWORK`.
- [ ] S3a-4. **Q9.** `TerminalControlHoldSwitch`. `console.*`, `terminal/*`, `syscall_abi.h`. I21, T9b.
- [ ] S3a-5. `sectest` and the mode `SECURITY_TEST` (cases as uid 1000 by `SpawnWith`): T17, T18, T19, T23 without Force Quit and views. New `src/user/sectest.cpp`, `tools/smoke/cases/security.py`, `smoke/cases/__init__.py`, `matrix.py` (new variable and its clearing), `build.sh`. Smoke `SECURITY` on both. Then the **full matrix**.

## S3b. Enforcement of files (risky: every path call)

Opus pass (`security-S3b.md`): `Authorized`'s signatures for the 17 functions and 19 walks, the two-path calls, `Mount`/`Unmount`/remount with the namespace lock, where the walker takes a volume's lock at a link and at `..`, `StatChain`'s buffer (the 16 KiB kernel stack), the cost per `ReadDirectory` index.

- [ ] S3b-1. `security/access.{h,cpp}` (`MayAccess`, sticky, owner rules, pure) and `Driver::StatChain` with its default and the core's (`filesystem.*`, `core_driver.*`, `drivers.cpp`); tests. D4, T2. Mutation: the group class falling through (T2).
- [ ] S3b-2. Mechanical: `Files::` path calls take `const Security::Credentials&`; `Authorized` replaces `Resolved` and `VolumeHold` with no check yet. `files.{h,cpp}`, `process.cpp`, about 10 host test files through one helper with `Security::Kernel`. No behaviour change: unit tests and smoke `SHELL STORAGE` identical.
- [ ] S3b-3. The checks in `Enter` and in `path_walk.cpp`. 5.3 steps 1 to 6, I6, I7, I8, T4, T5. TSan. Mutations: checking before the lock (T5); skipping one directory (T4).
- [ ] S3b-4. Sticky, link, `OpenCreate`, squashed-link and hard-link rules, `OpenNoLinks`, moving a directory. T4. Mutations: the link rule exempting uid 0 (T4, T21); `Link` without write (T4).
- [ ] S3b-5. The execute bit and `noexec` in `ProgramFile::Open`, the `SpawnWith` directory, `Access` and libc `access`; `sectest` T16, T21, T22; the test stays uid 0 for everything else. Smoke `SECURITY SHELL STORAGE ROOT USB_STORAGE NETWORK`. Then the **full matrix**.

## S3c. Setuid (risky: the only way to uid 0)

The bit is on no shipped file until S6c. Opus pass: what `ProgramFile::Open` hands on of the one node (mode, owner, mount), the order in `Process::Spawn` before the record is linked, a missing descriptor 0 to 2, and how T5's second point is reached on the host.

- [ ] S3c-1. `WithBits` (pure), `CredentialSetId`, T1's remaining sequences. Mutations (T1): no `Elevate` test, an effective 0 as "became 0", resetting by change instead of by difference.
- [ ] S3c-2. `Process::Spawn`, the resets of 5.9's table (environment, descriptors, mask, dispositions, limits, umask), the initramfs's bits, `AccessGroup` and `MaySignal` by the real uid and the owner. `process.cpp`, `files.*`, `signals.*`, `initramfs.*`, `process_arguments.*`. I1, I5, I23, I24, T5, T7, T9b. Mutations: the mode taken from a second lookup (T5); the terminal rule using the other uid (T9b).
- [ ] S3c-3. `settest` and T20 on an ext2 mounted with `MountSetuid`; the copies on the root, FAT16, `/tmp`, a squashed and a plain ext2. `sectest.cpp`, `settest.cpp`, `security.py`. **Verify first:** `settest`'s stripped size fits vda6 (8 MiB). Mutations: one per reset and per condition (T20), the directory checked after the bits (T20). Smoke `SECURITY SHELL`. Then the **full matrix**.

## S6a. Accounts and boot (risky: the boot order)

- [ ] S6a-1. Pure: `src/user/auth/` (SHA-256, PBKDF2, `passwd`/`group`/`shadow` parsing, attempts; tickets wait for **Q11**), libc `getpwnam`, `getpwuid`, `getgrnam`, `getgrgid`, names in `ls -l` and `id`. This is M43 A1's hash and file: M43 A1 shrinks to nothing but Settings' use, correct `gui-plan.md` and the roadmap. T14 (RFC 7914, `hashlib`), T15. Unit tests `auth`.
- [ ] S6a-2. Init: `key=value` options, `login`, `restart=keep`, descriptors of a service with `user=`; `/tmp/.auth`; the first accounts and `security-version` 1 (**Q1**), `useradd`. `init.cpp`, `init_config.*`, `useradd.cpp`, `security_names`. Users are looked up after the accounts exist. 4.6, I22, T13. Smoke `SHELL STORAGE ROOT`.
- [ ] S6a-3. **Q8.** `VFS::LoadRootAccounts` and the word `recovery`. `vfs.*`, `kernel_runtime.cpp`, `boot_options.*`, `init.cpp`, `boot_options_tests.cpp`. 5.12, I22, part of T29. Needs M38 merged. Opus pass: a crash between the files and `security-version`; init restarted by the kernel; a FAT16 root. Smoke `ROOT ROOT_DISK NODISK SHELL` (read-only, ext2, ext3, empty, unusable root, RAM).

## S6c. `sudo`, `su`, `passwd` (risky: setuid programs). Needs S3c, S6a, not S6b

- [ ] S6c-1. `passwd`, `TerminalControlFlush`, libc `tcflush` (missing today). 5.9 "passwd", rename only. Mutation: writing in place (T20b).
- [ ] S6c-2. `su`; `sudo` and its tickets (**Q11**). Signals, terminal stops, `WUNTRACED`. Mutations (T20b): `SIG_IGN` in `sudo`; no `WUNTRACED`; a stop signal left open with a lock held.
- [ ] S6c-3. `build.sh`: the bit on the three after the strip and before the `tar` (line 373), not in the disk's `/bin` (362-365); a check script over the archive and the image that fails on any other bit; T20b in `SECURITY`. `debugfs` and `create_test_disk.py` keep writing `0755`. Smoke `SECURITY SHELL ROOT`. Then the **full matrix** for S6a and S6c (the build, the image).

## S6b. `login`, daemons, migration (with M43 A2)

- [ ] S6b-1. `login` and the policy in use. 5.10, T25. Mutation: falling back to a shell (T29).
- [ ] S6b-2. The daemons' users in `initramfs/init.conf` (`_dhcp`; `ntp` and `httpd` where started): `dhcp` opens only `/dev/random` (`dhcp.cpp:80`), so `_dhcp` needs no file right. **Every** mode runs it: `boot.py:49` waits for `dhcp: leased`, and a root without accounts must not make the line invalid. Smoke `NETWORK ROOT NODISK SHELL`.
- [ ] S6b-3. **Q5.** Migration of 7.3. T27 (an image made by `debugfs`). The list and the key (7.3): the key is never asked in tests, whose disks carry `security-version` 2.
- [ ] S6b-4. `create_test_disk.py`: `/etc/{passwd,group,shadow,security-version}` with owners and modes by `debugfs`, `/home/feather` as 1000; `tools/smoke` and `fscli` need nothing else (`fscli` writes uid 0). T29. Smoke `SECURITY SHELL STORAGE ROOT ROOT_DISK`. Then the **full matrix**.

## S7. The desktop's wiring (with M43 A3 and A4, after M42)

- [ ] S7-1. Roles and Force Quit by `PeerCredentials` (5.10, T31). Under D13 every client of `WM`, `COMPOSITOR` and `SHELL_UI` is uid 0, and "never to a peer that is uid 0" would end their Force Quit checks: start those clients as uid 1000 with `SpawnWith`. Mutation: the number a client supplied.
- [ ] S7-2. `desktop` as launcher (rights per entry, `ResourceChildren` 128 instead of M42's 14, `issetugid` in the client library); settle Q7's rights of unconfined apps. T31.
- [ ] S7-3. The lock and the switch hold, the greeter through `desktop` (**Q9**; after S3a-4). I21, T30.
- [ ] S7-4. Removable disks (T26; its plain-mount half may run in S3c) and Settings' password path (**Q12**). Mutation: the mount point from the label (T26). Then the **full matrix**.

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
