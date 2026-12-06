# Security S3a-2: devices and terminals (design)

Step S3a-2 of `docs/plans/rights.md`; `docs/design/security.md` (4.6, 5.5, D3, I14, I24) is the parent. Lines checked at `dd7b64d`, M38 merged. Kernel paths are below `src/kernel/`. Written by an Opus design pass; the open questions at the end are the owner's.

## 1. What is settled

**1. Which descriptors the hang-up spares.** An open file of a console is stamped with the console's generation when it is opened. It is exempt (stamp `Exempt`) in two cases:
- It is the kernel's static console file (`files.cpp:118-120`; the plan's `:1012` is stale). Init and every respawn service without `user=` write through it.
- It was opened without `OpenRead` by a caller whose **real** uid is 0, through `/dev/ttyN` or `/dev/tty`.

The second case is 4.6's service. Init opens the console for writing only, in the file actions it runs before the spawn (`libc/spawn.cpp:258-267`), so init is the opener. `dhcp` with `user=_dhcp` keeps writing after tty1's shell exits and `restart.py` restarts it.

Nothing readable is exempt except the static console, so I14's goal holds: a leftover descriptor of a logged-out session can neither read the next password nor write to the next session. That descriptor is read-write, because init opened it read-write for `login`. A user cannot get an exempt file except from a real uid 0 process that hands one on (D3). Users cannot open `ttyN`. A user's `/dev/tty` opens are stamped. A setuid program has a real uid other than 0, so its opens are stamped too (I24).

Rejected alternatives:
- "All write-only descriptors": a logged-out user's job could print a false prompt over the next login. T25 says the leftover "writes nothing".
- "Opened by init only": too narrow. An administrator's `cmd > /dev/tty1 &` is the administrator's choice, as for the static file.

**2. Consoles only.** Pseudo-terminal files are stamped `Exempt`. A pty ends when its master closes (`HangUp`, which is permanent). Its sessions are kept apart by 1.3. 5.5 and I14 ask for consoles only. Owner question 2.

**3. The session rule needs the real uid.** `Caller` gains `real_root`. `AccessGroup` returns:
- the caller's own group, when the terminal belongs to the caller's session;
- `AnyGroup`, when the caller's real uid is 0;
- otherwise `Outsider`.

These calls give `EIO` to an `Outsider`: read, `HasInput` (poll says readable, so the read fails at once), mode change, change of the foreground group, and a size change through the slave. `tcgetattr` and writes stay allowed. `Outsider` is tested before `CheckBackgroundAccess`, so an outsider is never sent `SIGTTIN` or `SIGTTOU`.

**4. The hang-up.** `Terminal::Release(session)` already runs inside `ReleaseSession` under `process_lock` (`process.cpp:1002-1019`). When the session matches, it now does three things in one `lock` hold:
- raises `generation`;
- drops the queue and the kept canonical line;
- wakes `readers` and `room`.

`ReleaseSession` then calls `Poll::Notify` after it drops `process_lock`. `Reset` raises the generation too and never sets it back.

**5. The check sits in the terminal, under its lock.** `FindTerminal` hands out the file's stamp. Every terminal operation compares the stamp under `Terminal::lock`, in the same hold in which it takes bytes, changes the mode or the group, or acquires the terminal. So a raise between `FindTerminal` and the call is seen, and a blocked reader that wakes fails with `EIO`. A write is checked once per chunk (`FileChunkSize`). A chunk that passed the check before the raise may still finish; the next chunk fails.

**6. `/dev/tty` stamps what the caller saw.** `ControllingTerminal` returns the terminal and its generation from one `process_lock` hold. This closes a race:
- A process of the old session reads `process->terminal`.
- The leader exits and the generation is raised.
- The process then opens `/dev/tty` and would get a current stamp.

With the generation read earlier, the stamp is already old and the descriptor fails.

**7. The raise comes before init can see the exit.** `ReleaseSession` (`process.cpp:4288`) runs before `SIGCHLD`, and before the function returns and the task ends. `Wait` (`:1514`) waits for the task to end. So the console that init opens again is already at the new generation. A comment pins this order (K3).

