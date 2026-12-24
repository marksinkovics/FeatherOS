# Security: users, file permissions and per-process rights (design)

**Scope.** One model for who a process is, which stored files it may touch, and which kernel services it may use; from the syscall ABI to login, the desktop and `init`. Checked against the code on `feat/gui-design` at `665ab3a`, and the window server on `feat/compositor-server` at `3385b2d`. Nothing here is built. Setuid programs are the owner's decision of 2026-11-30 (Q2). The rest is a proposal: what the owner still decides is in "Questions for the owner".

Left out: encryption, a firewall, signed programs (one paragraph each in 7.5), access control lists, file capabilities, user namespaces, quotas on disk space, auditing, remote login.

## 1. Goals and threat model

**Goals.**
1. A program run by the user cannot read another user's files, change the system's files, or take over the machine (with a password set; section 8 says what holds without one).
2. A program can be started with less than its user has: an app that sees only its own folder, a network daemon that can only bind its port.
3. The password on the login and lock screens protects files, not only the keyboard (`docs/plans/gui-plan.md` D4 states it does not today).
4. A single-user hobby machine stays pleasant: no prompts in normal use, the test suite unchanged, one page of rules.
5. Small: three facts per process, one function per kind of check, no mechanism that needs a policy language.

**Attackers, in plain terms.**

| Who | From where | Wants | Stopped by |
|---|---|---|---|
| A hostile program the user runs | A process with the user's identity | Other users' files, the password hashes, a persistent foothold (`/etc/init.d`, `/bin`), to kill or snoop other programs, to become the administrator | File modes (5.3), rights (5.5), terminals bound to their session (5.5), a setuid program started clean and only for a holder of `Elevate` (D5, 5.9), `sudo`'s password |
| A hostile desktop client | A local socket to the compositor | Other windows' keys and pixels, the session lock, to get another process killed, to pose as the compositor | Peer credentials attested by the kernel (5.7), the reserved names (D11), roles by right and uid (5.10), a session of its own without a terminal (5.10), later a view (5.4) |
| A hostile network peer | Packets to an open socket | Code execution in `httpd`, `dhcp`, `ntp`, then the rest of the machine | The daemon's own user and rights, no readable terminal (5.10), later a view. A taken-over `ntp` can set the clock, use the network as a client and read what everyone may read |
| A hostile disk or USB stick | A filesystem that is mounted | A setuid program, a device node, files owned by "root", a label that is a path, a link out of the volume | Setuid bits count in the initramfs alone unless uid 0 mounts a volume so (D9), no device nodes from disk, squashed owners and no programs from volumes `desktop` mounts (D9), a mount point it names itself (5.10), links that leave a squashed volume are not followed (5.3) |
| Someone at the keyboard | The consoles and the desktop | A session without the password | `login` on every console, the lock role, no console with a live session while locked (5.10), accounts read from the root volume (5.12) |
| Any of them | Syscalls | To exhaust memory, processes or a shared pool | Per-user accounting (5.8) |

**Out of scope, and why.**
- **Kernel bugs.** The model assumes the kernel does what its code says. The whole-code security review (`docs/plans/review-fixes.md`, S1) is postponed; a memory-safety bug behind any syscall defeats everything here. Section 8 says so again.
- **Someone with the machine in their hands:** booting another system, editing the kernel command line in Limine, taking the disk out, hot-plugging a disk before boot. Only disk encryption answers this (7.5). Both Limine configurations have `editor_enabled: yes` beside `timeout: 0` (`configs/x86_64/limine.conf:2-3`); Q8.
- **Side channels** (timing, speculative execution, cache), covert channels between two cooperating programs, and CPU time: a user's programs can slow the machine down.
- **A hostile keyboard or other USB device** that types: it is someone at the keyboard.
- **Parser bugs in the filesystem core.** A hostile disk that crashes the ext or FAT code is that code's concern (its tests, a later fuzzing step); this model only limits what a well-formed hostile volume can grant.
- **The administrator.** uid 0 with all rights is trusted, and so is everything `init` starts that way.

## 2. Current state

Every process is equal. Each row was read in the code; paths are under `src/` unless they start with `docs/`.

| What | Where | Today |
|---|---|---|
| Signals | `kernel/process.cpp:2028-2066` | Any process signals any process or group, and `kill(-1)` all of them. Only init is exempt (2051-2058). A child joins its spawner's group (4372-4374), so `kill(0)` from a shell started by a uid 0 program reaches that program |
| Shutdown, restart | `kernel/process.cpp:3321-3336` | "Session leaders only" (3325), but any process becomes one: `CreateSession` (2004-2016), or a child spawned with `SpawnSessionLeader` (4365) |
| Wall clock | `kernel/process.cpp:1522-1530` | No check |
| Network settings | `kernel/process.cpp:3129-3163` | No check. Link down resets the device and drops every connection |
| Mount, remount, unmount, eject | `kernel/process.cpp:3266-3319` | No check. A mount hides what its point held (`kernel/filesystem/vfs.h:27-28`), so mounting over `/bin` replaces every program |
| Raw disks | `kernel/filesystem/devices.cpp:18-25` | No block nodes exist. A disk is reached only through `Mount` and `Eject`, so those two are the whole gate |
| Files | `kernel/files.cpp:1121` and every other path call | No call knows its caller. New files are `0666`, directories `0777`, owner 0 (`kernel/filesystem/core_driver.cpp:23-24`, `fs/core/ext/namespace.cpp:93`). Modes are "stored, not enforced" (`user/syscall_abi.h:585`). So `/bin`, `/sbin`, `/etc/hosts`, and `/etc/init.d` (run by init at every boot, `user/init.cpp:21`) are writable by all |
| Starting a program | `kernel/files.cpp:2833-2871` | Any regular, non-empty file is tried; no execute bit |
| `/dev` | `kernel/filesystem/drivers.cpp:38`, `kernel/files.cpp:889-945` | All `0666`, no check at open |
| Consoles | `kernel/files.cpp:929`, `kernel/terminal/terminal.cpp:516-519`, `542-545` | Any process opens any `/dev/ttyN`. A caller outside the terminal's session gets `AnyGroup`, which always counts as foreground: it reads another console's keys, a typed password included, and changes its modes |
| Leftover console descriptors | `kernel/process.cpp:911-929`, `kernel/terminal/pseudo_terminal.cpp:209` | A terminal is hung up only when a pty master closes. A console's leader that exits only releases the session: a descriptor passed to another process stays good and, through `AnyGroup`, reads the next login. It can also be given to a child as descriptor 0 of a new session, which takes the console (890-903, 4392-4395) |
| What init's children inherit | `kernel/process.cpp:4384-4386`, `user/init.cpp:246-261` | Descriptors 0 to 2 are tty1. `respawn` services get no others and stay in init's session, so a network daemon can read tty1 |
| Console output by number | `kernel/process.cpp:1066-1070`, `kernel/console.cpp:562-566` | `WriteCharacter` (syscall 1) writes on tty1 from any process |
| Pseudo-terminals | `kernel/files.cpp:919` | Any process opens any `/dev/pts/N` |
| Pointer | `kernel/files.cpp:870-887`, `892` | Every open of `/dev/mouse` has its own cursor and sees every event |
| Screen | `kernel/files.cpp:932`, `kernel/process.cpp:3529-3547`, `kernel/console.cpp:431` | `FB_ACQUIRE` needs only a console as controlling terminal and the foreground. The owner gets the raw keys |
| `/proc` | `kernel/filesystem/procfs.cpp:26-38`, `drivers.cpp:34`, `274-294` | Everything `0444`: any process reads any process's `maps` (the layout ASLR hides) and the kernel log |
| IP sockets | `kernel/process.cpp:2654-2698`, `kernel/network/socket.cpp:724-745` | Any process binds any port, below 1024 too, and sends anywhere |
| Local names | `kernel/ipc/local_socket.cpp:158-187` | The first to bind a name has it; nothing is reserved. `feather-desktop` (`user/desktop/wire/messages.h:16`, `compositor/transport.cpp:73` on the compositor branch) can be taken by any process before the compositor, or after it dies |
| Peer identity | `kernel/ipc/local_socket_calls.cpp:522-533`, `libc/socket.cpp:588` | A process ID only; libc fills user and group with 0 |
| Compositor | compositor branch: `compositor/transport.cpp:134`, `wire/messages.h:82` | Accepts every connection; one role (window). Force Quit is designed, not built: `SIGKILL` to the peer's process ID (`docs/design/M40.md`, "Closing"). Privileged roles "by `SO_PEERCRED` against the processes the session started" (`docs/design/M39.md` D13). While it owns the raw keys nothing else gets them; once it dies they go to tty1 (`kernel/console.cpp:289-315`) |
| Passing descriptors | `kernel/files.cpp:1819-1845` | Every kind but local sockets and the framebuffer travels: terminals and `/dev/mouse` too |
| Memory objects | `kernel/process.cpp:1426-1466`, `4034`, `kernel/memory/memory_object.cpp:36-45` | Any holder maps read-write; there is no read-only descriptor. Charged to the sizer, capped at half the frames |
| Limits | `kernel/files.cpp:1085-1108`, `kernel/process.cpp:59`, `4344` | Anyone raises the descriptor hard limit back to 1024. 16 live children per process (`hardening.cpp:904-911` pins it, `libc/spawn.cpp:23` assumes it), but no bound on the tree. No count per user of anything |
| Shared pools | `kernel/ipc/local_socket.h:32-33`, `user/syscall_abi.h:482`, `786`, `kernel/filesystem/tmpfs.h:24-26`, `kernel/files.cpp:85` | First come, first served: 256 local connections, 128 names, 4096 descriptors in flight, 16 pseudo-terminals, `/tmp`'s 128 entries and 4 MiB, 1024 open disk files. One process can take each whole |
| Kernel memory | `kernel/network/tcp_connection.h:13`, `tcp_connection.cpp:67`, `docs/plans/m36.md:48` | TCP rings grow to 256 KiB each way per socket from the kernel heap, charged to nobody: the default 256 descriptors pin 128 MiB, the hard limit's 1024 four times that. The page tables of object mappings are uncharged too: about 33 MiB per process |
| ext reserved blocks | `fs/core/ext/allocation.cpp:307` | Every caller counts as root |
| libc | `docs/posix.md:250-251`, `libc/unistd.cpp:104`, `424-437` | No `getuid`, `chmod`, `chown`. `access` only stats. `O_EXCL` is `lstat` then `open`: a race |
| init | `user/init.cpp:238-261`, `user/init_config.cpp:512-520` | Every service starts the same way. A service that exits five times in 10 s is disabled until the next boot, a console too |
| Open files as locks | `kernel/files.cpp:194-213` | One writer excludes every reader and the other way round (`EBUSY`), and a rename onto an open file is `EBUSY`: whoever may read a file can keep others from changing it |
| The accounts' directory | `kernel/kernel_runtime.cpp:517-520`, `kernel/filesystem/vfs.cpp:453-471` | With a read-only root `/etc` is a RAM copy of the initramfs; the root's own `/etc` is hidden. The RAM root (the laptop, `docs/hardware.md:5`) has only that copy |

**Kernel facts the design has to live with:**
- **Children never outlive their parent.** An exiting process kills and reaps its whole subtree, whatever sessions its members made (`kernel/process.cpp:3800-3848`). So ending a login's first process is a complete logout, and it also kills a setuid child at any point of its work, whatever its uid (5.9).
- **No `exec`.** `login` cannot become the shell. It stays its parent, and the `Shutdown` rule and the shell's Ctrl+Z test (`kernel/process.cpp:3325`, `user/shell.cpp:155`) want the shell to lead its session (5.10).
- **A session leader takes the terminal at its descriptor 0** if no session has it, without asking who opened it (`process.cpp:4392-4395`).

**What already helps,** and the design relies on:
- **Process IDs are never reused** (`kernel/process.cpp:4030-4033`, `4360`).
- **Processes start only by `Spawn`:** no `fork`, no `exec`, so there is one place where a process gets its identity.
- **No way from one process into another's memory:** no `ptrace`, no `/proc/<pid>/mem`.
- **No way from a descriptor back to a name:** no `openat`, `fchdir`, `/proc/<pid>/fd` or `/dev/fd`. An open file's access is fixed at open (`kernel/files.cpp:59-60`); `FileStatusFlags` changes only append and non-blocking.
- **Drivers never follow links.** Every call takes a physical path (`kernel/filesystem/vfs.h:31-33`), and the core driver walks it one `Lookup` at a time (`core_driver.cpp:465-499`), so a link in the middle is "not found". A call holds its volume's lock for its whole check-then-act sequence (`kernel/files.h:22-26`).
- **A directory with a mount inside cannot be renamed** (`kernel/files.cpp:2437`), and a node that is not a regular file cannot be opened from a disk (`core_driver.cpp:518-532`): a device node on a volume is never a device.
- **ext2/3/4 already store** 32-bit owners and groups and the mode (`fs/core/ext/inode.cpp:106`, `152-153`), and can change them (`fs/core/ext/write.cpp:1380`). `ls -l` shows them.
- Hardening from M12 and the review fixes: SMEP, SMAP, PAN, ASLR, no writable and executable memory, checked user copies.

## 3. Alternatives and the chosen model

| Alternative | What it gives | Why not alone |
|---|---|---|
| **Classic Unix users** (uid, gid, modes, setuid programs) | Protects users from each other; everyone knows it; the disks already store it | Every program the user runs is the user. Nothing for goal 2. Setuid programs inherit what the attacker chose; 5.9 says what the kernel takes from them |
| **Capabilities as descriptors** (everything is a handle; no ambient authority) | The cleanest answer to confused deputies; the kernel already passes descriptors | The whole system names things by path: the shell, libc, every program. Turning paths into handles means directory descriptors, `openat` everywhere and a new libc. Too large, and no longer POSIX-like |
| **Self-restriction** (`pledge`, `unveil`) | One call, easy to read, enforced in few places | It needs the program's cooperation, so it does nothing against a hostile program, and nothing between users |
| **Per-app sandboxes with portals** (each app in its own world; a trusted helper hands files in) | The right model for desktop apps | Needs something underneath that restricts a process, and a launcher that applies it. A sandbox per app as a kernel object (namespaces, containers) is a large mechanism |

**Chosen: three facts per process, each answering one question.**

| Fact | Question | Form | Checked against |
|---|---|---|---|
| **Identity** | Whose is it? | uid and gid, each real, effective and saved, up to 4 more groups | Owners and modes of stored files (the effective ones) |
| **Rights** | Which kernel services may this program use? | A 64-bit mask, 14 bits used | The operation asked for |
| **View** | Which part of the tree can this program name? | Up to 16 path prefixes, each read, write, execute; none means everything | The physical path of every path operation |

A request passes only if all three allow it. From the four alternatives: users and modes as Unix has them; rights are `pledge` and the view is `unveil`, but a parent can also set them for a child, which makes the sandbox; and descriptors are capabilities where it costs nothing, because the kernel already passes them: a portal opens a file and hands it over.

**Decisions.**

