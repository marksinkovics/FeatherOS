# Security: users, file permissions and per-process rights (design)

**Scope.** One model for who a process is, which stored files it may touch, and which kernel services it may use; from the syscall ABI to login, the desktop and `init`. Checked against the code on `feat/gui-design` at `665ab3a`, and the window server on `feat/compositor-server` at `3385b2d`. Nothing here is built. It is a proposal: what the owner decides is in "Questions for the owner".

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
| A hostile program the user runs | A process with the user's identity | Other users' files, the password hashes, a persistent foothold (`/etc/init.d`, `/bin`), to kill or snoop other programs, to become the administrator | File modes (5.3), rights (5.5), no setuid (D5), terminals bound to their session (5.5), the broker wants the `Elevate` right and the password (5.9) |
| A hostile desktop client | A local socket to the compositor | Other windows' keys and pixels, the session lock, to get another process killed, to pose as the compositor | Peer credentials attested by the kernel (5.7), the reserved names (D11), roles by right and uid (5.10), a session of its own without a terminal (5.10), later a view (5.4) |
| A hostile network peer | Packets to an open socket | Code execution in `httpd`, `dhcp`, `ntp`, then the rest of the machine | The daemon's own user and rights, no readable terminal (5.10), later a view. A taken-over `ntp` can set the clock, use the network as a client and read what everyone may read |
| A hostile disk or USB stick | A filesystem that is mounted | A setuid program, a device node, files owned by "root", a label that is a path, a link out of the volume | No setuid (D5), no device nodes from disk, squashed owners and no programs from volumes the broker mounts (D9), a mount point the broker names (5.9), links that leave a squashed volume are not followed (5.3) |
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
| Signals | `kernel/process.cpp:2028-2066` | Any process signals any process or group, and `kill(-1)` all of them. Only init is exempt (2051-2058). A child joins its spawner's group (4376-4378), so `kill(0)` from a shell started by a uid 0 program reaches that program |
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
- **Children never outlive their parent.** An exiting process kills and reaps its whole subtree, whatever sessions its members made (`kernel/process.cpp:3800-3848`). So ending a login's first process is a complete logout, and nothing of a broker survives it.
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
| **Classic Unix users** (uid, gid, modes, setuid programs) | Protects users from each other; everyone knows it; the disks already store it | Every program the user runs is the user. Nothing for goal 2. setuid programs inherit the attacker's environment, directory, descriptors and limits, and a hostile disk can carry them |
| **Capabilities as descriptors** (everything is a handle; no ambient authority) | The cleanest answer to confused deputies; the kernel already passes descriptors | The whole system names things by path: the shell, libc, every program. Turning paths into handles means directory descriptors, `openat` everywhere and a new libc. Too large, and no longer POSIX-like |
| **Self-restriction** (`pledge`, `unveil`) | One call, easy to read, enforced in few places | It needs the program's cooperation, so it does nothing against a hostile program, and nothing between users |
| **Per-app sandboxes with portals** (each app in its own world; a trusted helper hands files in) | The right model for desktop apps | Needs something underneath that restricts a process, and a launcher that applies it. A sandbox per app as a kernel object (namespaces, containers) is a large mechanism |

**Chosen: three facts per process, each answering one question.**

| Fact | Question | Form | Checked against |
|---|---|---|---|
| **Identity** | Whose is it? | uid, gid, up to 4 more groups | Owners and modes of stored files |
| **Rights** | Which kernel services may this program use? | A 64-bit mask, 12 bits used | The operation asked for |
| **View** | Which part of the tree can this program name? | Up to 16 path prefixes, each read, write, execute; none means everything | The physical path of every path operation |

A request passes only if all three allow it. From the four alternatives: users and modes as Unix has them; rights are `pledge` and the view is `unveil`, but a parent can also set them for a child, which makes the sandbox; and descriptors are capabilities where it costs nothing, because the kernel already passes them: a portal opens a file and hands it over.

**Decisions.**

- **D1. Nothing grows.** A child's rights are a subset of its spawner's and its view lies inside its spawner's. There is no call that adds a right or widens a view. The one way to more is to ask the broker, which wants the `Elevate` right (D5).
- **D2. Identity is fixed for a process's life.** It differs from the spawner's only when the spawner holds the `Identity` right and asks for it in `SpawnWith`. There is no `setuid(2)`: no process is ever half one user and half another, and threads need no rule.
- **D3. A check is made where a name becomes an object;** a descriptor is the proof and is not checked again. Names are paths, process IDs, addresses and ports, abstract socket names, device and disk names. So a parent or a portal hands on access by handing on a descriptor, and what it hands on is exactly what it opened. Terminals are the exception: a terminal descriptor works for its session (5.5).
- **D4. uid 0 passes every mode check,** the execute bit included: Unix asks uid 0 for one execute bit, but today any regular file may be tried as a program and the tests do (D13). It implies no right: uid 0 without `Mount` cannot mount. A right implies no file access: `ntp` holds `Time` as its own user. uid 0 owns the system's files, so a uid 0 process is confined only by a view.
- **D5. No setuid and no setgid, ever.** `Spawn` never looks at those bits. A process gets more than its spawner only by being spawned by someone else: the broker `authd`, which `init` starts with everything, runs a command for a user after checking who asks, with what rights (5.9). Justified in 5.9.
- **D6. One function per kind of check** (the table in 5.1), and for paths one class that owns the lock: a physical path cannot be had without the check.
- **D7. The screen and the pointer are gated by a right, not by modes.** The compositor and a hostile program may have the same user; only a right tells them apart. Consoles by name are uid 0's, an ordinary mode. `/dev` reports modes that match the rule.
- **D8. `/proc/<pid>` belongs to the process's user,** so the ordinary mode check covers it.
- **D9. A volume whose owners cannot be trusted is squashed:** FAT16 always (it stores none), and any volume mounted with `MountOwner`, which `authd` always asks for. Every node belongs to one user, stored owners and modes grant nothing and are not changed, and links that leave are not followed. `authd`'s mounts do not run programs. A plain `Mount` keeps an ext volume's owners, as today.
- **D10. tmpfs stores owner, group and mode per node;** `/tmp` is `1777`. The initramfs is all uid 0, read-only, executable where the archive says so.
- **D11. Abstract names starting with `feather-` are reserved.** Binding one needs the `Service` right and uid 0, except `feather-user-` names, which need `Service` alone. Connecting is free. Any other name needs `Ipc` to bind or connect. A connection carries the credentials of the process that made each end.
- **D12. Resources are counted per user in one table,** with one charge function. A user other than uid 0 gets at most a quarter of any fixed pool, all of them together three quarters, so uid 0 keeps a part.
- **D13. The default is today.** A process is uid 0 with every right and no view unless something asked otherwise, so every existing test runs unchanged until `login` exists (Q1).
- **D14. `Service` and `Identity` are not inherited by accident.** For a uid other than 0, plain `Spawn` drops both; only `SpawnWith` passes them, and only to a child that is asked to have them.
- **D15. Trust fails closed.** Accounts that cannot be read let nobody in; repair goes through the `recovery` word on the kernel command line, not through a guess by `login` (5.12).