## 2. Signatures

```cpp
// terminal/terminal.h
constexpr uint64_t Outsider = UINT64_MAX - 1;   // AccessGroup: not the session, real uid not 0
constexpr uint64_t Exempt = 0;                  // a stamp no hang-up ends; generations start at 1
struct Caller { uint64_t session; uint64_t group; bool real_root; };
struct Access {                                  // implicit from a group: existing tests unchanged
    constexpr Access(uint64_t group, uint64_t generation = Exempt);
    uint64_t group; uint64_t generation; };
uint64_t AccessGroup(const Caller& caller);
uint64_t Generation();
uint64_t Read(const Access& access, char* buffer, size_t capacity);      // EIO: Outsider or old
uint64_t ReadLine(const Access& access, const char* prompt, char* buffer, size_t capacity);
bool HasInput(const Access& access);
uint64_t Write(const char* text, size_t length, uint64_t generation = Exempt);
// Also EIO when the stamp is old: SetSettings, SetSize through a slave, ChangeForegroundGroup
// (each takes a generation argument).
bool Acquire(uint64_t session, uint64_t group, uint64_t generation, bool readable);
void Release(uint64_t session);   // when matched: raise, drop input, wake (1.4)
uint64_t generation GUARDED_BY(lock) = 1;

// filesystem/devices.h
bool IsConsole(const Terminals::Terminal* terminal);   // one of SetConsoles' terminals
uint32_t SlaveOwner(uint32_t number);                  // the uid SetSlaveOwner stored

// files.h
struct Controlling { Terminals::Terminal* terminal = nullptr; uint64_t generation = Exempt; };
struct TerminalUse { Terminals::Terminal* terminal; uint64_t generation; bool readable; };
uint64_t Open(Table*, const char* path, uint64_t flags, const Controlling& = {},
              const Caller& = KernelCaller, uint64_t mode = 0);
uint64_t FindTerminal(Table*, uint64_t descriptor, TerminalUse* use);
uint64_t FindTerminal(Table*, uint64_t descriptor, TerminalUse* use, FileHold* hold);
uint64_t FindTerminal(Table*, uint64_t descriptor, Terminals::Terminal**);  // kept: tests
// OpenFile gains: uint64_t generation; set before publishing, never changed

// process.cpp
Terminals::Caller CallerOf(const ProcessRecord&, const Security::Credentials&);
Files::Controlling ControllingTerminal(const ProcessRecord&);   // one process_lock hold
void AcquireTerminal(ProcessRecord*, uint64_t descriptor);      // Acquire(.., use.generation, use.readable)
```

The host tests' `Files::Open` calls keep compiling: `{}` is the old `nullptr`. Where a `Terminal*` is given, `Open` stamps the terminal's present generation.

**`OpenDeviceLocked`** checks in this order, before anything is added to the table:

| Device | Rule | Error |
|---|---|---|
| `null` `zero` `random` `ptmx` | Anyone | – |
| `tty` | The caller's controlling terminal, as today | `ENXIO` |
| `ttyN` | Effective uid 0 (its mode `0600`) | `EACCES` |
| `pts/N` | Effective uid equal to `SlaveOwner(N)`, or effective uid 0 | `EACCES` |
| `fb0`, `mouse` | `Security::Has(credentials, RightSeat)`, so also a uid 0 without `Seat` | `EPERM` |

The stamp is set like this:
- A console (by `IsConsole`) gets `Exempt` if it is opened without `OpenRead` and `credentials.real_user == 0`.
- Any other console open gets `Generation()`, or `Controlling::generation` for `tty`.
- Every other terminal file gets `Exempt`.

## 3. Lock order

No new lock. `generation` is guarded by `Terminal::lock`. It is raised only inside `Release` and `Reset`; `Release` runs with `process_lock` held.

