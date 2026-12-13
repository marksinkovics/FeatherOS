# Postponed work

## 1. Introduction

Written 2026-11-29. One list of everything that was decided "not now": features left out of a milestone, optional steps that were skipped, limits that were chosen, and follow-ups from run logs. It is for planning future milestones.

- **`docs/roadmap.md`** stays the place for planned milestones. Section 2 below only points at them.
- **`docs/ideas.md`** stays the place for unscheduled directions, described in detail. This file does not copy its entries. Each area below ends with a line "Also in `docs/ideas.md`" that names them.
- **This file** adds what neither holds: what designs, plans, run logs, reviews, old branches and the owner's answers in sessions postponed.

How to read it:

- **Size** is S (about one session), M (two to four) or L (five or more), as in `docs/plans/gui-plan.md`. It is this file's estimate unless marked "(doc)".
- **Source** is a repo-relative file with its section or line. "owner, date" is a decision the status board or a design records. "owner, date, session" is a decision found only in a session. "history: branch hash" is text found only in git history.
- Lane branches (`feat/compositor-server`, `feat/boot-splash`, `feat/window-management`, `feat/toolkit-windows`) hold newer plan run logs than `feat/gui`; they are cited by branch name.
- The two designs `docs/design/security.md` and `docs/design/ui-text-accessibility.md` are proposals. Their steps are listed as proposed, not planned.

What was read, and what was not, is at the end.

## 2. Already in a planned milestone

