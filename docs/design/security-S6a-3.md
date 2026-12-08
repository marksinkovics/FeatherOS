# Security S6a-3: the root's accounts and `recovery` (design)

Step S6a-3 of `docs/plans/rights.md`. The parent is `docs/design/security.md` (5.12, D15, I22, T29, Q8, Q1). Lines checked at `f05192c`, M38 merged. Kernel paths are below `src/kernel/`. Written by an Opus design pass; the open questions at the end are the owner's. Owner questions 1, 2 and 4 must be answered before the implementation starts; 3 and 5 can wait.

## 1. What is settled

**1. `LoadRootAccounts` copies four files, not three.** It copies `passwd`, `group`, `shadow` and `security-version`. Without the version, init would find accounts but no version on a read-only root, and would make the default accounts over them in RAM. Those have no password, so the boot would fail open.

**2. It runs whenever a disk root's `/etc` is the RAM copy.** There are two such cases:
- the root is read-only (`kernel_runtime.cpp:556-559`);
- the root is writable but `UseRootEtc` failed (`:564-568`). Today that RAM `/etc` holds no accounts, so init would make the defaults: fail-open.

It does not run for the RAM root (`MountRamRoot`, `:441-450`); init makes that root's accounts each boot (Q8).

**3. How it reads past the RAM `/etc`.** It takes the `/` driver from the mount table under `mount_lock`, then drops the lock. For each name it calls `StatChain("etc/<name>")` with a check that accepts every node, under the volume's lock (`Held`):
- `Whole`: the file is present. It is read in 512-byte chunks, and each chunk is written to `Tmpfs::Root::Etc` after the volume lock is dropped.
- `Missing` or `NotDirectory`: the file is absent.
- `Failed`, a short read, a file over `MaximumAccountFileSize`, or a full tmpfs: the file is unreadable.

`Stat` cannot tell "absent" from "unreadable" (`core_driver.cpp:544-552` reports no error); `StatChain` can (`:590-597`).