Order: `table_lock`, then `process_lock`, then `Terminal::lock` (a leaf spinlock).
- `OpenDeviceLocked` reads `Generation()` under `table_lock`. This nesting is new: no code holding `Terminal::lock` takes `table_lock`, and the terminal calls its hooks only after it unlocks.
- `AcquireTerminal` and `ReleaseSession` take `Terminal::lock` under `process_lock`, as today.
- `FindTerminal` drops `table_lock` before the call that checks the stamp.
- `Poll::Notify`, the device's `write` (display lock) and the memory lock are never taken under `Terminal::lock`.

## 4. Invariants

- **I14, I24** (security.md). I14 changes to: "...a descriptor from before a console's hang-up does nothing, except one opened for writing only by a real uid 0".
- **K1.** A terminal call on an open file whose stamp is neither `Exempt` nor the terminal's present generation returns `EIO`. The call reads and changes nothing; a write that passed the check before the raise may finish its current chunk (1.5).
- **K2.** `Exempt` console files are the static console file and write-only opens by a real uid 0. No readable one exists besides the static console file.
- **K3.** The generation is raised, and the input dropped, before the leader's exit is visible to `Wait` or `SIGCHLD`.
- **K4.** A terminal becomes a controlling terminal only through a readable descriptor with a present stamp.
- **K5.** An `Outsider` gets `EIO` for every call in 1.3, and its call leaves the queue as it was.
- **K6.** A terminal's generation only grows.

## 5. Edge cases

| Case | Result |
|---|---|
| `dhcp` (`user=`, write-only tty1 from init) after tty1's shell exits | Its writes still print |
| A job of a logged-out session: read, write, `tcsetattr`, `TIOCGWINSZ` on its console descriptor | `EIO` each; `close`, `dup` and `fstat` work |
| The same descriptor duplicated or passed after the exit | `EIO` (one open file, one stamp) |
| `poll` on an old descriptor | Readable, writable and hang-up, as for `HungUp` |
| A blocked `read` or `ReadLine` when the leader exits | Returns `EIO`; the typed input is gone |
| A new leader with a write-only, old or exempt descriptor at 0 | Starts; gets no controlling terminal |
| `/dev/tty` opened while the leader exits | Old stamp; `EIO` from the next call |
| An outsider with real uid 1000 (also with effective uid 0) reads another session's pty or console | `EIO`; nothing is taken from the queue |
| The same as real uid 0 | Works (`AnyGroup`) |
| An outsider writes; an outsider calls `tcgetattr` | Works |
| `open /dev/tty2` as 1000; another user's `pts/N`; `fb0` or `mouse` without `Seat` | `EACCES`; `EACCES`; `EPERM` |
| uid 0 restricted without `Seat` opens `fb0` | `EPERM` |
| `/dev/tty` with no controlling terminal | `ENXIO` |
| A console leader exits while nobody holds a descriptor | Raise only; nothing else happens |
| A pty's leader exits | No raise affects its files (`Exempt`); its master close ends them |
| A spawn of a leader fails after `AcquireTerminal` (`process.cpp:4958`) | Raise; the next try opens again |
| An `fb0` already acquired by the old session | Unchanged until it is closed (S3a-4, T30) |

## 6. Tests

**T9b, `tests/unit/kernel/terminal/terminal_tests.cpp`**
1. `AccessGroup`: an in-session caller gets its group, a real-root outsider `AnyGroup`, and both an outsider with session 0 and one with another session get `Outsider`. With `Outsider`, `Read`, `ReadLine`, `HasInput`, `SetSettings`, `ChangeForegroundGroup` and `SetSize` fail or are false, and the session's reader still gets every byte. `Write` works. K5, I14, I24.
2. Hang-up: `Acquire(s, g, 1, true)`, queue input and a kept line, then `Release(s)`. `Generation()` is 2; `Read({g,1})` and `Write(.., 1)` are `EIO`; `Write(.., Exempt)` prints; `Read({g,2})` finds nothing. Also `Acquire` with stamp 1 is false, with 2 and `readable == false` is false, and with 2 and true works. `Release` of another session raises nothing. K1, K4, K6.
3. A thread blocked in `Read({g,1})`, and one in `ReadLine`: `Release` from a second thread makes both return `EIO` within 1 s. Run under TSan. K1.