| Feature | Milestone | Source |
|---|---|---|
| Native toolchain: assembler, linker, C compiler, C++ subset; self-hosting as a stretch. Open decision: port TCC first (owner did not want to decide, 2026-10-27, session) | M17 | `docs/milestones/M17.md` |
| Shell scripts (a POSIX `sh` subset) and a Python subset | M18 | `docs/milestones/M18.md` |
| FAT32, exFAT, NTFS, APFS drivers, read then write; partitions mounted under `/media/<label>` | M19 Part 1 | `docs/milestones/M19.md` |
| The laptop run: boot an x86-64 UEFI laptop from the stick and record the log (manual) | M19 Part 2 step 5b, and M45 item 8 | `docs/hardware.md` "Runs"; `docs/plans/gui-plan.md` M45 |
| Split the shell smoke case into parallel sessions; start Debug cases while Release builds | M28 Part 3 (maybe) | `docs/milestones/M28.md` |
| FeatherFS, a journaling filesystem of our own; the Feather Disk repository split | M31 (deferred after M29; design deferred again, owner, 2026-11-29) | `docs/milestones/M31.md` |
| `FB_MAP` and `FB_FLUSH` (the compositor maps the kernel's back buffer) | M36 Part D, conditional on M39 D1 | `docs/plans/gui-plan.md` D9, M36 D1 |
| Decorations, move, resize, snapping, animations, workspaces, shortcuts, switcher, overview; Force Quit in the window menu | M40 | `docs/plans/m40.md` |
| Menu bar, dock, Feather menu, Quill, notifications, desktop icons, trash, customize mode, the settings file, the app registry, layer surfaces, privileged roles, Quit and Force Quit in the dock | M42 | `docs/plans/gui-plan.md` M42 |
| Shortcuts `Super+Q`, `Super+H`, `Super+,`, `Super+F2`, `Super+Alt+Esc`, `Ctrl+Super+Q`; `Super+Space`, `Super+Shift+Space`, `Super+L` | M42 to M44 | `docs/design/GUI.md` "Keyboard"; `docs/design/M40.md` 9 |
| Password, `passwd`, `login` on the text consoles, greeter, lock, the `desktop` session, log out, restart and shut-down screens, the desktop as default on `tty1` | M43 | `docs/plans/gui-plan.md` M43 |
| The crossfade from the splash, bar and dock motion; "Shutting down" with the feather | M43 A5, A4 | `docs/design/M38.md` "Left out" |
| Terminal (shared VT core), Files, System Settings, Task Manager (with disk and network counters in `/proc`), Notes, Calculator, the games in windows | M44 | `docs/plans/gui-plan.md` M44 |
| A key-repeat setting in the kernel; a control channel in `init` | M44 C2 | `docs/milestones/M44.md` |
| Drag and drop between apps (Files onto the trash), the system clipboard | M45 item 1 | `docs/plans/gui-plan.md` M45, assumption 10; `docs/design/M41.md` "Left out" |
| Motion audit, reduce motion | M45 item 2 | `docs/plans/gui-plan.md` M45 |
| Error states (app quit unexpectedly, disk full, boot failure), the first-run flow, a designed panic screen. They need designs first | M45 item 3 | `docs/plans/gui-plan.md` M45; `docs/design/M38.md` 1.8 |
| Accessibility pass: high contrast per control, keyboard-only paths, role and label on every widget | M45 item 4 | `docs/plans/gui-plan.md` M45 |
| Interface scale 125% to 400%, `mono-48` and `mono-64`, a scale in the protocol, a larger feather on large screens | M45 item 5 | `docs/plans/gui-plan.md` M45; `docs/design/M38.md` 9 |
| Choosing a resolution that Limine sets at the next boot (needs a writable boot configuration; the EFI partition is FAT32) | M45, candidate | `docs/plans/gui-plan.md` M45 item 5; `docs/plans/gui-status.md` "Decisions still open" |
| More keyboard layouts (UK, Hungarian), time zones | M45 item 6 | `docs/plans/gui-plan.md` M45, assumption 12 |
| Compact mode below 720 px, a check at 800x600 | M45 item 7 | `docs/plans/gui-plan.md` M45 |
| virtio-gpu 2D driver, `FB_SET_MODE`, the mode list, following the QEMU window, run-time resolution change | M46 Part A, conditional on M39 D1; the owner decides run-time resolution after D1 (2026-11-29) | `docs/plans/gui-plan.md` M46; `docs/plans/gui-status.md` Queue |
| Hardware cursor, page flips, blur, scaled transitions, dock magnification | M46 Part B | `docs/plans/gui-plan.md` M46 |
| `featherfall` and `wickdeep` laid out for any size, more detailed drawing; layouts for small windows | M47 (deferred until the desktop is done, 2026-11-28) | `docs/milestones/M47.md` |

Proposed in the two designs, with a time but no plan yet:

| Feature | Proposed for | Source |
|---|---|---|
| X1 one text shaper and layout under all controls; Y1 widget descriptions, `DumpTree` | Own lane after M41 A5b, merged before A6a (owner, 2026-11-29) | `docs/design/ui-text-accessibility.md` 8 |
| X2 Unicode tables, clusters, words, line breaks; X3 FFNT 2 with kerning, marks, tabular digits; X4 console cells | Before M44 (X3 before M42 A2) | same, 8 |
| X7a sealed memory objects (the next free syscall number at its merge; 83 to 86 are the rights lane); X7b the East Asian font file, its generator and reader; X7c `fontd` and the fallback in the toolkit and the Terminal | After X2 to X4; before M44's tests of Files and the Terminal | same, 1.4.1, 8 |
| X5 `vi` by units | Any time after X4 | same, 8 |
| Y2 the accessibility protocol, `uitest`, `ACCESS_TEST` | With M42 A1 | same, 8 |
| Y3 sticky and slow keys | After M40 A1d | same, 2.8 |
| Y4 zoom; Y5 the narrator; X6 sizes for 125% to 400% from outlines | M45 | same, 8 |
| Y6 the Accessibility pane | M44 C2 or M45 | same, 8 |
| Security S1 to S6: credentials, owners and modes, enforcement, setuid programs, accounts, `login`, `sudo`, `su`, `passwd` | S1 to S3 and S6 before M43 (owner, 2026-11-30); S5 before M44, S4 after it | `docs/design/security.md` 7.1, 7.4 |
| Security S7 the desktop's wiring; S8 the portal and confined apps | Before M43 A3; before M44 E1 | same, 7.4 |

## 3. Postponed with no milestone

### Desktop and toolkit

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| Tooltips in a window without the focus | The owner: none for now, maybe later; M41 A5a's popup rules stay as built | M41 A5 | S | owner, 2026-11-29, session; pre-check question 3 |
| The compositor ignores a failed `munmap` (`transport.cpp`) | An `ENOMEM` would leave the region mapped; found in the review of M39 B3 to C2 | M39 | S | `docs/plans/m39.md` run log |
| Finer kernel timers: sleeps, `poll` and futex waits end at their time, not at the tick (M39 K2b to K2e) | After M40 (owner, 2026-11-30); the design is `docs/design/M39-K2.md` | M39 K2a and K3 measured | L | owner, 2026-11-30, session |
| ~~Apps survive a compositor restart: the client library reconnects, apps keep their state, the compositor takes surfaces back~~ (done 2026-12-13, on `feat/compositor-restart`; what is still lost: `docs/design/compositor-restart.md`) | They end for now; the owner wants it fixed later (2026-11-30). The protocol's shape need not change | M42; larger the more apps there are | L | owner, 2026-11-30, session; `docs/design/M42.md` question 2 |
| Modal dialogs as separate windows | The owner: M41's in-window dialog is the one kind for now; M40 A7 lost them | M40, M41 A5 | M | `docs/design/M41.md` 8; `docs/design/M40.md` "Left out"; owner, 2026-11-29 |
| ~~Submenus~~ (done 2026-12-12, on `main`) | Left out of M41 | M41 A5d | S | `docs/design/M41.md` "Left out" |
| Constraint layout | Left out of M41; layouts are on the 4 px grid | – | M | `docs/design/M41.md` "Left out" |
| Num Lock state: keypad digits always type digits | The owner: no Num Lock bit for now | Kernel key events | S | `docs/design/M41.md` 8; owner, 2026-11-29 |
| Several outputs (more than one screen) | Left out of M39 | A display driver | L | `docs/design/M39.md` "Left out" |
| Quill: a persistent file index; commands registered by apps | "Decide later"; M42 walks directories without an index | M42 A5 | M | `docs/design/GUI.md` 15, Open 1 |
| Icons for the Settings panes and the whole app family | Design work not done; panes use generic tiles | Artwork | S | `docs/design/GUI.md` 15, Open 3; `docs/design/gui/HANDOFF.md` "Backlog" |
| The user picker and the guest account | Hidden while there is one user | Users (security design) | S | `docs/plans/gui-plan.md` D4, assumption 5 |
| Battery and sound items in the menu bar, the Wi-Fi switch, the Sound and Power panes, Sleep | No drivers; shown disabled with the reason | ACPI, sound and Wi-Fi drivers | S each, after the drivers | `docs/plans/gui-plan.md` D16; `docs/design/GUI.md` 14 item 8 |
| The Sharing pane's remote shell | Listed as "planned" in the pane | The remote shell idea | S | `docs/design/GUI.md` 9 |
| A saved document keeps the old file's mode, is flushed by itself (`fsync`) and checks its owner by a real uid | M42 A9a: libc has no `chmod`, `fchmod`, `fsync` or uid yet | rights S2a-4, S6 | S | `docs/plans/m42.md` run log |
| A boot menu; the keyboard usable earlier in the boot; reduce motion at boot; a pointer during the boot picture | Left out of M38 | M38 | S each | `docs/design/M38.md` "Left out"; `docs/plans/gui-plan.md` assumption 14 |
| Gradients and image files in the pixel library | Left out of M37; the wallpaper is flat colour | – | M | `docs/design/M37.md` "Left out" |
| A full-screen toolkit host on `/dev/fb0` | Dropped from M41's first draft: nothing needs it | – | S | `docs/design/M41.md` "Left out" |
| A shared limit of 160 buffers for all clients; 32 clients; 64 MiB mapped per client | Chosen limits of M39 | – | S | `docs/design/M39.md` 1.5; `feat/compositor-server` `docs/plans/m39.md` B3a |
| M43: `user=` in `/etc/session` and more than one person on the login screen | Owner, 2026-12-02: plans cut for the usage budget. `autologin=` and the once-per-boot marker are built (C4, `docs/design/admin-ui-autologin.md`) | M43 | S | `docs/design/M43.md` Scope, D13, 1.7 |
| M43: an app may refuse to quit and cancel a log out, restart or shut down (`QuitRefuse`, `OnQuitRequested`, the notification) | Owner, 2026-12-02: budget. M42's rule stays (asked, then ended after 5 s); unsaved work is lost at a confirmed end | M43, M44 Notes | S | `docs/design/M43.md` Scope, D18 |
| M43: user chips and more than one person on the login screen | Owner, 2026-12-02: budget. The lowest uid from 1000 is the person | M43 | S | `docs/design/M43.md` Scope, 1.6, question 10 |
| M43: the greeter's restart delays (1, 2, 4, 8, 10 s), the shell's entrance (bar slide, dock fade), the ending screen with the feather | Owner, 2026-12-02: budget. Restarted after 1 s; no entrance; a dark screen with one line | M43 | S | `docs/design/M43.md` Scope, D12, D16, 1.8 |
| M43: measurements P1 and P3 to P9, the `robust` rounds in QEMU (20 kills, leak check over 20 lock rounds, hostile floods), the Release and second 1920x1080 cases, a `console` part of its own | Owner, 2026-12-02: budget. Only the unlock latency is measured; the three kills that show I11, I13 and I14 stay | M43 | S | `docs/design/M43.md` Scope, 6, 9 |
| ~~M44: Task Manager, with `/proc/diskstats`, `/proc/netstat`, the network counters, `Sparkline`, End Task and the `Tasks` role~~ (done 2026-12-10, `feat/taskmanager`; Services was read only until Stop, Start and Restart of 2026-12-12) | Owner, 2026-12-02: budget. `top` and `ps` in Terminal | M44 | L | `docs/design/M44.md` Scope, 1.7 |
| ~~M44: the games in windows (`SetFullscreen`, `DisplayBackend`, the registry entries)~~ (done 2026-12-10, `feat/taskmanager`) | Owner, 2026-12-02: budget. They run on a text console | M44, M40 | M | `docs/design/M44.md` Scope, 1.8, D39, D40 |
| ~~M44: the administrator's actions from Settings: `init`'s control socket and `service`, `sysconf`, the password dialog and `sudo -S`; the Services, Sharing, Users (password, automatic login), Date & Time and Network DHCP and DNS rows, and Task Manager's service buttons~~ (done 2026-12-12, `docs/design/admin-ui.md`) | Owner, 2026-12-02: budget | M44; sec S6c, Q12 | L | `docs/design/M44.md` Scope, 1.6, D27, D28 |
| M44: Mount and Unmount in Settings' Disks pane (Eject is built: the `eject` call with `Mount`, else `sudo eject` behind the password dialog) | Wait for sec S7-4's request | M44; sec S7-4 | S | `docs/design/M44.md` 1.6 |
| Sec S7-4: `desktop` mounting and ejecting removable disks: the mount `SessionOp`, its executor over `PlanMount` (`session/removable.h`), `mkdir /media/<disk>`, and T26's smoke (a stick labelled `../etc` made with `debugfs`: a `04755` uid 0 program, a device node, a `0600` uid 0 file, links to `/etc/shadow`) with T30's refused cases | Pure plan and judge built in S7-4; no wire op, no caller, no stick image. M44's Mount and Unmount wait for it | M43 session; M44 Disks | M | `docs/design/security.md` T26, T30, As built (S7-4) |
| ~~M44: the lock after idle time~~ (done 2026-12-12, on `main`; `lock.idle`, `docs/design/` idle note) | Owner, 2026-12-02: budget | M43, `SetBehavior` | S | `docs/design/M44.md` Scope, D29 |
| M44: key repeat and pointer behaviour settings (delay, rate, swapped buttons, pointer size), the Keyboard pane (the Mouse pane has scrolling direction and pointer speed, 2026-12-08) (key repeat delay and rate and a Keyboard pane done 2026-12-12; pointer behaviour settings still open) | Owner, 2026-12-02: budget. The kernel's repeat stays | M44 Settings | M | `docs/design/M44.md` Scope, 1.6, D26 |
| M44: a note or document for a running app (`ShellOpen`, `OpenNote`, `OpenDocument`); Files and Notes as one process with many windows that stays without one | Owner, 2026-12-02: budget. A launch is a new process; a running Settings is raised as it is | M44 S1 | S | `docs/design/M44.md` Scope, D2, D6 |
| M44 Files: Info with the mode's switches, Delete Now (also for files on another volume), Quill's file results, the refresh every 2 s | Owner, 2026-12-02: budget. Files never unlinks; `chmod` and `rm` in Terminal | M44 Files | M | `docs/design/M44.md` Scope, D19, D21, D22 |
| M44 Settings: search, Auto mode (`theme.mode=auto`), the snapping, wrap and 24-hour rows where the shell has no key | Owner, 2026-12-02: budget. Rows without a key are disabled | M44 Settings | S | `docs/design/M44.md` Scope, D31 |
| M44 Terminal: the grid's access node | Owner, 2026-12-02: budget | M44 Terminal, Y1 | S | `docs/design/M44.md` Scope, 1.3 |
| M45b: drag and drop between apps, files in the clipboard, text drags | Owner, 2026-12-02: budget; designed, no tasks | M44 | L | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.2, 1.3 |
| M45b: Files' Copy, Move and Duplicate with progress and conflicts | Owner, 2026-12-02: budget; designed, no tasks. `cp` and `mv` in Terminal | M44 Files, `/proc/fsstat` | M | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.4 |
| M45b: the motion audit: the motion table, the cancel and budget rules, reduce motion on every row | Owner, 2026-12-02: budget; designed, no tasks | M40, M44 | M | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.5 |
| M45b: the first run (`welcome`) | Owner, 2026-12-02: budget; designed, no tasks; its pictures are not drawn | M44 | M | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.7 |
| M45b: the other error states: one table of sentences (`UI::ErrorText`), the read-only and RAM-root disk notices, the Details card, the designed panic screen, a boot that fails | Owner, 2026-12-02: budget; designed, no tasks | M45 N2 | M | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.6 |
| M45b: the accessibility audit (contrast in eight themes, high contrast per control, Move and Size by keys, keyboard-only scripts and trees) and Y3 sticky and slow keys, Y4 zoom, Y6 the Accessibility pane, the narrator | Owner, 2026-12-02: budget; designed, no tasks | M44; Y1, Y2 | L | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.8 |
| M45b: keyboard layouts (UK, Hungarian, dead keys, `keymap=`) (UK and Hungarian layouts, dead keys, `keymap=` done 2026-12-12 and checked against xkeyboard-config 2.49; no `/etc/keymap`, multi-layout list or `Ctrl+Space`; dead hook, horn, macron and below-dot not implemented) | Owner, 2026-12-02: budget; designed, no tasks. US only; a password is typed on the US layout | M40, M44 | L | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.11 |
| M45b: time zones (TZif in libc, the zone files, the Date & Time row) (TZif zones, `timezone` command and local time in the clock done 2026-12-12; searchable zone list in Settings done 2026-12-13; `%Z` on `gmtime` results prints the local zone) | Owner, 2026-12-02: budget; designed, no tasks. Everything is UTC | – | M | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.12 |
| M45b: compact mode and small screens (the fit rule, the size class, 640x480 and 800x600) | Owner, 2026-12-02: budget; designed, no tasks. The desktop is tested at 1024x768 and 1920x1080 | M40, M44 | M | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.13 |
| M45b: a resolution for the next boot (`/proc/display`, `boot_config`, a FAT16 EFI partition on the stick) | Owner, 2026-12-02: budget; designed, no tasks. `SCREEN=` when the stick is made | The laptop run | M | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.10 |
| M45b: the scales 125%, 150%, 300% and 400%, outline faces above 64 px (the Clock role at 200% draws `sans-64`), five more font files, the scale chosen in Settings and per person, a boot picture at twice the size | Owner, 2026-12-02: budget; designed, no tasks. 100% and 200%, set in `/etc/session` | M45 Q1 to Q4 | L | `docs/plans/m45.md` M45b; `docs/design/M45.md` 1.9 |
| M45b: `compositor --self-drag` for frame times on the laptop, M45's robustness and Release cases, its measurements and the two re-decisions of `m39-decisions.md` (D45) | Owner, 2026-12-02: budget | M45 | S | `docs/plans/m45.md` M45b; `docs/design/M45.md` D45, D60, 9 |
| M42b: Y2 in the server (A1g): the access relay for one reader, window 0 with the shell's layers, the highlight ring, the `Assistive` role's grant, `ShellState` flag 4 and the bar's "Assistive" item | Owner, 2026-12-02: plans cut for the usage budget. Requests 56 to 66 answer `NotPermitted`; the numbers stay reserved | M42 A1e1, Y1; M43's closed phase | M | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.15, D21; `docs/design/ui-text-accessibility.md` 2.3 |
| M42b: Y2 in the clients (A1h): `AccessProvider`, `StaticTree`, `WindowHost`'s provider, `uitest`, the mode `ACCESS_TEST` | Owner, 2026-12-02: plans cut for the usage budget. QEMU cases act by QMP keys and wait on `shell --log`; M44's apps log instead (`--log`, QMP keys; owner, 2026-12-03) | The row above | M | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.15; `ui-text-accessibility.md` 2.4, 2.10 |
| ~~M42b: customize mode (A8b): the dashed outlines, the edit bar, adding, removing and reordering bar and dock items by drag, `bar.items`; moving them by key (A11)~~ (done 2026-12-12, on `main`; moving items by key (A11) still open) | Owner, 2026-12-02: plans cut for the usage budget. The dock's menu has Keep in Dock and Remove from Dock; the bar's items are fixed | M42 | M | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.13, 1.12 |
| ~~M42b: the Feather menu as the prototype's popover (side column, search, chips, `openFeather`'s lists, `favorites`, `recent`); the shell's shortcuts sheet~~ (done 2026-12-12, on `main`; the account name in the side column is still the fixed text "FeatherOS") | Owner, 2026-12-02: plans cut for the usage budget. A plain menu with About, Settings, Force Quit, Restart, Shut Down and Log Out; apps start from the dock and Quill | M42 A2b+A4 | M | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.7 |
| ~~M42b: the CPU and network items of the menu bar with the network's popover~~ (done 2026-12-12, `feat/dock-bar`) | Owner, 2026-12-02: plans cut for the usage budget. The bar has Quill, workspaces, notifications and the clock; `top` and `net` on a console | M42 A2a | S | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.7 |
| ~~M42b: the clock's popover with the calendar~~ (done 2026-12-10, `feat/shell-extras`) | Owner, 2026-12-02: plans cut for the usage budget. The clock is a label | M42 A6+A8a (the popover) | S | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.7, T13 |
| The workspaces tile's right-click list | `GUI.md` has it; M42 opens the overview on a press only | M42 (the popover) | S | `docs/design/GUI.md`; `src/user/desktop/shell/bar_view.cpp` |
| ~~M42b: the menu bar's overflow: the `…` menu for titles that do not fit, and status items hiding in order~~ (done 2026-12-12, `feat/dock-bar`) | Owner, 2026-12-02: plans cut for the usage budget. Titles that do not fit are left out from the right; the four status items always stay | M42 A2a | S | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.7 |
| ~~M42b: the dock at the left and at the right (`dock.position`)~~ (done 2026-12-10, `feat/shell-extras`) | Owner, 2026-12-02: plans cut for the usage budget. Bottom only; the key is kept in the file and does nothing | M42 A3 | S | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.7, T14, T25 |
| ~~M42b: the dock's auto-hide (`dock.autohide`) and its shrinking when it is longer than the screen~~ (done 2026-12-12, `feat/dock-bar`) | Owner, 2026-12-02: plans cut for the usage budget. Always shown; items that do not fit are left out from the unpinned end | M42 A3 | S | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.7 |
| M42b: desktop icons (Home, System, Trash), the root menu of the desk, `BackgroundPress` (`desktop.icons`, `desktop.menu`) (icons, root menu and `BackgroundPress` done 2026-12-12; Enter to open, arrow selection and the Trash-full smoke added 2026-12-12) | Owner, 2026-12-02: plans cut for the usage budget. Nothing could open them before M44's Files; the trash is the dock's item. M44 B2's launch note comes from the dock and `launch --note` | M42 A5b+A7b; M44 Files | S | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 1.13 |
| M42b: the shell's robustness rounds in QEMU (20 kills with a popover, dialog and menu open, a shell that covers the screen, `desktop` killed five times, `wintest`'s hostile modes against a running desktop) as a part `robust`; the Release `bar` case, the 1920x1080 case on AArch64, the sheets in eight themes; the measurements P1 to P3 and P5 to P7; the settings file's mutation check; the full matrix after A1h and A7b | Owner, 2026-12-02: plans cut for the usage budget. One round (the shell killed, hung and ended by its key, the compositor killed), one 1920x1080 case on x86-64, P4 by hand. Built in A10: the round in the `dock` part (and `SHELL_UI_PART=robust`, no matrix case), the whole-screen compare in the `dock` part and case 226; P4 still owed to the coordinator | M42 | S | `docs/plans/m42.md` M42b; `docs/design/M42.md` Scope, 6, 7, 9 |

