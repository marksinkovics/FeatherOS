# M44: core apps

Branches cut from `feat/gui` once M43 is merged, one per lane: `feat/apps-terminal` (A), `feat/apps-files` (B), `feat/apps-settings` (C), `feat/apps-tasks` (D and E), `feat/apps-games` (F), after `feat/apps-base` (S) is merged; the kernel and pure tasks (D1, B0, A1a to A1c, C2a, B1a, B1b, C1b, D2a, E1a) may start before, on `feat/gui` as it is. Requirements: `docs/roadmap.md` milestone 44 and M44 in `docs/plans/gui-plan.md`. Design: `docs/design/M44.md`: decisions D1-D40, "What makes this harder", the design by topic in section 1 (launches, notes and the clipboard 1.1, the VT core 1.2, Terminal 1.3, the directory cursor 1.4, Files 1.5, Settings with `init`'s control and `sysconf` 1.6, counters and Task Manager 1.7, Notes, Calculator and games 1.8, differences 1.9, bounds 1.10, numbers 1.11), files per step in section 2, invariants I1-I28 in section 3, edge cases in section 4, the step table with what each needs of M42, M43 and the rights lane in section 5, tests T1-T30 and T41-T50 and the mutation checks in section 6, the matrix in section 7, what hostile programs can do in section 8, measurements in section 9, other lanes in section 10, the owner's questions in section 11. The prototype's script (`docs/design/gui/prototype.html`: `renderFiles`, `renderTerm`, `renderNotes`, `renderCalc`, `SET`, `STATIC`, `renderSettings`, `renderTasks`) is the reference for what each app shows.

The full matrix runs after S3, after A1b, after B0, after C2a, after D1 and at the end; a lane's matrix runs at night (`docs/plans/gui-status.md`). Otherwise a task is verified by its unit tests, `quality.sh check` with both architectures built, and its smoke modes on both architectures.

**Rules for every task:**
- First bring `feat/gui` in and check the real names of what the step uses: M42 A1d2 to A10, M43 and rights S2b to S7 were designs when this was written. A "to verify" of the design is done before the code that stands on it.
- An app is a pure model in `src/user/apps/<app>/` (no toolkit, system header or clock; time and files are arguments), a view, and a program made with the `add-program` skill. Integers only in pixel paths. No external code.
- Bytes from a pseudo-terminal, names from a disk, text of `/proc`, of `init` and of another process are untrusted: nothing of them is a size, index or count before it is checked, every list has its bound of design 1.10, and the bound has a test. Text of others is a `Text::Foreign` until it is drawn.
- `Vt::` allocates nothing and calls nothing but its `Host`; the kernel's console gains no allocation and no lock (I10).
- No loop of an app, of `init` or of the compositor waits on another process: descriptors are non-blocking, work is cut into steps (I8, I15, I18).
- Files unlinks only in `Operations::DeleteNow` and through `trash empty` (I12). Notes saves only through `Document::Save` (I25).
- A password is held in one fixed buffer, wiped with `Auth::Wipe` after its one write, and never logged, formatted, passed as an argument or put in the environment (I17).
- A row that cannot work is disabled with its sentence from the pane table; no control pretends (I20).
- The numbers of design 1.11 are fixed in S1 and `Version` is raised once, there. A lane adds its handler in a file of its own, not a second copy of a number.
- A number or text from the prototype is cited by its function in the test that pins it. A deviation that design 1.9 does not list is a question, not a decision.
- QEMU cases act and wait by `uitest`, not by coordinates. A changed sheet is looked at before its checksum is re-pinned.
- Never `pkill` or `killall`; a process is stopped by its ID.
- Each mutation is run, must fail the named test, and is reverted.

## Models

| Task | Worker | Design |
| --- | --- | --- |
| A1b, B0, C2a, S1 (risky: a parser on untrusted bytes in the kernel's console, the syscall ABI across every driver, PID 1, roles and descriptors in flight) | `sonnet`, `effort: "high"`, `opus` reviewer | 1.1, 1.2, 1.4, 1.6 cover them; the Opus design pass is this design. On a second failed fix round, retry on `opus` |
| A1a, A2b, B1b, C1a, C1e, C2b, C2e, D1, D2c, F1a, S2 (risky: the console, process lifetimes, file system writes, roles, the lock, passwords, kernel hot paths, signals, what is on the screen) | `sonnet`, `effort: "high"`, `sonnet` reviewer | 1.1 to 1.8. On a second failed fix round, retry on `opus` |
| A1c, A2a, A2c, B1a, B1c, B1d, C1b, C1c, C1d, C2c, C2d, D2a, D2b, E1a, E1b, F1b | `sonnet`, `effort: "high"` | On a second failed fix round, retry on `opus` |
| S3, E1c, F1c, G1 | `sonnet`, default effort | — |

## Before the start

- The owner answers design section 11 (thirteen questions). Question 1 decides whether S2 exists; 2 changes A2b and A2c; 3 the rows of C1d to C2e; 5 the size of B1b and B1c; 7 whether a Display task is added after C2c (and M46 Part A before it); 8 changes D2c; 12 one line per app.
- The rights lane agrees to design section 10's asks: `sudo -S` and `passwd -S` read one line from a pipe and answer by exit status (S6c), the name `feather-init` reserved, 128 children for `desktop` (S7-2).
- Merged before the step that needs them (design section 5): all of M42 for S1 to S3 and every app's program; M43 A3a for S1's numbers, A3c1 for S2, C1e (A3c2), D2c and F1a, A4a for S3, A4b for E1b, A1b and A3e for C2b. Rights S3a-1 for D2c, S3a-2 for A2b, S3b for B1c, S6a-1 for B1a and D2a's names, S6a-2 for C2a, S6c for C2b and C2e, S7-2 for A2b and B1c.
- X4 (console cells) is scheduled or not: if not, A1a moves today's rule.
- The documents listed in design section 10 are corrected by the coordinator at the merge.

## Part S: what the apps share (`feat/apps-base`)

- [ ] S1. `Launch` with documents and with a note: `LaunchDocument`, `LaunchNote`, the gate's names, `OpenNote` and `OpenDocument` for a running app, `ShellOpen`, `UI::LaunchDocuments`, `Document::FromDescriptor` (path-backed only when path and descriptor agree), `Application::SetOpensWindows` with a note, `launch --note`; all of design 1.11's numbers and the one `Version` step. Risky (roles, descriptors in flight). Design 1.1, 1.11, D2, D3, invariants I1, I2, test T1. About 14 files. Unit tests `session`, `wire`, `document`; smoke `SHELL_UI COMPOSITOR` on both. Mutations: a note accepted from any peer; a document with a foreign path made writable (both T1).
- [ ] S2. The text clipboard in the compositor and behind `UI::Clipboard`; `wintest --clipboard`. Only if the owner said yes to question 1. Risky (untrusted input). Design 1.1, D4, invariant I3, test T2. About 12 files. Unit tests `clipboard`, `server`; smoke `COMPOSITOR ELEMENTS` on both. Mutations: a get answered without the keyboard; the 64 KiB bound off (both T2).
- [ ] S3. The mode `APPS_TEST` with `APPS_PART`, its harness file, the matrix variables, `guirender apps`' frame, the staging of `initramfs/apps/`. Design D5, section 7. About 8 files. Smoke `APPS` (a session of `feather` reached, nothing more), `SHELL_UI` on both. Then the **full matrix** (the image and the harness).

## Part A: Terminal (`feat/apps-terminal`)

- [ ] A1a. Move the parser and the cell logic out of `Term` into `src/user/vt/` unchanged, behind `Vt::Screen` with caller-given storage; `Term` keeps the status bar and the drawing; a frozen `legacy_term` in the tests. Risky (the kernel's console). Pure. Design 1.2, D7, D8, invariants I6, I10, test T3. About 10 files. Unit tests `vt`, `framebuffer`; smoke `SHELL FONTS` on both. Mutations: a cell written through the old buffer only; the alternate screen's cursor not saved (both T3).
- [ ] A1b. The DEC state machine with its bounds, the feature mask, the `Window` set (colours, regions, insert and delete, tabs, reports, the title, bracketed paste), the fixtures and their generator, the fuzz suite. Risky (untrusted input, the kernel's console). Pure. Design 1.2, D9 to D11, invariants I4 to I7, tests T3 to T6. About 12 files. Unit tests `vt`; smoke `SHELL FONTS SPLASH PANIC` on both. Mutations: a parameter not clamped (T5, T6); the OSC bound off (T5, T6); a `Window` sequence acting with `Console` (T3). Then the **full matrix** (the kernel's console).
- [ ] A1c. Scrollback, selection, `EncodeKey`, the paste filter. Pure. Design 1.2, D13, invariant I9, tests T7, T8. About 12 files. Unit tests `vt`. Mutation: `ESC` left in pasted text (T8).
- [ ] A2a. The grid view and its palette, `guirender apps terminal --feed`. Host-rendered. Design 1.3, test T9. About 9 files. Unit tests `terminal`; smoke `PIXELS` on both.
- [ ] A2b. The `terminal` program: the pseudo-terminal and the shell, the loop with its bounds, resize, exit, the menus, the close question, the registry entry, the mode's part `terminal` (`vi`, `top`, the fixture stream). Verify first: a way to watch a descriptor in `UI::Application`, `tcgetpgrp` on a master. Risky (process lifetimes, untrusted output). Design 1.3, D12, invariant I8, tests T10, T41. About 11 files. Unit tests `terminal`; smoke `APPS` (`terminal`), `SHELL` on both. Mutations: the master read until empty in one round (T10); a reply written with a blocking call (T10).
- [ ] A2c. Selection by pointer, copy and paste with both key pairs, scrolling, New Window, the note from Quill's `$`, the access node, two terminals at once. Design 1.3, D13, tests T7, T10, T41. About 10 files. Smoke `APPS` (`terminal`), `SHELL_UI`, `ACCESS` on both.

## Part B: Files (`feat/apps-files`)

- [ ] B0. `ReadDirectoryEntries` in the kernel (the default by index, the core's cookie), libc's `readdir` on it, `DirectoryLister` on it with the new bounds, `docs/posix.md`. Verify first: how each core driver treats a cookie after the folder changed. Risky (the syscall ABI, every file system driver). Design 1.4, D16, invariant I11, test T11. About 14 files. Unit tests `filesystem`, `fs.core`, `libc`, `document`; smoke `SHELL STORAGE ROOT NODISK USB_STORAGE ELEMENTS` on both. Mutations: the cursor reused after a removal without validation; the user copy with the driver's length unchecked (both T11). Then the **full matrix** (a syscall, libc).
- [ ] B1a. Files' model, places and formats. Pure. Design 1.5, D22, invariant I14, test T12. About 8 files. Unit tests `files`.
- [ ] B1b. The operations: New Folder, Rename, Trash, Put Back, Delete Now, Set Mode, with the identity check, over a fake and a real temporary folder. Risky (file system writes). Design 1.5, D17 to D19, D21, invariants I12, I13, test T13. About 9 files. Unit tests `files`, `trash`. Mutations: the identity check skipped; `RemoveTree` following a link; a second place that unlinks (all T13).
- [ ] B1c. The `files` program: head, places, grid, menus and keys, Info, the trash's view, opening into Notes, the desktop's icons through a note, the registry entry, the test disk's folder of 2000 names, the mode's part `files` with `debugfs` and `fscli`. Design 1.5, D20, invariant I15, tests T14, T42. About 13 files. Unit tests `files`; smoke `APPS` (`files`), `SHELL_UI`, `STORAGE` on both.
- [ ] B1d. Quill's files (the `/` prefix and the walk), Files' refresh rule, the large folder's numbers. Design 1.5, D22, tests T15, T42. About 10 files. Unit tests `shell`, `files`; smoke `APPS` (`files`), `SHELL_UI` on both.

## Part C: Settings (`feat/apps-settings`)

- [ ] C1a. The relay (`SettingSet`, `AppSetting`, `SettingValue`, `SettingChanged`), the ask form, the `Settings` role's grant, the new keys in the shell, `SetBehavior` on the wire. Risky (roles, untrusted input). Design 1.6, D23, invariant I16, test T16. About 12 files. Unit tests `server`, `settings`, `wire`; smoke `SHELL_UI COMPOSITOR` on both. Mutations: `SettingSet` taken without the role; a refused value written to the file (both T16).
- [ ] C1b. The pane table and Settings' model; the shell's results on the table. Pure. Design 1.6, D24, D25, invariant I20, test T17. About 7 files. Unit tests `settings`, `shell`.
- [ ] C1c. The `settings` program: grid, search, the pane frame, the row views, Appearance, the registry entry, `Super+,`, a pane from a note. Design 1.6, test T18. About 12 files. Unit tests `settings`; smoke `APPS` (`settings`), `SHELL_UI` on both.
- [ ] C1d. Desktop, Dock, Menu Bar, Workspaces, Notifications; Auto mode in the shell; snapping and wrap in the compositor; the mode's part `settings` (theme and dock position apply and survive). Design 1.6, D31, tests T18, T43. About 13 files. Unit tests `settings`, `shell`, `wm`; smoke `APPS` (`settings`), `SHELL_UI`, `WM` on both.
- [ ] C1e. The lock after idle time. Risky (the lock). Design 1.6, D29, invariant I19, test T19. About 7 files. Unit tests `desk`; smoke `SESSION` (`lock`), `COMPOSITOR` on both. Mutations: the timer firing with `lock.idle=off`; the timer calling anything but the close (both T19).
- [ ] C2a. `init`'s control socket and the `service` program. Risky (PID 1). Design 1.6, D28, invariant I18, test T20. About 10 files. Unit tests `init control`, `init config`; smoke `SHELL NETWORK POWER ROOT NODISK` on both. Mutations: `init` waiting for a request; a change taken from uid 1000; a core service stopped (all T20). Then the **full matrix** (`init`).
- [ ] C2b. The administrator's dialog and runner, the command table, `sysconf` and its three files. Risky (passwords, a setuid path, `/etc`). Design 1.6, D27, invariant I17, test T21. About 12 files. Unit tests `admin`, `sysconf`; smoke `SECURITY SHELL` on both. Mutations: a value passed unparsed; the buffer not wiped; `sysconf` writing in place (all T21).
- [ ] C2c. Display, Keyboard, Mouse, Disks, Sound, Power; the compositor's repeat, gain, scroll sign and buttons. Design 1.6, D26, D30, tests T18, T22, T43. About 13 files. Unit tests `settings`, `seat`; smoke `APPS` (`settings`), `COMPOSITOR`, `WM` on both.
- [ ] C2d. Network, Sharing, Date & Time, Services, About; the mode's part `system` (`httpd` stopped and started, seen from the host). Design 1.6, tests T18, T44. About 12 files. Smoke `APPS` (`system`), `NETWORK` on both.
- [ ] C2e. Users: the person, Change Password through `passwd -S`, automatic login through `sysconf`. Risky (passwords). Design 1.6, invariant I17, tests T21, T44. About 9 files. Unit tests `admin`; smoke `APPS` (`system`), `SESSION` (`console`) on both. Mutations: the new password kept after the write (T21); automatic login written without the administrator (T44).

## Part D: counters and Task Manager (`feat/apps-tasks`)

- [ ] D1. The network counters, `/proc/diskstats`, `/proc/netstat`, the `SHELL` part with QMP's block statistics and the packet capture. Risky (paths every frame and sector take). Design 1.7, D32, invariant I22, tests T23, T45. About 11 files. Unit tests `procfs`, `network`; smoke `SHELL NETWORK STORAGE` on both. Mutations: a counter added twice; a counter under the driver's lock (T23, T45). Then the **full matrix** (the kernel).
- [ ] D2a. `process_table` with the user and any count, Task Manager's model and rings. Pure. Design 1.7, test T24. About 8 files. Unit tests `process table`, `tasks`; smoke `SHELL` on both (`ps`, `top`).
- [ ] D2b. `Sparkline` and its gallery section, the `tasks` program with Processes and Performance, the frame-driven sampler, the registry entry. Design 1.7, D33, invariant I21, test T25. About 11 files. Unit tests `sparkline`, `tasks`; smoke `ELEMENTS`, `APPS` (`tasks`) on both. Mutation: the sampler on the timer instead of the frame (T25).
- [ ] D2c. End Task, the `Tasks` role, the Services tab, the mode's part `tasks`. Risky (signals, a role). Needs C2a. Design 1.7, D34 to D36, invariants I23, I24, tests T26, T46. About 12 files. Unit tests `tasks`, `server`; smoke `APPS` (`tasks`), `SECURITY` on both. Mutations: `SIGKILL` before the question; process 1 allowed; a window title in a `TaskApp` (all T26).

## Part E: Notes and Calculator (`feat/apps-tasks`, after D)

- [ ] E1a. Notes' document model and the keypad machine, with the generated cases. Pure. Design 1.8, D37, D38, invariants I25, I26, tests T27, T28. About 8 files. Unit tests `notes`, `keypad`.
- [ ] E1b. The `notes` program: the area, menus, dialogs, launched documents, the close and quit questions, the mode's part `notes`. Design 1.8, tests T27, T47. About 9 files. Smoke `APPS` (`notes`), `ELEMENTS` on both. Mutation: a read-only document saved (T27).
- [ ] E1c. The `calculator` program and its case. Design 1.8, tests T28, T47. About 6 files. Smoke `APPS` (`notes`) on both.

## Part F: games in windows (`feat/apps-games`)

- [ ] F1a. `SetFullscreen`, the scene layer, the focus rule, pointer shape `None`; `wintest --fullscreen`. Risky (what is on the screen, input routing). Design 1.8, D39, invariant I27, test T29. About 11 files. Unit tests `scene`, `server`, `desk`; smoke `COMPOSITOR WM SESSION` (`lock`) on both. Mutations: the layer kept without the focus; `None` honoured over an ordinary window (both T29).
- [ ] F1b. `DisplayBackend`, the framebuffer backend from today's code, the window backend in the client library, the choice by terminal. Verify first: the wire's key codes are the kernel's. Design 1.8, D40, invariant I28, test T30. About 11 files. Unit tests `display`; smoke `GRAPHICS DUNGEON FONTS` on both (the console, unchanged). Mutation: the backend chosen by the socket alone (T30).
- [ ] F1c. The two registry entries, `GAMES_DESKTOP=ON` for `GRAPHICS_TEST` and `DUNGEON_TEST`, the mode's part `games`. Design 1.8, test T48. About 7 files. Smoke `GRAPHICS DUNGEON` with and without the variable, `APPS` (`games`) on both.

## Part G: the end

- [ ] G1. The robustness part (T49), the 1920x1080 and Release cases (T50), measurements on an idle host, docs: `docs/development.md` (the apps, `APPS_TEST`, `service`, `sysconf`, the two `/proc` files, the syscall table), `docs/posix.md` (`readdir`), the roadmap's M44 summary and "Complete when", `docs/deferred.md` (design section 10's list), CLAUDE.md Status, Layout and Commands. Design 7, 8, 9. Smoke `APPS SHELL SHELL_UI SESSION COMPOSITOR WM ELEMENTS GRAPHICS DUNGEON FONTS SECURITY STORAGE NETWORK` on both. Then the final **full matrix**. **Stop:** the owner uses the six apps in the interactive image and reviews design 1.9.

## Lanes

| Lane | Tasks, in order | Starts when | Shares with other lanes |
|---|---|---|---|
| Base | S1, S2, S3 | M42 and M43 merged | The numbers (fixed in S1) |
| A | A1a, A1b, A1c, A2a, then A2b, A2c | A1a to A2a: now. A2b: Base, S3a-2 | `guirender.cpp`, `apps.py` |
| B | B0, B1a, B1b, then B1c, B1d | B0, B1a, B1b: now (B1b after M42 A7a, which is done). B1c: Base, S3b | `ui/directory_lister`, `apps.py` |
| C | C1b, C2a, then C1a, C1c, C1d, C1e, C2b, C2c, C2d, C2e | C1b: now. C2a: after S6a-2. C1a: Base | `compositor/server.cpp`, `seat` |
| D, E | D1, D2a, E1a, then D2b, D2c, E1b, E1c | D1, D2a, E1a: now. D2b: Base. D2c: C2a, S3a-1 | `compositor/server.cpp` (the role) |
| F | F1b's framebuffer half, then F1a, F1b, F1c | F1a: Base, M40 merged | `scene`, `desk` |

At most three lanes at once (`gui-status.md`); A2c needs S2 for its copy between windows, D2c needs C2a, nothing else crosses. Order for one lane: D1, B0, A1a, A1b, A1c, the pure models, then S1 to S3, A2a to A2c, C1a to C1e, B1c, B1d, D2b, D2c, C2a to C2e, E1b, E1c, F1a to F1c, G1.

## Left to other milestones

Drag and drop, copying and moving files, a richer clipboard, the error screens, layouts and time zones, interface scale: M45. Run-time resolution: M46 Part A. Confinement of Notes, Calculator and the games: sec S4 and S8. Reflow, tabs and more colours in Terminal, the console with the `Window` set, per-volume trash, mounting from Settings, per-user totals in Task Manager: `docs/deferred.md`. Games laid out for a window: M47.

## Smoke modes and the matrix

- `APPS_TEST` with `APPS_PART=terminal|files|settings|system|tasks|notes|games`: both architectures at 1024x768 (14 cases); `terminal`, `files` and `settings` together, short, at 1920x1080 per architecture (2); `terminal` in Release on x86-64 (1); `GRAPHICS_TEST` and `DUNGEON_TEST` with `GAMES_DESKTOP=ON` on both (4). Twenty-one new cases, the next free numbers at the merge; `matrix.py` clears the new variables elsewhere, weight 3.
- A case boots with `session=desktop` into a session of `feather` by automatic login (M43), acts through `uitest` and QMP keys, and reads files and process lists through M43's `sessiontest`. The image is read afterwards by `debugfs`, `fscli` and `e2fsck -fn`. Pictures are compared with `guirender apps` (build it with `./build.sh unit-test` first).
- T41 is the part `terminal`, T42 `files`, T43 `settings`, T44 `system`, T46 `tasks`, T47 `notes`, T48 `games`; T45 is a part of `SHELL`; T49 and T50 are G1's.

## Run log