**4. What it leaves in the RAM `/etc`.** First it removes the four names from the RAM `/etc`, so nothing the initramfs's `etc/` held survives. Then:
- **All four absent:** `None`. Nothing is written; init decides as on a fresh disk.
- **None unreadable:** `Copied`. Each present file is copied, uid 0. `shadow` gets `0600`; the others get `0644`.
- **Any of the four unreadable:** `Unreadable`.
  - `passwd` and `group` are copied if they can be read.
  - `shadow` is written empty. Every account then has no line in it, which counts as `*` (6.2's table): nobody logs in.
  - `security-version` is the root's if it parses as set up; otherwise it is `1\n`. So init never makes the default accounts.

This replaces 5.12's "every account is `*`" with an empty `shadow`, which means the same and needs no parser in the kernel.

**5. `recovery` is one bare word on the kernel command line.** `recovery=1`, `Recovery` and `norecovery` are not it. Whoever can change the command line may use it: today that is anyone at the Limine menu (`configs/*/limine.conf`: `editor_enabled: yes`). Nothing else gives it: user programs cannot see or change the command line, and init is not setuid. A user who runs `/system/init recovery` gets only their own rights, and cannot open `/dev/tty1` (S3a-2: `EACCES`).

**6. The kernel starts `/system/init recovery`, never `/sbin/init`.** It does so at every restart of its loop (`kernel_runtime.cpp:789-834`). A root's `/sbin/init` may be the broken program, or an older one that ignores the word. A failure to start it panics, as the rescue init's failure does today.

**7. What `init recovery` does.** It does not read `/system/init.conf`, `/etc/init.d` or `/etc/init.disabled`. It does not make accounts, `/tmp/.auth` or `/home`, and writes nothing under `/etc`. It prints `init: recovery: a uid 0 shell on /dev/tty1, no services`. It then runs its own text as a built-in configuration:

```
env PATH=/system:/bin:/sbin
console /dev/tty1 /system/shell
```

That is a uid 0 shell with every right (D13), restarted when it exits. `/system` comes first so a damaged `/bin` cannot supply the shell. init ignores any other argument (and prints its usage), so the system still boots.

**8. Normal init: when the first accounts are made.** `Decide` maps the version and whether any of the three files exists to an answer:

| `security-version` | Any of the three present | Answer |
|---|---|---|
| Absent | no | `Create` |
| Absent | yes | `UseStored` (Q2 below) |
| `Creating` (empty, all NUL bytes, or `0\n`) | either | `Create` |
| `SetUp(n)` (decimal from 1, no leading zero, optional `\n`) | either | `UseStored` |
| `Malformed` (anything else, or unreadable) | either | `UseStored`: login then refuses if a file is broken |

`Create` always writes all three files, over whatever partial ones are there.

**9. The crash order.** The steps are below. `sync()` is syscall 71 and waits for every mount. No step renames a file, because a rename is not crash-safe on ext2.

| Step | Write | A crash during or after this step leaves | Next boot |
|---|---|---|---|
| a | `security-version` = `0\n` (create, truncate), `sync` | Absent, empty, NUL bytes (ext2 allocated the block but never wrote it), or `0\n`; no account file | `Create` |
| b | `passwd`, `group` (`0644`), `shadow` (`0600`), each created and truncated, then `sync` | `Creating` plus any mix of whole, partial or missing files | `Create`: all three again |
| c | `1\n` written in place at offset 0 (same length, one sector, no truncate), `sync` | `0\n` or `1\n`: one sector is written whole | `Create`, or `UseStored` with three whole files |

No session or service starts before step c returns. So no password can exist while the version is `0`, and redoing a creation loses nothing. If a step fails (a full disk or an I/O error), init prints `init: cannot make the first accounts: <path>` and starts its services anyway; login refuses whatever it cannot parse. S6c's `passwd` and `useradd` refuse unless the version is `SetUp`, so a password never lands on a version that the next boot would undo. S6b's migration writes `2` the same way, in place.

**10. A restart of init by the kernel.** It runs `Decide` again. `SetUp`: nothing is written. `Creating`: the earlier init died during creation, before any session started, and creation is redone. In recovery the kernel passes the word again.

**11. A FAT16 root.** It stores no owners, so `shadow` is readable by everyone. Recommendation (Q1): keep the root's own `/etc` as today, and let init store the default accounts there (no password, nothing secret). S6c's `passwd` refuses to set a password on a volume where `StoresAttributes` is false. A read-only FAT16 root is copied as in point 4.

## 2. Signatures

```cpp
// boot_options.h
// The word "recovery" alone, anywhere; any other spelling is absent.
bool ParseRecovery(const char* command_line);
void SelectRecovery(bool recovery);          // kernel.cpp:111-117, beside the others
bool SelectedRecovery();

// filesystem/vfs.h
constexpr uint64_t MaximumAccountFileSize = 32 * 1024;   // 64 lines of 256 bytes is 16 KiB
enum class RootAccounts : uint8_t { None, Copied, Unreadable };
// For a disk root whose /etc is the RAM copy (1.2). Runs before init, on the boot CPU alone.
RootAccounts LoadRootAccounts();

// kernel_runtime.cpp
constexpr char RecoveryInit[] = "init recovery";   // /system/init, argv {"init", "recovery"}

// src/user/auth/accounts.h (pure, host-tested; the libc builds this file too: no heap)
enum class VersionState : uint8_t { Absent, Creating, SetUp, Malformed };
VersionState ParseSecurityVersion(const char* text, size_t length, uint32_t* version);
enum class FirstAccounts : uint8_t { Create, UseStored };
FirstAccounts Decide(VersionState version, bool any_account_file);
struct AccountWriter {                       // init's is open/write/close/sync; tests' records
    virtual bool Replace(const char* name, const char* text, size_t length, uint32_t mode) = 0;
    virtual bool Overwrite(const char* name, const char* text, size_t length) = 0;  // in place
    virtual bool Sync() = 0;
};
// Steps a to c of 1.9; false at the first failed call, naming it in *failed.
bool CreateFirstAccounts(AccountWriter& writer, const char* passwd, const char* group,
                         const char* shadow, const char** failed);
```

The kernel logs these lines:
- `VFS: /etc accounts: copied from the root` (Info);
- `VFS: /etc accounts: none on the root` (Info);
- `VFS: /etc accounts: the root's cannot be read; nobody logs in, boot with recovery to repair` (Warning);
- `Init: recovery: starting /system/init recovery` (Warning).

**Lock order.** `mount_lock` is held only to find `/`. The volume lock (`Held`) is held for each read. The tmpfs lock is taken for each write, after the volume lock is dropped. Nothing nests. No other CPU, writeback task or process exists yet (`StartSecondaryCpus` and `Writeback::Start` come later, in `RunConsole`).

## 3. Boot order

1. `kernel.cpp:111-117`: `SelectRecovery(ParseRecovery(...))`, beside the other options.
2. `MountInitramfs` (`kernel_runtime.cpp:224-237`): `MountBuiltIn`, then `LoadEtc`. The RAM `/etc` holds the initramfs's `etc/`.
3. `MountAndVerifyDisk`:
   - with no disk, `MountRamRoot`;
   - a read-only root, or a writable root whose `UseRootEtc` fails: `LoadRootAccounts`, then its log line;
   - a writable root whose `UseRootEtc` works: the root's own `/etc`, nothing copied.

   This all happens before `RunStorageTests` (`:570-575`). In recovery the same happens: the copy changes no disk.
4. `RunConsole`: CPUs, network, writeback, USB, consoles.
5. The init loop: with `SelectedRecovery()`, `RecoveryInit`; otherwise `/sbin/init`, then `/system/init`, as today.
6. init without the word: `Decide` and `CreateFirstAccounts` (S6a-2's account contents), then `/tmp/.auth` (S6a-2), then the configuration, the `once` services, the rest.
7. init with the word: 1.7.

## 4. Invariants

- **I22** (security.md). It holds for this step's part: the copy, the creation and the word.
- **R1.** init makes accounts only when `Decide` says `Create`. It never makes them over a `SetUp` or `Malformed` version.
- **R2.** A crash or a kill at any point of 1.9 leaves a state that `Decide` maps to `Create`, or to `UseStored` with three whole files. It never leaves `UseStored` with a partial file that init wrote.
- **R3.** After `LoadRootAccounts` (`Unreadable`), the RAM `/etc` has an empty `shadow` and a `SetUp` version. Nobody logs in, and init makes nothing.
- **R4.** When `/` is a disk, the RAM `/etc` holds none of the four names unless `LoadRootAccounts` copied it from the root. The RAM `shadow` is uid 0 and `0600`.
- **R5.** `recovery` comes only from the kernel command line. With it, every start of init is `/system/init recovery`. That init starts exactly one service, a uid 0 shell on `/dev/tty1`, and writes nothing under `/etc`.

## 5. Edge cases

| Case | Result |
|---|---|
| A RAM root | Nothing copied; init makes the defaults every boot (Q8) |
| A read-only ext root with version `1` and three files | `Copied`; login uses them; a password change reaches only the RAM copy (8) |
| A read-only root, `shadow` with a bad extent | `Unreadable`: empty `shadow`, nobody logs in |
| A read-only root whose `/etc` directory cannot be read | `StatChain` says `Failed`: `Unreadable` |
| A read-only root with no `/etc`, or `/etc` is a file | `None`; init makes the defaults in RAM (never set up, Q8) |
| A read-only root with version `0` | `Copied`; `Create` in RAM: the same as the disk would have done |
| A `passwd` of 40 KiB | `Unreadable` (above `MaximumAccountFileSize`) |
| A writable root whose `UseRootEtc` fails | As read-only (1.2) |
| A root that `root=` names but cannot be used | The default root, then the cases above |
| `storage=ro` | Read-only root: the copy |
| Power cut during the first boot's creation | 1.9; the next boot makes them again |
| init killed during creation | The kernel restarts it, which makes them again |
| The version cannot be read on a writable root | `Malformed`: nothing is made |
| Version missing, `passwd` present (a disk made by other tooling) | `UseStored` (Q2) |
| `recovery` with `root=vda3 test=...` | Both apply; the root mounts as usual |
| `recovery` twice | The same as once |
| `recovery=1`, `Recovery` | Absent: a normal boot |
| A user runs `/system/init recovery` | Runs as that user; `/dev/tty1` is `EACCES`; it gets nothing |
| Recovery on a read-only boot, repairing the root's `shadow` | The RAM `/etc` hides it. Unmount `/etc`, then remount `/` read-write (check that `Unmount("/etc")` of the built-in mount works) |
| `/system/init recovery` cannot start | Panic, as for `RescueInit` today |

## 6. Tests

**T29a, `tests/unit/kernel/boot_options_tests.cpp`.** Not the existing `T31` names, which are an older numbering.
1. `ParseRecovery`: `nullptr`, `""`, `root=vda1`, `recovery=1`, `norecovery`, `recoveryx`, `Recovery` are false. `recovery`, `root=vda1 recovery test=input` and `recovery recovery` are true. `SelectRecovery` keeps the value. R5.

**T29b, `tests/unit/user/auth_accounts_tests.cpp`.**
2. `ParseSecurityVersion`:
   - `Creating`: `""`, `"\0\0"`, `"0\n"`, `"0"`;
   - `SetUp`: `"1\n"` (1), `"2"` (2);
   - `Malformed`: `"01\n"`, `"1x"`, `"-1"`, `" 1"`, 17 bytes, `"1\n\n"`.

   `Decide` over all four states, with and without files, against 1.8's table. R1.
3. `CreateFirstAccounts` with a recording writer. The writer stops after its k-th call, for every k, and the recorded files are fed back to `Decide`. Every k gives `Create`, or `UseStored` with three whole files. The last step is an `Overwrite` of the same length. R2.

**T29c, `tests/unit/kernel/filesystem/filesystem_tests.cpp`**, beside `CheckRootRemount` (`:2861`).
4. An ext2 root is written with the four files, then remounted read-only, and the tmpfs is mounted at `/etc` again.
   - `LoadRootAccounts` gives `Copied` with equal bytes, uid 0, and `shadow` at `0600`.
   - An initramfs whose `etc/` holds a `passwd` leaves nothing of it.
   - No `/etc` on the root gives `None`, and the RAM copy has none of the four.
   - R3, R4.
5. The same root with `shadow`'s data block pointer cut in the disk vector:
   - `Unreadable`, an empty `shadow`, `passwd` copied, version `1`.
   - The same with the version also unreadable: version `1\n`.
   - R3.
6. A read-only FAT16 root: `Copied`.

**T13 (init configuration), `tests/unit/kernel/process/init_config_tests.cpp`.**
7. `AddBuiltIn` of the recovery text gives one `console` service on `/dev/tty1` with `/system/shell`, without `user=`, and `PATH` with `/system` first. R5.

**Smoke:**
- `ROOT` on ext2, ext3 and ext4: after the boot, `debugfs` finds the three files and `security-version` `1`; a second boot changes no byte of them.
- `ROOT_DISK`: in the read-only cases the log has `copied` or `none` and the image is unchanged; the FAT16 case keeps the root's `/etc`.
- `NODISK`: RAM accounts exist.
- The root that cannot be used, and `SHELL`.
- Recovery: Q3.

T29's password half (login refuses, a uid 0 shell appears only with `recovery`) stays with S6b-1 and S6b-4.

**By invariant:** I22: 3, 5. R1: 2. R2: 3. R3: 4, 5. R4: 4. R5: 1, 7, and the recovery smoke.

**Mutations** (each fails the named test and is then reverted):
- `CreateFirstAccounts` without step a: `1\n` is written last over no `0` (3).
- On a failed read, `LoadRootAccounts` copies nothing and writes no version (5).

## 7. Files

- `boot_options.{h,cpp}`, `kernel.cpp`, `kernel_runtime.cpp`.
- `filesystem/vfs.{h,cpp}`.
- `src/user/init.cpp`.
- `src/user/auth/accounts.{h,cpp}` (not in the plan's list).
- Tests: `boot_options_tests.cpp`, `auth_accounts_tests.cpp`, `filesystem_tests.cpp`, `init_config_tests.cpp`.
- For Q3: `build.sh` and `tools/check_command_lines.py`.

## 8. Where security.md and the plan are wrong about the code

- **5.12, "`passwd`, `group` and `shadow`":** `security-version` is copied too (1.1). "Every account is `*`" becomes an empty `shadow` (1.4).
- **5.12, "a password cannot be changed then (`EROFS`)":** the RAM `/etc` is writable tmpfs, so a change works until the reboot. Hand-on to S6c's `passwd`: refuse with `EROFS` while `/etc`'s mount is `tmpfs etc` and `/` is not `tmpfs root`.
- **5.12, "The kernel starts `init recovery` (`kernel/kernel_runtime.cpp:721-725`)":** the loop is at `:789-834`. It is `/system/init recovery`, never the root's `/sbin/init` (1.6).
- **5.12, "init makes the files only if `/etc/security-version` is missing too":** replaced by 1.8 and 1.9. A missing version with no files was not enough: a crash between the files and the version is caught by the `0` written first.
- **4.7 and 7.3, FAT16 "holds none":** see 1.11 and Q1.
- **The plan's S6a-3 smoke:** it names no recovery boot (Q3). It also needs the files under `src/user/auth/` and `filesystem_tests.cpp`.
- **Hand-on to S6b-1:** init's fallbacks `FallbackConfig` (`init.cpp:25`, used at `:315`) and `EnsureConsole` (`:319`) start a uid 0 shell on tty1. Once `login` is the policy, they must start `login /dev/tty1 restart=keep login` instead, or I22 fails when `/system/init.conf` cannot be read.
- **Hand-on to S6c:** `passwd` and `useradd` refuse unless `security-version` is `SetUp` (1.9).

## Owner decisions (2026-12-04)

1. A writable FAT16 root: **keeps its own `/etc`**, init stores the default no-password accounts there, and `passwd` refuses a password on a volume that stores no owners.
2. Version missing but account files present: **use them as stored** (`UseStored`).
3. Recovery smoke: **added in this step** (`KERNEL_RECOVERY=ON` in `build.sh` and `tools/check_command_lines.py`, a short case: the log line, a uid 0 shell on tty1, no `dhcp`).
4. The second Limine entry "FeatherOS (recovery)": **later, with S6b**.
5. A read-only boot remounted read-write (`/etc` stays the RAM copy, `passwd` refuses): **not asked; the recommended answer stands until the owner says otherwise.**

## Questions for the owner (1 to 4 answered above)

1. **A writable FAT16 root:** keep its own `/etc` and store the default accounts there, with `passwd` refusing a password on a volume that stores no owners (recommended; the laptop's `/etc` edits keep persisting)? Or keep `/etc` as the RAM copy on any squashed root? That copy is lost at every boot, and `root_disk.py`'s FAT16 case changes.
2. **Version missing but account files present** (a disk made by other tooling): use them as stored (recommended; 5.12's wording)? Or let nobody in until `recovery`?
3. **A recovery smoke now:** `KERNEL_RECOVERY=ON` in `build.sh` and `check_command_lines.py`, and a short case that checks the log line, a uid 0 shell on tty1 and no `dhcp` (recommended)? Or leave it to S6b-4's T29?
4. **A second Limine entry "FeatherOS (recovery)":** in this step, or with S6b when the editor goes off in images that keep a password (recommended: with S6b)? Q8 says repair needs the editor or such an entry.
5. **A read-only boot then remounted read-write:** `/etc` stays the RAM copy, and S6c's `passwd` refuses (recommended)? Or should `Remount` of `/` call `UseRootEtc`, a change to the remount path beyond this step?

## As built (S6a-3)

- **`CreateFirstAccounts`** (`src/user/auth/first_accounts.*`), changed from S6a-2 by the design's table 1.8: it writes each missing file by temporary and rename, with a `sync` before each rename, and `security-version` last, but with the version absent and a `passwd` or `shadow` there (after the untrusted names are removed) it writes only the version, never the default `shadow` beside a stored `passwd`. A crash inside a file leaves a `.new` that the next boot unlinks. A crash between the default files and the version therefore leaves a `passwd` (and maybe a `group`) without `shadow`: nobody can log in, and `recovery` repairs it; the first boot of a disk is the only time it can happen. An existing version of any content counts as made once: nothing is created over it, and `login` refuses what it cannot parse.
- **`LoadRootAccounts`** (`vfs.*`): as 1.1 to 1.4, with two differences. The root's `security-version` is kept whatever it holds when it could be read (`1`, `1 listed`, `2`), since init only asks whether the file exists and the migration reads its text. An unreadable or absent one becomes `2\n` in the `Unreadable` case, the migrated version, so the migration never walks a disk this copy changed nothing on (it was `1\n`, the pending one, before the fix). A file over 32 KiB, a directory or link under an account name, a failed `StatChain`/`Open`/`Read` or a full tmpfs is unreadable. A failed copy is removed again from the RAM `/etc`. It also leaves an empty `shadow` when only `passwd` could not be read. The version is written first, then the shadow; when either cannot be written the result is `Failed` and the kernel panics (I22: no failure short of `recovery` may let init make the default accounts).
- **Called** from `MountAndVerifyDisk` whenever `/etc` stays the RAM copy: read-only root, or `UseRootEtc` failed. A writable FAT16 root keeps its own `/etc` (owner decision 1). With the RAM `/etc` over the root, init skips `MigrateDisk` (`OnSameVolume("/", "/etc")` is false): the migration would walk the root at every boot and could write its version nowhere.
- **`recovery`**: `ParseRecovery` matches the bare word between spaces only (a tab does not separate). The kernel starts `init recovery` (the bare name, so `/system/init`), logs a warning, and panics if it cannot start; the loop starts it again after every exit. `init recovery` prints one line, uses `RecoveryConfig` (`init_config.*`, tested), skips the configuration, `/etc/init.d`, the first accounts, the migration and `/tmp/.auth`, and starts a uid 0 shell on `tty1`.
- **Host tests:** `boot_options_tests.cpp` (T29a), `init_config_tests.cpp` (recovery text), `filesystem_tests.cpp` `[root_accounts]` (T29c: ext2 and FAT16 read-only roots, none, too big, version unreadable, every read failing, a full RAM `/etc`, RAM root), `auth_first_accounts_tests.cpp` (a stop after any step, a stored `passwd` or `shadow` with no version, `OnSameVolume`).
- **Smoke:** the real boots (`ROOT`, `ROOT_DISK`, `NODISK`, `SHELL`) and `RECOVERY_TEST=ON` (`KERNEL_RECOVERY=ON` only puts the word on the command line; matrix case 228, `tools/smoke/cases/recovery.py`: a uid 0 shell on tty1, no `/tmp/.auth`, no `.new` file under `/etc`, no `dhcp: leased` line; the test disk's `/etc` already holds the accounts, so an absence of writes there is not observable). Not covered: a bad extent on a real ext root; init restarted by the kernel. **Not built:** the second Limine entry (decision 4, S6b).
- **Accepted:** the `Failed` panic when the RAM `/etc` is full cannot be reached by the initramfs's few files, only by a smaller tmpfs limit; it is tested with a filled tmpfs.