Also in `docs/ideas.md`: "A basic browser and 3D graphics", "Image viewer", "Games".

### Text and languages

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| Chinese, Japanese and Korean text shown: the whole main Han block (20,992), all 11,172 Hangul syllables, kana, their punctuation and fullwidth forms (32,752 code points) | Wanted by the owner, display before typing; designed as steps X7a to X7c, not planned yet. The kernel's console keeps wide boxes | X2 to X4; the rows below | S (X7a), M to L (X7b), M (X7c) (doc) | owner, 2026-11-29; `docs/design/ui-text-accessibility.md` O1, O2, 1.4.1, 8 |
| Fonts above the 4 MiB file limit, one copy shared between processes | Designed: one file per regional form with outlines and a 16 px strike, 15.8 MB measured on stand-in fonts (bitmaps at six sizes: 85.2 MB); read once by a font service into a sealed memory object. Sealing is a kernel addition (M36 left it out). Three owner questions are open (10 to 12: how much is bitmaps, the kernel change and service, committing the generated file) | M36 shared memory; X3 | S + M | owner, 2026-11-29; same design, D34 to D36, 1.4.1, 10 |
| Which regional Han form ships first | Answered: Simplified Chinese (owner, 2026-11-29). Readers of Japanese, Korean and Traditional Chinese see mainland shapes until the row below | – | – | owner, 2026-11-29; same design, O3, 1.1 |
| Further regional Han forms as more font files (`cjk-ja`, `cjk-ko`, `cjk-tc`, about 13 MB each, estimate), and a language setting that picks one | The owner: one form now, a setting later. Step X7d; the fallback list already names a language per font, and the rule for text without a language is fixed | X7c; M44 Settings | S each (doc) | owner, 2026-11-29; same design, D37, 8 |
| Input methods: Korean first (X10a, X10b), then Chinese and Japanese (X11, X12: conversion dictionaries, their licence) | Built after M45. Designed: one input-method process behind the compositor, protocol numbers 48 to 55 and 148 to 155, the toolkit's uncommitted-text state and hooks in X1, so no control or number changes later. The dictionaries' licence is decided when X11 is designed | X7c; X1; M45; the security design's S7 for the role | S to M, L, L, L (doc) | owner, 2026-11-29; same design, D40 to D42, 1.11, 8 |
| Hebrew: UAX #9, visual carets | X8, after M45 | X1 to X4 | L (doc) | `docs/design/ui-text-accessibility.md` 1.7, 8 |
| Arabic and Persian: joining, anchors, a font | X9, after X8 | X8 | L (doc) | same, 8 |
| Devanagari and other Indic scripts, Thai, Khmer | "Not planned": needs a run-time GSUB and GPOS engine (4 000 to 6 000 lines, doc) and, for Thai, a dictionary | X8, X9 | L | same, 1.1, "Alternatives weighed" |
| Emoji | "Not planned": the 4-bit glyph format has no colour | A colour glyph format | L | same, 1.1 |
| Vietnamese, Latin Extended-B and Additional, polytonic Greek | A repertoire line, about +0.6 MB (doc estimate); what is left of the owner's question 1 is open | X3 | S | same, 1.1, 10 |
| A second font weight (bold); Inter's contextual alternates | One regular weight per family; about 1.5 MB more font data for bold | FFNT generator | M | `docs/design/GUI.md` 15, Open 2; `docs/design/M34.md`; same design, 9 |
| Styled text in editable areas: bold, italic, underline, strikethrough and size for a selection (styled runs kept through edits, mixed line heights, the controls to apply them) | Owner, 2026-12-02: postponed to a later milestone; days of work, and bold and italic need fonts first (the bold row above; italic or a synthetic oblique) | The bold row above, an editor such as Quill (M42 A5b, M44) | L | owner, 2026-12-02 |
| Hyphenation; dictionary-order sorting per language; search that ignores accents | Deferred in the design | X2 | M | same, 9, 1.10 |
| GPOS mark anchors (marks are placed by a rule) | With X8 or X9 | X3 | M | same, 9 |
| FAT16 long names beyond ASCII and 63 characters | "Left for M19's FAT work" | M19 Part 1 | S | `docs/milestones/M22.md` (line 65); `CLAUDE.md` limits |
| `locale.h`, `wchar.h`, multibyte functions | "Not scheduled"; ASCII and the "C" locale only | – | M | `docs/posix.md` "Left out on purpose" |