- **D1. Nothing grows** but through a setuid program. A child's rights are a subset of its spawner's and its view lies inside its spawner's. No call widens a view, and none adds a right beyond `permitted`, which a program that began with the bits may put down and take up again (5.9). A holder of `Elevate` without a view may start a setuid program, and that is the one way to more (D5).
- **D2. Identity is three uids and three gids,** as in Unix. `SpawnWith` sets all of them alike, for a spawner with the `Identity` right. A setuid program gets the file's owner as effective and saved uid and keeps the real one. `setuid()` and its family move the effective uid among the process's own three; uid 0 with `Identity` may set any. They change the whole process at once, since credentials are the process's and are swapped as one object (5.2), so threads need no rule. Files go by the effective uid; signals to it and `/proc` by its **owner**, which is uid 0 while any of the three is 0 and else the effective uid, so a daemon that uses `seteuid` is not handed to that user; terminals and accounts by the real one.
- **D3. A check is made where a name becomes an object;** a descriptor is the proof and is not checked again. Names are paths, process IDs, addresses and ports, abstract socket names, device and disk names. So a parent or a portal hands on access by handing on a descriptor, and what it hands on is exactly what it opened. Terminals are the exception: a terminal descriptor works for its session (5.5).
- **D4. Effective uid 0 passes every mode check,** the execute bit included: Unix asks uid 0 for one execute bit, but today any regular file may be tried as a program and the tests do (D13). It implies no right: uid 0 without `Mount` cannot mount. A right implies no file access: `ntp` holds `Time` as its own user. uid 0 owns the system's files, so a uid 0 process is confined only by a view.
- **D5. Setuid and setgid programs, started clean** (owner, 2026-11-30, against this design's first recommendation, a broker). The bits count in the initramfs, and on ext2, ext3 and ext4 where the mount says so, which no mount of ours does. The kernel, not the program, takes away what the caller could have poisoned: environment, descriptors above 2, signal dispositions and mask, limits, umask (5.9). A caller without `Elevate` or with a view gets the program without its bits. Three programs have the bit, `sudo`, `su` and `passwd`, and they are only in `/system`: read-only, part of the boot image, trusted like the kernel beside it. No file on a disk has to be trusted with it. There is no second privileged path: the broker `authd` is gone, and what a desktop needs beyond these is `desktop`'s, which is uid 0 already (5.10).
- **D6. One function per kind of check** (the table in 5.1), and for paths one class that owns the lock: a physical path cannot be had without the check.
- **D7. The screen and the pointer are gated by a right, not by modes.** The compositor and a hostile program may have the same user; only a right tells them apart. Consoles by name are uid 0's, an ordinary mode. `/dev` reports modes that match the rule.
- **D8. `/proc/<pid>` belongs to the process's owner (D2),** and to uid 0 for as long as a process that a setuid program began lives, also after it gave its uid up, so the ordinary mode check covers it.
- **D9. A volume whose owners cannot be trusted is squashed:** FAT16 always (it stores none), and any volume mounted with `MountOwner`, as `desktop` mounts removable disks. Every node belongs to one user, stored owners and modes grant nothing and are not changed, and links that leave are not followed. Its mounts do not run programs. A plain `Mount` keeps an ext volume's owners, as today. **No mount honours setuid bits unless it asks** (`MountSetuid`, `mount -o suid`), the root neither; the administrator may.
- **D10. tmpfs stores owner, group and mode per node;** `/tmp` is `1777`. The initramfs is all uid 0, read-only, executable where the archive says so.
- **D11. Abstract names starting with `feather-` are reserved.** Binding one needs the `Service` right and uid 0, except `feather-user-` names, which need `Service` alone. Connecting is free. Any other name needs `Ipc` to bind or connect. A connection carries the credentials of the process that made each end.
- **D12. Resources are counted per user in one table,** with one charge function. A user other than uid 0 gets at most a quarter of any fixed pool, all of them together three quarters, so uid 0 keeps a part.
- **D13. The default is today.** A process is uid 0 with every right and no view unless something asked otherwise, so every existing test runs unchanged until `login` exists (Q1).
- **D14. `Service` and `Identity` are not inherited by accident.** For a real uid other than 0, plain `Spawn` drops both; only `SpawnWith` passes them, and only to a child that is asked to have them.
- **D15. Trust fails closed.** Accounts that cannot be read let nobody in; repair goes through the `recovery` word on the kernel command line, not through a guess by `login` (5.12).

| Right | Gates | Typical holder |
|---|---|---|
| `Identity` | `SpawnWith` with another uid, gid or groups; `setuid` to a uid that is not one of the process's; more than 16 children | init, `login`, `desktop`, `sudo`, `su` |
| `Elevate` | Setuid and setgid bits of the programs it starts count; useless by itself | Sessions, unconfined apps |
| `Signal` | Signals to processes that are not the caller's descendants or group (same uid; any, for uid 0) | Shells, Task Manager, the compositor |
| `Mount` | `Mount`, `Unmount`, remount, `Eject` | init, `desktop`, what `sudo` runs |
| `NetAdmin` | Changing network settings | `dhcp`, `net` |
| `NetClient` | `connect` and `sendto` on IP sockets | Most programs |
| `NetServer` | `bind` to a chosen port, `listen` | `httpd`, `nc -l`, `dhcp` |
| `Time` | `SetClock` | `ntp`, `date -s` |
| `Power` | `Shutdown` (with today's session-leader rule); mounting and ejecting removable disks through `desktop` | init, sessions at the machine |
| `Seat` | Opening `/dev/fb0` and `/dev/mouse` | The compositor, console sessions |
| `Service` | Binding `feather-` names (D11); the compositor's privileged roles; asking `desktop` to launch | The compositor, the desktop shell, the portal, `desktop` |
| `Ipc` | Binding or connecting to other abstract names, so a confined app cannot talk to another app's socket | Unconfined programs |
| `Sound` | Opening `/dev/audio` (uid 0 needs no right) | Console and desktop sessions, unconfined apps, the desktop shell |
| `Pages` | A spawn with a page limit above 16384 (up to 262144), nothing else of `Identity` | init and root, and an app whose entry names `pages` (the `code` editor: its builds run `toolrun`); not console or desktop sessions (`SessionRights`), whose programs ask for no more than 16384 pages. `compositor --start` keeps it for a program whose `/system/apps/<name>.app` names it |

**How it meets the machine.**

- **Shell.** Nothing changes for uid 0. As a user: `ls -l` shows names, `id` and `whoami` exist, `chmod`, `chown` and `umask` work, the prompt ends in `#` for uid 0. What needs more goes through `sudo <command>`, which asks for the user's password if one is set (Q11).
- **Login.** `login` on a console, the greeter on the desktop. Both end in one `SpawnWith` that sets the user and the session's rights. With no password set, login is automatic once per boot, as `gui-plan.md` D4 decided; after a log out the login screen stays, so another account can be chosen.
- **Lock.** Only `_greeter` gets the lock surface, and only `desktop` (uid 0), which checks the password itself, tells the compositor to lock and to unlock. Killing the greeter or the compositor leaves the session locked. While locked the kernel shows no console that has a session of its own.
- **Apps.** The session starts every app, from its entry in `/system/apps/`, which gains `rights=` and `view=` lines. An app without them runs as the user with the session's rights. A confined app sees its own data folder and `/system`.
- **File open and save dialogs** return a toolkit `Document` (owner, 2026-11-30): the display name, reading, saving (safely: a new file renamed over the old one), later "remember for next time". What is behind it is hidden: a path now; once apps are confined, a descriptor the portal opened (a separate program running as the user without a view, D3) or a grant of that one file to the process, decided with S4 and S8. An app that needs a raw path (Terminal, Files) asks for it explicitly and is not confined.

## 4. ABI

Syscall numbers, error numbers and option numbers are the next free ones when each step lands. Syscalls take three arguments. Old programs keep working: every changed call treats 0 in a new argument as "as before" (the wrappers pass 0, `user/syscall.h:11`).

### 4.1 New syscalls

| Syscall | Arguments | Returns |
|---|---|---|
| `Credentials` | pointer to a `ProcessCredentials` | 0; the caller's own |
| `SpawnWith` | command line, pointer to a `SpawnRequest`, environment | the child's process ID |
| `Restrict` | rights | 0; the caller keeps its rights that are also in this |
| `ChangeMode` | path, mode, flags | 0 |
| `ChangeOwner` | path, user in bits 0-31 and group in bits 32-63 (`0xFFFFFFFF` leaves one), flags | 0 |
| `SetFileMask` | mask | the previous mask |
| `SetUserIds`, `SetGroupIds` | real, effective, saved (`0xFFFFFFFF` keeps one) | 0 (5.9) |
| `Access` | path, wanted (`AccessRead` 4, `AccessWrite` 2, `AccessExecute` 1, 0 for existence) | 0; judged by the real ids, as POSIX has it |

`ChangeMode`, `ChangeOwner` flag: `ChangeNoFollow` 1 (act on a link itself; `ChangeMode` on a link is `EOPNOTSUPP`).

```cpp
struct ProcessCredentials    // 64 bytes
{
    uint32_t user, group;    // the effective ones
    uint32_t real_user, real_group;
    uint32_t saved_user, saved_group;
    uint32_t group_count;    // 0 to MaximumGroups (4)
    uint32_t file_mask;      // the umask
    uint32_t groups[4];
    uint64_t rights;
    uint32_t flags;          // CredentialConfined 1 (a view), CredentialSetId 4 (5.9)
    uint32_t view_count;
};

struct ViewEntry             // 16 bytes
{
    uint64_t path;           // a string; resolved to its physical path when set
    uint32_t access;         // ViewRead 1, ViewWrite 2, ViewExecute 4
    uint32_t reserved;       // 0
};

struct SpawnRequest          // 72 bytes
{
    uint64_t flags;          // the Spawn flags and group, plus the bits below
    uint32_t user;
    uint32_t group;
    uint32_t group_count;
    uint32_t file_mask;      // used with SpawnSetIdentity
    uint32_t groups[4];
    uint64_t rights;         // used with SpawnSetRights
    uint64_t view;           // ViewEntry array, used with SpawnSetView
    uint32_t view_count;     // 1 to MaximumViewEntries (16)
    uint32_t descriptors;    // used with SpawnLimitDescriptors
    uint64_t working_directory; // a path, used with SpawnSetDirectory
};

struct PeerCredentials       // 32 bytes
{
    uint64_t process;
    uint64_t rights;
    uint32_t user;           // effective
    uint32_t group;
    uint32_t flags;          // CredentialConfined, CredentialPair 2, CredentialSetId
    uint32_t real_user;
};
```

- `SpawnRequest` flags beside `SpawnBackground` 1, `SpawnSessionLeader` 2, `SpawnSetGroup` 4: `SpawnSetIdentity` 8, `SpawnSetRights` 16, `SpawnSetView` 32, `SpawnLimitDescriptors` 64 (the child inherits only descriptors below `descriptors`; 3 for the standard ones), `SpawnSetDirectory` 128.

### 4.2 Changed syscalls

| Syscall | Change |
|---|---|
| `Open` | A third argument, the mode for `OpenCreate`: 0 means `0666`; else `ModeGiven` (`0x10000`) plus the bits. New flags: `OpenExclusive` (`1 << 9`), with `OpenCreate` an existing name is `EEXIST`, decided under the volume lock; `OpenNoLinks` (`1 << 10`), a link anywhere in the path is `ELOOP` |
| `MakeDirectory` | A second argument, the mode, encoded the same; 0 means `0777` |
| `Mount` | New flags `MountNoExecute` 8 and `MountOwner` `0x10000`; with `MountOwner` the request is 24 bytes: `type`, `flags`, then `uint32_t owner, reserved`. The group is the owner's number, the mask `077`. `MountSetuid` `0x20000`: setuid bits count there. A remount sets it and `MountNoExecute` as given, so one without them clears them; `EINVAL` with `MountOwner` and on other types than ext |
| `GetSocketOption` | `SocketOptionPeerCredentials`: stores a `PeerCredentials`, local sockets only |
| `ResourceLimit` | Also `ResourceChildren`, the caller's own cap on live children: 16 at start and not inherited, up to 128 with `Identity`. libc's table of children (`libc/spawn.cpp:23`) grows with it |
| `TerminalControl` | `TerminalControlHoldSwitch` 3, argument 1 or 0, on the caller's controlling console, real uid 0 with `Seat` (5.5). `TerminalControlFlush` 4 drops unread input, as a read is allowed (5.5); libc's `tcflush(TCIFLUSH)`, which is missing today (`libc/include/termios.h:70`) |
| The arguments page (`user/process.h:17-31`) | Gains `flags`; `ProgramSetId` 1 for a process with `CredentialSetId`, so also for a plain child of a setuid program |
| `WriteCharacter` | Writes on the caller's controlling terminal. Without one, real uid 0 writes on the first console, as today; anyone else gets `EPERM` |
| `Stat` and the others | `FileStatus` is unchanged; `owner`, `group` and `mode` now mean something |
| `Shutdown` | Needs the `Power` right as well as a session leader. The old rule stays because `hardening` and `libctest` check it as uid 0 (`user/hardening.cpp:912`, `user/libctest.cpp:3078`); the right is what holds |

### 4.3 Errors

- **`EACCES`** (new: `SyscallErrorAccessDenied`, errno 13): a mode or a search bit refuses.
- **`EPERM`** (exists): a right is missing; a change only the owner or uid 0 may make; a signal to a process that is not the caller's to signal; `SpawnWith` or `SetUserIds` asking for more.
- **`EIO`** (exists): a terminal read or mode change from outside its session; any call on a console descriptor from before its hang-up.
- **`ENOENT`:** a path outside the caller's view, whatever is there.
- **`EROFS`, `EEXIST`, `ELOOP`, `ESRCH`, `EAGAIN`** as today; `EAGAIN` also when a per-user count is full.

### 4.4 libc

- `<unistd.h>`: `getuid`, `geteuid`, `getgid`, `getegid`, `getgroups`, `getlogin`, `chown`, `lchown`; `access` becomes the `Access` syscall. `setuid`, `seteuid`, `setgid`, `setegid` as POSIX has them, over the two syscalls; no `setreuid`, `setregid`, `setgroups` (a spawner sets groups with `SpawnWith`); `issetugid()` from the arguments page. `fchown` is not provided.
- `<sys/stat.h>`: `chmod`, `umask`; `open`, `creat` and `mkdir` pass their mode; `O_EXCL` becomes `OpenExclusive`. `fchmod` is not provided: a file gets its mode when it is created.
- `<pwd.h>`, `<grp.h>`: `getpwnam`, `getpwuid`, `getgrnam`, `getgrgid` over the files of 4.7.
- `<sys/socket.h>`: `SO_PEERCRED` fills `uid` and `gid`; `SO_PEERCRED_FEATHER` gives the whole `PeerCredentials`.
- `<spawn.h>`: `posix_spawnattr_setcredentials_np`, `_setrights_np`, `_setview_np`, `_setdirectory_np` and `_setdescriptors_np`; a spawn that uses none stays the `Spawn` syscall.
- `<featheros/security.h>`: `feather_credentials`, `feather_restrict`, `feather_peer`, and the right and view constants.

### 4.5 `/proc`

- `/proc/<pid>/` belongs to the process's user and group (D8): the directory `0555`, `status` `0444`, `maps` and the new `view` `0400`.
- `status` gains `Uid`, `Gid` (real, effective, saved), `Groups`, `Rights` (hex), `Confined`, `SetId`; never the arguments. `view` has one line per entry: `<rwx> <path>`.
- `kmsg` is `0440`, uid 0, group `admin`. The others stay `0444`.
- New `/proc/accounts`: one line per user with something charged: `<uid> <processes> <pages> <kernel bytes>`.
- `/proc/mounts`: the options column becomes `ro` or `rw`, then `noexec`, `suid` and `owner=<uid>` when set.

### 4.6 `init` service syntax

Words of the form `key=value` between the policy (or the console's terminal) and the program are options. No program name holds a `=`, so existing lines mean what they did.

```
respawn user=_dhcp rights=net-admin,net-client,net-server dhcp
login /dev/tty1 restart=keep login
```

- `user=<name>`: uid, gid and groups from `/etc/passwd` and `/etc/group`. Default: uid 0. A `respawn` service with `user=` leads its own session and gets `/dev/null` as 0 and the console, opened for writing only, as 1 and 2, so its messages stay and tty1's keys do not reach it.
- `rights=<list>`: `identity elevate signal mount net-admin net-client net-server time power seat service ipc`, or `all` or `none`; default: all; for a non-zero uid, all but `service` and `identity`. `view=<path>:<rwx>,...`: default none; from S4.
- `restart=keep`: after five exits in 10 s the service is restarted every 10 s instead of being disabled (`init_config.cpp:512-520`). For `desktop` and `login`.
- `login <terminal>`: as `console`, but the program leads no session: its group is its own and the terminal is only its descriptors 0 to 2 (5.10).
- An unknown key, user or right makes the line invalid, reported as today; the service does not start with more than it asked for.
- `/etc/init.d` and `/etc/init.disabled` are uid 0, `0755` and `0644`: only the administrator adds a service.
- **As built (S6a-2).** `user=` is looked up each time the service starts; without `rights=` init asks the kernel for none, which gives the default above. `view=` makes a line invalid until S4. A `restart=keep` service whose start fails is tried again after 10 s. In `src/user/auth/first_accounts.*`, an account file already there is kept, `security-version` is written last, and `feather`'s home is not made (S6b). `useradd [-u <uid>] [-c <full name>] <name>` writes `group`, `shadow` (`*`), then `passwd`; a repeated run completes what a stopped one left.

### 4.7 On disk

- **`/etc/passwd`** (`0644`, uid 0): `name:x:uid:gid:full name:home:shell`. Names are `[a-z_][a-z0-9_-]{0,30}`; at most 64 lines of 255 bytes are read.
- **`/etc/group`** (`0644`): `name:x:gid:member,member`.
- **`/etc/shadow`** (`0600`, uid 0): `name:hash`. The hash is `$fp1$<iterations>$<salt, 32 hex digits>$<64 hex digits>`: PBKDF2-HMAC-SHA256 as M43 A1 plans, the salt from `/dev/random`. Empty means no password; `*` means no login.
- **Numbers:** 0 `root`; 1 to 99 services, whose gid is their uid (`_dhcp` 10, `_ntp` 11, `_httpd` 12, `_greeter` 21); group `admin` is 100; 1000 on, people, whose gid is their uid. The first person is `feather`, 1000, in `admin` (Q1). `useradd` refuses a number or group number in use. `root`'s line in `shadow` is `*`: one becomes uid 0 by `sudo`, not by a root password.
- **As built (S6a-1, `src/user/auth/`).** The salt's 32 hex digits are 16 raw bytes, the PBKDF2 salt; the default count is 10000 and a file's count above 1000000 is malformed. In `passwd`, a full name is at most 80 bytes, a home 80 and a shell 40, the home is absolute and the shell empty or absolute, ids are decimal without a leading zero up to 4294967294; blank lines count among the 64; a group has at most 255 bytes of members, all names. `getpwnam` and the others skip a malformed line, while the strict walkers (`NextPasswd`, `NextGroup`, `NextShadow`) report it, for `login`, `sudo` and `passwd`. The attempts counter holds one decimal count; tickets wait for Q11.
- **ext2, ext3, ext4:** `i_mode`'s 12 bits, 32-bit `i_uid` and `i_gid`, as Linux writes them and the core already reads and writes. Bits `04000` and `02000` count by 5.9; `ChangeMode` sets them, and 5.3 says what clears them. A new node gets the caller's uid and gid in the same transaction as its creation. Root's reserved blocks become real: only uid 0 allocates from them.
- **FAT16:** stores nothing. Always squashed: uid 0, `0755` and `0644` as it reports today, or the owner of `MountOwner`. An execute bit cannot be stored, so on a squashed volume the mount alone decides whether programs run: they do unless `MountNoExecute` (Q4). `ChangeMode` and `ChangeOwner` are `EPERM`, setuid bits never count. An ext volume mounted with `MountOwner` reports the same way; what it stores is left alone, and new nodes are stored as uid 0, `0644` or `0755`.
- **tmpfs** (`/tmp`, the RAM `/etc`, the RAM root): each node gains owner, group and mode; setuid bits never count. `/tmp` is `1777`; `/etc` is `0755` with files `0644` and `shadow` `0600`.
- **initramfs** (`/system`): all uid 0; a file is `0555` if its archive header has the owner's execute bit, else `0444`; directories `0555`. The header's owner is the build machine's and is ignored. Its `04000` counts. `build.sh` sets it on `sudo`, `su` and `passwd` before it archives `/system` (373), leaves the three out of the loop that copies programs to the disk's `/bin` (362-365), and a host test fails if any other entry has it, one of the three lacks it, or the disk holds one. `PATH` has `/system` last; nothing else of these names is in front of it.
- **`/dev`:** `null`, `zero`, `random`, `tty`, `ptmx` `0666`; `ttyN`, `fb0`, `mouse` `0600`; `pts/N` `0600`, owned by the user that opened its master. All uid 0 but `pts/N`.

## 5. Kernel design

New code is `src/kernel/security/` (namespace `FeatherOS::Security`: credentials, the mode rule, views, the rights table) and `src/kernel/accounts.{h,cpp}`. All of it is architecture-neutral; nothing under `arch/` changes. `process.cpp` gets handlers and one pointer.

### 5.0 What makes this harder (existing code)

| Where | Assumption | Plan |
|---|---|---|
| `Files::` path calls (`kernel/files.h:235-298`) | No caller | Each takes a `const Security::Credentials&`; the kernel's own callers pass `Security::Kernel` |
| `Filesystem::Driver` (`kernel/filesystem/filesystem.h:122-156`) | Takes paths, so checking each directory is a `Stat` per prefix | `StatChain`: one walk (5.3) |
| The core's `Create` and `MakeDirectory` (`fs/core/include/fs/filesystem.h:135-137`) | A mode only; owner and group 0 | Both gain owner and group |
| `Syscall::Dispatch` (`kernel/syscall.cpp:6`) | Knows only a `void*` context | `Handlers` gains `rights(context)` |
| tmpfs nodes (`kernel/filesystem/tmpfs.cpp:16-27`) | A name, a parent, data | Three more fields per node |
| The descriptor hard limit, `/dev/ttyN`, `kill` | "No users to ask" | The rules of 5.5, 5.6 and 5.8, which uid 0 with every right passes (D13) |
| Console output of services (`tools/smoke/boot.py:49` waits for `dhcp: leased`) | Services print on tty1 | Write-only descriptors, not `/dev/null`, for 1 and 2 (4.6) |
| `process.cpp` | 4592 lines | New logic in `kernel/security/` and `accounts.*`; handlers stay thin |
| The compositor starts its own test clients (compositor branch, `compositor/compositor.cpp:392-412`) | Children are equals | In a session only `desktop` launches (5.10); the test path keeps plain `Spawn` as uid 0 |

### 5.1 Choke points

| Name that becomes an object | The one function | Checks |
|---|---|---|
| A path, in every `Files::` call | `Files::Authorized::Enter` (5.3) | View, search on every directory, the mode on the last node, sticky and link rules |
| A program file | The same, with `Want::Execute` | Also the mount's `noexec` |
| A device under `/dev` | `Files::OpenDeviceLocked` | `Seat`, `Sound` or uid 0 for `audio`, uid 0 for `ttyN`, the pair's owner |
| A terminal descriptor | `Terminal::AccessGroup`, `Files::FindTerminal`, `AcquireTerminal` | The session, the generation, readable (5.5) |
| A syscall that is gated whatever its arguments | `Syscall::Dispatch`, from a table with one entry per syscall number | `Power`, `Time`, `Mount` |
| A process ID or group | `MaySignalLocked` in `KillSyscall` | 5.6 |
| An address or port | `Security::MayUseAddress`, called by the `Connect`, `SendTo`, `Bind` and `Listen` handlers | `NetClient`, `NetServer` |
| An abstract name | `LocalSockets::Calls::Bind` and `Connect` | `Service` (and uid 0) or `Ipc` |
| Another identity, rights, a view | `Security::Derive`, called by `Spawn`, `SpawnWith` and `Restrict`; `Security::ChangeIds`, by the three identity calls | D1, D2, D14 |
| A program's setuid bits | `Security::WithBits`, called once by `Process::Spawn` | 5.9 |
| A resource | `Accounts::Charge` | 5.8 |

The dispatch table is a `constexpr` array sized by the last syscall number, with a `static_assert`: a new syscall does not compile until someone decides its entry. Entries decided as free: `Sync`, the terminal calls (the descriptor decides), `ProcessGroup` and `SessionId` (numbers only). `NetworkSettings` (gated only when it changes something) and `ResourceLimit` (only `ResourceChildren` above 16) check in their handlers with the same `Security::Has`. `SendMessage` never takes an address on an IP socket (`process.cpp:2744-2770`), so it needs no check.

### 5.2 Credentials

```cpp
struct View                  // immutable, shared by reference count
{
    std::atomic<uint32_t> references;
    uint32_t count;
    struct Entry { const char* path; uint32_t length; uint32_t access; } entries[16];
};

struct Credentials           // immutable, shared by reference count
{
    std::atomic<uint32_t> references;
    uint32_t user, group, real_user, real_group, saved_user, saved_group;
    uint32_t group_count, groups[4], flags;
    uint64_t rights;         // what checks see: permitted, or permitted & base (5.9)
    uint64_t permitted, base;
    const View* view;        // null: the whole tree
};
```

- **Before it is seen.** `Process::Spawn` gives the record its final credentials, bits included, before it links it into `process_list` (`process.cpp:4376-4377`); inheriting, the resets and the load come after (4384-4406), and until then another process already judges it by them.
- `ProcessRecord` gains `const Credentials* credentials GUARDED_BY(process_lock)` and `uint32_t file_mask`.
- **A syscall takes one snapshot:** the handler copies the pointer and adds a reference under `process_lock`, and drops it when it returns. `Restrict` and the identity calls build a new object and swap the pointer; calls already running finish with the old one.
- **`Security::Kernel`** is a static object (uid 0, every right, no view) for the kernel's own file calls (`LoadEtc`, `UseRootEtc`, the test hooks) and for init.
- **`Derive(parent, request)`** is pure and host-tested: it returns a new object or `EPERM`. Rights: `parent.rights & request.rights`, and `EPERM` if the request names a bit the parent lacks. Identity: equal to the parent's unless the parent has `Identity`. View: every new entry must be allowed by the parent's view with at least its access; the new list replaces the old. A plain `Spawn` by a real uid other than 0 is `Derive` without `Service` and `Identity` (D14).
- **Locks.** `process_lock` guards only the pointer. The objects need none. Freeing a `Credentials` or a `View` happens outside every spinlock. No lock is added to the order in `docs/development.md` ("Locking") but `accounts_lock`, below all of them (5.8).

### 5.3 Paths

`Files::Authorized` replaces the pair `Resolved` and `VolumeHold` (`kernel/files.cpp:588`, `401`) in the 17 functions that walk a path today, `ProgramFile::Open` among them (19 walks, `kernel/files.cpp:962` to `2839`; `Rename` and `Link` walk two). Its only way in:

```cpp
uint64_t Enter(const Security::Credentials& subject, const char* path, VFS::Follow follow, Want want);
```

`Want` is `Read`, `Write`, `Execute`, `Search` (a directory to enter or list from), `Stat`, `CreateIn`, `RemoveFrom` and `Attributes`. `Enter` does, in order:

1. **Walk** (`VFS::ResolvePath`). The walker now carries the subject and checks a directory at the two places where it leaves one behind: before it reads a link there (`Expand`, `kernel/filesystem/path_walk.cpp:196`) and before `..` looks at it (`LeaveDirectory`, `151`). The check is the view first (the directory lies in an entry or above one, else `ENOENT`), then search permission. At a link it also applies the link rules below.
2. **View.** The result is a physical path. `View::Allows(path, bits)`: some entry equals the path or is a prefix of it at a `/`, and has the bits. No: `ENOENT`. So nothing outside the view, or of the links there, is told by an error.
3. **Outer mounts.** For each mount the path crosses before its last, outermost first: take that volume's lock, check search on its directories of the path, release.
4. **Lock** the last volume, as `VolumeHold` does, and keep it.
5. **Chain.** `Driver::StatChain(path, infos)` returns the `FileInfo` of every node of the path on this volume in one walk (the core driver's `ResolveParent` already visits them; the default implementation calls `Stat` per prefix). Search is checked on every directory, then `want` on the last node, or on its parent for `CreateIn` and `RemoveFrom`.
6. The caller acts on `Path()` while the object lives. The destructor drops the lock.

The walker's checks in step 1 are steps 3 and 5 on the prefix it is about to leave, one volume's lock at a time. `Rename` and `Link` enter both paths under the one lock; two volumes are `EXDEV` before any lock, as today. `Mount`, `Unmount` and remount keep the namespace lock and pass their point through steps 1 to 3 and 5 with `Want::Search`.

**Why there is no time-of-check to time-of-use gap.**
- Steps 5 and 6 are under one hold of the volume's lock, and every change to that volume takes the same lock. What was checked is what is used.
- Between steps 1 and 4 the tree can change. Then the text names something else: step 5 checks whatever is there now, by the same rule. It can never be a link, because no driver follows one: a directory swapped for a link makes the call fail with `ENOENT`.
- Step 3's checks are older than step 5's. What can change meanwhile is a mode (the same as the change arriving a moment later) or a mount (needs `Mount`). The directories above a mount point cannot be renamed or removed.
- The view is tested on the same physical text the driver walks, and the driver stays inside it.
- The working directory is text, joined to relative paths before the walk (`kernel/process.cpp:1029`), so every call checks from the root again. A directory the caller may no longer enter stops working as its working directory at once.

**The mode rule** (`Security::MayAccess`, pure): uid 0 passes. Otherwise exactly one class applies: the owner's bits if the uid matches, else the group's if the gid or a supplementary group matches, else the others'.

| `Want` | Bits on the last node (its parent for the two "entry" wants) | View bits |
|---|---|---|
| `Read`, `Search` to list | read (and search for a directory) | `ViewRead` |
| `Search` to enter, `Stat` | search; none | any |
| `Write`, `Attributes` | write; owner or uid 0 | `ViewWrite` |
| `Execute` | execute | `ViewExecute` |
| `CreateIn`, `RemoveFrom` | write and search on the parent | `ViewWrite` on the name |

**More rules, all in the same class:**
- **Sticky directories.** Removing or renaming an entry in a directory with `01000` needs the caller to own the entry or the directory, or be uid 0.
- **Links in sticky directories.** A symbolic link in a directory that is sticky and writable by others is followed only if the link's owner is the caller or the directory's owner. `OpenCreate` of an existing regular file there needs the same of the file. uid 0 is not exempt from either: they protect it in `/tmp`.
- **Links on squashed volumes.** One whose target is absolute or holds a `..` component is not followed, by uid 0 neither: `EACCES`.
- **Hard links.** `Link` needs a regular file that the caller owns or may read and write, `ViewRead` and `ViewWrite` on both names, so a link never turns a read-only entry into a writable one.
- **Moving a directory** to another parent also needs write on the directory itself.
- **`Attributes`:** `ChangeMode` by the owner or uid 0; the mode is cut to `07777` for a regular file on ext and `01777` elsewhere; `02000` only with a group the caller is in, or by uid 0. `ChangeOwner`: the user only by uid 0; the group by the owner, to a group it is in, or by uid 0.
- **Clearing the bits.** `04000` and `02000` go when a file is opened for writing (a truncating open too), truncated, or given another owner or group (then in the change's transaction), by uid 0 as well. An open clears them after `AddUse` let it in, so a refused open changes nothing, and has them on the disk before it returns: the journal commits, on ext2 without one the inode is flushed; if that fails the open fails. One open writer excludes everyone (`files.cpp:194-213`), so the open is the place and later writes need no check; for the same reason `ChangeMode` that adds one of the two to a file with a writer is `EBUSY`. A rename or a hard link keeps them; the link rule above keeps a user from holding on to an old `sudo` by a second name. New files never have them.
- **Creation.** The driver's `Create`, `MakeDirectory` and `SymbolicLink` take the owner, the group and `mode & ~file_mask & 0777`; the core's `Create` and `MakeDirectory` gain the two fields, so the node is never on disk with another owner.
- **Squashed mounts** (D9) answer `StatChain` with the mount's owner and modes, so the rule above needs no special case but one: `Execute` on a file asks the mount, not a bit (4.7).
- **Read-only mounts and `noexec`** are tested after the mode: `EROFS`, `EACCES`.

### 5.4 Views

- An entry's path is resolved once, when the view is set, to its physical form. The prefix test is on text. A view follows the **name**: if the directory is renamed away and another put in its place by someone allowed to, the process sees the new one.
- What is inside a prefix cannot come to include an outside node except by someone who was allowed to name both: a rename into it, a hard link (rule above), a mount.
- A view is given at spawn and never changes; a program that wants to shrink its own is not foreseen. It also bounds what a confined process may hand to a child: `Derive` tests each entry against it.
- The view covers `/dev` and `/proc` like anything else. libc's helper for building a view adds `/dev/null`, `/dev/zero`, `/dev/random` and `/dev/tty`. Descriptors are not covered (D3), so a confined process's spawner uses `SpawnLimitDescriptors`.

### 5.5 Devices, terminals and gated operations

- `OpenDeviceLocked` gets the subject: `ttyN` is uid 0's (its mode); `fb0` and `mouse` need `Seat`; `pts/N` needs the uid that opened the master (stored in the pair) or uid 0; `tty` is the caller's own controlling terminal, as today.
- **A terminal belongs to its session.** `AccessGroup` gives `AnyGroup` only to a real uid 0, so a setuid program, which keeps its user's real uid, cannot be handed another session's terminal as 0 to read it for its caller. What `sudo` then runs is the administrator's and reads what it is given. Any other caller outside the terminal's session gets `EIO` for a read, `ReadLine`, a mode change, a change of the foreground group, or a size change through the slave; writing stays allowed. There is no call that puts input into a terminal (`process.cpp:2579-2620`); only a pty's master does.
- **A console is hung up when its leader exits.** `ReleaseSession` raises a generation in the terminal, drops what was typed and wakes its readers. An open file stores the generation it was opened at; an older one fails every call with `EIO`. The kernel's own static console file (`files.cpp:1012`) is exempt; init writes to it.
- **Becoming a controlling terminal** (`AcquireTerminal`) needs a descriptor open for reading and of the current generation, so a write-only or leftover one cannot be put at a new leader's descriptor 0.
- **`TerminalControlHoldSwitch`.** While the caller lives and holds it, `Console::Show` refuses a console whose terminal has a session other than the holder's. Taking it shows the holder's console. A console at its login prompt has none (5.10), so a person can always reach a prompt.
- `FB_ACQUIRE` keeps its rule (a console as controlling terminal, the foreground). The descriptor is the proof of `Seat`.
- `Shutdown` needs `Power` and, as today, a session leader. `Mount`, `Unmount`, remount and `Eject` need `Mount`; a non-root mounter does not exist, since `desktop` mounts for users (5.10).
- IP sockets: making one is free. `Connect` and `SendTo` with an address need `NetClient`. `Bind` to a port other than 0 and `Listen` need `NetServer`; `Bind` to port 0 needs either. `Accept`, reads and writes on a socket one holds are free (D3). There is no rule for ports below 1024: init starts `_httpd` as its own user, which must be able to bind 80, and the right alone decides who serves.
- `NetworkSettings` with changes needs `NetAdmin`; reading is free.

### 5.6 Signals

`MaySignalLocked(sender, target)`: init never, oneself always. Otherwise the sender's effective uid must be 0 or equal to the target's owner (D2), and the target must be a descendant of it (`DescendsFromLocked`, `kernel/process.cpp:662`) or in its process group, or the sender must hold `Signal`. The uid counts for the group too: a child starts in its spawner's group, and the spawner may be `login` or `desktop`. So the real user of a running `sudo` cannot stop or kill it with `kill`, which Unix allows; the terminal's keys still reach it. `SIGCONT` goes to any process of the sender's session, so `fg` works on a stopped `sudo`. `kill(-1)` reaches exactly the processes this allows; a target that only holds refused ones is `EPERM`. Signals the kernel sends (terminal keys, hang-up, `SIGPIPE`, `SIGCHLD`, the end of a parent) are not checked.

### 5.7 Sockets and passed descriptors

- **Peer credentials are a copy,** taken when `Connect`, `Listen` or `SocketPair` is called, of the caller's process ID, effective and real uid, gid, rights and flags (beside the existing `peer_process`, `kernel/ipc/local_socket.cpp:480`, `644`, `650`). They name the process that made the end, not its holder, and stay after a later `Restrict`.
- **What a server may conclude.** Only a connection that came in through a name by `Connect` tells who asks, because the kernel saw that process ask. A later holder of the client's end has it by inheritance and acts in the maker's name, so a program that holds a connection to a server opens it close-on-exec or starts children with `SpawnLimitDescriptors`. The end of a `SocketPair` proves nothing about who holds the other one: it reports the process ID as today (`user/unixtest.cpp:535` checks it), uids and gid `0xFFFFFFFF`, no rights and `CredentialPair`. A check for uid 0, here and for the reserved names, means the real and the effective uid; a peer with `CredentialSetId` is trusted with nothing, and the desktop's client library does not connect when `issetugid()`.
- **A descriptor received is a descriptor opened by the sender.** Its access is the sender's open mode. The receiver needs no mode, right or view for it, and cannot get more: there is no way back to the name, and `FileStatusFlags` does not touch the access bits.
- **Charges stay with the creator** of an object (5.8), wherever its descriptor goes. Descriptors in flight count against the sender's user.

### 5.8 Accounts

```cpp
namespace FeatherOS::Accounts
{
enum class Resource : uint8_t { Processes, UserPages, KernelBytes, LocalConnections, LocalNames,
                                InFlight, PseudoTerminals, TmpBytes, TmpEntries, DiskFiles, Count };
bool Charge(const Credentials& subject, Resource resource, uint64_t amount);
void Uncharge(uint32_t user, bool confined, Resource resource, uint64_t amount);
}
```

- A fixed table of 32 accounts under `accounts_lock`, a spinlock that is **innermost everywhere**: `Charge` and `Uncharge` call nothing. An account lives while anything is charged to it; a 33rd user at once is `EAGAIN` at `SpawnWith`.
- **Limits** are constants scaled at boot. uid 0: none. Others: 128 processes; user pages (mapped pages and sized objects of all the user's processes) half the frames; kernel bytes an eighth of RAM; a quarter of each fixed pool; and all users but uid 0 together at most three quarters of the frames and of each pool.
- **Confined processes of a user share half of its limits,** counted beside the whole (from S4), so one app cannot take what the desktop and the shell need.
- **A child that uid 0 starts for a user** with `SpawnWith` may pass each of the user's limits by a sixteenth, so a login and Task Manager start when the user is full. Logging out always works: it needs nothing.
- **Charge sites.** A process is charged to the real uid it was started with for its whole life, so `setuid()` cannot fail for a limit and 128 waiting `sudo`s count as their user's. Each object records the uid it charged and gives back exactly that.

| Resource | Charged at | Amount |
|---|---|---|
| `Processes` | `Spawn`, to the child's user | 1 |
| `UserPages` | Wherever `mapped_page_count` or `object_pages` rises | Pages |
| `KernelBytes` | The process record and each thread's kernel stack; a descriptor table when it grows; an open file; a pipe; an IP socket and its datagram queue; a TCP ring when it grows (`tcp_connection.cpp:67`); a local endpoint and its ring; an object's frame array; a region list when it grows; a mapped region's page tables, as an upper bound (one frame per 2 MiB it touches and three more), so `arch/` does not change | The allocation's size |
| The pools | Where each pool's entry is taken today | 1, or bytes |

- A TCP ring that cannot be charged does not grow: the segment is dropped and the peer sends it again. A connection accepted from the network is charged to the listener's user.

### 5.9 Spawn and setuid programs

**Inheritance.** `Spawn` shares the parent's `Credentials` (one more reference, or the copy of D14) and copies `file_mask` and the limits. `SpawnWith` calls `Derive` first; on `EPERM` no process exists. Descriptors are inherited as today, or only those below `descriptors` with `SpawnLimitDescriptors`. The child's working directory is the parent's or the one asked for, checked with `Want::Search` as the child's credentials before any bits (`Derive`'s, not `WithBits`'), so a caller cannot place a setuid program where it could not go itself.

**When the bits count.** All of it: a regular file of the initramfs, or of an ext mount with `MountSetuid`; the caller may execute it; `04000`, or `02000` with the group's execute bit; the credentials the child would have had hold `Elevate` and no view; and the caller asked for no identity, rights or view, since such a spawner said exactly what the child is. Otherwise the program runs without its bits, as on a `nosuid` volume elsewhere. There are no scripts (`ELF::Parse` refuses them), so no interpreter race.

**No race with the file.** Mode, owner and content are those of the one node `ProgramFile::Open` found under the volume's lock, and its use as a program excludes writers until the image is in memory (`files.cpp:2833-2871`). A file with an open writer is `EBUSY`; one changed later does not change the running program, which is a copy.

**What it starts as** (`Security::WithBits`, pure). Effective and saved uid become the owner (`04000`), effective and saved gid the group (`02000`); real ones and supplementary groups stay. If the effective uid was not 0 and became it, `permitted` is every right; else the caller's without `Identity` and `Service`. `base` is the caller's rights. If afterwards each real id equals its effective one (uid 0 starting `sudo`), nothing below is reset and no flag is set; otherwise all of it is, also when the bits changed nothing (a setuid program starting another), and `CredentialSetId` stays for the process's life. Plain `Spawn` passes on ids, `permitted`, `base` and the flag; `SpawnWith` with an identity starts with three equal ids, no flag and `permitted` = `rights`, `base` the same, for uid 0 cut to a session's rights.

**What the caller chose, and what becomes of it.**

| Chosen | For a setuid program | By |
|---|---|---|
| Arguments, program path | Kept (the first word names the program; never empty) | – |
| Environment | Replaced by `PATH=/bin:/sbin:/system`. Of ours, libc reads only `PATH` (`libc/spawn.cpp:293`), the desktop's client `FEATHER_DISPLAY`, full Swift its `SWIFT_` variables (`swift_runtime/CMakeLists.txt:75`), ported programs anything: the kernel need not know | kernel |
| Working directory | Kept, as in Unix; one asked for is checked as the caller's would-be child, before the bits | kernel |
| Descriptors | 0 to 2 kept as they are; a missing one is `/dev/null`, so no file opened later becomes standard error, and if that cannot be had the spawn fails; the rest dropped | kernel |
| File actions | Nothing to do: they run in the caller before `Spawn` (`libc/spawn.cpp:258-267`), with its access | – |
| Signal mask, ignored signals | Mask empty, all default (today inherited, `kernel/signals.cpp:41-52`) | kernel |
| Limits, umask | Descriptors 256 and 1024, children 16, umask `022` | kernel |
| Session, group, terminal, foreground | Kept: `sudo` is a job of the shell. A session leader at descriptor 0 as in 5.5 | – |
| Parent | Kept. Its end kills the program at any point (section 2), so a setuid program changes files by rename only | program |
| Priority, memory layout, `ptrace`, core files | There is no call or file for them | – |

`setuid` and `setgid` are decided by the kernel in one step (S1a-4, 2026-12-01): `SetUserIds` and `SetGroupIds` take the mode bit `SetIdsPosix` (bit 32 of `real`), so libc does not read the effective id first; `setreuid`, `setregid`, `setgroups` and `initgroups` are not provided.

**A spawn with an identity and no rights** (S1a-3, 2026-12-01): a child with a uid other than 0 that does not name its rights gets the spawner's rights without `Service` and `Identity`; a uid 0 child and a spawn that names rights are as 5.2. A spawn whose parent's credentials another thread changed after the request was checked is derived again from the new ones before the child is linked (I1). A full child cap is `EAGAIN`; the cap is the lower of the process's own and the ceiling of its present `Identity`.

**The identity calls** (`Security::ChangeIds`, pure). With effective uid 0 and `Identity` any of the three, and a uid that is not one of the process's own empties the supplementary groups, as does the real uid leaving 0 (S1a-1, 2026-11-30; a setuid program's real uid is not 0, so it keeps its user's groups); else only a rearrangement of its own three. `setuid` by uid 0 sets all three, as POSIX says. Rights follow: while the effective uid is not 0, checks see `permitted & base`; when none of the three is 0 any more, `permitted` becomes that for good. init has as `base` a session's rights (5.10). `Restrict` cuts `rights`, `permitted` and `base` alike, so nothing restricted returns with `seteuid(0)`, and a process that dropped for good cannot come back.

**What others may do to it.** Read its `status`; not `maps` (D8). Signal it by 5.6. Its standard descriptors are the caller's, so it may meet a closed pipe, a full terminal, a non-blocking file or a hang-up, and treats each as a refusal. It receives descriptors only if it calls `recvmsg`, which ours do not. It hands on only what it passes: `shadow` is opened close-on-exec.

**The three programs,** C++ without Swift, over one support library `auth` (accounts, hash, prompt, attempts) with host tests.
- **`sudo [-u user] [-S] command`:** members of `admin` (by the real uid, from the account files, never from the process's groups; a `*` or missing `shadow` line refuses). Asks for the caller's password on `/dev/tty` without echo, after `tcflush` dropped what was typed ahead and only in the foreground, or with `-S` on 0; no terminal and no `-S` is a refusal. Then `SpawnWith` with all three uids the target's, its groups, for uid 0 every right and for `-u` another a session's rights that are also in the caller's `base`, a fixed environment plus `SUDO_USER`, descriptors 0 to 2, the caller's session and group, so Ctrl+C and Ctrl+Z reach both. While it waits, `SIGINT` and `SIGQUIT` have an empty handler (an ignored signal would be inherited by the command, `kernel/signals.cpp:41-52`); it waits with `WUNTRACED`, stops itself when the command stops, continues it when continued, and ends with its status, or by its signal. `su` does the same. The command is a path with a `/` or a name in `/bin:/sbin:/system`. No `sudoers` file (Q11).
- **`su [user]`:** the target's password, and a refusal if it is empty or `*`; real uid 0 needs none. A shell as that user in its home or `/`, with a session's rights that are also in the caller's `base`, so `su feather` in Terminal gives no `seat`.
- **`passwd [-S] [user]`:** the old password, then the new one twice, of the real uid; any user's for real uid 0. Holds `/tmp/.auth/shadow` open for writing as the lock, writes `/etc/shadow.new` (`0600`), closes it (an open file cannot be renamed, `files.cpp:2447-2459`), syncs and renames it over `shadow`; an open reader is `EBUSY`, tried for 1 s. A leftover of a killed run is truncated. A `shadow` with a malformed line or more lines than are read (4.7) is left alone with a message. Then it deletes the user's tickets. Settings runs it with `-S`.
- **Attempts.** `/tmp/.auth` is a `0700` directory of uid 0, made by init before any session. `/tmp/.auth/<real uid>` is held open for writing around each guess, so a user's guesses are one at a time; a guess is counted there before it is checked, so a killed one counts, and the next waits 1 s doubling to 30 s for the wrong ones before it. The lock screen has its own counter in `desktop`, so a program cannot slow it down.
- **While a file of `/tmp/.auth` or `shadow` is open,** the three block `SIGTSTP`, `SIGTTIN` and `SIGTTOU` and neither read nor write a terminal, so no key and no full or background terminal stops one that others wait for: they ask first, then open, and speak after closing.
- **Tickets.** `/tmp/.auth/<real uid>.<session>` holds the monotonic time of the last right password given on the terminal; 5 minutes in that session need none (Q11), a rule of `auth` tested on the host with a given time. `-S` neither reads nor writes one, so an app holds none. `sudo` deletes those whose session's leader is gone. Session numbers are process IDs, never reused, and the wall clock plays no part.

**As built (S6c-2).** Real uid 0 needs no password and no `admin` for `sudo`, and an account with no password needs no terminal; with `-S` nothing is then read from input. A required password refuses a background job and a missing terminal even where a ticket would stand. While waiting, `sudo` and `su` also catch `SIGTSTP`, `SIGTTIN` and `SIGTTOU`, so the command alone decides a stop and they follow it with `SIGSTOP`. `sudo` holds the account lock while it checks a password and writes the ticket, so a `passwd` cannot leave a ticket of the old one. The caller's `base` is read by taking another effective uid for a moment (`auth/run_as`). `su` refuses an account whose hash is empty or `*` before any prompt, and such a try is not counted. `TERM` is not passed on: the environment is fixed, and a set-id program never gets the caller's. A spawn that fails in the home with `ENOENT`, `EACCES` or `ENOTDIR` is tried once in `/`. Two limits are accepted: the sweep of stale tickets takes 8 at a time and stops early if none of a batch can be removed (the next run sweeps again), and a `passwd` that removes a ticket just while a `sudo` has it open gets `EBUSY` and only warns that tickets are left.

**As built (S6c-3).** `build.sh` runs `chmod 4755` on `system/{sudo,su,passwd}` after the strip and before the `tar`, and leaves the three out of the disk's `/bin` (a `/bin` copy would come before `/system` in `PATH`, and 7.3's migration already treats one as shadowing); `create_test_disk.py` and `debugfs` still write `0755`. `tools/check_set_id.py` fails on any set-id bit in the archive but those three (which must be exactly `4755`) and in the image's root volume (`debugfs` at the root partition's offset), and on a `sudo`, `su` or `passwd` in `/bin` or `/sbin`; `build.sh` runs it on the archive and on the image. `sectest t20b` (`SECURITY`): the three are `4555` and uid 0 in `/system`, a walk finds no other bit in `/system`, `/bin` or `/sbin`, and as user 1000 (started with pipes for descriptors 0 to 2) `sudo -S -u root whoami` prints `root`, while a wrong password, `su root` (a `*` account), `passwd` without a terminal and `passwd -S` with a wrong old password are refused with exit status 1 and no "not set-user-ID root here". Not in this test: the rest of T20b (stops, tickets, concurrent guesses, a killed `passwd`). Found by it: `WriteCount` ended with `ftruncate`, which sizes only memory objects here (`EINVAL` on a file), so every counted guess failed; the count is now always 10 digits and a newline.

**Not setuid:** `login` (uid 0 from init), `ping` (ICMP sockets need `NetClient` only), `mount` and `net` (`sudo mount`), `shutdown` (a shell built-in for holders of `Power`). Setgid: none of ours.

### 5.10 The desktop and the services

| Program | Started by | User | Rights | View (from S4) |
|---|---|---|---|---|
| `init` | kernel | 0 | all | none |
| `login` | init, per console | 0 | all | none |
| A console session | `login` | the user | `signal net-client net-server ipc power seat elevate` | none |
| `desktop` (session manager) | init on `tty1` | 0 | all | none |
| `compositor` | `desktop` | 0 | `seat service signal` | `/system:r`, `/dev/fb0:rw`, `/dev/mouse:r` |
| `greeter` | `desktop` | `_greeter` | none | `/system:r` |
| Desktop shell | `desktop`, after login | the user | `signal ipc power service` | none |
| Portal | `desktop`, after login | the user | `service` | none |
| An unconfined app (Terminal, Files, Settings, Task Manager) | `desktop` | the user | `signal net-client net-server ipc power elevate` (Q7) | none |
| A confined app | `desktop` | the user | what its registry entry asks, at most an unconfined app's without `elevate` | `/system:rx`, its data folder `~/Library/<app id>:rw`, what its entry adds |
| `dhcp`, `ntp`, `httpd` | init | `_dhcp`, `_ntp`, `_httpd` | `net-admin net-client net-server`; `time net-client`; `net-server` | Each `/system:rx` and `/etc:r`; `dhcp` also `/dev/random:r` (`user/dhcp.cpp:80`); `httpd` its document root `r` |

- **`login`.** init starts it session-less (the `login` policy), in a group of its own, with the terminal as 0 to 2. It reads the password there as uid 0, then starts the shell with `SpawnSessionLeader`, which takes the terminal and may shut down and stop jobs like today's. When the shell exits, the console is hung up, `login` exits and init starts the next. A home that is missing or refused gives `/` and a warning, not a failed login.
- **As built (S6b-1).** `src/user/login.cpp` asks `login: ` and `Password: ` (`PromptLine`, no echo for the password), reads `passwd`, `shadow` and `group` afresh on each try (`ReadAccountFile`, 2 s for a writer's `EBUSY`), and `Authenticate` (`auth/login.cpp`) answers `Accepted`, `Refused` or `Unreadable`; `Decide` turns an answer into start or ask again, so the only path to a shell is `Accepted`. A user with uid 0 is refused whatever its hash, even an empty one; no delay or counter between tries; the first line of a duplicated name decides. The shell starts with `POSIX_SPAWN_SETSID` (it leads its own session), the user's uid, gid, groups, umask 022 and `SessionRights`, in the home or, when that is refused, in `/` with a warning; `HOME`, `USER`, `LOGNAME` and `SHELL` are set. The policy in use: init's own fallbacks, one constant `FallbackConfig` (`init_config.cpp`) used for an unusable `/system/init.conf` and by `EnsureConsole` for a boot with no console left, are `login /dev/tty1 restart=keep /system/login`, by a path under `/system` so a damaged `/bin` cannot supply the program, and never a uid 0 shell (I22); the shipped `initramfs/init.conf` still runs shells (D13, Q1). Smoke: `LOGIN_TEST=ON` (matrix 230, `tools/smoke/cases/login.py`) puts `login` on tty1 of the ext4 test root through `/etc/init.d/login` (`create_test_disk.py --login-service`) and, on that disk only (`--second-root`), a second uid 0 account `toor` with an empty hash, so its refusal can only come from the uid rule. The script tries `toor`, `root` (hash `*`), a wrong password and an unknown user (four refusals, no shell), then `feather` (`id` with `admin`, home, no `shadow`, no `/dev/tty2`, Ctrl+Z), and `exit` gives a new prompt. `LOGIN_FALLBACK_TEST=ON` (matrix 232) leaves `/system/init.conf` out of the initramfs and runs the same session on init's fallback. The ROOT smoke's empty root, whose consoles are all disabled, logs in as the default `feather` (no password) and no longer writes `/rootwrite.txt`. Not covered by a smoke test: T25's leftover-descriptor cases, a removed home, five exits in 10 s; T29's bad extent, writer, 1024 open files and removed `passwd`, which only the unit tests (`[auth][login][fails]`) reach.
- **The compositor as a deputy.** It is uid 0 only to end a client: Force Quit sends `SIGKILL` to `PeerCredentials.process` of that client's own connection, never to a number a client supplied, and never to a peer that is uid 0, `_greeter` or holds `Service`. Process IDs are not reused, so a late kill finds nobody. It has no `NetClient` and no `Identity`. It already owns the screen and the keys, so it is trusted with those regardless.
- **As built (S6b-2).** The shipped `initramfs/init.conf` starts `respawn user=_dhcp rights=net-admin,net-client,net-server dhcp`; `ntp` and `httpd` are not started by any configuration, so they have no line. `dhcp` opens only `/dev/random` and writes through the console init opened, so `_dhcp` has no file right beyond `/system:rx`. Every mode runs it (`boot.py` waits for `dhcp: leased`). The user is looked up when the service starts, not when the line is read, so a root without accounts does not make the line invalid: `SetUser` finds no `_dhcp`, init prints `init: no user _dhcp for dhcp`, the start fails like any other (`cannot start`, the service is disabled) and the daemon is never started as uid 0. `CreateFirstAccounts` runs before the first service, so a root without accounts gets them, in the RAM `/etc` where the root is read-only. Test: `init_config_tests.cpp` "S6b-2" parses the shipped file.
- **Roles.** A window needs nothing. Layer surfaces, the window list and any later request that sees other clients' pixels or input (screenshots, global shortcuts, the clipboard's history) need a role, which the compositor grants by process ID as in M42 (`RoleTable::Of`), and `Service` in the peer's credentials beside it. `Service` alone does not decide, because every uid 0 program has it (D13): the grant says which role, the right says that the peer may hold one. `desktop` starts apps with `SpawnWith` without `Service`. The lock surface needs the uid `_greeter`; the lock and unlock requests need uid 0. This narrows M39 D13's list of process IDs and does not replace it (S1b-2).
- **As built (S1b-2).** The transport reads `SO_PEERCRED_FEATHER` once at accept (the process and the rights of the one `PeerCredentials` the kernel copied at `Connect`); `PeerHoldsService` (`transport.cpp`, pure, host-tested) says Service only for a successful call that filled the whole struct with the `RightService` bit in `rights`, else false, so it fails closed. The result goes to `Server::Accept(..., service)`, which keeps it in the `Client`. Every role lookup goes through `Server::HeldRoles`/`HoldsRole` by the connection, at each request, so a revoke, a late grant and two connections of one process with different credentials all hold. `RolesNeedingService` (`session/control.h`) is `Shell | Assistive`: Settings, Lock and Tasks are held by apps and the greeter, which have no `Service` (the table above), so they stay by grant (the lock by uid, as above), and the room kept for role holders counts only a holder with `Service`. `desktop` starts every `Kind::App` with `posix_spawnattr_setrights_np` of its own rights without `Service` (`RightsToStart`, `SetsRightsOnStart`, `session/roles.cpp`), always and not only when the mask differs, because a caller whose effective uid is not 0 sees only `permitted & base` and a plain spawn would pass on a `permitted` that still has Service; the compositor, the shell, the reader and the text shell keep what `desktop` has, and the compositor's test path (`--start`) still uses plain `Spawn`, so its stand-ins keep `Service` as uid 0. Not closed here: an app can regain Service through a setuid-root child (D5), but the child holds no role, because the grant by process ID is the gate; and Force Quit's refusal (`m_roles.Of`, I5) still goes by the table alone, with no check of Service (S7-1). Tests: `server_tests.cpp` T5 (grant without `Service`, `Service` without grant, both, per-connection, Settings, kept room), `session_tests.cpp` (`RightsToStart`, `SetsRightsOnStart`), `transport_tests.cpp` (`PeerHoldsService`); smoke `SHELL_UI` (the compositor's `--log` line `accepted process <pid> service <0|1>`: the shell 1, the app `desktop` launched 0), `COMPOSITOR`.
- **As built (S7-1).** The transport passes `PeerCredentials.user` and `real_user` with the Service bit to `Server::Accept`, which keeps them in the `Client`; `Server::ForceQuit` asks `Session::RefusesForceQuit` (`session/roles.cpp`, pure) after the role check and refuses a peer that holds Service, has the effective or the real uid 0, or either uid `_greeter` (`GreeterUser`, 21, the number `first_accounts.cpp` gives it). Both uids count: a setuid-root child has effective 0, a process that dropped has real 0 and may come back. Credentials the kernel did not give arrive as process 0 and uid 0, so Force Quit refuses them; `Accept`'s uid parameters default to 0 for the same reason. `FindApp` now asks `HeldRoles` (grant and Service), like every other role lookup. The target process is still the one `m_processes` recorded at accept; no message of a client or of the shell names a process, only a client number the compositor handed out. The compositor's `--start` programs (the `wintest` stand-ins of `WM` and `COMPOSITOR`) now start with `SpawnWith` as uid 1000, group 1000 and the compositor's rights without Service (`StartAsPerson`), so their Force Quit still works; `--start-role` programs keep a plain `Spawn` (role holders are never ended), and so does a `--start compositor`, the rival that `COMPOSITOR` expects to find the name taken: as uid 1000 it fails earlier, on the reserved name (D11), with `Operation not permitted`. Apps that `desktop` itself starts (`SHELL_UI`) are still uid 0 under D13, so the compositor refuses their Force Quit; `desktop` starts them as the user once a session exists (M43). Known limit: Force Quit is a no-op for apps `desktop` starts as uid 0 until M43; the refusal is logged (`force quit: refused client N`, under `--log`) and the shell shows no difference. Review fixes: (1) the credentials at `Connect` are a copy, and a client may `dup2` the display socket onto descriptor 0 (D5 closes only those above 2) and `exec` a setuid program, keeping its pid; so `SocketTransport::Kill` reads `/proc/<pid>/status` again at the moment of the kill and refuses (`StatusRefusesForceQuit`: real, effective or saved uid 0 or `_greeter`, Rights with Service, or an unreadable or incomplete text), and `Transport::Kill` returns false for it and the Server then ends nothing; (2) `CredentialSetId` at accept is kept in the `Client` and refused (5.7); (3) `StartAsPerson` gives the started program `Auth::SessionRights` intersected with the compositor's own rights, so never Service, and file mask 022, like login. Tests: `server_tests.cpp` T31 (plain app ended; uid 0, setuid-root, dropped, `_greeter`, Service, set-id and no credentials refused; credentials fine at Connect but uid 0 when read at the kill, by the fake transport's `changed`; an Assistive grant without Service is found by `FindApp`, is asked to quit and is not force-quit), `transport_tests.cpp` (`StatusRefusesForceQuit`), the older Force Quit tests name their clients plain (`Rig::without_service`, `Rig::plain`), `session_tests.cpp` (`RefusesForceQuit`); smoke `WM` Force Quit of a uid 1000 stand-in.
- **As built (S7-2).** Q7 settled as the table above: an unconfined app holds `signal net-client net-server ipc power elevate`, never `Service` (`UnconfinedAppRights`, `session/launch_plan.h`). `AppRights(entry)` is the entry's `rights` (all, when it says nothing) at most that, and without `Elevate` when the entry has a `view` (a confined app); `LaunchPlan::Rights` carries it, `Supervisor::Launch` puts it in `SpawnRequest::rights`, and `RightsToStart(kind, own, asked)` gives an app `own & asked & ~Service`, so it never holds more than `desktop` itself. `MaxChildren` is 128 (`User::MaximumChildLimit`, libc's table is the same size) in place of M42's 16; `desktop` calls `setrlimit(RLIMIT_NPROC, {128, 128})` at start (it holds `Identity`), and prints `desktop: cannot raise the limit on children` if that fails, after which launches past 16 fail as `CannotStart`. `issetugid` itself was in libc since S1a-4; the client library (`SocketPeer::Connect`) now ignores `FEATHER_DISPLAY` when `issetugid()` is nonzero (`Wire::DisplayName`, pure), because the environment of a program started through a set-id one is the caller's; an explicit name still counts. The compositor's `--log` line is now `accepted process <pid> service <0|1> rights 0x<hex>`. Apps are still uid 0 under D13 until M43; only their rights narrowed. Tests: `session_tests.cpp` (`AppRights`, `RightsToStart`, `MaxChildren`), `supervisor_tests.cpp` (T31: 20 apps at once with the entry's rights; the limit at 128), `wire_tests.cpp` (`DisplayName`); smoke `SHELL_UI` checks the launched app's rights are exactly `0x966`.
- **As built (S7-3).** Written on `feat/rights`, which has none of M43's lock; on `feat/session` the phase machine (`Session::Machine`, B2), the lock layer, `RoleLock` and the keys while closed (B4, B5) are built. What is here is the rights side that the merge must connect, as pure predicates. `session/lock.{h,cpp}`: `JudgeLockSurface(LockPeer)` allows only a peer whose credentials the kernel attested (`valid`, false by default, so a missing set refuses), whose effective and real uid are both `_greeter` (`GreeterUser`), with no Service; a set-id start (`CredentialSetId`) is `Disconnect`. There is no judge for Lock and Unlock: on `feat/session` they are `LockAsked` and the Verifier's verdict on the control channel between `desktop` and the compositor, not requests of a socket peer, and an end of a `SocketPair` reports uid `0xFFFFFFFF` (5.7), so a uid test would not apply to it. `desktop` is the only one that can unlock, since the password is checked there. `Kind::Greeter` in `session/supervisor.h`, with `StartUser` = `_greeter` and `RightsToStart` = 0 (table above); `SystemHost::Spawn` refuses a kind whose `StartUser` is not 0 (`desktop: cannot start greeter ...: Function not implemented`), because `posix_spawn` would start it as uid 0. Tests: `session_tests.cpp` T30 (the surface by `_greeter`; one uid only, Service, set-id, no attested credentials; the greeter kind's user and rights). Owed to M43 at the merge, none of it checkable here: (1) AND `JudgeLockSurface` (fail-closed, `Disconnect` ends the connection) into `Server::LayerPermitted`, `HoldsLayers` and `LockKeyboardOwner`, with the `RoleLock` grant by process and `MaxLocks` = 1, never in place of them; (2) B6 starts the greeter as `_greeter` by `SpawnWith` with no rights and `/system:r`, restarts it while the screen is closed, and ends the session after five deaths in 10 s; (3) `Machine`'s `Hold` command drives `TerminalControlHoldSwitch`, which is on in `Greeting`, `Locked` and `Ending` and off in `Active` (M43 1.1), not only while locked; (4) T30's smoke: the greeter or the compositor killed while locked, keys while the compositor is down, `feather-session` bound with Service while `desktop` is down, a setuid peer disconnected, and S7-4's removable mount; the server cases that flip at the merge (layer 7 refused, `RoleLock` not grantable) were left out for that reason. The console half of T30 (a switch to a logged-in tty2 refused, to tty3's prompt allowed, the hold's end with its holder) is T9b's kernel unit tests (S3a-4), with no smoke.
- **As built (S7-4).** Pure parts only; `desktop` has no mount path on this branch (no `SessionOp` for mounting and no caller). The mount `SessionOp`, its executor, the `mkdir /media/<disk>` and T26's smoke are open work of S7-4 itself, recorded in `docs/deferred.md`; M44's Mount and Unmount wait for it. `session/removable.{h,cpp}`: `PlanMount(RemovableVolume{disk, type, label}, RemovablePeer, session_user, MountPlan*)` gives source = the kernel's disk name, target `/media/<disk>`, flags `User::MountNoExecute` always and never `MountSetuid`, and `MountOwner` with `owner` = the session's user for every type: `CoreDriver::SquashTo` accepts it on FAT16 too, and without it FAT16 reports uid 0 with `0755` and `0644`, so the user could not write to an ordinary stick. The label is an input that is never read: T26's `../etc` cannot steer the path. `ValidDiskName` (lowercase letters and digits, a letter first, at most 15) is checked for the disk and the type, `IsMediaMountPoint` is the same test for the path a later unmount or eject would take. `JudgeMountRequest(peer, session_user)`: the peer's credentials attested, `Power`, real uid equal to the session's user and neither 0 nor `0xFFFFFFFF`, no view; a set-id start is `Disconnect`, like the lock surface. A session of uid 0 gets no mount, so under D13 (every app uid 0) there is none until M43 starts the session as a user; a console uses `sudo mount`. Q12: `session/password_feed.{h,cpp}`, `PasswordFeed`: `Add(password)` (at most two lines: `passwd -S` takes the old and then the new, `sudo -S` one) allows an empty line, since an account with no password (the default under D13) is still asked, and refuses one over `MaximumPasswordLength` (255, what `ReadInputLine` takes) and one holding `\n` or NUL, since a newline would move the rest into the next field; `AddNew(password)` is the new password of `passwd -S` and also refuses an empty one, as `passwd` does; `Send(Sink, context)` writes `<password>\n` per line through a short-write loop (`Sink` = the pipe's `write`), then zeroes the buffer with `SecureZero` whether it worked or not; the destructor zeroes too. Owed to the consumer of `docs/deferred.md` (the password dialog, `sudo -S`, Users' password), not built: the pipe, `posix_spawn` of `/system/sudo -S ...` or `/system/passwd -S` with its standard input on it, closing the write end, reading the exit status, and no ticket for the session; it must ignore `SIGPIPE` (it would die if `sudo` or `passwd` exits before reading) and its `Sink` must retry `EINTR`, because `Send` treats -1 as a failure and wipes the password. Tests: `removable_tests.cpp`: T26 (the point for labels `../etc`, `/etc`, `..`, `/media/../etc` and others is `/media/sda1`; invalid names refused; `MountNoExecute` and `MountOwner` set and `MountSetuid` clear for each type, FAT16 included; who may ask), Q12 (line order and short writes, refusals, an empty line for no password but not as the new one, a failed or empty write and the destructor still forget). The kernel half of T26 is T4 20 and 21, S3b-5 18, S3c-2 1 and sectest T20's squashed ext2 (`owner=1000`). Open with the wire op (deferred.md): the smoke of T26 with a stick image labelled `../etc` (`debugfs` image: a `04755` uid 0 program, a character device node, a `0600` uid 0 file, links to `/etc/shadow` and `../../etc/shadow`; no such image exists in `create_usb_disks.py`) and T30's refused cases (no `Power`, another uid, a setuid peer).
- **As built (S0).** `src/user/security_names.{h,cpp}` holds the right names in bit order (`RightName`, `ParseRights`) and the `view=` grammar (`ValidView`); init (S6a-2) and the registry call them. The width is 64 bits (`syscall_abi.h` `RightsAll`; `AppEntry::rights` is `uint64_t`), and the limit is the kernel's `MaximumViewEntries`, 16, in place of the registry's 8, so what a registry entry may ask is what `SpawnRequest` accepts. `desktop` adds `/system:rx` and the app's data folder, so S4's launcher must check the sum against 16 and refuse an entry that overflows it. The registry's `MaxViewBytes` (255) stays. A path with a `:` inside is accepted (the last `:` splits). Tests: `security_names_tests.cpp`, `session_tests.cpp` (`[session]`).
- **The name.** `feather-desktop` is reserved for uid 0 (D11), so a client that connects to it reaches the compositor; it need not check. The portal binds a `feather-user-` name.
- **The client library** opens the display socket close-on-exec, so a program an app starts does not speak, or get killed, in its name.
- **Removable disks.** `desktop` mounts and ejects for a peer with `Power`, the session's real uid and neither a view nor `CredentialSetId`, over `feather-session`: at `/media/<disk name>` with `MountOwner` (that uid) and `MountNoExecute`. The name is the kernel's (`sda1`); `/media` is a uid 0 directory of mode `0755` and the point one that `desktop` made in it. A label is text to show, never part of a path. On a console it is `sudo mount`.
- **Passwords in windows.** Settings gives what the user typed to `/system/sudo -S` or `/system/passwd -S` on a pipe and forgets it; its session holds no ticket. There is no dialog drawn by someone else (Q12).
- **Launching.** Only `desktop` starts apps and raises its `ResourceChildren` to 128. Every app leads its own session, so `desktop`'s terminal and group are not its own, with `/dev/null` as 0 to 2, `SpawnLimitDescriptors` and the entry's rights and view. The limit is 3 plus the documents plus the gate: the documents become 3 and up and the gate (M42 D3) is the first descriptor after them, 3 without documents. `desktop` listens on `feather-session`. A launch request names an app ID of the registry and passes at most 8 descriptors of documents the asker opened, each with a display name (`LaunchDocument`); it carries no path, argument, environment or right. `Service` holders may ask, and unconfined peers with the session's uid (Files opening a document).
- **Lock.** `Super+L` makes the compositor tell `desktop`, which sets the locked flag, holds the console switch (5.5) and asks for the lock; the compositor routes all input to the `_greeter` surface. The greeter sends what was typed to `desktop`, which checks it with the `auth` library and then unlocks. A greeter or compositor that dies is restarted locked; a greeter that dies five times in 10 s ends the session, so a broken one does not lock the machine up. `Super+L` is the trusted path: the real lock screen always follows it. A full-screen window can imitate it, as it can any prompt.
- **Log out.** `desktop` asks apps to close, then sends `SIGTERM` and `SIGKILL` to its own children of the session. Each takes its whole subtree along, a child that called `setsid` too (section 2). What `sudo` runs is in that subtree too. Then the greeter shows.

### 5.11 Revocation

- **A path:** at once, for the next call (5.3). **An open descriptor:** never, by a mode or view change; this is Unix's rule and D3's. What ends descriptors: closing, the holder's death, a terminal hang-up, a dead volume after an unplug.
- **A user:** log out, which ends the session's processes and hangs its terminals up. **A right or view:** only by ending the process; nothing takes one back from a running process but itself (`setuid`, `Restrict`).

### 5.12 Accounts that cannot be read, and recovery

- **Read-only root.** Before init starts, `VFS::LoadRootAccounts` reads `passwd`, `group` and `shadow` through the root's driver, past the RAM `/etc` (`UseRootEtc` already removes and adds that mount, `vfs.cpp:471-513`), and puts them in the RAM copy with uid 0 and their modes. If the root has any of the three but one cannot be read, every account is `*`. A password cannot be changed then (`EROFS`).
- **No stored accounts** (a RAM root, as on the laptop; a root that was never set up): init makes the default ones, without a password (Q8).
- **Accounts are created once.** init makes the files only if `/etc/security-version` is missing too. Afterwards a missing or malformed file lets nobody in. As built: while it is missing, init keeps a `passwd`, `group` or `shadow` only as a regular file of uid 0 with one link, and replaces anything else, so that 7.3 never gives what one of them names to `feather`.
- **`login` never opens a uid 0 shell.** Whatever it cannot read is a refusal with a message and another try: a writer holds the file (`EBUSY`), the pools are full, the disk fails.
- **Recovery** is the word `recovery` on the kernel command line. The kernel starts `init recovery` (`kernel/kernel_runtime.cpp:721-725`), which starts a uid 0 shell on `tty1` and no service.

## 6. Invariants, edge cases, tests

### 6.1 Invariants

**Credentials**
- **I1.** A process's `permitted` and `base` are subsets of its spawner's `rights` at the spawn where it gets a new identity (so `base` can exceed the spawner's `base`, as 5.9's `sudo` needs) and of its `permitted` and `base` otherwise, but for `permitted` where a setuid program of uid 0 began; no change by one thread undoes a cut by another (a compare-and-swap on the credentials); its rights are never more than `permitted`, and all three only shrink. Without `Elevate`, or with a view, the bits never count.
- **I2.** A process's view allows nothing its spawner's did not and never changes, and no call makes a name writable that the view gives for reading.
- **I3.** A process's ids change only by `ChangeIds`: to one of its own three, or from effective uid 0 with `Identity`. They differ from its spawner's at the start only by `Identity` or by the bits. For a real uid other than 0, plain `Spawn` passes on neither `Service` nor `Identity`. A process none of whose uids is 0 has no right its `base` lacks.
- **I4.** A `Credentials` object is never modified after it is published; a syscall uses one object from entry to return.
- **I5.** Setuid bits count only for a file of the initramfs or of an ext mount with `MountSetuid`, and the mode, owner and bytes are one node's, no writer between. They never survive a write, a truncation or a change of owner, a crash included, and are never put on a file that has a writer.

**Files**
- **I6.** No `Files::` path call reaches a driver without `Authorized::Enter`, and it acts on the path that was checked, under the same hold of the volume's lock. **Riskiest.**
- **I7.** No driver follows a symbolic link; a physical path that has one when the lock is taken makes the call fail.
- **I8.** The view and search permission are checked on every directory a walk passes through: where it leaves by a link or `..`, or in the final chain. No error tells what is outside the view.
- **I9.** A new node has the creator's uid and gid and `mode & ~file_mask & 0777` from the moment it exists on the volume.
- **I10.** An open file's access never grows, and no call turns a descriptor into a name.
- **I11.** On a squashed volume nothing stored decides access, nothing stored changes, and no link is followed off it. No node of any disk volume opens as a device. `desktop` mounts only at `/media/<disk name>`.

**Operations**
- **I12.** Every syscall number has an entry in the dispatch table, and each gated operation of 5.1 has exactly one check.
- **I13.** A signal reaches a process only by the rule of 5.6, across uids only from uid 0; init is never signalled.
- **I14.** `/dev/ttyN`, `/dev/fb0`, `/dev/mouse` and another user's `/dev/pts/N` cannot be opened without the uid or the right. A terminal is read, and its modes changed, only by its session or uid 0; a descriptor from before a console's hang-up does nothing.
- **I15.** Peer credentials describe the process that called `Connect` or `Listen`, at that call; a `SocketPair` end claims no rights and no user. A process ID is never given out twice.
- **I16.** A name starting with `feather-` is bound only by a process holding `Service`, and by uid 0 unless it starts with `feather-user-`.
- **I17.** Another user's `/proc/<pid>/maps` and `view` cannot be read except by uid 0.
- **I23.** A process whose real and effective ids differ because of the bits has from its caller its real ids, groups, `base`, parent, arguments, working directory, descriptors 0 to 2, session, group and terminal, and nothing else.
- **I24.** A process begun by the bits reads terminals and is charged as its real uid, is signalled as its owner (D2), and claims no trust in its peer credentials.
- **I21.** While the desktop is locked: only `_greeter` has the lock surface, only uid 0 unlocks, and no console with another session can be shown.
- **I22.** With a stored password, no boot and no failure short of the `recovery` word gives a session without it.

**Resources**
- **I18.** Every charge is given back exactly once, to the account it was taken from. A user other than uid 0 never holds more than its limit (with a sixteenth for what uid 0 starts), nor all of them together more than three quarters of a pool. Page tables are charged.
- **I19.** `accounts_lock` is never held across a call; `process_lock` is never held while a `Credentials` or `View` is freed.

**Compatibility**
- **I20.** A process with uid 0, every right and no view gets from every existing syscall what it got before, except the default modes of new files and directories (7.2) and a console descriptor from before a hang-up.

### 6.2 Edge cases

| Case | Result |
|---|---|
| Open a file without the mode bit; or below a directory without search | `EACCES` |
| Any path call on a path outside the view, existing or not, also one that leaves and comes back by `..` | `ENOENT` |
| Relative path while the working directory is outside the view or no longer searchable | `ENOENT`; `EACCES` |
| `OpenNoLinks` on a path with a link; `OpenCreate` in a directory without write; with `OpenExclusive` on an existing name, a link included | `ELOOP`; `EACCES`, nothing is created; `EEXIST` |
| Third argument of `Open` not 0 and without `ModeGiven`, or with bits above `07777` | `EINVAL` |
| uid 0 follows another user's link in `/tmp`, or opens another user's file there with `OpenCreate` | `EACCES` |
| A link on a squashed volume to `/etc/shadow` or `../x` | `EACCES`; a link to a name beside it works |
| `Link` of a file a view gives as `r` into a folder it gives as `rw`; `ChangeMode` there | `ENOENT` |
| Remove another user's file from `/tmp`; rename over it; `Link` to a file the caller neither owns nor can read and write | `EPERM` |
| `ChangeMode` by neither owner nor uid 0, on FAT16 or a squashed volume; `ChangeOwner` of the user by the owner; of the group to one the owner is not in | `EPERM` |
| `Spawn` of a file without an execute bit by a user; by anyone from a `noexec` mount | `EACCES` |
| `Spawn` of a file without an execute bit by uid 0 | Tried, as today: `ENOEXEC` if it is not a program |
| `Spawn` of a `04755` file of uid 0: of the initramfs, or an ext mount with `MountSetuid`; on the root, a FAT16, `/tmp`, squashed or plainly mounted volume; by a confined process or one without `Elevate`; by `SpawnWith` with rights | Effective uid 0; the others run as the caller and succeed |
| `Spawn` of a `04755` program by uid 0; of one of uid 1001 by 1000 | Nothing is reset; effective 1001 with 1000's rights but `Identity` and `Service` |
| A `04755` file opened for writing, by uid 0 too; an open refused with `EBUSY`; `chown`ed; renamed | The bits go before the open returns; stay; go; stay |
| `chmod 04755` by the owner; on FAT16; `02755` with a group the owner is not in; `04755` while a writer has it open | Set; `EPERM`; `EPERM`; `EBUSY` |
| `setuid(1001)` by 1000; `seteuid(0)` after `setuid(getuid())`; after `seteuid(getuid())` | `EPERM`; `EPERM`; works in a setuid program |
| `sudo` when the terminal hangs up; in the background | Refuses both, without reading |
| `SpawnWith` naming a right the caller lacks, another uid without `Identity`, a view entry outside the caller's, more than 4 groups or 16 entries | `EPERM`; `EPERM`; `EPERM`; `EINVAL`. No process is made |
| `SpawnWith` with a working directory the child may not search, for a setuid program one its caller may not | `EACCES`; no process is made |
| `Restrict` with rights the caller lacks; between `seteuid(getuid())` and `seteuid(0)` | 0, the caller keeps the intersection; what was cut stays cut |
| A thread calls `Restrict` while another is inside a syscall | That call finishes under the old credentials; the next one uses the new |
| `Kill` of an unrelated process of the same user without `Signal`; of another user's, one of the caller's own group too; of the caller's own running `sudo`; of init | `EPERM`; `SIGCONT` within the session works |
| `Shutdown`, `SetClock`, `Mount`, `Unmount`, `Eject`, changing network settings, without the right | `EPERM` |
| `Open` of `/dev/fb0`, `/dev/mouse` without `Seat`; of `/dev/tty2`, another user's `/dev/pts/N` | `EPERM`; `EACCES` |
| Reading or `tcsetattr` on a same-user pseudo-terminal of another session; any call on a console descriptor after the hang-up | `EIO` |
| A new leader with a write-only or leftover console descriptor at 0 | Starts; gets no controlling terminal |
| `WriteCharacter` without a controlling terminal by a user | `EPERM` |
| `Bind` to `feather-x` without `Service` or uid 0; to `feather-user-x` without `Service`; to another name, or `Connect` to one, without `Ipc` | `EPERM` |
| `Connect` or `SendTo` on an IP socket without `NetClient`; `Bind` to a port or `Listen` without `NetServer` | `EPERM` |
| Reads and writes on an inherited connected socket without `NetClient` | Work (D3) |
| `recvmsg` of a descriptor for a file outside the receiver's view; a write on it if opened read-only | Installed, reads as the sender opened it; `EBADF` |
| `Kill` of a process ID that has exited; `kill(-1)` reaching nobody | `ESRCH` |
| `MountSetuid` with `MountOwner` or on FAT16; `MountOwner` with a uid nobody has | `EINVAL`; mounts, only uid 0 gets in |
| A service line with an unknown right or user; a 33rd user with a live process; `Spawn` when the user has 128 processes; a pool at its quarter | Invalid and reported, not started; `EAGAIN`; `EAGAIN`; the pool's own error (`ENOBUFS`, `EMFILE`, `ENOSPC`, `ETOOMANYREFS`) |
| `ResourceChildren` above 16 without `Identity`, above 128 | `EPERM`; `EINVAL` |
| `passwd`, `group` or `shadow` missing, malformed, held by a writer, or unopenable because a pool is full, after the first boot | Nobody logs in; `recovery` is the way back |
| A user in `passwd` without a line in `shadow` | No login (`*`), no `sudo` |
| A home that is missing or refused | The session starts in `/` with a warning |
| A console switch while locked, to a console with a shell; to one with a prompt; `exit` or `desktop` ending five times in 10 s | Refused; shown; restarted every 10 s |

### 6.3 Tests

**Unit (host),** under `tests/unit/kernel/security/` unless named.

- **T1** `derive_tests.cpp`: 100 000 random `Derive` requests against a set model: rights are subsets, identity changes only with `Identity`, plain `Spawn` drops `Service` and `Identity` for a real uid other than 0; 100 000 random sequences of `WithBits`, `ChangeIds`, `SpawnWith` and `Restrict`, `Restrict` between two `ChangeIds` among them, against a model of three uids and three right sets, with `WithBits` from an effective uid that is 0 already and from ids that differ already; the group rules the same; every allowed path of the child's view is allowed by the parent's (I1, I2, I3); with threads under ThreadSanitizer, readers of a snapshot while `Restrict` swaps it (I4).
- **T2** `access_tests.cpp`: `MayAccess` for all 512 modes times owner, group member, supplementary member, other and uid 0, times read, write, execute, against a ten-line independent model (pick the class, shift the bits). (D4)
- **T3** `view_tests.cpp`: prefixes at a `/` only (`/home/a` does not allow `/home/ab`), `/` itself, the longest path, access bits, the `Want` table, 50 000 random paths against a model.
- **T4** files tests over a fake driver that records calls: for each function that walks a path, the wants asked, the order of errors, search refused at each depth, across two mounts; the sticky rules; the link and the `OpenCreate` rule in a sticky directory, for uid 0 too; the squashed-link rule; `OpenNoLinks`; the hard-link rule with an `r` and an `rw` entry; a write open, `OpenTruncate`, truncation and `ChangeOwner` clearing the bits, for uid 0 too, only after `AddUse`, and an open that fails if they cannot be; `ChangeMode` adding them under a writer; for paths that leave the view and come back, the same `ENOENT` and no `ReadLink` outside, whether the outside name is missing, a file, a directory or a link; no driver call other than `StatChain` before a refusal (I2, I5, I6, I8, I11).
- **T5** files tests with the pause hook (`Files::Testing::SetPauseHook`, a new point between the walk and the lock): a second thread swaps a directory of the path for a link out of the view, renames it away, replaces the file. The call fails or acts on a node the caller may use, never on the outside one. A second point, between `ProgramFile::Open` and the load: a `chmod` of the bits away and back, a rename of another file over the program, a write open (`EBUSY`); the process has the bits, owner and bytes of the node that was opened (I5, I6, I7). Under ThreadSanitizer too.
- **T6** `rights_tests.cpp`: every syscall number has a table entry; with fake handlers, each gated call is refused without its right before the handler runs, and runs with it; ports: `Bind` to 0 needs one of the two rights (I12).
- **T7** `signal_tests.cpp`: `MaySignalLocked` over uid, right, descendant, group, init; a group member and a descendant of another uid are refused, a setuid child by its real user too, also after `seteuid(getuid())`, and a uid 0 process after `seteuid(1000)` by 1000; `SIGCONT` in and out of the session (I13, I24).
- **T8** `accounts_tests.cpp`: 200 000 random charges and returns against a model; each limit; the quarter, the three quarters, the sixteenth and the confined half; the page-table bound against the frames `MapObject` takes; the 33rd account; `[concurrency]` under ThreadSanitizer (I18, I19).
- **T9** local socket tests: the peer copy at `Connect` and `Listen` and that it stays after the peer changes its rights; a pair claims nothing; effective uid 0 with another real uid binds no reserved name and has `CredentialSetId`; the reserved prefixes by `Service` and uid; `Ipc` (I15, I16).
- **T9b** terminal tests: a reader, a mode change and `ReadLine` from outside the session, by a user, by uid 0 and by effective uid 0 with a real user; the generation after a leader's exit, with a blocked reader; `AcquireTerminal` with a write-only and a leftover descriptor; the switch hold against consoles with and without a session, and its end with its holder (I14, I21).
- **T10** procfs tests: owner and mode of every entry; the new `status` lines; `view`; `accounts` (I17).
- **T11** tmpfs and devices tests: owner, group and mode per node, `/tmp` `1777`, the device table of 4.7 (I14).
- **T12** core tests over images made by `mke2fs`: `Create` and `MakeDirectory` with an owner; `SetAttributes`; the reserved blocks; a squashed mount; the bits set, cleared by a write open, truncation and owner, kept by rename, and on the disk when a clearing open returns, with a journal and on ext2 without (crash images). Afterwards `debugfs stat` shows the uid, gid and mode, and `e2fsck -fn` is clean (I5, I9, I11). **Oracle: e2fsprogs.**
- **T13** `init_config` tests: the options, every right's name, `login`, `restart=keep` (never disabled), the descriptors of a service with `user=`, each invalid line (4.6).
- **T14** account file tests: parsing `passwd`, `group` and `shadow`, the limits, malformed lines; a service's gid is not `admin`; `useradd`'s refusals; attempts and tickets with a given time (5 minutes, a gone session, `-S`); the hash against the PBKDF2-HMAC-SHA256 vectors of RFC 7914 (section 11) and against Python's `hashlib.pbkdf2_hmac` in the smoke harness. **Oracle: the RFC, Python.**
- **T15** libc tests: the mode encoding of `open` and `mkdir`, `umask`, `getpwnam` and the others, 128 tracked children.

**QEMU (both architectures),** a new mode `SECURITY_TEST` and program `sectest`, which starts its cases as uid 1000 with `SpawnWith`.

- **T16** files: cannot read a `0600` uid 0 file, write `/bin/ls`, add to `/etc/init.d`; can write its home; a new file is `0644` and owned by 1000; after shutdown the host's `debugfs` reads the same uid, gid and mode from the image, and `e2fsck -fn` is clean (I6, I9). **Oracle: e2fsprogs.**
- **T17** operations: each row of 6.2 that names a right, from a process without it, gives its error and changes nothing: init and a uid 0 process are still alive, the mounts, the clock and the link are as before; shutdown is refused also through `setsid` and a session-leader child; `/proc/1/maps` is refused; `kill(0)` from a user child in a uid 0 parent's group leaves the parent alive; `WriteCharacter` from a user without a terminal leaves tty1 as it was (I12, I13, I14, I16, I17).
- **T18** inheritance: three generations, each narrower; each tries plain `Spawn` and `SpawnWith` to get a right or a path back; `/proc/<pid>/status` and `view` of every one show a subset of its parent's. A program started with plain `Spawn` by a user holding `Service` has none (I1, I2, I3).
- **T19** descriptors: an unconfined sender passes a read-only descriptor for a file outside a confined receiver's view: reading works, writing is `EBADF`, the path is `ENOENT`. Two confined processes with different views and an inherited socket pair each try to pass a file of the other's view: neither can open it to send. A child started with `SpawnLimitDescriptors` 3 by a parent holding `/dev/mouse` and a connected socket has descriptors 0 to 2 only (I10).
- **T20** setuid programs, the attacker's side, as uid 1000 with `settest`, a program of the test image that `sectest` gives `04755` as uid 0 and that prints what it got, on an ext2 mounted with `MountSetuid`: ids, rights, environment, descriptors, mask, ignored signals, limits, umask, `issetugid`, for a caller that closed 0 to 2, opened 9, ignored every signal, blocked all, set `ulimit -n 3`, umask 0 and 32 variables; the same for a caller without `Elevate`, one with a view (S4), `SpawnWith` with rights, and copies on the root, FAT16, `/tmp`, a squashed and a plainly mounted ext2: there it runs as the caller. `maps` is refused, also after it called `setuid(getuid())`, and a uid 0 process's after `seteuid(1000)`; a `kill` of either is `EPERM`; with another session's pty as 0 it reads `EIO`; with a working directory the caller may not search no process is made; `settest` started by `settest` is reset too, and a plain child of it has `issetugid`; with no descriptor to be had for a missing 0 the spawn fails. After `seteuid(getuid())`, `Restrict` and `seteuid(0)` the cut rights are gone. After `setuid(getuid())` its rights are the caller's and `seteuid(0)` is `EPERM` (I1, I3, I5, I23, I24).
- **T20b** `sudo`, `su`, `passwd`: a user outside `admin`, a `*` account, a wrong password, no terminal, a background job are refused; the command's environment and descriptors are the fixed ones; two guesses at once take turns and the delay grows, while the lock screen's check is not delayed; a ticket works in its session, not in another, not after `date -s` nor `passwd`, not with `-S`; Ctrl+Z during a check or a lock's hold stops it only afterwards, and a second `sudo` is not held up; on a stopped or full terminal neither; a `passwd` whose parent exits between its write and its rename leaves the old `shadow`, and the next run works; one under an open reader says `EBUSY`; two `passwd` at once; one on a `shadow` of 65 lines or with a bad line changes nothing; Ctrl+Z and `fg` of `sudo vi`; Ctrl+C reaches a command that handles it and `sudo` ends with its status; a command under `sudo` does not ignore `SIGINT`; a line typed before the prompt is not taken as the password. `su` to an account without one is refused; `su feather` from a caller without `seat` gives none, nor does `sudo -u`. `/bin` has none of the three, and `sudo` by name is `/system/sudo`.
- **T21** races, on 4 CPUs, each loop counting how often it won and lost and failing if either count is 0: a user's thread swaps `/tmp/x` between its own file and a link to `/etc/shadow` while a uid 0 helper opens `/tmp/x`: the helper never reads `shadow`. A confined process's thread swaps a directory inside its view for a link out of it while another thread opens through it: no open returns outside data. A user renames a directory between another process's walk and open: the opener gets a file it may read, or an error. T5's hook is the proof; this one finds what the hook does not (I6, I7).
- **T22** hard links, on ext2: `link` of `/etc/shadow` into the user's home is `EPERM`; of its own file works; a confined process cannot link a name outside its view, nor a readable one into its writable folder (I2).
- **T23** process IDs: 1000 spawns give strictly rising IDs; a kill of an exited ID is `ESRCH`; Force Quit of a client that just exited ends nobody (I15).
- **T24** exhaustion as uid 1000: a tree of spawns, one of waiting `sudo`s too, stops at 128 with `EAGAIN` and a uid 0 shell still starts programs, as does a login of the same user; the same for local connections, names, pseudo-terminals, `/tmp`, memory objects, 256 object regions per process (page tables) and TCP sockets that never read; with a second user doing the same, uid 0 still opens, binds and maps. After the user's processes are killed, its line in `/proc/accounts` is gone and `MemFree` is back (I18).
- **T25** login: a wrong password is refused, the right one gives a shell whose `id` is the user's, which leads its session, stops a job with Ctrl+Z and can shut down; a program of that session cannot open `/dev/tty2`; `exit` ends a child that called `setsid`. A descriptor of the console passed to another login's process reads nothing and writes nothing after that exit, and a leader started with it at 0 gets no terminal; the next password typed is not read by it. A removed home gives `/`. Five exits in 10 s leave a prompt (I14).
- **T26** a USB stick with an ext4 volume made on the host, labelled `../etc`: a program owned by uid 0 with `04755`, a character device node, a `0600` uid 0 file, links to `/etc/shadow` and `../../etc/shadow`. Mounted through `desktop`: at `/media/sda1` and `/etc` is as before, every node is the user's, the program does not run, the node is not a device, neither link is followed, by `sudo cat` neither. Mounted plainly by uid 0: the owners are the stored ones and the program runs as its caller; with `MountSetuid` as uid 0. The same stick with FAT16 (I5, I11). **Oracle: the host's image.**
- **T27** an image from before this design (`/etc` files `0666`), with `/home/x` a hard link to `/bin/ls`, a link in `/bin` to `/home`, a planted `/etc/init.d` file, a planted `/bin/sudo` and a `04755` program in `/home`, and an extra `0777` directory in `/`: the first boot lists what it would change; after the confirmation `/etc` is `0755`, its files `0644`, uid 0, the account files exist, `/bin/ls` is still uid 0's, the planted `sudo` does not run, the `04755` program runs as its caller, and the link was not followed; a second boot changes nothing; `debugfs` confirms.
- **T28** the matrix: `security` on both architectures in Debug and x86-64 in Release; every existing case passes with only the changes of 7.2 (I20).
- **T29** accounts, with a password set on the ext4 root: booted read-only, the password is asked for and works; booted with `shadow` made unreadable (a bad extent, by `debugfs`), nobody logs in; with a writer holding `passwd`, with 1024 files open, and with `passwd` removed, `login` refuses and no uid 0 shell appears; with `recovery` there is one; an image without accounts gets the default ones once (I22).
- **T30** the lock, in the compositor's mode: with the lock surface asked for by the shell's uid holding `Service`, by a plain client, and `Unlock` by both and by the greeter: all refused; a console switch to a logged-in tty2 is refused and to tty3's prompt works; killing the greeter and the compositor leaves it locked; keys typed while the compositor is down reach no app by its descriptors, `/dev/tty` or `ReadLine`; `feather-session` bound by a user with `Service` while `desktop` is down is refused; a setuid process that asks for the lock is disconnected; a removable mount asked for without `Power`, from another uid and from a setuid process is refused (I14, I16, I21).
- **T31** launching: an app's session, group, descriptors 0 to 2 and controlling terminal are not `desktop`'s; `kill(0, SIGKILL)` and `tcsetpgrp` by an app leave the desktop running; 20 apps run at once; a request with a path, from a confined peer or from another uid is refused; Force Quit of a client that inherited another process's socket ends the one that connected and no other (I13, I15).
- **T32** the portal (with S8): a confined app's `notes.txt` linked to `~/.secret`, a directory swapped for a link after the listing, and a suggested save name with `../`: the portal hands over none of them.

**Each invariant's test:** I1: T1, T18, T20. I2: T1, T3, T4, T22. I3: T1, T18, T20. I4: T1. I5: T4, T5, T12, T20, T26, T27. I6: T4, T5, T21. I7: T5, T21. I8: T4. I9: T12, T16. I10: T19. I11: T4, T12, T26. I12: T6, T17. I13: T7, T17, T31. I14: T9b, T11, T17, T25, T30. I15: T9, T23, T31. I16: T9, T17, T30. I17: T10, T17. I18: T8, T24. I19: T8. I20: T28. I21: T9b, T30. I22: T29, T20b. I23: T20. I24: T7, T9b, T20.

**Mutation checks** (each must fail the named test, then be reverted): `Derive` or-ing rights (T1); the group class falling through to others (T2); a prefix match without the `/` (T3); `Enter` checking before taking the lock, or skipping one directory (T5, T4); the link rule exempting uid 0 (T21); `Link` without the view's write bit (T4); the view tested only after the walk (T4); a table entry set to none (T6); `MaySignalLocked` without the uid test for the group (T7); `AccessGroup` giving `AnyGroup` to all (T9b); no generation in the open file (T25); an uncharge skipped on one path (T8); the peer copy read at `getsockopt` instead of taken at `Connect` (T9); `WithBits` without the `Elevate` or the view test, treating an effective 0 as "became 0", or resetting by change instead of by difference (T1, T20), with the mount's flag ignored, or leaving one of environment, descriptors, mask, limits or umask (T20, each); `Restrict` leaving `permitted` or `base` (T1); the bits kept on a write open, cleared before `AddUse`, or not committed (T4, T12); `ChangeMode` under a writer (T4); the directory checked after the bits (T20); the mode taken from a second lookup (T5); `WithBits` after the record is linked (T5); the owner rule by the effective uid (T7); `SIG_IGN` in `sudo`, or no `WUNTRACED` (T20b); a stop signal left open with a lock held (T20b); `MaySignalLocked` and the terminal rule using the other uid (T7, T9b); `base` not applied after `setuid` (T1, T20); `passwd` writing in place (T20b); the mount point built from the label (T26); `login` falling back to a shell (T29); `Create` setting the owner in a second step (T12, by a crash image).

## 7. Migration

### 7.1 Steps

Each step leaves every existing test passing; the kernel steps end in a full matrix.

| Step | What | Risky | Size |
|---|---|---|---|
| S0 | Conventions, no kernel work: registry with `rights=` and `view=` (parsed, unused), a launch API of app ID and descriptors, dialogs that return a `Document`, apps in their own session on `/dev/null`, the display socket close-on-exec, roles as a question the compositor asks one function | – | S |
| S1a | Credentials on every process, three uids and gids, all 0 with every right; `Credentials`, `SpawnWith` (identity, rights, descriptors, directory), `Restrict`, `SetUserIds`, `SetGroupIds`; the dispatch table and the gated operations, `WriteCharacter`; `ResourceChildren`; `/proc` fields; libc's getters and the `setuid` family | The syscall ABI | M |
| S1b | Peer credentials, the reserved names, `Ipc` | – | S |
| S2a | Owners and modes on disk: the core's creation with an owner, the file mask, `ChangeMode`, `ChangeOwner`, `Open`'s mode and `OpenExclusive`, `cp`, the reserved blocks; the bits stored, cleared by a write open and committed | Filesystem writes | M |
| S2b | Owners and modes elsewhere: tmpfs, devfs, procfs, initramfs, squashed mounts, `noexec`, `MountSetuid` (off, and shown in `/proc/mounts`), `mount -o suid` and `-o noexec`; `chmod`, `chown`, `id` | – | M |
| S3a | Enforcement beside files: signals, devices, terminals and the console hang-up, the switch hold, IP rights; `SECURITY_TEST` begins | Terminals, lifetimes | M |
| S3b | Enforcement of files: `Authorized`, `StatChain`, the sticky, link and hard-link rules, `OpenNoLinks`, the execute bit, `Access`; the rest of `SECURITY_TEST` | Every path call | L |
| S3c | Setuid: `WithBits` in `Process::Spawn`, the resets, `CredentialSetId`, the initramfs's bits, `settest` | **The only way to uid 0:** every reset and every condition | M |
| S6a | The account files and their first creation by init, `useradd`, the `auth` library, `/tmp/.auth`, init's options, `LoadRootAccounts`, `recovery` | Boot | M |
| S6c | `sudo`, `su`, `passwd`, attempts and tickets, `TerminalControlFlush`; `build.sh`: the bit, and not on the disk. Needs S3c and S6a, not S6b | Setuid programs | M |
| S6b | `login` and the `login` policy, the daemons' own users, the migration of 7.3, the test disk's `/etc` and `/home/feather` | – | M |
| S7 | The desktop's wiring (5.10): roles, Force Quit by peer credentials, `desktop` as the launcher, the lock and the switch hold, the greeter through `desktop`, removable disks | The compositor as a deputy | M |
| S5 | Accounts, the per-user limits, page tables | Charges on every allocation path | M–L |
| S4 | Views, init's `view=`, the daemons' and the compositor's views, the confined half of 5.8 | The syscall ABI | M |
| S8 | The portal, and the first confined apps | – | M–L |

Until S6b nothing runs as anyone but uid 0 outside `sectest`, which is why S3b can land in one piece, and S3c before any account exists: the bit is on no shipped file until S6c. S3c is reviewed line by line against 5.9's table.

### 7.2 What changes in existing tests

- **Two patterns:** `tools/smoke/cases/shell/ext2.py:97` and `ext4.py:55` expect a file FeatherOS made to be `-rw-rw-rw-`; with the file mask it is `-rw-r--r--`. New directories are `0755`.
- **`cp` creates its target with the source's mode.** It asks for `0644` today (`user/file_copy.cpp:39`), which nothing honours. The tests that copy a program and run it (`tools/smoke/cases/shell/limits.py:12-16`, `root_programs.py:22-25`) run as uid 0 and pass either way (D4); a user's copy of a program runs only with this change.
- **`docs/posix.md`:** the lines on `mkdir` ignoring its mode, `O_EXCL`, `access`, `chmod`, `getuid`, `reboot` (the right beside the session leader), `setuid` and its family (what is there and what is not) and `SO_PEERCRED` ("0").
- **`hardening`** gains the negative checks of T17 that need no second user. **`power`**, **`ipc`**, **`compositor`** run as uid 0 and are unchanged.
- **The matrix** gains three `security` cases. **`create_test_disk.py`** already sets `0755` on programs and `0644` on files (lines 70, 322-343); it gains the account files, `security-version` and a home.
- **To verify in S2:** that every program staged into the initramfs has the owner's execute bit in the archive `build.sh:373` makes; whether a shell test pins `/system`'s `-r--r--r--` for a program (it becomes `-r-xr-xr-x`); whether any case starts a program from a FAT16 volume (it still runs: 4.7).

### 7.3 Existing disks

- Files FeatherOS created so far are uid 0 and `0666`, directories `0777`. That includes the `/etc` files copied from the initramfs at first boot. Nothing breaks, but they stay world-writable.
- **At boot, S6b's init** does once, before any session or service, recorded last as 2 in `/etc/security-version` (S6a's init writes 1 with the accounts), so a boot that stops half-way does it again: `/` and its directories but `/home`, `/tmp` and `/media`, and everything in `/bin`, `/sbin` and `/etc`, to uid 0 with group and other write removed; `/home/feather` (owned by 1000) if missing. `/home`'s old contents are given to `feather` (Q5). A `sudo`, `su` or `passwd` found in `/bin` or `/sbin` is listed and loses its execute bits: it would be found before `/system`'s. Setuid bits on the disk are left and listed if in those directories; they count nowhere, and whoever remounts with `-o suid` takes them over.
- **It gives nothing away that is not the user's.** It works with `lstat` and `lchown` and never follows a link. A file with more than one link outside `/bin`, `/sbin` and `/etc` is left uid 0's and listed: before this design any program could link `/bin/ls` into `/home`. The files in `/etc/init.d` and `/etc/init.disabled` are listed by name, since any program could have put one there.
- Programs in `/bin` built before S1a keep working: they pass 0 in the new arguments and never ask who they are. A FAT16 root is squashed to uid 0: readable and runnable by all, writable by uid 0 only. Users on it have no writable home, so a session there starts in `/home` read-only; accounts stored on it are readable by all (`shadow` too, `0644`), so it holds none and the default accounts apply (Q8). The RAM root gets its homes from init.
- Volumes made by another system keep their owners. A root volume is not squashed, so a disk from a Linux machine shows that machine's uids, and a file of its uid 1000 is `feather`'s.

### 7.4 When, against the milestones

| By | Steps | Why then |
|---|---|---|
| M41 A5d and A5e, M42 A1 (next) | S0 | The launch call, the dialog result and the registry format are in every app afterwards |
| M42 A2 | S1a, S1b | Roles and Force Quit by kernel-attested credentials; M40 A1e already stands on `SO_PEERCRED` |
| M43 A1 | S2a, S2b, S3a, S3b, S3c, S6a, S6c | A1 then writes `shadow` in its final format |
| M43 A2 | S6b (daemons without views) | A2's `login` is S6b's, written once. Without S1 to S3 and S6, M43 ships the password that "guards the keyboard, not the files" |
| M43 A3 and A4 | S7 | The lock role by uid; `desktop` as launcher |
| M44 | S5 | Task Manager's per-user numbers; S3a's pseudo-terminal rules serve Terminal, S2 Files and Settings |
| After M44, before the first app that opens other people's files | S4, S8 | Nothing in M42 to M45 needs them; S0 has made the apps ready |

### 7.5 What builds on it

**A firewall with per-program rules.** Every address already passes one function (`MayUseAddress`) with the caller's credentials, and a confined app's registry entry is where "may reach the network" lives. Rules per program need a stable name for a program, which the app's ID given by the launcher (a field in the credentials) would be, and a table consulted in that one function for outgoing calls and in `Accept` for incoming ones. Packet filtering below sockets is a different piece of work.

**Disk encryption.** It answers the attacker this design leaves out: someone with the disk. A block layer between `Storage::Disk` and the filesystem core that encrypts sectors, with the volume key wrapped by a key derived from the login password using the PBKDF2 that S6 brings; the greeter or a boot prompt would unlock it, `desktop` or `login` passing the password on. The root volume is the hard part, since the kernel mounts it before any program runs.

**Signed packages.** With `/bin`, `/sbin` and `/system/apps` writable only by uid 0, installing is already an administrator's act; a signature says whose program it is before an installer run by `sudo` copies it there, and gives the registry entry's `rights=` and `view=` an author to blame. It needs a signature scheme written here (Ed25519 is the small one), a key store under `/etc` and a package format. Checking signatures at every `Spawn` is a further step and needs the kernel to hash files.

## 8. Accepted limits and residual risks

- **The kernel is the trusted base and has not had its security review.** Every guarantee here is as good as the syscall layer's memory safety. S1 of `docs/plans/review-fixes.md` should run, at least over the syscall handlers and `Files`, before a second real user depends on this.
- **uid 0 is everything.** A uid 0 process without a view can replace any program, so its rights are a formality. Only the services with views are meaningfully confined uid 0 code.
- **With no password set, `sudo` asks nothing:** any unconfined program the user runs is then the administrator, as today. Programs without `Elevate`, confined apps and the network daemons are still held. The protection against the user's own programs starts when a password is set, and for 5 minutes after a password given to `sudo` it does not cover that session: on a text console that is everything the login left running (Q11).
- **Each setuid program, and everything it links, is a way to uid 0.** Three programs, libc's parts they use and the kernel's reset list are the administrator's attack surface. A bug in one is a local root, where the broker's caller would have had only a message. Anything later ported with the bit adds to it, and the kernel's resets (empty environment, descriptors) will break some ports, which then need a wrapper, not a switch. Its caller can end it at any point, by exiting (section 2) or by the terminal: hence rename only.
- **The attempts' limits.** One counter per asking uid, whatever account is guessed; it and the tickets are in `/tmp` and gone at a reboot; two uids guess at once; at 30 s a wrong guess, a program of the user's still makes about 2900 a day; and it can keep its own user's `sudo` waiting, or, by filling the user's share of `/tmp`, refused. The lock screen and `login` are not affected.
- **With a password, a hostile program in the user's session can still wait for it:** draw a false prompt or a false lock screen, put an alias or a `PATH` entry before `sudo`, or read the terminal the user types it on (a pty master's holder sees its slave; a background job of the same session that ignores `SIGTTOU` may take the foreground, `terminal.cpp:125-128`). There is no trusted path for `sudo`; for the lock it is `Super+L`. A full-screen program on a console can imitate `login` too; switching consoles reaches the real one.
- **Programs of one user are not protected from each other** unless confined: same-uid programs read each other's files, end each other with `Signal`, write on each other's terminals, and, since they may open a pty by name before its shell does, can take it first.
- **Whoever may read a file can keep it from being changed** (open files are locks, section 2): a user holding `/etc/passwd` open stops its edits until it exits. Accepted unless Q10 says otherwise.
- **A view follows names, not nodes** (5.4), and does not cover descriptors a process already holds.
- **Search permission is checked from the root on every call,** so path calls cost a walk per call (one, with `StatChain`), and `ReadDirectory` by index pays it per entry. No cache is designed; if listings get slow, one keyed by volume and directory node, emptied on any attribute change, is the fix.
- **Memory objects are writable by every holder.** A process that shares one with a less trusted peer must expect it to change, as the compositor already does. An object is sized once, so it cannot shrink under a holder.
- **Limits are constants.** No per-user settings, no disk quotas (a user can fill a volume up to root's reserve), no CPU limits, and 32 users with live processes at most. uid 0 has no limits; `Sync` is free to everyone.
- **Kernel memory is counted where it is listed** (5.8). Path buffers during a call, the page cache (bounded on its own) and anything a later feature adds without a charge are not.
- **A file's mode at open is its mode for ever** for that descriptor; a password file left open by a process that then drops to a user with `setuid` stays readable through it.
- **Removable volumes are all-or-nothing:** one user owns everything on them, and programs do not run from them unless uid 0 mounts them so. A fixed volume of another system is trusted with its owners, not with its setuid bits. FAT16 as the root holds nobody's files privately.
- **`/dev/mouse` gives every opener all events:** a console session's program sees the desktop's pointer, not its keys.
- **Abstract names outside `feather-` are first come, first served** among programs with `Ipc`, and so is every free port among programs with `NetServer`, port 80 included: a user's program can take a daemon's port while the daemon is down.
- **`/proc/<pid>/status` and the process list are visible to everyone:** names, sizes and users of all processes, never arguments (Q7).
- **A stored password protects the running system.** A machine that boots another root, or a RAM root, has other accounts (Q8).
- **Not protected against at all:** physical access to the disk or the boot loader, hostile firmware or devices, side and covert channels, denial of service by CPU use, bugs in the filesystem core triggered by a crafted volume, and an administrator's mistakes.

## Questions for the owner

Nothing is open before the first step (2, 6 and the dialog half of 3 are answered). Before the step named: 1 and 8 (S6a), 11 (S6c), 4 (S2b), 5 (S6b), 9 and 12 (S7). Can wait: 7, 10, the rest of 3.

1. **When do interactive sessions stop being uid 0, and who is the first user?** Recommended: tests and the default `init.conf` stay uid 0 (D13); the interactive desktop build (M43 A4) logs `feather` (uid 1000, in `admin`) in, automatically once per boot while no password is set, and `sudo` asks nothing then. *You would notice:* typing `sudo` before `mount`, `net`, `date -s` and edits under `/etc`. Automatic login with a free `sudo` means any unconfined program can still become uid 0; that ends when you set a password. *Cost of staying uid 0 until then:* everything written meanwhile is uid 0's and must be handed over, and bugs in the user path show up late.
2. **Setuid programs or a broker?** **Setuid (owner, 2026-11-30): "if I use elevate now I will need to replace it sooner than later".** This design had recommended the broker. What the decision buys: `sudo`, `su` and `passwd` work as everywhere, ported programs may call the `setuid` family, and one privileged path instead of a broker beside it. What it costs: three programs that run as uid 0 in a process their caller made, to write and review with care (S3c, S6c); the kernel's reset list; clearing the bits on every write open; three uids instead of one in every check; and one ID change after the start, which D2 had ruled out. What keeps it small: no scripts, no dynamic linker, no `ptrace`, empty environment, `Elevate` and no view needed, bits off on every disk: the three are in the boot image, so a new `sudo` comes with a new image.
3. **Which bundled apps are confined, and from when? And do dialogs return a descriptor from the start?** **The dialog half (owner, 2026-11-30): a `Document` object that hides what is behind it.** The rest is open. Recommended: Confinement after M44 with S4 and S8: Notes, Calculator, the games and `elements`; Terminal, Files, Settings and Task Manager not, since they act for the user. *You would notice:* nothing until then, and then only that Notes opens files through the dialog alone. *Cost of earlier confinement:* S4 and the portal before Notes, about two M steps inside M44. *Cost of never:* goal 2 is met only for daemons.
4. **Removable volumes: owned by whoever is at the machine, programs do not run (D9)? Do programs run from other FAT16 volumes?** Recommended: yes; and yes, as today. *You would notice:* a program on a USB stick needs `sudo mount` without `noexec`; Unix permissions on an ext stick are ignored unless mounted plainly. *Cost of `noexec` on all FAT16:* a FAT16 root cannot run its own programs.
5. **Tighten existing disks at the first boot of S6b (7.3)?** Recommended: yes, once, but list first: the boot prints what it will change and what it leaves (hard-linked files, the `init.d` files it found) and applies it after a key, or at the next boot. *Cost of doing it silently:* a planted service or a lost permission goes by unseen. *Cost of no:* old disks keep a world-writable `/etc/init.d`, and S6b's `login` on them protects nothing.
6. **Land S1 to S3 and S6 before M43?** **Yes (owner, 2026-11-30).** Recommended: yes; they are one L, eight M and one S of kernel and libc work with no visible feature, and M43's password then protects files. S5 is not needed for M43. *Cost of M43 first:* `login`, the hash file and the greeter are written against "one user, nothing enforced" and partly rewritten; the lock stays what D4 calls it.
7. **What may every unconfined app do without asking?** Recommended: see every process's name, size and user (`ps`, Task Manager), end your other programs, and shut the machine down (`power`). *You would notice:* a misbehaving app can power off without a confirmation; the Feather menu's question is only the shell's. *Cost of taking `power` from apps:* `shutdown` typed in Terminal is refused, and a `shutdown` program for `sudo` must be written. *Cost of hiding processes:* a per-entry check in `/proc`'s listing and an emptier Task Manager.
8. **What happens where no password can be stored or read, and who may recover?** Recommended: a RAM or FAT16 root (the laptop's normal boot) has the default accounts and no password, and Settings says so; a root whose accounts cannot be read lets nobody in; recovery is the `recovery` word, and Limine's editor is off in an image with a password meant to hold, on in development images. *You would notice:* a damaged account file means booting with `recovery`, which needs the editor or a second boot entry. *Cost of the fail-open uid 0 shell instead:* anyone who can fill a table or cut the power gets it. *Cost of leaving the editor on:* whoever reaches the boot menu (its `timeout` is 0 today; whether a key still opens it was not tried) is uid 0.
9. **Text consoles while the desktop is locked?** Recommended: only those at a `login` prompt can be shown. *You would notice:* a shell left open on tty2 is out of reach until you unlock. *Cost of refusing every switch:* a broken greeter strands you (it ends the session after five deaths). *Cost of leaving them as they are:* `Alt+F2` to a shell left open passes the lock, which M43's completion line forbids.
10. **Keep open files as locks between users?** Recommended: accept for now and revisit when there is a second real user. *You would notice:* an edit of `/etc/passwd` refused while a program holds it open. *Cost of Unix's rule instead:* handles that cache size and position must be shared or revalidated, in every driver: a milestone of its own.
11. **How does `sudo` decide, and does it remember the password?** Recommended: every member of `admin` may run anything, no `sudoers` file; a password is remembered for 5 minutes for the session that gave it. *You would notice:* one password per terminal window and five minutes. *Its cost:* in those minutes every program of that session is the administrator without asking; on a text console one session is the whole login, so that is every program left running there. *Asking each time:* a program in the session then has to wait for, or fake, a prompt; you type the password before every command. *Cost of a `sudoers` file:* a parser in a setuid program, and a policy to keep.
12. **When Settings needs the administrator, who draws the password dialog?** Recommended: Settings itself, passing it to `sudo -S` or `passwd -S`, for now: no second privileged path. Its session holds no ticket, so it asks each time. *You would notice:* nothing; but while the password goes through Settings, a false Settings window of any program looks the same and gets it. *A trusted dialog:* the greeter's surface and `desktop` grow a request that starts commands as uid 0, the broker again, in M44; you would then know the real dialog by its screen, as the lock's.