**T9b and T11, `tests/unit/kernel/filesystem/virtual_files_tests.cpp`**
4. 2.'s device table as uid 1000 with and without `Seat`, as uid 0, and as uid 0 without `Seat`. On a refusal the table, the pair count and the slave owner are unchanged. I14.
5. Stamps: a read-write `tty1` gives the current generation; after `Release` `FindTerminal` still returns the old one; `dup` and `Inherit` share it. (`no generation in the open file`.) K1.
6. Exemptions: `OpenConsole` gives `Exempt`; a write-only open by real 0 gives `Exempt`. Stamped: write-only by real 1000 through `/dev/tty`, write-only by effective 0 with real 1000, and read-write by real 0. A pty slave gives `Exempt`. K2.
7. `/dev/tty` with `Controlling{terminal, 1}` after the raise to 2: stamp 1, `EIO`. K1.
8. `AcquireTerminal`'s inputs: `FindTerminal` reports `readable` false for a write-only descriptor. K4.

**Smoke.** `SHELL` (`restart.py`: the restarted shell reads input, so init's new open is current; K3); `GRAPHICS INPUT COMPOSITOR` (`fb0` and `mouse` as uid 0 with `Seat`). 4.6's `dhcp` with `user=` is checked at the end-to-end level by S6a-2's smoke, and its rule here by test 6.

**By invariant:** I14: 1, 2, 4. I24: 1, 6. K1: 2, 3, 5, 7. K2: 6. K3: smoke `SHELL`. K4: 2, 8. K5: 1. K6: 2.

**Mutations** (each fails the named test and is then reverted):
- `AccessGroup` gives `AnyGroup` to all (1).
- No generation in the open file: `FindTerminal` returns `Generation()` (5).
- The exemption tests the effective uid (6).
- The exemption ignores `OpenRead` (6).
- The raise keeps the queue (2).
- The raise wakes no reader (3).
- `Acquire` ignores the stamp, or ignores `readable` (2).
- `/dev/tty` is stamped at the open instead of from the snapshot (7).
- The `pts` owner is not tested (4).
- `Seat` is tested by uid instead of by right (4).

## 7. Where security.md and the plan are wrong about the code

- **5.5, plan S3a-2:** the static console file is at `files.cpp:118-120`, not `:1012`. The plan's statement that "only init's static console file is exempt" is replaced by 1.1.
- **I14:** add 1.1's exception. T25's "writes nothing" holds, since `login`'s descriptors are read-write.
- **5.5 "an older one fails every call":** pty files are not stamped (1.2).
- **Plan files:** `filesystem/devices.*` (not `devices.*`), and `tests/unit/kernel/filesystem/virtual_files_tests.cpp` beside the two terminal tests.
- **S6a-2:** `login`'s own descriptors die with its user's shell, so `login` must exit then and be restarted (`restart=keep`). It must not prompt again on those descriptors.

## Owner decisions (2026-12-04)

1. Exemption: write-only by a real uid 0 (as recommended).
2. Ptys: **left unstamped** (as recommended; reconfirmed 2026-12-04 after the owner first chose stamping on a wrong claim that Linux hangs up ptys at leader exit; Linux ends pty slaves at master close). Section 1.2 stands.
3. A uid 0 without `Seat` is refused `fb0` and `mouse` (as recommended).

## Questions for the owner (answered above)

1. **The exemption:** write-only and opened by a real uid 0 (recommended), or opened by init only? With "init only", an administrator's `> /dev/tty1 &` also falls silent at logout.
2. **Ptys:** leave their files unstamped (recommended, since a master close already ends them), or stamp them too, as Linux's hang-up does? Stamping would end a terminal app's own slave descriptor when the shell in it exits.
3. **A uid 0 without `Seat`** (restricted by `Restrict`) is refused `fb0` and `mouse` (recommended, since D13 says a right decides). Or let uid 0 always pass?