Also in `docs/ideas.md`: "A console font that scales with the screen".

### Accessibility

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| Speech output | No sound driver and no synthesizer; the narrator writes instead | A sound driver | L | `docs/design/ui-text-accessibility.md` 2.9, 9 |
| A USB HID braille display | Deferred; QEMU's needs a host daemon, so no matrix test | Y5 | M | same, 2.9, 9 |
| Bounce keys, mouse keys, colour filters | Deferred | Y3 | S each | same, 9 |
| A reader, sticky keys and slow keys for the text consoles | Deferred; accepted limit | Y3, Y5 | M | same, 9, 11 |
| Narration in languages other than English | Accepted limit | Y5 | M | same, 11 |
| Reading-order hints for layouts not in visual order | None exist yet | Y1 | S | same, 9 |
| Mirroring the interface for right-to-left languages | Non-goal of the design; it follows X8 if ever wanted | X8 | M | same, "Non-goals" |

### Security

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| S1: the read-only security review of the whole code, and S2, fixing its confirmed findings | Postponed by the owner on 2026-11-26 after 2 of 17 reviewers | – | L | `docs/plans/review-fixes.md` S1, S2 |
| Users, file permissions, per-process rights and views | A design exists; questions 2 (setuid), 6 and the dialog half of 3 are answered, 9 and the rest of 3 are open; `docs/posix.md` still says "Not scheduled" | Owner's answers | L (doc: before M43 one L, eight M and one S) | `docs/design/security.md`; `docs/ideas.md` "Security" |
| Disk encryption | Left out of the design; answers the attacker with the disk in hand | Security S6; a block layer | L | `docs/design/security.md` 7.5 |
| Signed packages | Left out; needs a signature scheme, a key store, a package format | Security S6; packaging idea | L | same, 7.5 |
| Access control lists, file capabilities, user namespaces, disk quotas, auditing, remote login | Left out of the design | Security S1 to S6 | M each | same, "Left out", 8 |
| Per-user settings for limits; CPU limits | Limits are constants | Security S5 | S | same, 8 |
| A cache for search-permission checks | Only if listings get slow | Security S3 | S | same, 8 |
| Fuzzing the filesystem core against crafted volumes | "A later fuzzing step" | – | M | same, 1 |
| A trusted path for the password on a text console | Residual risk, no design | Security S6 | M | same, 8 |
| An audit of padding in structs copied to user memory; the NMI or machine-check window between `swapgs` and `iretq` | Reported as possible new findings, out of scope of the fix | – | S | `docs/plans/review-fixes.md` run log A3; `docs/design/review-A3.md` 4 |
| Account files planted before the upgrade: `CreateFirstAccounts` does nothing when `security-version` exists, so a pre-upgrade program that plants `security-version` with a symlinked `shadow` keeps the hole | Owner, 2026-12-05: not now; found in the whole-lane review of rights S6 | Security S6b-3 | S | `src/user/auth/first_accounts.cpp`; `docs/design/security.md` 5.12 |
| `CommitFile` opens its temporary with `O_TRUNC` and follows a planted `<path>.new` link, so `passwd` and `useradd` write through it; fix: unlink first, `O_EXCL` | Owner, 2026-12-05: not now; same review | – | S | `src/user/auth/` (`CommitFile`) |
| A planted regular uid-0 account file with one link and attacker-chosen content is kept at first boot | Owner, 2026-12-05: not now; same review; needs a trust anchor such as a content check | – | M | `src/user/auth/first_accounts.cpp` |
| Force Quit reads `/proc/<pid>/status` and then calls `kill()`: the process can still change between the read and the kill (the pid can be reused, or a set-id exec can land) | Found in the whole-lane review of rights (2026-12-07); closing it needs a kill by process handle or a kernel check in `kill` | – | M | `src/user/desktop/compositor/transport.cpp` (`ProcessStillMayBeEnded`) |
| `--start compositor` (a rival compositor, exact word) is spawned with the compositor's own uid 0 and rights: the smoke test needs it to fail on the taken name, not on its rights | Same review; the exact-word match is done, the rights stay | – | S | `src/user/desktop/compositor/compositor.cpp` (`StartAsPerson`) |