| Right | Gates | Typical holder |
|---|---|---|
| `Identity` | `SpawnWith` with another uid, gid or groups; more than 16 children | init, `login`, `authd`, `desktop` |
| `Elevate` | Asking `authd` to run a command as uid 0; useless by itself | Sessions, unconfined apps |
| `Signal` | Signals to processes that are not the caller's descendants or group (same uid; any, for uid 0) | Shells, Task Manager, the compositor |
| `Mount` | `Mount`, `Unmount`, remount, `Eject` | init, `authd` |
| `NetAdmin` | Changing network settings | `dhcp`, `net` |
| `NetClient` | `connect` and `sendto` on IP sockets | Most programs |
| `NetServer` | `bind` to a chosen port, `listen` | `httpd`, `nc -l`, `dhcp` |
| `Time` | `SetClock` | `ntp`, `date -s` |
| `Power` | `Shutdown` (with today's session-leader rule); mounting and ejecting removable disks through `authd` | init, sessions at the machine |
| `Seat` | Opening `/dev/fb0` and `/dev/mouse` | The compositor, console sessions |
| `Service` | Binding `feather-` names (D11); the compositor's privileged roles; asking `desktop` to launch | The compositor, the desktop shell, the portal, `authd` |
| `Ipc` | Binding or connecting to other abstract names, so a confined app cannot talk to another app's socket | Unconfined programs |

**How it meets the machine.**

- **Shell.** Nothing changes for uid 0. As a user: `ls -l` shows names, `id` and `whoami` exist, `chmod`, `chown` and `umask` work, the prompt ends in `#` for uid 0. What needs more goes through `elevate <command>` (the client of `authd`), which asks for the user's password only if one is set.
- **Login.** `login` on a console, the greeter on the desktop. Both end in one `SpawnWith` that sets the user and the session's rights. With no password set, login is automatic once per boot, as `gui-plan.md` D4 decided; after a log out the login screen stays, so another account can be chosen.
- **Lock.** Only `_greeter` gets the lock surface, and only `desktop` (uid 0), which checks the password with `authd` itself, tells the compositor to lock and to unlock. Killing the greeter or the compositor leaves the session locked. While locked the kernel shows no console that has a session of its own.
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
| `Access` | path, wanted (`AccessRead` 4, `AccessWrite` 2, `AccessExecute` 1, 0 for existence) | 0 |

`ChangeMode`, `ChangeOwner` flag: `ChangeNoFollow` 1 (act on a link itself; `ChangeMode` on a link is `EOPNOTSUPP`).

```cpp
struct ProcessCredentials    // 48 bytes
{
    uint32_t user;
    uint32_t group;
    uint32_t group_count;    // 0 to MaximumGroups (4)
    uint32_t file_mask;      // the umask
    uint32_t groups[4];
    uint64_t rights;
    uint32_t flags;          // CredentialConfined 1: the process has a view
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
    uint32_t user;
    uint32_t group;
    uint32_t flags;          // CredentialConfined, CredentialPair 2
    uint32_t reserved;
};
```

- `SpawnRequest` flags beside `SpawnBackground` 1, `SpawnSessionLeader` 2, `SpawnSetGroup` 4: `SpawnSetIdentity` 8, `SpawnSetRights` 16, `SpawnSetView` 32, `SpawnLimitDescriptors` 64 (the child inherits only descriptors below `descriptors`; 3 for the standard ones), `SpawnSetDirectory` 128.

### 4.2 Changed syscalls

| Syscall | Change |
|---|---|
| `Open` | A third argument, the mode for `OpenCreate`: 0 means `0666`; else `ModeGiven` (`0x10000`) plus the bits. New flags: `OpenExclusive` (`1 << 9`), with `OpenCreate` an existing name is `EEXIST`, decided under the volume lock; `OpenNoLinks` (`1 << 10`), a link anywhere in the path is `ELOOP` |
| `MakeDirectory` | A second argument, the mode, encoded the same; 0 means `0777` |
| `Mount` | New flags `MountNoExecute` 8 and `MountOwner` `0x10000`; with `MountOwner` the request is 24 bytes: `type`, `flags`, then `uint32_t owner, reserved`. The group is the owner's number, the mask `077` |
| `GetSocketOption` | `SocketOptionPeerCredentials`: stores a `PeerCredentials`, local sockets only |
| `ResourceLimit` | Also `ResourceChildren`, the caller's own cap on live children: 16 at start and not inherited, up to 128 with `Identity`. libc's table of children (`libc/spawn.cpp:23`) grows with it |
| `TerminalControl` | `TerminalControlHoldSwitch` 3, argument 1 or 0, on the caller's controlling console, uid 0 with `Seat` (5.5) |
| `WriteCharacter` | Writes on the caller's controlling terminal. Without one, uid 0 writes on the first console, as today; anyone else gets `EPERM` |
| `Stat` and the others | `FileStatus` is unchanged; `owner`, `group` and `mode` now mean something |
| `Shutdown` | Needs the `Power` right as well as a session leader. The old rule stays because `hardening` and `libctest` check it as uid 0 (`user/hardening.cpp:912`, `user/libctest.cpp:3078`); the right is what holds |

### 4.3 Errors

- **`EACCES`** (new: `SyscallErrorAccessDenied`, errno 13): a mode or a search bit refuses.
- **`EPERM`** (exists): a right is missing; a change only the owner or uid 0 may make; a signal to a process that is not the caller's to signal; `SpawnWith` asking for more.
- **`EIO`** (exists): a terminal read or mode change from outside its session; any call on a console descriptor from before its hang-up.
- **`ENOENT`:** a path outside the caller's view, whatever is there.
- **`EROFS`, `EEXIST`, `ELOOP`, `ESRCH`, `EAGAIN`** as today; `EAGAIN` also when a per-user count is full.

### 4.4 libc

- `<unistd.h>`: `getuid`, `geteuid`, `getgid`, `getegid`, `getgroups`, `getlogin`, `chown`, `lchown`; `access` becomes the `Access` syscall. `setuid`, `setgid`, `seteuid`, `setgroups`, `fchown` are not provided.
- `<sys/stat.h>`: `chmod`, `umask`; `open`, `creat` and `mkdir` pass their mode; `O_EXCL` becomes `OpenExclusive`. `fchmod` is not provided: a file gets its mode when it is created.
- `<pwd.h>`, `<grp.h>`: `getpwnam`, `getpwuid`, `getgrnam`, `getgrgid` over the files of 4.7.
- `<sys/socket.h>`: `SO_PEERCRED` fills `uid` and `gid`; `SO_PEERCRED_FEATHER` gives the whole `PeerCredentials`.
- `<spawn.h>`: `posix_spawnattr_setcredentials_np`, `_setrights_np`, `_setview_np`, `_setdirectory_np` and `_setdescriptors_np`; a spawn that uses none stays the `Spawn` syscall.
- `<featheros/security.h>`: `feather_credentials`, `feather_restrict`, `feather_peer`, and the right and view constants.

### 4.5 `/proc`

- `/proc/<pid>/` belongs to the process's user and group: the directory `0555`, `status` `0444`, `maps` and the new `view` `0400`.
- `status` gains `Uid`, `Gid`, `Groups`, `Rights` (hex), `Confined`; never the arguments. `view` has one line per entry: `<rwx> <path>`.
- `kmsg` is `0440`, uid 0, group `admin`. The others stay `0444`.
- New `/proc/accounts`: one line per user with something charged: `<uid> <processes> <pages> <kernel bytes>`.
- `/proc/mounts`: the options column becomes `ro` or `rw`, then `noexec` and `owner=<uid>` when set.

### 4.6 `init` service syntax

Words of the form `key=value` between the policy (or the console's terminal) and the program are options. No program name holds a `=`, so existing lines mean what they did.

```
respawn user=_dhcp rights=net-admin,net-client,net-server dhcp
respawn restart=keep authd
login /dev/tty1 restart=keep login
```

- `user=<name>`: uid, gid and groups from `/etc/passwd` and `/etc/group`. Default: uid 0. A `respawn` service with `user=` leads its own session and gets `/dev/null` as 0 and the console, opened for writing only, as 1 and 2, so its messages stay and tty1's keys do not reach it.
- `rights=<list>`: `identity elevate signal mount net-admin net-client net-server time power seat service ipc`, or `all` (the default) or `none`. `view=<path>:<rwx>,...`: default none; from S4.
- `restart=keep`: after five exits in 10 s the service is restarted every 10 s instead of being disabled (`init_config.cpp:512-520`). For `authd`, `desktop` and `login`.
- `login <terminal>`: as `console`, but the program leads no session: its group is its own and the terminal is only its descriptors 0 to 2 (5.10).
- An unknown key, user or right makes the line invalid, reported as today; the service does not start with more than it asked for.
- `/etc/init.d` and `/etc/init.disabled` are uid 0, `0755` and `0644`: only the administrator adds a service.

### 4.7 On disk

- **`/etc/passwd`** (`0644`, uid 0): `name:x:uid:gid:full name:home:shell`. Names are `[a-z_][a-z0-9_-]{0,30}`; at most 64 lines of 255 bytes are read.
- **`/etc/group`** (`0644`): `name:x:gid:member,member`.
- **`/etc/shadow`** (`0600`, uid 0): `name:hash`. The hash is `$fp1$<iterations>$<salt, 32 hex digits>$<64 hex digits>`: PBKDF2-HMAC-SHA256 as M43 A1 plans, the salt from `/dev/random`. Empty means no password; `*` means no login.
- **Numbers:** 0 `root`; 1 to 99 services, whose gid is their uid (`_dhcp` 10, `_ntp` 11, `_httpd` 12, `_greeter` 21); group `admin` is 100; 1000 on, people, whose gid is their uid. The first person is `feather`, 1000, in `admin` (Q1). `useradd` refuses a number or group number in use.
- **ext2, ext3, ext4:** `i_mode`'s 12 bits, 32-bit `i_uid` and `i_gid`, as Linux writes them and the core already reads and writes. Bits `04000` and `02000` are shown by `ls` and never honoured; `ChangeMode` clears them. A new node gets the caller's uid and gid in the same transaction as its creation. Root's reserved blocks become real: only uid 0 allocates from them.
- **FAT16:** stores nothing. Always squashed: uid 0, `0755` and `0644` as it reports today, or the owner of `MountOwner`. An execute bit cannot be stored, so on a squashed volume the mount alone decides whether programs run: they do unless `MountNoExecute` (Q4). `ChangeMode` and `ChangeOwner` are `EPERM`. An ext volume mounted with `MountOwner` reports the same way; what it stores is left alone, and new nodes are stored as uid 0, `0644` or `0755`.
- **tmpfs** (`/tmp`, the RAM `/etc`, the RAM root): each node gains owner, group and mode. `/tmp` is `1777`; `/etc` is `0755` with files `0644` and `shadow` `0600`.
- **initramfs** (`/system`): all uid 0; a file is `0555` if its archive header has the owner's execute bit, else `0444`; directories `0555`. The header's owner is the build machine's and is ignored.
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
| A device under `/dev` | `Files::OpenDeviceLocked` | `Seat`, uid 0 for `ttyN`, the pair's owner |
| A terminal descriptor | `Terminal::AccessGroup`, `Files::FindTerminal`, `AcquireTerminal` | The session, the generation, readable (5.5) |
| A syscall that is gated whatever its arguments | `Syscall::Dispatch`, from a table with one entry per syscall number | `Power`, `Time`, `Mount` |
| A process ID or group | `MaySignalLocked` in `KillSyscall` | 5.6 |
| An address or port | `Security::MayUseAddress`, called by the `Connect`, `SendTo`, `Bind` and `Listen` handlers | `NetClient`, `NetServer` |
| An abstract name | `LocalSockets::Calls::Bind` and `Connect` | `Service` (and uid 0) or `Ipc` |
| Another identity, rights, a view | `Security::Derive`, called by `Spawn`, `SpawnWith` and `Restrict` | D1, D2, D14 |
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
    uint32_t user, group, group_count, groups[4];
    uint64_t rights;
    const View* view;        // null: the whole tree
};
```

- `ProcessRecord` gains `const Credentials* credentials GUARDED_BY(process_lock)` and `uint32_t file_mask`.
- **A syscall takes one snapshot:** the handler copies the pointer and adds a reference under `process_lock`, and drops it when it returns. `Restrict` builds a new object and swaps the pointer; calls already running finish with the old one.
- **`Security::Kernel`** is a static object (uid 0, every right, no view) for the kernel's own file calls (`LoadEtc`, `UseRootEtc`, the test hooks) and for init.
- **`Derive(parent, request)`** is pure and host-tested: it returns a new object or `EPERM`. Rights: `parent.rights & request.rights`, and `EPERM` if the request names a bit the parent lacks. Identity: equal to the parent's unless the parent has `Identity`. View: every new entry must be allowed by the parent's view with at least its access; the new list replaces the old. A plain `Spawn` by a uid other than 0 is `Derive` without `Service` and `Identity` (D14).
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
- **`Attributes`:** `ChangeMode` by the owner or uid 0; the mode is cut to `01777`. `ChangeOwner`: the user only by uid 0; the group by the owner, to a group it is in, or by uid 0.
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
- **A terminal belongs to its session.** `AccessGroup` gives `AnyGroup` only to uid 0. Any other caller outside the terminal's session gets `EIO` for a read, `ReadLine`, a mode change, or a size change through the slave; writing stays allowed. Broker commands read the caller's terminal because they are uid 0.
- **A console is hung up when its leader exits.** `ReleaseSession` raises a generation in the terminal, drops what was typed and wakes its readers. An open file stores the generation it was opened at; an older one fails every call with `EIO`. The kernel's own static console file (`files.cpp:1012`) is exempt; init writes to it.
- **Becoming a controlling terminal** (`AcquireTerminal`) needs a descriptor open for reading and of the current generation, so a write-only or leftover one cannot be put at a new leader's descriptor 0.
- **`TerminalControlHoldSwitch`.** While the caller lives and holds it, `Console::Show` refuses a console whose terminal has a session other than the holder's. Taking it shows the holder's console. A console at its login prompt has none (5.10), so a person can always reach a prompt.
- `FB_ACQUIRE` keeps its rule (a console as controlling terminal, the foreground). The descriptor is the proof of `Seat`.
- `Shutdown` needs `Power` and, as today, a session leader. `Mount`, `Unmount`, remount and `Eject` need `Mount`; a non-root mounter does not exist, since `authd` mounts for users (5.9).
- IP sockets: making one is free. `Connect` and `SendTo` with an address need `NetClient`. `Bind` to a port other than 0 and `Listen` need `NetServer`; `Bind` to port 0 needs either. `Accept`, reads and writes on a socket one holds are free (D3). There is no rule for ports below 1024: a daemon cannot start as uid 0 and drop to its own user (D2), so `_httpd` must be able to bind 80, and the right alone decides who serves.
- `NetworkSettings` with changes needs `NetAdmin`; reading is free.

### 5.6 Signals

`MaySignalLocked(sender, target)`: init never. Otherwise the sender must be uid 0 or have the target's uid, and the target must be the sender itself, a descendant of it (`DescendsFromLocked`, `kernel/process.cpp:662`) or in its process group, or the sender must hold `Signal`. The uid counts for the group too: a child starts in its spawner's group, and the spawner may be `login` or `desktop`. `kill(-1)` reaches exactly the processes this allows; a target that only holds refused ones is `EPERM`. Signals the kernel sends (terminal keys, hang-up, `SIGPIPE`, `SIGCHLD`, the end of a parent) are not checked.

### 5.7 Sockets and passed descriptors

- **Peer credentials are a copy,** taken when `Connect`, `Listen` or `SocketPair` is called, of the caller's process ID, uid, gid, rights and the confined flag (beside the existing `peer_process`, `kernel/ipc/local_socket.cpp:480`, `644`, `650`). They name the process that made the end, not its holder, and stay after a later `Restrict`.
- **What a server may conclude.** Only a connection that came in through a name by `Connect` tells who asks, because the kernel saw that process ask. A later holder of the client's end has it by inheritance and acts in the maker's name, so a program that holds a connection to a server opens it close-on-exec or starts children with `SpawnLimitDescriptors`. The end of a `SocketPair` proves nothing about who holds the other one: it reports the process ID as today (`user/unixtest.cpp:535` checks it), uid and gid `0xFFFFFFFF`, no rights and `CredentialPair`.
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
- **Charge sites.** Each object records the uid it charged and gives back exactly that.

| Resource | Charged at | Amount |
|---|---|---|
| `Processes` | `Spawn`, to the child's user | 1 |
| `UserPages` | Wherever `mapped_page_count` or `object_pages` rises | Pages |
| `KernelBytes` | The process record and each thread's kernel stack; a descriptor table when it grows; an open file; a pipe; an IP socket and its datagram queue; a TCP ring when it grows (`tcp_connection.cpp:67`); a local endpoint and its ring; an object's frame array; a region list when it grows; a mapped region's page tables, as an upper bound (one frame per 2 MiB it touches and three more), so `arch/` does not change | The allocation's size |
| The pools | Where each pool's entry is taken today | 1, or bytes |

- A TCP ring that cannot be charged does not grow: the segment is dropped and the peer sends it again. A connection accepted from the network is charged to the listener's user.

### 5.9 Spawn, and the replacement for setuid

**Inheritance.** `Spawn` shares the parent's `Credentials` (one more reference, or the copy of D14) and copies `file_mask` and the limits. `SpawnWith` calls `Derive` first; on `EPERM` no process exists. Descriptors are inherited as today, or only those below `descriptors` with `SpawnLimitDescriptors`. The child's working directory is the parent's or the one asked for, checked with `Want::Search` as the **child**.

**Why not setuid.** A setuid program runs with more than its caller in a process the caller built: its arguments, environment, working directory, descriptors, signal mask and limits are the attacker's. Each one has been an exploit somewhere, and the fix is always the same list of things the program must clean. Every such program is the administrator's attack surface, and a hostile disk can bring its own. Here a process's identity would also have to change at `Spawn` from a file's bits, the one place D1 and D2 forbid.

**The broker.** `authd` is started by init as uid 0 with every right and binds `feather-auth`; its clients check that the peer is uid 0. A request is one message on a new connection; a connection that sends none in 5 s is closed, and one user has at most 16 open. `authd` takes who asks from `PeerCredentials`, never from the message, and refuses `CredentialConfined` and `CredentialPair`. It raises its `ResourceChildren` to 128.

| Request | Who may | What happens |
|---|---|---|
| `Verify` | uid 0 (`desktop`, `login`) | Checks a password against `shadow` |
| `ChangePassword` | Anyone, for its own uid, with the old password | Writes a new `shadow` beside the old and renames it over (atomic on ext). An open reader gives `EBUSY` (section 2); it tries for 1 s |
| `Run` | A peer with `Elevate` in `admin` (primary or other group), after the password if one is set; a `*` or missing `shadow` line refuses | `SpawnWith` as uid 0 with every right, a session of its own, working directory `/`, a fixed environment, and only the three descriptors the client passed as 0, 1, 2. The command must be an absolute path or a name found in `/bin:/sbin:/system`. The exit status goes back on the connection; `SIGINT` from the client is passed on. When the connection closes, the command is killed, so a full or hung set of commands can be ended by its user. At most 16 of one user run at once |
| `MountRemovable`, `Eject` | A peer holding `Power` | Mounts a removable disk's volume at `/media/<disk name>` with `MountOwner` (the peer's uid) and `MountNoExecute`; ejects it. The name is the kernel's (`sda1`); `/media` is a uid 0 directory of mode `0755` and the point one that `authd` made in it. A label is text to show, never part of a path |

A wrong password doubles a delay from 1 s to 30 s, counted per asking uid and per account: a user's wrong guesses do not slow the lock screen, which asks as uid 0. What `Run` starts was built by `authd`, not by the caller: nothing of the caller reaches it but the command line and a terminal.

### 5.10 The desktop and the services

| Program | Started by | User | Rights | View (from S4) |
|---|---|---|---|---|
| `init`, `authd` | kernel, init | 0 | all | none |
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
- **The compositor as a deputy.** It is uid 0 only to end a client: Force Quit sends `SIGKILL` to `PeerCredentials.process` of that client's own connection, never to a number a client supplied, and never to a peer that is uid 0, `_greeter` or holds `Service`. Process IDs are not reused, so a late kill finds nobody. It has no `NetClient` and no `Identity`. It already owns the screen and the keys, so it is trusted with those regardless.
- **Roles.** A window needs nothing. Layer surfaces, the window list and any later request that sees other clients' pixels or input (screenshots, global shortcuts, the clipboard's history) need `Service` in the peer's credentials. The lock surface needs the uid `_greeter`; the lock and unlock requests need uid 0. This replaces M39 D13's list of process IDs.
- **The name.** `feather-desktop` is reserved for uid 0 (D11), so a client that connects to it reaches the compositor; it need not check. The portal binds a `feather-user-` name.
- **The client library** opens the display socket close-on-exec, so a program an app starts does not speak, or get killed, in its name.
- **Launching.** Only `desktop` starts apps and raises its `ResourceChildren` to 128. Every app leads its own session, so `desktop`'s terminal and group are not its own, with `/dev/null` as 0 to 2, `SpawnLimitDescriptors` and the entry's rights and view. `desktop` listens on `feather-session`. A launch request names an app ID of the registry and passes at most 8 descriptors of documents the asker opened, which become 3 and up; it carries no path, argument, environment or right. `Service` holders may ask, and unconfined peers with the session's uid (Files opening a document).
- **Lock.** `Super+L` makes the compositor tell `desktop`, which sets the locked flag, holds the console switch (5.5) and asks for the lock; the compositor routes all input to the `_greeter` surface. The greeter sends what was typed to `desktop`, which asks `authd` to `Verify` and then unlocks. A greeter or compositor that dies is restarted locked; a greeter that dies five times in 10 s ends the session, so a broken one does not lock the machine up. `Super+L` is the trusted path: the real lock screen always follows it. A full-screen window can imitate it, as it can any prompt.
- **Log out.** `desktop` asks apps to close, then sends `SIGTERM` and `SIGKILL` to its own children of the session. Each takes its whole subtree along, a child that called `setsid` too (section 2). A broker command ends with its client's connection. Then the greeter shows.

- **A path:** at once, for the next call (5.3). **An open descriptor:** never, by a mode or view change; this is Unix's rule and D3's. What ends descriptors: closing, the holder's death, a terminal hang-up, a dead volume after an unplug.
- **A user:** log out, which ends the session's processes and hangs its terminals up. **A right or view:** only by ending the process; there is nothing to take back from a running one, because nothing was ever added.

### 5.12 Accounts that cannot be read, and recovery

- **Read-only root.** Before init starts, `VFS::LoadRootAccounts` reads `passwd`, `group` and `shadow` through the root's driver, past the RAM `/etc` (`UseRootEtc` already removes and adds that mount, `vfs.cpp:471-513`), and puts them in the RAM copy with uid 0 and their modes. If the root has any of the three but one cannot be read, every account is `*`. A password cannot be changed then (`EROFS`).
- **No stored accounts** (a RAM root, as on the laptop; a root that was never set up): init makes the default ones, without a password (Q8).
- **Accounts are created once.** init makes the files only if `/etc/security-version` is missing too. Afterwards a missing or malformed file lets nobody in.
- **`login` never opens a uid 0 shell.** Whatever it cannot read is a refusal with a message and another try: a writer holds the file (`EBUSY`), the pools are full, the disk fails.
- **Recovery** is the word `recovery` on the kernel command line. The kernel starts `init recovery` (`kernel/kernel_runtime.cpp:721-725`), which starts a uid 0 shell on `tty1` and no service.

## 6. Invariants, edge cases, tests

### 6.1 Invariants

**Credentials**
- **I1.** A process's rights are a subset of what its spawner had at the spawn, and only ever lose bits afterwards. The broker starts nothing for a peer that lacks `Elevate`, is confined, or whose `shadow` line is `*` or missing.
- **I2.** A process's view allows nothing its spawner's did not and never changes, and no call makes a name writable that the view gives for reading.
- **I3.** A process's uid, gid and groups never change. They differ from its spawner's only if the spawner held `Identity`. For a uid other than 0, plain `Spawn` passes on neither `Service` nor `Identity`.
- **I4.** A `Credentials` object is never modified after it is published; a syscall uses one object from entry to return.
- **I5.** `Spawn` gives nothing because of a file's owner or mode bits. `04000` and `02000` are never honoured and never written.

**Files**
- **I6.** No `Files::` path call reaches a driver without `Authorized::Enter`, and it acts on the path that was checked, under the same hold of the volume's lock. **Riskiest.**
- **I7.** No driver follows a symbolic link; a physical path that has one when the lock is taken makes the call fail.
- **I8.** The view and search permission are checked on every directory a walk passes through: where it leaves by a link or `..`, or in the final chain. No error tells what is outside the view.
- **I9.** A new node has the creator's uid and gid and `mode & ~file_mask & 0777` from the moment it exists on the volume.
- **I10.** An open file's access never grows, and no call turns a descriptor into a name.
- **I11.** On a squashed volume nothing stored decides access, nothing stored changes, and no link is followed off it. No node of any disk volume opens as a device. `authd` mounts only at `/media/<disk name>`.

**Operations**
- **I12.** Every syscall number has an entry in the dispatch table, and each gated operation of 5.1 has exactly one check.
- **I13.** A signal reaches a process only by the rule of 5.6, across uids only from uid 0; init is never signalled.
- **I14.** `/dev/ttyN`, `/dev/fb0`, `/dev/mouse` and another user's `/dev/pts/N` cannot be opened without the uid or the right. A terminal is read, and its modes changed, only by its session or uid 0; a descriptor from before a console's hang-up does nothing.
- **I15.** Peer credentials describe the process that called `Connect` or `Listen`, at that call; a `SocketPair` end claims no rights and no user. A process ID is never given out twice.
- **I16.** A name starting with `feather-` is bound only by a process holding `Service`, and by uid 0 unless it starts with `feather-user-`.
- **I17.** Another user's `/proc/<pid>/maps` and `view` cannot be read except by uid 0.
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
| `OpenCreate` in a directory without write | `EACCES`; nothing is created |
| `OpenCreate` with `OpenExclusive` on an existing name, a link included | `EEXIST` |
| Third argument of `Open` not 0 and without `ModeGiven`, or with bits above `07777` | `EINVAL` |
| uid 0 follows another user's link in `/tmp`, or opens another user's file there with `OpenCreate` | `EACCES` |
| A link on a squashed volume to `/etc/shadow` or `../x` | `EACCES`; a link to a name beside it works |
| `OpenNoLinks` on a path with a link anywhere | `ELOOP` |
| `Link` of a file a view gives as `r` into a folder it gives as `rw`; `ChangeMode` there | `ENOENT` |
| Remove another user's file from `/tmp`; rename over it | `EPERM` |
| `Link` to a file the caller neither owns nor can read and write | `EPERM` |
| `ChangeMode` by neither owner nor uid 0; on FAT16 or a squashed volume | `EPERM` |
| `ChangeOwner` of the user by the owner; of the group to one the owner is not in | `EPERM` |
| `Spawn` of a file without an execute bit by a user; by anyone from a `noexec` mount | `EACCES` |
| `Spawn` of a file without an execute bit by uid 0 | Tried, as today: `ENOEXEC` if it is not a program |
| `SpawnWith` naming a right the caller lacks, another uid without `Identity`, a view entry outside the caller's, more than 8 groups or 16 entries | `EPERM`; `EPERM`; `EPERM`; `EINVAL`. No process is made |
| `SpawnWith` with a working directory the child may not search | `EACCES`; no process is made |
| `Restrict` with rights the caller lacks | 0; the caller keeps the intersection |
| A thread calls `Restrict` while another is inside a syscall | That call finishes under the old credentials; the next one uses the new |
| `Kill` of another user's process, one of the caller's own group too; of init | `EPERM` |
| `Kill` of an unrelated process of the same user without `Signal` | `EPERM` |
| `Shutdown`, `SetClock`, `Mount`, `Unmount`, `Eject`, changing network settings, without the right | `EPERM` |
| `Open` of `/dev/fb0`, `/dev/mouse` without `Seat`; of `/dev/tty2`, another user's `/dev/pts/N` | `EPERM`; `EACCES` |
| Reading or `tcsetattr` on a same-user pseudo-terminal of another session; any call on a console descriptor after the hang-up | `EIO` |
| A new leader with a write-only or leftover console descriptor at 0 | Starts; gets no controlling terminal |
| `WriteCharacter` without a controlling terminal by a user | `EPERM` |
| `Bind` to `feather-x` without `Service` or uid 0; to `feather-user-x` without `Service`; to another name, or `Connect` to one, without `Ipc` | `EPERM` |
| `Connect` or `SendTo` on an IP socket without `NetClient`; `Bind` to a port or `Listen` without `NetServer` | `EPERM` |
| Reads and writes on an inherited connected socket without `NetClient` | Work (D3) |
| `Spawn` when the user has 128 processes; a pool at its quarter | `EAGAIN`; the pool's own error (`ENOBUFS`, `EMFILE`, `ENOSPC`, `ETOOMANYREFS`) |
| `ResourceChildren` above 16 without `Identity`, above 128 | `EPERM`; `EINVAL` |
| A service line with an unknown right or user | The line is invalid and reported; the service does not start |
| `passwd`, `group` or `shadow` missing, malformed, held by a writer, or unopenable because a pool is full, after the first boot | Nobody logs in; `recovery` is the way back |
| A user in `passwd` without a line in `shadow` | No login (`*`), no `elevate` |
| A home that is missing or refused | The session starts in `/` with a warning |
| A console switch while locked, to a console with a shell; to one with a prompt | Refused; shown |
| `exit` five times in 10 s, `authd` killed five times | Restarted every 10 s |

### 6.3 Tests

**Unit (host),** under `tests/unit/kernel/security/` unless named.

- **T1** `derive_tests.cpp`: 100 000 random `Derive` requests against a set model: rights are subsets, identity changes only with `Identity`, plain `Spawn` drops `Service` and `Identity` for a uid other than 0, every allowed path of the child's view is allowed by the parent's (I1, I2, I3); with threads under ThreadSanitizer, readers of a snapshot while `Restrict` swaps it (I4).
- **T2** `access_tests.cpp`: `MayAccess` for all 512 modes times owner, group member, supplementary member, other and uid 0, times read, write, execute, against a ten-line independent model (pick the class, shift the bits). (D4)
- **T3** `view_tests.cpp`: prefixes at a `/` only (`/home/a` does not allow `/home/ab`), `/` itself, the longest path, access bits, the `Want` table, 50 000 random paths against a model.
- **T4** files tests over a fake driver that records calls: for each function that walks a path, the wants asked, the order of errors, search refused at each depth, across two mounts; the sticky rules; the link and the `OpenCreate` rule in a sticky directory, for uid 0 too; the squashed-link rule; `OpenNoLinks`; the hard-link rule with an `r` and an `rw` entry; for paths that leave the view and come back, the same `ENOENT` and no `ReadLink` outside, whether the outside name is missing, a file, a directory or a link; no driver call other than `StatChain` before a refusal (I2, I6, I8, I11).
- **T5** files tests with the pause hook (`Files::Testing::SetPauseHook`, a new point between the walk and the lock): a second thread swaps a directory of the path for a link out of the view, renames it away, replaces the file. The call fails or acts on a node the caller may use, never on the outside one (I6, I7). Under ThreadSanitizer too.
- **T6** `rights_tests.cpp`: every syscall number has a table entry; with fake handlers, each gated call is refused without its right before the handler runs, and runs with it; ports: `Bind` to 0 needs one of the two rights (I12).
- **T7** `signal_tests.cpp`: `MaySignalLocked` over uid, right, descendant, group, init; a group member and a descendant of another uid are refused (I13).
- **T8** `accounts_tests.cpp`: 200 000 random charges and returns against a model; each limit; the quarter, the three quarters, the sixteenth and the confined half; the page-table bound against the frames `MapObject` takes; the 33rd account; `[concurrency]` under ThreadSanitizer (I18, I19).
- **T9** local socket tests: the peer copy at `Connect` and `Listen` and that it stays after the peer changes its rights; a pair claims nothing; the reserved prefixes by `Service` and uid; `Ipc` (I15, I16).
- **T9b** terminal tests: a reader, a mode change and `ReadLine` from outside the session, by a user and by uid 0; the generation after a leader's exit, with a blocked reader; `AcquireTerminal` with a write-only and a leftover descriptor; the switch hold against consoles with and without a session, and its end with its holder (I14, I21).
- **T9** local socket tests: the peer copy at `Connect`, `Listen` and `SocketPair` and that it stays after the peer changes its rights; the reserved prefix; `Ipc` (I15, I16).
- **T10** procfs tests: owner and mode of every entry; the new `status` lines; `view`; `accounts` (I17).
- **T11** tmpfs and devices tests: owner, group and mode per node, `/tmp` `1777`, the device table of 4.7 (I14).
- **T13** `init_config` tests: the options, every right's name, `login`, `restart=keep` (never disabled), the descriptors of a service with `user=`, each invalid line (4.6).
- **T14** account file tests: parsing `passwd`, `group` and `shadow`, the limits, malformed lines; a service's gid is not `admin`; the hash against the PBKDF2-HMAC-SHA256 vectors of RFC 7914 (section 11) and against Python's `hashlib.pbkdf2_hmac` in the smoke harness. **Oracle: the RFC, Python.**
- **T15** libc tests: the mode encoding of `open` and `mkdir`, `umask`, `getpwnam` and the others, 128 tracked children.
- **T15** libc tests: the mode encoding of `open` and `mkdir`, `umask`, `getpwnam` and the others.

**QEMU (both architectures),** a new mode `SECURITY_TEST` and program `sectest`, which starts its cases as uid 1000 with `SpawnWith`.

- **T16** files: cannot read a `0600` uid 0 file, write `/bin/ls`, add to `/etc/init.d`; can write its home; a new file is `0644` and owned by 1000; after shutdown the host's `debugfs` reads the same uid, gid and mode from the image, and `e2fsck -fn` is clean (I6, I9). **Oracle: e2fsprogs.**
- **T17** operations: each row of 6.2 that names a right, from a process without it, gives its error and changes nothing: init and a uid 0 process are still alive, the mounts, the clock and the link are as before; shutdown is refused also through `setsid` and a session-leader child; `/proc/1/maps` is refused; `kill(0)` from a user child in a uid 0 parent's group leaves the parent alive; `WriteCharacter` from a user without a terminal leaves tty1 as it was (I12, I13, I14, I16, I17).
- **T18** inheritance: three generations, each narrower; each tries plain `Spawn` and `SpawnWith` to get a right or a path back; `/proc/<pid>/status` and `view` of every one show a subset of its parent's. A program started with plain `Spawn` by a user holding `Service` has none (I1, I2, I3).
- **T19** descriptors: an unconfined sender passes a read-only descriptor for a file outside a confined receiver's view: reading works, writing is `EBADF`, the path is `ENOENT`. Two confined processes with different views and an inherited socket pair each try to pass a file of the other's view: neither can open it to send. A child started with `SpawnLimitDescriptors` 3 by a parent holding `/dev/mouse` and a connected socket has descriptors 0 to 2 only (I10).
- **T20** the broker: a relative command is refused; the command prints its environment, working directory and open descriptors, which are `authd`'s fixed ones; a user outside `admin`, a peer restricted to no rights, a confined peer, a pair's end, a `*` account and a wrong password are refused, the last with the delay; `Verify` from a user is refused; wrong guesses by the user leave uid 0's `Verify` undelayed; a `ChangePassword` whose message names another user changes the caller's own, and one under an open reader reports `EBUSY` and keeps the old file; closing the connection kills the command; after 16 hung commands a 17th is refused, and closing them lets one in (I1).
- **T21** races, on 4 CPUs, each loop counting how often it won and lost and failing if either count is 0: a user's thread swaps `/tmp/x` between its own file and a link to `/etc/shadow` while a uid 0 helper opens `/tmp/x`: the helper never reads `shadow`. A confined process's thread swaps a directory inside its view for a link out of it while another thread opens through it: no open returns outside data. A user renames a directory between another process's walk and open: the opener gets a file it may read, or an error. T5's hook is the proof; this one finds what the hook does not (I6, I7).
- **T22** hard links, on ext2: `link` of `/etc/shadow` into the user's home is `EPERM`; of its own file works; a confined process cannot link a name outside its view, nor a readable one into its writable folder (I2).
- **T23** process IDs: 1000 spawns give strictly rising IDs; a kill of an exited ID is `ESRCH`; Force Quit of a client that just exited ends nobody (I15).
- **T24** exhaustion as uid 1000: a tree of spawns stops at 128 with `EAGAIN` and a uid 0 shell still starts programs, as does a login of the same user; the same for local connections, names, pseudo-terminals, `/tmp`, memory objects, 256 object regions per process (page tables) and TCP sockets that never read; with a second user doing the same, uid 0 still opens, binds and maps. After the user's processes are killed, its line in `/proc/accounts` is gone and `MemFree` is back (I18).
- **T25** login: a wrong password is refused, the right one gives a shell whose `id` is the user's, which leads its session, stops a job with Ctrl+Z and can shut down; a program of that session cannot open `/dev/tty2`; `exit` ends a child that called `setsid`. A descriptor of the console passed to another login's process reads nothing and writes nothing after that exit, and a leader started with it at 0 gets no terminal; the next password typed is not read by it. A removed home gives `/`. Five exits in 10 s leave a prompt (I14).
- **T26** a USB stick with an ext4 volume made on the host, labelled `../etc`: a program owned by uid 0 with `04755`, a character device node, a `0600` uid 0 file, links to `/etc/shadow` and `../../etc/shadow`. Mounted through `authd`: at `/media/sda1` and `/etc` is as before, every node is the user's, the program does not run, the node is not a device, neither link is followed, by `elevate cat` neither. Mounted plainly by uid 0: the owners are the stored ones and the program runs as its caller. The same stick with FAT16 (I5, I11). **Oracle: the host's image.**
- **T27** an image from before this design (`/etc` files `0666`), with `/home/x` a hard link to `/bin/ls`, a link in `/bin` to `/home`, a planted `/etc/init.d` file and an extra `0777` directory in `/`: the first boot lists what it would change; after the confirmation `/etc` is `0755`, its files `0644`, uid 0, the account files exist, `/bin/ls` is still uid 0 and the link was not followed; a second boot changes nothing; `debugfs` confirms.
- **T28** the matrix: `security` on both architectures in Debug and x86-64 in Release; every existing case passes with only the changes of 7.2 (I20).
- **T29** accounts, with a password set on the ext4 root: booted read-only, the password is asked for and works; booted with `shadow` made unreadable (a bad extent, by `debugfs`), nobody logs in; with a writer holding `passwd`, with 1024 files open, and with `passwd` removed, `login` refuses and no uid 0 shell appears; with `recovery` there is one; an image without accounts gets the default ones once (I22).
- **T30** the lock, in the compositor's mode: with the lock surface asked for by the shell's uid holding `Service`, by a plain client, and `Unlock` by both and by the greeter: all refused; a console switch to a logged-in tty2 is refused and to tty3's prompt works; killing the greeter and the compositor leaves it locked; keys typed while the compositor is down reach no app by its descriptors, `/dev/tty` or `ReadLine`; `feather-auth` bound by a user with `Service` while `authd` is down is refused (I14, I16, I21).
- **T31** launching: an app's session, group, descriptors 0 to 2 and controlling terminal are not `desktop`'s; `kill(0, SIGKILL)` and `tcsetpgrp` by an app leave the desktop running; 20 apps run at once; a request with a path, from a confined peer or from another uid is refused; Force Quit of a client that inherited another process's socket ends the one that connected and no other (I13, I15).
- **T32** the portal (with S8): a confined app's `notes.txt` linked to `~/.secret`, a directory swapped for a link after the listing, and a suggested save name with `../`: the portal hands over none of them.

**Each invariant's test:** I1: T1, T18, T20. I2: T1, T3, T4, T22. I3: T1, T18. I4: T1. I5: T26. I6: T4, T5, T21. I7: T5, T21. I8: T4. I9: T12, T16. I10: T19. I11: T4, T12, T26. I12: T6, T17. I13: T7, T17, T31. I14: T9b, T11, T17, T25, T30. I15: T9, T23, T31. I16: T9, T17, T30. I17: T10, T17. I18: T8, T24. I19: T8. I20: T28. I21: T9b, T30. I22: T29.

**Mutation checks** (each must fail the named test, then be reverted): `Derive` or-ing rights (T1); the group class falling through to others (T2); a prefix match without the `/` (T3); `Enter` checking before taking the lock, or skipping one directory (T5, T4); the link rule exempting uid 0 (T21); `Link` without the view's write bit (T4); the view tested only after the walk (T4); a table entry set to none (T6); `MaySignalLocked` without the uid test for the group (T7); `AccessGroup` giving `AnyGroup` to all (T9b); no generation in the open file (T25); an uncharge skipped on one path (T8); the peer copy read at `getsockopt` instead of taken at `Connect` (T9); `authd` not asking for `Elevate` (T20); the mount point built from the label (T26); `login` falling back to a shell (T29); `Create` setting the owner in a second step (T12, by a crash image); `Spawn` honouring `04000` (T26).

## 7. Migration

### 7.1 Steps

Each step leaves every existing test passing; the kernel steps end in a full matrix.

| Step | What | Risky | Size |
|---|---|---|---|
| S0 | Conventions, no kernel work: registry with `rights=` and `view=` (parsed, unused), a launch API of app ID and descriptors, dialogs that return a `Document`, apps in their own session on `/dev/null`, the display socket close-on-exec, roles as a question the compositor asks one function | – | S |
| S1a | Credentials on every process, all uid 0 with every right; `Credentials`, `SpawnWith` (identity, rights, descriptors, directory) and `Restrict`; the dispatch table and the gated operations, `WriteCharacter`; `ResourceChildren`; `/proc` fields; libc's getters | The syscall ABI | M |
| S1b | Peer credentials, the reserved names, `Ipc` | – | S |
| S2a | Owners and modes on disk: the core's creation with an owner, the file mask, `ChangeMode`, `ChangeOwner`, `Open`'s mode and `OpenExclusive`, `cp`, the reserved blocks | Filesystem writes | M |
| S2b | Owners and modes elsewhere: tmpfs, devfs, procfs, initramfs, squashed mounts, `noexec`; `chmod`, `chown`, `id` | – | M |
| S3a | Enforcement beside files: signals, devices, terminals and the console hang-up, the switch hold, IP rights; `SECURITY_TEST` begins | Terminals, lifetimes | M |
| S3b | Enforcement of files: `Authorized`, `StatChain`, the sticky, link and hard-link rules, `OpenNoLinks`, the execute bit, `Access`; the rest of `SECURITY_TEST` | Every path call | L |
| S6a | The account files, `passwd`, `authd` and `elevate`, init's options, `LoadRootAccounts`, `recovery` | The broker, boot | M |
| S6b | `login` and the `login` policy, the daemons' own users, the migration of 7.3, the test disk's `/etc` and `/home/feather` | – | M |
| S7 | The desktop's wiring (5.10): roles, Force Quit by peer credentials, `desktop` as the launcher, the lock and the switch hold, the greeter through `desktop` | The compositor as a deputy | M |
| S5 | Accounts, the per-user limits, page tables | Charges on every allocation path | M–L |
| S4 | Views, init's `view=`, the daemons' and the compositor's views, the confined half of 5.8 | The syscall ABI | M |
| S8 | The portal, and the first confined apps | – | M–L |

Until S6 nothing runs as anyone but uid 0 outside `sectest`, which is why S3b can land in one piece.

### 7.2 What changes in existing tests

- **Two patterns:** `tools/smoke/cases/shell/ext2.py:97` and `ext4.py:55` expect a file FeatherOS made to be `-rw-rw-rw-`; with the file mask it is `-rw-r--r--`. New directories are `0755`.
- **`cp` creates its target with the source's mode.** It asks for `0644` today (`user/file_copy.cpp:39`), which nothing honours. The tests that copy a program and run it (`tools/smoke/cases/shell/limits.py:12-16`, `root_programs.py:22-25`) run as uid 0 and pass either way (D4); a user's copy of a program runs only with this change.
- **`docs/posix.md`:** the lines on `mkdir` ignoring its mode, `O_EXCL`, `access`, `chmod`, `getuid`, `reboot` (the right beside the session leader) and `SO_PEERCRED` ("0").
- **`hardening`** gains the negative checks of T17 that need no second user. **`power`**, **`ipc`**, **`compositor`** run as uid 0 and are unchanged.
- **The matrix** gains three `security` cases. **`create_test_disk.py`** already sets `0755` on programs and `0644` on files (lines 70, 322-343); it gains the account files and a home.
- **To verify in S2:** that every program staged into the initramfs has the owner's execute bit in the archive `build.sh:372` makes; whether a shell test pins `/system`'s `-r--r--r--` for a program (it becomes `-r-xr-xr-x`); whether any case starts a program from a FAT16 volume (it still runs: 4.7).

### 7.3 Existing disks

- Files FeatherOS created so far are uid 0 and `0666`, directories `0777`. That includes the `/etc` files copied from the initramfs at first boot. Nothing breaks, but they stay world-writable.
- **At boot, S6b's init** does once, recorded last in `/etc/security-version`, so a boot that stops half-way does it again: `/` and its directories but `/home`, `/tmp` and `/media`, and everything in `/bin`, `/sbin` and `/etc`, to uid 0 with group and other write removed; `passwd`, `group`, `shadow` and `/home/feather` (owned by 1000) if missing. `/home`'s old contents are given to `feather` (Q5).
- **It gives nothing away that is not the user's.** It works with `lstat` and `lchown` and never follows a link. A file with more than one link outside `/bin`, `/sbin` and `/etc` is left uid 0's and listed: before this design any program could link `/bin/ls` into `/home`. The files in `/etc/init.d` and `/etc/init.disabled` are listed by name, since any program could have put one there.
- Programs in `/bin` built before S1a keep working: they pass 0 in the new arguments and never ask who they are.
- A FAT16 root is squashed to uid 0: readable and runnable by all, writable by uid 0 only. Users on it have no writable home, so a session there starts in `/home` read-only; accounts stored on it are readable by all (`shadow` too, `0644`), so it holds none and the default accounts apply (Q8). The RAM root gets its homes from init.
- Volumes made by another system keep their owners. A root volume is not squashed, so a disk from a Linux machine shows that machine's uids, and a file of its uid 1000 is `feather`'s.

### 7.4 When, against the milestones

| By | Steps | Why then |
|---|---|---|
| M41 A5d and A5e, M42 A1 (next) | S0 | The launch call, the dialog result and the registry format are in every app afterwards |
| M42 A2 | S1a, S1b | Roles and Force Quit by kernel-attested credentials; M40 A1e already stands on `SO_PEERCRED` |
| M43 A1 | S2a, S2b, S3a, S3b, S6a | A1 then writes `shadow` in its final format |
| M43 A2 | S6b (daemons without views) | A2's `login` is S6b's, written once. Without S1 to S3 and S6, M43 ships the password that "guards the keyboard, not the files" |
| M43 A3 and A4 | S7 | The lock role by uid; `desktop` as launcher |
| M44 | S5 | Task Manager's per-user numbers; S3a's pseudo-terminal rules serve Terminal, S2 Files and Settings |
| After M44, before the first app that opens other people's files | S4, S8 | Nothing in M42 to M45 needs them; S0 has made the apps ready |

### 7.5 What builds on it

**A firewall with per-program rules.** Every address already passes one function (`MayUseAddress`) with the caller's credentials, and a confined app's registry entry is where "may reach the network" lives. Rules per program need a stable name for a program, which the app's ID given by the launcher (a field in the credentials) would be, and a table consulted in that one function for outgoing calls and in `Accept` for incoming ones. Packet filtering below sockets is a different piece of work.

**Disk encryption.** It answers the attacker this design leaves out: someone with the disk. A block layer between `Storage::Disk` and the filesystem core that encrypts sectors, with the volume key wrapped by a key derived from the login password using the PBKDF2 that S6 brings; the greeter or a boot prompt would unlock it through `authd`. The root volume is the hard part, since the kernel mounts it before any program runs.

**Signed packages.** With `/bin`, `/sbin` and `/system/apps` writable only by uid 0, installing is already an administrator's act; a signature says whose program it is before `authd` copies it there, and gives the registry entry's `rights=` and `view=` an author to blame. It needs a signature scheme written here (Ed25519 is the small one), a key store under `/etc` and a package format. Checking signatures at every `Spawn` is a further step and needs the kernel to hash files.

## 8. Accepted limits and residual risks

- **The kernel is the trusted base and has not had its security review.** Every guarantee here is as good as the syscall layer's memory safety. S1 of `docs/plans/review-fixes.md` should run, at least over the syscall handlers and `Files`, before a second real user depends on this.
- **uid 0 is everything.** A uid 0 process without a view can replace any program, so its rights are a formality. Only the services with views are meaningfully confined uid 0 code.
- **With no password set, `elevate` asks nothing:** any unconfined program the user runs is then the administrator, as today. Programs without `Elevate`, confined apps and the network daemons are still held. The protection against the user's own programs starts when a password is set.
- **With a password, a hostile program in the user's session can still wait for it:** draw a false prompt or a false lock screen, or read the terminal the user types `elevate` on (a pty master's holder sees its slave). There is no trusted path for `elevate`; for the lock it is `Super+L`. A full-screen program on a console can imitate `login` too; switching consoles reaches the real one.
- **Programs of one user are not protected from each other** unless confined: same-uid programs read each other's files, end each other with `Signal`, write on each other's terminals, and, since they may open a pty by name before its shell does, can take it first.
- **Whoever may read a file can keep it from being changed** (open files are locks, section 2): a user holding `/etc/passwd` open stops its edits until it exits. Accepted unless Q10 says otherwise.
- **A view follows names, not nodes** (5.4), and does not cover descriptors a process already holds.
- **Search permission is checked from the root on every call,** so path calls cost a walk per call (one, with `StatChain`), and `ReadDirectory` by index pays it per entry. No cache is designed; if listings get slow, one keyed by volume and directory node, emptied on any attribute change, is the fix.
- **Memory objects are writable by every holder.** A process that shares one with a less trusted peer must expect it to change, as the compositor already does. An object is sized once, so it cannot shrink under a holder.
- **Limits are constants.** No per-user settings, no disk quotas (a user can fill a volume up to root's reserve), no CPU limits, and 32 users with live processes at most. uid 0 has no limits; `Sync` is free to everyone.
- **Kernel memory is counted where it is listed** (5.8). Path buffers during a call, the page cache (bounded on its own) and anything a later feature adds without a charge are not.
- **A file's mode at open is its mode for ever** for that descriptor; a password file left open by a process that then drops to a user stays readable through it.
- **Removable volumes are all-or-nothing:** one user owns everything on them, and programs do not run from them unless uid 0 mounts them so. A fixed volume of another system is trusted with its owners. FAT16 as the root holds nobody's files privately.
- **`/dev/mouse` gives every opener all events:** a console session's program sees the desktop's pointer, not its keys.
- **Abstract names outside `feather-` are first come, first served** among programs with `Ipc`, and so is every free port among programs with `NetServer`, port 80 included: a user's program can take a daemon's port while the daemon is down.
- **`/proc/<pid>/status` and the process list are visible to everyone:** names, sizes and users of all processes, never arguments (Q7).
- **A stored password protects the running system.** A machine that boots another root, or a RAM root, has other accounts (Q8).
- **Not protected against at all:** physical access to the disk or the boot loader, hostile firmware or devices, side and covert channels, denial of service by CPU use, bugs in the filesystem core triggered by a crafted volume, and an administrator's mistakes.

## Questions for the owner

Before any step: **2** (6 and the dialog half of 3 are answered). Before the step named: 1 and 8 (S6a), 4 (S2b), 5 (S6b), 9 (S7). Can wait: 7, 10, the rest of 3.

1. **When do interactive sessions stop being uid 0, and who is the first user?** Recommended: tests and the default `init.conf` stay uid 0 (D13); the interactive desktop build (M43 A4) logs `feather` (uid 1000, in `admin`) in, automatically once per boot while no password is set, and `elevate` asks nothing then. *You would notice:* typing `elevate` before `mount`, `net`, `date -s` and edits under `/etc`. Automatic login with a free `elevate` means any unconfined program can still become uid 0; that ends when you set a password. *Cost of staying uid 0 until then:* everything written meanwhile is uid 0's and must be handed over, and bugs in the user path show up late.
2. **No setuid, a broker instead (D5), and what may it start?** Recommended: yes, and anything, a uid 0 shell included, for members of `admin` whose process holds `Elevate`. *Cost:* ported Unix programs that rely on setuid bits or call `setuid()` do not work as they are; `su` and `sudo` are `elevate`. *Cost of a fixed list of commands:* a policy file to keep, and you would often meet its edge. *Cost of setuid instead:* the cleaning rules in libc and `Spawn`, a `nosuid` mount option, and each such program audited.
3. **Which bundled apps are confined, and from when? And do dialogs return a descriptor from the start?** **The dialog half (owner, 2026-11-30): a `Document` object that hides what is behind it.** The rest is open. Recommended: Confinement after M44 with S4 and S8: Notes, Calculator, the games and `elements`; Terminal, Files, Settings and Task Manager not, since they act for the user. *You would notice:* nothing until then, and then only that Notes opens files through the dialog alone. *Cost of earlier confinement:* S4 and the portal before Notes, about two M steps inside M44. *Cost of never:* goal 2 is met only for daemons.
4. **Removable volumes: owned by whoever is at the machine, programs do not run (D9)? Do programs run from other FAT16 volumes?** Recommended: yes; and yes, as today. *You would notice:* a program on a USB stick needs `elevate mount` without `noexec`; Unix permissions on an ext stick are ignored unless mounted plainly. *Cost of `noexec` on all FAT16:* a FAT16 root cannot run its own programs.
5. **Tighten existing disks at the first boot of S6b (7.3)?** Recommended: yes, once, but list first: the boot prints what it will change and what it leaves (hard-linked files, the `init.d` files it found) and applies it after a key, or at the next boot. *Cost of doing it silently:* a planted service or a lost permission goes by unseen. *Cost of no:* old disks keep a world-writable `/etc/init.d`, and S6b's `login` on them protects nothing.
6. **Land S1 to S3 and S6 before M43?** **Yes (owner, 2026-11-30).** Recommended: yes; they are one L, six M and one S of kernel and libc work with no visible feature, and M43's password then protects files. S5 is not needed for M43. *Cost of M43 first:* `login`, the hash file and the greeter are written against "one user, nothing enforced" and partly rewritten; the lock stays what D4 calls it.
7. **What may every unconfined app do without asking?** Recommended: see every process's name, size and user (`ps`, Task Manager), end your other programs, and shut the machine down (`power`). *You would notice:* a misbehaving app can power off without a confirmation; the Feather menu's question is only the shell's. *Cost of taking `power` from apps:* `shutdown` typed in Terminal needs `elevate`. *Cost of hiding processes:* a per-entry check in `/proc`'s listing and an emptier Task Manager.
8. **What happens where no password can be stored or read, and who may recover?** Recommended: a RAM or FAT16 root (the laptop's normal boot) has the default accounts and no password, and Settings says so; a root whose accounts cannot be read lets nobody in; recovery is the `recovery` word, and Limine's editor is off in an image with a password meant to hold, on in development images. *You would notice:* a damaged account file means booting with `recovery`, which needs the editor or a second boot entry. *Cost of the fail-open uid 0 shell instead:* anyone who can fill a table or cut the power gets it. *Cost of leaving the editor on:* whoever reaches the boot menu (its `timeout` is 0 today; whether a key still opens it was not tried) is uid 0.
9. **Text consoles while the desktop is locked?** Recommended: only those at a `login` prompt can be shown. *You would notice:* a shell left open on tty2 is out of reach until you unlock. *Cost of refusing every switch:* a broken greeter strands you (it ends the session after five deaths). *Cost of leaving them as they are:* `Alt+F2` to a shell left open passes the lock, which M43's completion line forbids.
10. **Keep open files as locks between users?** Recommended: accept for now and revisit when there is a second real user. *You would notice:* an edit of `/etc/passwd` refused while a program holds it open. *Cost of Unix's rule instead:* handles that cache size and position must be shared or revalidated, in every driver: a milestone of its own.