### Graphics and display hardware

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| Drivers for real GPUs: old Intel i5 integrated graphics, Intel Arc | The owner wants to run on both; software rendering into the firmware's framebuffer suffices for now. reopened in `docs/ideas.md` | The laptop run; a display driver interface | L | owner, 2026-11-29, session; `docs/ideas.md` "3D Graphics"; `docs/plans/gui-plan.md` D3 |
| A display driver interface that `ramfb`, virtio-gpu and a real GPU fit | To be designed after M39 D1, with M46 Part A | M39 D1 | M | owner, 2026-11-29, session |
| Run-time resolution on real hardware | The firmware's mode stays; needs a driver for the GPU's display engine | A real GPU driver | L | `docs/plans/gui-plan.md` D3, M46 |
| 4K screens | Waits until the 64 MiB per-process limit is raised: a maximized 4K window is about 60 MiB | The page limit | M | `docs/plans/gui-plan.md` D3, D8; `docs/design/GUI.md` 12 "Memory" |
| EDID; a different resolution for the USB stick image | Left out of M35 | – | S | `docs/design/M35.md` "Left out" |
| `ramfb` on x86-64; real AArch64 boards; returning the firmware's framebuffer memory | Left out of M35 Part D | – | S to M | `docs/design/M35-D.md` "Left out" |
| ACPI for battery, sleep, the lid and the power button | Prerequisite named, no milestone | ACPI AML | L | `docs/design/GUI.md` 14 item 8 |
| A 60 Hz frame grid (a 1000 Hz tick, or a vblank signal) | 50 Hz from the 100 Hz tick; judged at M39 D1 and on hardware | M39 D1, M46 B | M | `docs/plans/gui-plan.md` D9; `docs/design/GUI.md` 14 |

Also in `docs/ideas.md`: "Software rasterizer", "virtio-gpu with 3D", "Shaders", "A virtio-gpu driver for AArch64 screens above 1024x768" (now M46 Part A), "Sound".

### Storage and filesystems

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| The Feather Disk app (Mac first, Windows later) | Follows the M31 split; no milestone of its own | M31 | L | `docs/milestones/M31.md`, 22 |
| btrfs and XFS, maybe, from documentation only | Mentioned once as later filesystems | M19 Part 1 | L | owner, 2026-11-14, session |
| Mounting a USB drive at `/media/<label>` when it is plugged in | The owner: by hand with `mount` for now | M19 Part 2 (done) | S | `docs/milestones/M19.md`; `docs/design/M19-P2.md` 0 |
| UAS, streams, several LUNs, the root on a USB drive | Left out of M19 Part 2 | – | M | `docs/design/M19-P2.md` (line 17), 8 |
| NCQ, several I/O queues, SGLs, zero-copy DMA, TRIM, controller hot-plug, ATAPI, SD and eMMC | Left out of M16; one command in flight | – | M each | `docs/design/M16.md` "Left out"; `docs/milestones/M16.md` |
| NVMe and AHCI on real hardware (writes need `storage=rw`) | M16 was tested in QEMU only | The laptop run | S | `docs/milestones/M16.md`; `CLAUDE.md` limits |
| Page cache write-back and read-ahead | Write-through "for now", to keep the crash ordering | – | M | `docs/milestones/M30.md`; `CLAUDE.md` limits |
| Parallel requests on virtio-blk | Out of scope of M30 Part 5 | – | M | `docs/design/M30-P5.md` D20 |
| POSIX `unlink` and rename of open files (open-unlinked inodes) | "Left for a later part"; both give `EBUSY` (owner kept `EBUSY`, 2026-11-20, session) | – | M | `docs/design/M30-P2.md` (line 47); `CLAUDE.md` limits |
| Hard links on tmpfs | Needs a name and node split, "left for when it is wanted" | – | S | `docs/milestones/M22.md` (line 71) |
| FAT timestamps | "Left for later" | The file timestamps idea | S | `docs/milestones/M22.md` (line 64) |
| ext features refused or read-only: meta_bg, inline_data, encryption, casefold, large_dir, bigalloc, external or version 1 journals, fast commits; no `commit=` option; block maps never converted; directories never shrink; blocks only below 2^32; data journalling (ordered mode accepted, owner, 2026-11-18, session) | Chosen limits of M22 | – | M each | `CLAUDE.md` limits; `docs/design/M22-P6-s4.md` 9 |
| FAT16 on 4096-byte sectors; block nodes in `/dev`; a volume at more than one mount point; bind and move mounts, `umount2` | Chosen limits | – | S each | `CLAUDE.md` limits; `docs/posix.md` `sys/mount.h` |
| A writable `/etc` on a read-only root (today a RAM copy whose edits are lost) | Chosen limit of M29 | – | S | `CLAUDE.md` limits |

Also in `docs/ideas.md`: "File timestamps", "swapping pages out to disk", "Installation and updates", "Packaging programs".

### Network

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| A firewall: a stateful packet filter with per-program rules | The owner deferred its design; it is in no plan. Per-program rules need the security model | Security S3; an app ID from the launcher | L | owner, 2026-11-29; `docs/design/security.md` 7.5 |
| TCP SACK | "May follow" | – | M | `docs/milestones/M10.md` (line 71) |
| Booting with the network off; following QEMU's link status | "Can follow later" | – | S | `docs/milestones/M10.md` (line 86) |
| EDNS, search domains, a services database | Missing from the resolver | – | S | `docs/posix.md` `netdb.h` |
| Local sockets: datagram and sequenced-packet kinds, socket files, `SCM_CREDENTIALS`, `MSG_PEEK`, `SO_RCVTIMEO`, passing a local socket over a local socket | Left out of M36 | – | S each | `docs/design/M36.md` "Left out"; `docs/posix.md` `sys/un.h` |
| An RFC 5961 ACK throttle | Accepted limit of the review fixes | – | S | `docs/plans/review-fixes.md` run log D4 |
| Larger TCP limits: 4 out-of-order ranges, a backlog of 16, 256 KiB rings | Chosen limits | – | S | `CLAUDE.md` limits |

Also in `docs/ideas.md`: "TLS 1.3", "HTTP/1.1 client and JSON parser", "Remote shell", "Browser, in stages", "Broader hardware support" (other network adapters), "Setting the clock at boot".

### Processes and memory

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| The scheduler design: per-CPU run queues, work stealing, fair scheduling | The owner deferred the design; better judged after M39 D1's numbers | M39 D1 | L | owner, 2026-11-29; `CLAUDE.md` limits; `docs/milestones/M8.md` "Follow-on work" |
| `malloc` taking large blocks from `mmap` (M36 A3), so any freed block returns to the kernel | Optional, skipped: no dependants and Part A needed a fix round | M36 (done) | S (doc) | `docs/plans/m36.md` A3 and run log; `docs/milestones/M11.md` (line 197) |
| `fork`, `exec*` and copy-on-write | `posix_spawn` covers process creation; `docs/posix.md` still says "M11, if adopted" though M11 is complete | – | L | `docs/posix.md` "Left out on purpose"; history: `main` ba33832 |
| `mprotect`, `mremap`, `MAP_FIXED`, `PROT_EXEC`, file-backed `mmap`, `msync`, `mlock`, `madvise`; growing or sealing a memory object | Left out of M36; sealing alone is proposed as X7a ("Text and languages") | – | M | `docs/design/M36.md` "Left out"; `docs/posix.md` `sys/mman.h` |
| Shared libraries, a dynamic linker, `dlopen` | Static PIEs only; `docs/posix.md` points to `docs/ideas.md`, which has no entry | – | L | `docs/posix.md` "Left out on purpose"; `docs/development/userspace.md` (line 147) |
| A higher per-process memory limit than 64 MiB | Chosen limit; 4K screens wait for it | – | S to M | `CLAUDE.md` limits; `docs/plans/gui-plan.md` D8 |
| More than 16 threads per process; larger argument and environment limits | Chosen limits | – | S | `CLAUDE.md` limits |
| A console end-of-file key (Ctrl+D) | Chosen limit | – | S | `CLAUDE.md` limits |
| A lock for `KLogger`'s serial and screen output | Follow-on from M8; lines from two CPUs can interleave on screen, and split exact-match hook lines in the smoke tests (`75_aarch64_nvme`, 2026-12-01) | – | S | `docs/milestones/M8.md` (line 13); `CLAUDE.md` limits |
| A performance audit of the code | After M39 D1 gives measured numbers | M39 D1 | M | owner, 2026-11-29, session |

Also in `docs/ideas.md`: "Scalability" (per-CPU run queues, swapping), "A `cron` service", "Stack traces with symbol names on panic", "GDB stub over serial", "Sampling profiler", "`dmesg`" leftovers, "Develop FeatherOS on FeatherOS".

### C library and POSIX

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| `SA_SIGINFO`, `sigaltstack`, `sigpending`, `alarm`, `timer_create`, real-time signals | "Not scheduled": handlers get only the number, no timers send signals | – | M | `docs/posix.md` "Left out on purpose", `signal.h` |
| `threads.h`, read-write locks, barriers, spinlocks, `pthread_cancel`, `pthread_kill`, `pthread_sigmask` | "Not scheduled": no program needs them | – | M | `docs/posix.md` `pthread.h` |
| `system` and `popen` | There is no `/bin/sh -c` | M18 Part 1 | S | `docs/posix.md` `stdlib.h`, `stdio.h` |
| `chmod`, `chown`, `getuid` and the user functions | No users | Security S1, S2 | with security | `docs/posix.md` `unistd.h` |
| `fsync`, `fdatasync`, `ftruncate` on files, file locks, the remaining `*at` functions, `brk` | Not provided | – | S each | `docs/posix.md` `unistd.h` |
| `mkstemp`, `tmpfile`, `tmpnam`, `freopen`, `scandir`, `seekdir`, `telldir`, `fdopendir`, `putenv`, `arc4random` | Not provided | – | S | `docs/posix.md` |
| `readv` and `writev`; more `getsockopt` options; terminal speeds, `tcflush`, `tcdrain` | Missing | – | S | `docs/posix.md` |
| `getrusage`, `prlimit`, limits other than `RLIMIT_NOFILE`, `clock`, `CLOCK_PROCESS_CPUTIME_ID` | Not provided | – | S | `docs/posix.md` `sys/resource.h`, `time.h` |
| `fenv.h`, `lround`, `nextafter`, `erf`, `lgamma`; `long double` arithmetic on AArch64; exact `sin` and `cos` for large arguments | Not provided; AArch64 has no 128-bit float runtime | – | M | `docs/posix.md` `math.h`; `CLAUDE.md` limits |
| ~~Time zones in libc (everything is UTC)~~ (done 2026-12-12) | "Not scheduled" in `docs/posix.md`, though M45 item 6 plans time zones | M45 | S | `docs/posix.md` "Left out on purpose" |
| libcxx: iostreams, locales, `<regex>`, `<filesystem>`, time zones, most of `<ranges>`, `<stacktrace>` | Out of scope of M26 | – | M each | `docs/milestones/M26.md` (line 20) |

Also in `docs/ideas.md`: "`ppoll` and `pselect`" (with `select` and `sigsuspend`).

### USB and input

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| I2C-HID keyboards and touchpads | Out of scope of M14: needs ACPI AML, an I2C and a GPIO driver. A laptop needs a USB mouse until then | ACPI AML | L | `docs/design/M14.md` 1; `docs/plans/gui-plan.md` 4 "Real hardware" |
| EHCI, OHCI and UHCI controllers | Logged as unsupported | – | L | `docs/milestones/M14.md`; `docs/hardware.md` 4 |
| PS/2 mice; PS/2 keyboard LEDs | Left out of M35 and M14 | – | S | `docs/design/M35.md` "Left out"; `docs/design/M14.md` (line 236) |
| The laptop blockers: firmware-enabled x2APIC, a gated 8254 PIT | "Known blockers this milestone does not fix" | The laptop run | M | `docs/hardware.md` 6 |
| The xHCI Debug Capability as a serial console | "A possible later serial console" | – | M | `docs/hardware.md` 5 |
| GICv3 and ITS; non-coherent DMA (Raspberry Pi) | Out of scope of M14 | The Raspberry Pi idea | M | `docs/design/M14.md` (lines 81, 595) |
| `EVIOC*` ioctls on `/dev/mouse`; wheel events from a boot-protocol mouse | Left out | – | S | `docs/posix.md` `featheros/input.h` |

Also in `docs/ideas.md`: "Real hardware" (Raspberry Pi, a real PC), "RISC-V port".

### Swift and languages

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| A Swift binding for the toolkit | Left out of M41; Swift reaches C++ through interop | M41 | M | `docs/design/M41.md` "Left out"; `docs/plans/gui-plan.md` D2 |
| The canvas headers in the `FeatherGraphics` Swift module | Left out of M37; M47's `featherfall` needs them | – | S | `docs/design/M37.md` "Left out"; `docs/milestones/M47.md` |
| The window client library from Swift | "Usable from Swift through interop later" | M39 C1 | S | `docs/design/M39.md` 4 (line 201) |
| Full-Swift programs importing Embedded modules; smaller full-Swift binaries (2.4 to 3.1 MB) | Chosen limits of M27 | – | M | `CLAUDE.md` limits |

Also in `docs/ideas.md`: "Other Languages", "Executable Formats" (PE, Mach-O, Linux compatibility; the owner deferred Mach-O on 2026-10-27 and it is not to be suggested again unasked), "Claude on FeatherOS".

### Tools and tests

| Feature | Why postponed | Depends on | Size | Source |
|---|---|---|---|---|
| A feature-gap audit of docs against code | Queued for after the M39 B3 to C2 merge | M39 merge | M | owner, 2026-11-29, session |
| An independent review of M39 B3 to C2 for untrusted input and buffer lifetimes | Runs beside the matrix, before the merge | M39 C2 | S | owner, 2026-11-29, session |
| clang-tidy out of the pre-commit hook, to shorten commits | The owner: leave it as is for now | – | S | owner, 2026-11-29, session |
| Tests under KVM or HVF (cache coherence of `ramfb` is proven under TCG only) | Left out of M35 Part D | – | S | `docs/plans/m35d.md` run log D1; `docs/design/M35-D.md` "Left out" |
| Host checks never run: `fsck.fat` (not installed), a real Linux mount of volumes FeatherOS wrote, QEMU with `queue-size=1024` | "Not run" in the run log | – | S | `docs/plans/review-fixes.md` run log F1, B3, D1 |
| Compositor paths not tested: `SIGTERM` by itself, a real mouse, a failing `FB_PRESENT`, `SocketPeer`'s `EINTR` and partial writes | "Not tested" in the run log | – | S | `feat/compositor-server` `docs/plans/m39.md` B2b, C1 |
| `STORAGE_POLICY` through `check.sh --modes` (it needs `KERNEL_STORAGE=ro`) | Carried | – | S | `docs/plans/m16.md` run log C3 |

Also in `docs/ideas.md`: "Continuous integration".

### Documentation

| Item | Why open | Depends on | Size | Source |
|---|---|---|---|---|
| `docs/design/ui-text-accessibility.md`: questions 2 to 6, 8 and 9, the rest of 1 (further scripts), 7's Y2 half and the new 10 to 12 (the font's bitmaps, the kernel change with the font service, committing the generated font) are unanswered | Uncommitted; revised on 2026-11-30 for the owner's answers (East Asian text, typing, font memory, the lane of X1 and Y1) | Owner's answers | S | owner, 2026-11-29; same design, 10 |
| `docs/design/security.md`: the open owner questions (1, 3's rest, 4, 5, 7 to 12) | Uncommitted | Owner's answers | M | `docs/design/security.md` "Questions for the owner" |
| The pre-check's 25 findings applied to `M38.md`, `M40.md`, `M41.md` | Report written, not applied | – | S | owner, 2026-11-29, session |
| Designs and plans for M42, M43, M44 | Written one milestone ahead; M42's has the go-ahead | M40 A1d | M each | `docs/plans/gui-status.md` Queue |
| `docs/plans/m39-decisions.md` | Written after D1 | M39 D1 | S | `docs/plans/gui-status.md` Queue |
| `docs/handover.md` | Stale: its next steps moved to the plan, and it says to delete it then | – | S | `docs/handover.md` |
| `docs/posix.md` "Left out on purpose": stale rows (`fork` "M11, if adopted"; dynamic linking "ideas.md"; users "Not scheduled") | Not updated | – | S | `docs/posix.md` |
| `docs/milestones/M28.md`: heading not marked complete while Part 3 is "maybe" | Owner's call | – | S | `CLAUDE.md` Status |

## 4. Known defects and follow-ups that are not features

| Item | State | Source |
|---|---|---|
| M44 D3: a document is path-backed (saveable in place) on a dev/ino match alone, so a read-only descriptor from a lower-uid peer lets an app running as uid 0 save over the file; check the peer's write right to the path or require an O_RDWR descriptor | Open; owner decision before rights S6/S7 wiring | M44 S1 Opus review, 2026-12-06 |
| ~~`docs/limits.md` says a disk file is `ENFILE` at the system-wide 1024; the design has a pool of 1024 with 256 per user and `EMFILE`~~ | Checked: pool 1024, 256 per user (`accounts.cpp:160`), both refusals `ENFILE` (`files.cpp:198`, `:223`); docs fixed | `docs/limits.md`; `docs/design/security-S5.md` |
| ~~The rights docs say `desktop` makes the app data folder as the user~~ | Checked, docs right: `/system/mkdir` with the user's ids and mask 077 (`desktop_main.cpp:369`, `:610`) | `docs/design/security*.md` |
| JPEG in the Viewer (V4); the row button of Files' eject (U2c); the games' `-h` text names the old `$HOME` paths | Small leftovers | `docs/design/files-usb-ui.md` |
| Real hardware: the USB stick, eject and confined games | The owner's run | `docs/hardware.md` |
| Flakes: `admin T21` and `harness golden` in the unit tests (pass alone); AArch64 smokes under host load; `36_aarch64_network` timed out four times, then passed five times | Watch in the matrix | run logs of 2026-12-12 |
| The client library acknowledges the newest `Configure` with every commit, so a resize can be resolved by an old buffer | Confirmed; to fix with M40 A2b and M41 A5c | pre-check C1; owner, 2026-11-29, session |
| The seat drops every key while nothing has the focus, so shortcuts die on an empty workspace | Found by the pre-check, unverified; M40 A1d | pre-check A5 |
| Non-blocking terminal calls keep a raw `Terminal*`; a blocked pty slave read is held but not revoked | Accepted limit | `docs/plans/review-fixes.md` run log E1; `CLAUDE.md` Status |
| SIMD and floating-point registers are neither cleared nor checked at user entry | Accepted limit | `docs/plans/review-fixes.md` run log E3 |
| Blocked reads of `/dev/fb0` and `/dev/mouse` are not woken by `close` | Accepted limit | same, A1 |
| UDP and ICMP still block in `Resolve` while a neighbour is unresolved | Accepted | same, E4 |
| FAT16: a replacing rename can leak or briefly share clusters; a crash during directory growth leaks one; `ReadDirectory` walks the chain from the start on each call | Accepted limits | same, F1, F2 |
| ext: a failed tree commit leaks a block; a crash between a truncate's commit and its zeroing leaves a stale tail Linux could show; ext2 frees blocks before storing the size | Accepted limits | same, B2, B3 |
| `LoadUserProgram` does not check that an image avoids the stack region (the two boot programs) | Accepted | same, E2 |
| xHCI: `CRR` can drop between the read and the abort write; no hardware run | Accepted | same, D2 |
| A directory listing can repeat or skip an entry when a mount changes between calls | Accepted (as on Linux) | same, D1 |
| More than 8 pending disks overflow the storage worker queue; serial bytes typed before `Input::SetTerminal` are dropped; `Ahci::Probe` leaks on a failed create | Accepted limits | `docs/plans/m16.md` run log |
| Page-table frames of object mappings are not charged; one process can fill the 4096 files in flight; a 9.3 ms lock hold for 8192 pages (Debug, TCG) | Accepted; M39 D1 measures again | `docs/plans/m36.md` run log A2, B2, C2 |
| A program that frees its pages during its own present can leave a row part-written; a 640x480 present at 800x600 on AArch64 costs as much as a full one (unexplained) | Accepted | `docs/plans/m35.md` run log C3 |
| The rest of the present regression after the rebase is unexplained | Open; M39 D1 measures | `docs/plans/gui-status.md` "Present regression" |
| A one-axis tablet report after `SYN_DROPPED` can leave the other axis stale | Accepted | `feat/compositor-server` `docs/plans/m39.md` B2b |
| After K1: a start whose load takes longer than the 2 s deadline still counts as running | Accepted | `feat/compositor-server` `docs/plans/m39.md` K1 |
| The unit-test binary run as one process fails 63 `filesystem_tests` that pass under ctest; an ASan use-after-free in an initramfs link test was seen once | Carried, test isolation | `docs/plans/review-fixes.md` run log A3, C1; `docs/plans/m41.md` run log |
| Flakes: `77_aarch64_nvme_namespaces` failed once; `NETWORK` hit the 300 s limit under host load | Logged, not chased | `docs/plans/review-fixes.md` D4; `docs/plans/m36.md` C2 |
| AArch64 kernel jumped to a user address once (2026-11-08); likely fixed by review task A3, not seen since | Open in `docs/ideas.md` "Known Bugs" | `docs/ideas.md` |
| A compositor process (shell, reader, lock) may hold up to 8 connections, as any other process; a per-process cap for role holders is open | Open decision, default: keep 8 (`MaxClientsPerProcess`); M43 B4 review | `docs/plans/m43.md` B4 |

## 5. Deliberate non-goals

So they are not proposed again. Each is "never" or "not by us" in its source, not "later".

- Outside code other than Limine and the Swift sources; porting GCC or Clang. `docs/ideas.md` intro; `docs/milestones/M17.md`.
- Full C++ in the M17 compiler (general templates, exceptions, RTTI). `docs/milestones/M17.md`.
- Running real Windows or macOS programs. `docs/ideas.md` "Executable Formats".
- Foundation, and compiling Swift on FeatherOS. `docs/milestones/M27.md` "Out of scope"; `docs/ideas.md` "Other Languages".
- NVIDIA and AMD GPU drivers (closed firmware). `docs/ideas.md` "3D Graphics". Intel is in section 3: the owner reopened it.
- HarfBuzz, ICU or FreeType; a run-time OpenType engine or TrueType rasterizer of our own (`docs/design/M34.md` says one "may come later as its own milestone"). `docs/design/ui-text-accessibility.md` "Non-goals", "Alternatives weighed".
- Arabic Nastaliq; vertical text; ligatures; sub-pixel glyph positions; smeared bold. Same design, "Non-goals", D6, D11.
- A magnifier that re-renders (that is the interface scale). Same design, "Non-goals".
- A privilege broker (`authd`, `elevate`) beside or instead of setuid programs: the owner chose setuid on 2026-11-30. `docs/design/security.md` D5, Q2, and Q12 for a trusted password dialog.
- Capabilities as the only way to name things; per-app kernel containers. `docs/design/security.md` 3.
- Protection against physical access to the boot loader, hostile firmware, side channels and CPU-time denial of service. `docs/design/security.md` 1, 8.
- Keyboard focus on the title-bar buttons: the window menu and its shortcut replace it. `docs/design/M40.md` "Left out", 9.
- Pre-rendered artwork: icons, tiles, pointers and shadows are drawn live; only the boot frames are pre-rendered. `docs/plans/gui-plan.md` D12.
- The shell inside the compositor; virtio-gpu in place of `ramfb` at boot; the Bochs registers for run-time modes on x86-64. `docs/plans/gui-plan.md` D7, D3.
- Changing the approved boot animation's motion. `docs/milestones/M38.md`.
- Closing a window quitting its app (apps may opt in). `docs/design/GUI.md` 15; owner, 2026-11-29.
- `Alt+F1` to `Alt+F4` for the desktop: they stay with the kernel's consoles. `docs/plans/gui-plan.md` D10.
- `select`: `poll` does the job. `docs/posix.md` "Left out on purpose" (`docs/ideas.md` "`ppoll` and `pselect`" would add it over the same syscall).
- Reading GPL filesystem code for NTFS, btrfs or XFS. owner, 2026-11-14, session.

## 6. Suggested grouping into future milestones

**A suggestion only. The owner decides the grouping, the order and the numbers.** Candidates take entries from section 3 and from `docs/ideas.md`; none changes M38 to M47.

| # | Candidate | Would take | Needs first |
|---|---|---|---|
| A | Users and permissions | `docs/design/security.md` S0 to S8; `chmod`, `chown`, `getuid`; the user picker and guest account; S1, the security review, at least over the syscall handlers | The owner's answers still open (1, 4, 5, 8, 9, 11, 12 each before its step). S1 to S3 and S6 come before M43 (owner, 2026-11-30) |
| B | Text foundation | X1 to X5; Vietnamese and the rest of Latin; a bold weight | X1 and Y1 before M41 A6a; the rest before M44 |
| C | East Asian text | X7a to X7c (sealed memory objects, the font file, the font service), further regional forms and the language setting (X7d), then Korean, Chinese and Japanese input (X10 to X12) | B's X2 to X4; the owner's answers 10 to 12; input after M45 |
| D | Accessibility | Y2 to Y6, then braille, bounce and mouse keys, colour filters, the console reader | Y1; M42 A1 for Y2; M45 for the rest; speech waits for G |
| E | Right-to-left and complex scripts | X8 Hebrew, X9 Arabic, mark anchors, interface mirroring; Indic and Thai only if the engine is accepted | B, after M45 |
| F | Display drivers | M46 Part A, the display driver interface, EDID, an Intel display-only driver, run-time resolution on hardware, 4K with a higher memory limit, several outputs | M39 D1; the laptop run |
| G | Laptop hardware | The laptop run, x2APIC and PIT blockers, I2C-HID, ACPI battery, sleep and lid, sound, Wi-Fi, NVMe and AHCI on hardware, the battery and sound items | M45 item 8; ACPI AML is the long pole |
| H | Scheduler and memory | Per-CPU run queues, `malloc` on `mmap`, the page limit, `mprotect` and file-backed `mmap`, copy-on-write and `fork`, swapping, the `KLogger` lock, the performance audit | M39 D1's numbers |
| I | Storage after M19 Part 1 | M31 FeatherFS and the split, the Feather Disk app, auto-mount, UAS, NCQ and queues, write-back, open-unlinked files, file timestamps | M19 Part 1 for the FAT rows; M31's design |
| J | Network security and services | The firewall, TLS 1.3, the HTTP client, the remote shell, SACK, the resolver gaps | A for per-program rules; `docs/ideas.md` for TLS |

Order of dependencies: A before M43 if its answer is yes, and before J's firewall. B before C, D and E, and before M44. F and G both start from the laptop run. H after M39 D1. I after M19 Part 1. The POSIX gaps and the documentation rows are small and can ride with whichever candidate touches the same code.

## 7. Looks postponed but is done

| Item | State | A doc still says otherwise |
|---|---|---|
| The shutdown race with `init` respawning | Fixed by M39's K1: `Spawn` gives `ESHUTDOWN` once a shutdown begins and the kill repeats every tick; `POWER` kind `race`, matrix cases 118 and 119. The original failure was never reproduced | `CLAUDE.md` Status; `docs/plans/review-fixes.md` E4; `docs/plans/m36.md` run log |
| `ReleaseStackSlot` freeing a slot before its TLB shootdown | Fixed by the same K1 | `docs/plans/m36.md` run log A2 |
| M37's T21, the test card at 1920x1080 | Done, matrix cases 116 and 117 | `docs/plans/m37.md` run log; `docs/plans/m35d.md` run log |
| `mmap` and `munmap` "still open" | Anonymous and shared mappings are built (M36); only `malloc` on `mmap` is left (section 3) | `docs/milestones/M11.md` (line 197) |
| TLB shootdown | Built with threads (M11) | `docs/ideas.md` "Scalability" |
| A virtio-gpu driver to get AArch64 screens above 1024x768 | The size is solved by M35 Part D (`ramfb`); the driver remains as M46 Part A | `docs/ideas.md` "Graphics And Sound" (says so itself) |
| `/etc` as a RAM copy, "find a better way later" (owner, 2026-10-29, session) | `/etc` is on the root since M29; the RAM copy remains only on a read-only root | – |
| `docs/design/M41.md` "uncommitted on purpose" | Committed and A1 to A4 built | `docs/handover.md` |
| "Toolkit language is an open decision"; the heap-shrinking follow-up; an M35 draft "left for another branch" | Decided or built | history: `feat/gui` 65d02f6, `main` a11af5f, `main` 909f970 |

## 8. Found in history or sessions, relevance to be confirmed

| Item | What was found | Check |
|---|---|---|
| A test race: Ctrl+C can arrive before the second process of `sleep 100 \| sleep 100` starts (`38_aarch64_shell_release`) | The owner chose "commit, then fix race" | owner, 2026-11-22, session. No fix commit was found by message search; the matrix has since passed many times |
| I/O APIC routing for x86-64 device interrupts | Listed as follow-on work of M8 | `docs/milestones/M8.md` (line 13). No I/O APIC code was found under `src/kernel/arch/x86_64`; devices use MSI and the PIC. Whether it is still wanted is the owner's call |
| SD and eMMC for ARM boards | An early roadmap line | history: `main` 85d4b42; also `docs/design/M16.md` "Left out" |
| The laptop blocker "no 1024x768 GOP mode" | Listed in the checklist | `docs/hardware.md` 6. M35 takes any size from the bootloader, so it may no longer apply |
| An overlay mount or a configuration partition for `/etc` | Alternatives in an old roadmap text | history: `main` 5878148. Superseded by M29; listed only so it is not rediscovered |

## What was read

- **Docs** on `feat/gui-design` and `feat/gui` (identical but for the two new designs): `docs/roadmap.md`, `docs/ideas.md`, `docs/posix.md`, `docs/hardware.md`, `docs/handover.md`, `CLAUDE.md`, all of `docs/plans/`, and the two new designs in the sections on goals, decisions, steps, deferred work, questions and limits. `docs/development.md`, `docs/quality-log.md`, `docs/reviews/` and the designs M14 to M41 were searched for deferral words, not read whole.
- **Lane plans** on `feat/compositor-server`, `feat/boot-splash`, `feat/window-management` and `feat/toolkit-windows`: run logs searched.
- **The coordinator's notes** (lanes, the pre-check report's summary and ranking, the text answers).
- **Git history**, 2022-02-16 to 2026-11-29, all 29 local and remote branches: deleted lines in markdown files that carry deferral words, deleted roadmap and ideas bullets, deleted files, commit messages.
- **Sessions:** the owner's messages and answers from 2026-10-27 to 2026-11-22 and from 2026-11-29. Sessions from 2026-11-23 to 2026-11-28 (M16, the review fixes, the GUI plan) were not available; their decisions are covered only as far as the docs record them.
- **Not read:** source code (but for three existence checks), the full pre-check findings, the accepted limits of M22 and M30 designs line by line, `docs/design/gui/prototype.html`.
