# M42: the desktop shell

Branch `feat/desktop-shell` (queue item 8 in `docs/plans/gui-status.md`), cut from `feat/gui`. Requirements: `docs/roadmap.md` milestone 42 (`grep -n "### 42\." docs/roadmap.md`) and M42 in `docs/plans/gui-plan.md`. Design: `docs/design/M42.md`: decisions D1-D21, "What makes this harder", the design by topic in section 1 (registry 1.1, `desktop` and roles 1.2, layers 1.3, keyboard and shortcuts 1.4, window list and actions 1.5, menus 1.6, bar, dock and Feather menu 1.7, Quill 1.8, notifications 1.9, toolkit 1.10, `Document` 1.11, settings 1.12, icons, trash and customize 1.13, differences 1.14, accessibility 1.15, bounds 1.16, numbers 1.17), files per step in section 2, invariants in section 3, edge cases in section 4, the step table with the M40 steps each needs in section 5, tests and mutation checks in section 6, the matrix in section 7, measurements in section 9, other lanes in section 10. Y2's rules are in `docs/design/ui-text-accessibility.md` 2.1 to 2.4 and 2.10. The prototype's script and CSS (`docs/design/gui/prototype.html`) are the reference. A finished task also gets its "done" sentence in the roadmap and in CLAUDE.md's Status through the `finish-step` skill, and its row in `docs/plans/gui-status.md`.

The full matrix runs after A1h, after A7b and at the end. Otherwise a task is verified by its unit tests, `quality.sh check` with both architectures built, and its smoke modes on both architectures.

**Rules for every task:**
- First bring `feat/gui` in and check the real names of what the step uses: M40 A1e to A7 and M41 A6 were designs when this was written.
- A role comes from `RoleTable` and the peer's process only, asked at each request (I1). No client field decides a privilege or joins a registered app's item (I23).
- A descriptor of `desktop` is close-on-exec from its creation and at 16 or above (I4).
- Nothing from a client, a file name or a file is used as a size, index or count before it is checked; every list has its bound of design 1.16, and the bound has a test.
- Text of another process is a `Text::Foreign` until it is drawn.
- Models (`shell/`, `session/` but the programs, `trash/`) include no toolkit, system header or clock; time is an argument. Integers only in pixel paths.
- A number from the prototype is cited by its function in the test that pins it. A deviation that 1.14 does not list is a question, not a decision.
- State is sent as level with dirty bits, never as a stream of edges (D7).
- `Version` is raised once, in A1a.
- No picture with text is pinned before X3 is merged. A changed sheet is looked at before its checksum is re-pinned.
- QEMU cases act and wait by `uitest` where they can, not by coordinates; T22 and T34 come before it and use log lines.

## Models

| Task | Worker | Design |
| --- | --- | --- |
| A1c1, A1c2, A1d1, A1d2, A1e1, A1e2, A1e3, A1g (risky: roles and process lifetimes, input routing, buffer lifetimes, untrusted input) | `sonnet`, `effort: "high"` | 1.2 to 1.6 and 1.15 cover them. A1c1 and A1e1: `opus` reviewer. On a second failed fix round, retry on `opus` |
| A1a, A1b, A1f, A1h, A2a, A2b, A3a, A3b, A5b, A7a, A8a, A9a, A9b | `sonnet`, `effort: "high"` | On a second failed fix round, retry on `opus` |
| A4, A5a, A6, A7b, A8b, A10 | `sonnet`, default effort | — |

## Before the start

- The owner answered design section 11 on 2026-11-30.
- M40 A1e merged for A1c1, A1 to A3 and M41 A5 for A1d1, M40 A5 for A1e1, A7 for A2a and A3b, M41 A6a for A1f and A9b, X3 for A2a. A1a, A1b, A5a, A7a and A9a need no M40 step.
- The documents listed in design section 10 are corrected by the coordinator at the merge.

## Part A1: the protocol, `desktop`, and accessibility

- [x] A1a. The wire: all messages of M42 and Y2, sides 5 and 6 of `PlacePopup`, `RoleLayer`, `NotPermitted`, `Version` 3; `AccessAttach` flag 4 refused. Design 1.3 to 1.6, 1.9, 1.12, 1.15, 1.17, D12 to D14, test T1. Pure. Unit tests `wire`.
- [x] A1b. The registry, the role table, the launch plan, the control and session messages (a grant without a role, the user flag, `AppEnded`, one reader, the names' bound, all children counted); `elements.app` and the test registry. Design 1.1, 1.2, D2, D9, D10, D19, tests T2 and T3. Pure. Unit tests `session`. Mutation: a grant without a role refused (T3).
- [x] A1c1. `desktop`: supervision, the control channel, descriptors, the gate, the bind retry and the 3 s minimum life (`init`'s limit of 5 ends in 10 s stays as it is, and its reason goes to `docs/development.md`), the text shell after three compositor ends, `AppEnded`; the peer's process and the kept connections in the server. Risky (roles, process lifetimes). Needs M40 A1e. Design 1.2, D1 to D3, invariants I1 to I5 and I24, tests T4 and T5. Unit tests `supervisor`, `server`; smoke `COMPOSITOR IPC`. Mutations: the role by the `Hello` ID (T5); the grant after the gate (T4); the role kept after `Revoke` (T5); `PassGate` leaves its variable (T4); no kept connections (T5); exit at once on a taken name (T4).
- [x] A1c2. `feather-session` without documents, `launch`, the user flag, `EndSession` with `QuitRequested`. Risky (untrusted input). Design 1.2, invariants I3, I4, I23, tests T3, T4 and T34. Unit tests `session`, `supervisor`; smoke `COMPOSITOR IPC`. Mutations: a descriptor without close-on-exec (T34); the user flag for every launch (T4).
- [x] P1 (added 2026-12-01 for the owner's preview). `./build.sh --arch <arch> desktop`: a preview disk that boots into the desktop on tty1, `desktop --shell-at-end`, smoke `DESKTOP_TEST`.
- [x] A1d1. `IsPopup` first, alone and without a change of behaviour (seven places, design's table of existing code). Then layer surfaces, scene layers, placement, zones with their grace, the scrim, popup sides; `wintest --layer`. Risky (buffer lifetimes). Needs M40 A1e, A2b, A3. Design 1.3, D4, D5, invariants I6 and I9, tests T6 and T7. Unit tests `scene`, `placement`, `server`, `desk`, `client`; smoke `COMPOSITOR WM`. Mutations: `IsPopup` true for a layer (T6); zones dropped at once (T7); the input rectangle ignored (T6).
- [ ] A1d2. The keyboard owner, window keys under a layer, modal layers, popovers, popups of layers, the watchdog and `Super+Shift+Alt+Esc`. Risky (input routing). Design 1.3, 1.4, D6, invariants I7 and I8, test T7. Unit tests `server`, `desk`, `seat`; smoke `COMPOSITOR WM`. Mutations: `KeyboardOwner` without popups; a press outside a modal layer delivered; an unresponsive shell keeping its modal layer; pings only to clients with a surface; a late loop counted; `Super+W` under Quill (all T7).
- [ ] A1e1. The window and app lists, actions, `Server::ForceQuit(ClientId)`, the focus rule, hint 3; `wintest --app`, `--shell-hostile`. Risky (untrusted input, process deaths). Needs M40 A5. Design 1.4, 1.5, D7, D10, D20, invariants I11 to I14 and I23, tests T8 and T9, the rest of T34. Force Quit is reviewed with care. Unit tests `shell link`, `desk`, `server`, `wm`; smoke `COMPOSITOR WM`. Mutations: a dirty bit cleared when the queue is full (T8); Force Quit without the second check (T9); a new window always focused (T8); the user flag ignored (T8).
- [ ] A1e2. Menus: lists, the cursor, the rate, choices; `wintest --menu`, `--menu-flood`. Risky (untrusted input). Design 1.6, D8, invariants I10 and I12, test T8. Unit tests `shell link`, `server`; smoke `COMPOSITOR`. Mutations: a list without its end check; an old serial accepted; a list sent whole (all T8).
- [ ] A1e3. Notifications, shortcuts, the look; `wintest --notify`. Risky (untrusted input, keys). Design 1.4, 1.9, 1.12, tests T8 and T9. Unit tests `shell link`, `desk`, `server`; smoke `COMPOSITOR WM`.
- [ ] A1f. `ConnectionHub`, `LayerHost`, several windows per `Application`, the menu export, the `shell` program with a bar stub, the mode `SHELL_UI_TEST`. Needs M41 A6a. Design 1.6 (control characters replaced), 1.10, tests T10 and T22 (log lines). Unit tests `hub`, `window host`; smoke `SHELL_UI ELEMENTS COMPOSITOR`.
- [ ] A1g. Y2 in the server: the relay for one reader, window 0 with layers, the highlight ring, `ShellState` flag 4. Beside A1e2 and A1e3. Risky (untrusted input). Needs Y1. Design 1.15, `ui-text-accessibility.md` 2.3, invariants I14 and its I19, I20, I24, test T11. Unit tests `access relay`, `server`; smoke `COMPOSITOR`. Mutations: the role check removed (T11); window 0 without layers (T11); a reply passed on without the clamp.
- [ ] A1h. Y2 in the clients: `AccessProvider`, `StaticTree`, `WindowHost`'s provider, `uitest`, the mode `ACCESS_TEST`. Design 1.15, `ui-text-accessibility.md` 2.4, 2.10, tests T12 and T23. Unit tests `access client`; smoke `ACCESS ELEMENTS`. Then the full matrix.

## Part A2: the menu bar

- [ ] A2a. The bar's model and view, the status items (with "Assistive" while a reader is attached), overflow, `guirender shell`. Needs X3 and M40 A7a. Design 1.7, invariants I15 and I18, tests T13 and T24. Unit tests `bar`; smoke `SHELL_UI PIXELS`. Mutation: overflow hides the clock first (T13).
- [ ] A2b. Menus with tracking, the shell's own menus, popovers, the calendar, `Super+F2`. Design 1.6, 1.7, tests T13 and T24. Unit tests `menus`; smoke `SHELL_UI`.

## Part A3: the dock

- [ ] A3a. The dock's model and view at three positions, shrinking. Design 1.7, D10, I23, test T14. Unit tests `dock`. Mutation: an unlaunched program joins a registered item (T14).
- [ ] A3b. Launch, click, menu, Quit and Force Quit, icon targets, auto-hide, `Super+F3`, `Super+Q`, `Super+H`. Needs M40 A4b and A7a. Design 1.5, 1.7, test T25. Smoke `SHELL_UI WM`.

## Part A4: the Feather menu

- [ ] A4. The Feather menu, the shell's dialogs, Force Quit (`Super+Alt+Esc`), restart and shut down through `desktop`. Design 1.2, 1.7, D18, tests T15 and T26. Unit tests `feather`; smoke `SHELL_UI POWER`.

## Part A5: Quill

- [x] A5a. The command registry, scoring, results, the calculator's `%`, `^`, `0x` and `0b`. Design 1.8, D16, invariant I16, test T16. Pure. The expected results come from the prototype's own script, committed with the script that makes them. Unit tests `quill`, `calculator`; smoke `SHELL`. Mutation: the prefix and word scores swapped (T16).
- [ ] A5b. Quill's view and keyboard. Needs M40 A6b. Design 1.8, tests T16 and T27. Files wait for M44 B1. Smoke `SHELL_UI`.

## Part A6: notifications

- [ ] A6. Toasts, the list, Do Not Disturb, the shell's own notifications. Design 1.9, tests T18 and T28. Unit tests `notices`; smoke `SHELL_UI`.

## Part A7: the desktop and the trash

- [x] A7a. The trash library and the program `trash`. Design 1.13 (percent-encoding, Put Back's rules), invariant I21, test T19. Pure over a file interface that fails at every call. Unit tests `trash`; smoke `SHELL`. Mutations: `Empty` follows a link; the info file after the rename; `path=` raw; Put Back by a plain `rename` (all T19).
- [ ] A7b. Desktop icons, the root menu, the dock's Trash. Design 1.13, tests T19 and T29. Smoke `SHELL_UI`. Then the full matrix.

## Part A8: settings and customize mode

- [ ] A8a. The settings file and the look (the `SettingSet` relay and Auto mode are M44 C1). Design 1.12, D11, invariants I17 and I22, tests T20 and T30. Unit tests `settings`; smoke `SHELL_UI`. Mutation: the temporary not checked before the rename (T20).
- [ ] A8b. Customize mode, without moving items by key. Design 1.13, tests T20 and T30. Smoke `SHELL_UI`.

## Part A9: documents

- [x] A9a. `Document` without descriptors, safe save, the directory lister. Design 1.11, invariant I20, test T21. Unit tests `document`. Mutations: `Save` writes in place; mode 0644 always (both T21).
- [ ] A9b. The open and save dialogs, two buttons in the gallery's thirteenth section. Needs M41 A6a. Design 1.11, tests T21 and T31. Smoke `ELEMENTS`.

## Part A10: the end

- [ ] A10. Robustness runs, the default screen at both sizes, the Release and 1920x1080 cases, measurements on an idle host, docs: `docs/development.md` (running the desktop, the registry, `uitest`), the roadmap's M42 summary and "Complete when", `docs/deferred.md`, CLAUDE.md Status and Layout. Design 7, 8, 9, tests T32 and T33. Smoke `SHELL_UI ACCESS WM COMPOSITOR ELEMENTS IPC PIXELS GRAPHICS SHELL`. Then the final matrix. **Stop:** the owner tries the desktop interactively and reviews design 1.14.
- [ ] A11 (optional, after the milestone; the owner decides). Moving bar and dock items by key in customize mode.

## Moved to M44

`Launch` with documents, `UI::LaunchDocuments`, `Document::FromDescriptor` and the gate's names: B1 (Files sends the first; the dialogs stay in their program). Quill's files and a directory cursor in the kernel: B1. The `SettingSet` relay, Auto mode: C1. The `Tasks` role: D2. The places for per-session grants and quit refusal (M43) are kept in design 1.2.

## Smoke modes and the matrix

- `SHELL_UI_TEST` with `SHELL_UI_PART=bar|dock|robust`: both architectures at 1024x768 (6 cases); one combined short case at 1920x1080 per architecture (2); one Release `bar` case on x86-64 (1). `ACCESS_TEST`: both architectures (2). Eleven new cases, the next free numbers; `matrix.py` clears the new variables elsewhere, weight 3.
- T31 runs in `ELEMENTS`, T34 in `COMPOSITOR`, the `trash` program in `SHELL`; T30 and T32 are the `robust` part. T26's power-off is the last step of `bar`.
- `desktop` is started from `/etc/init.d` (`console /dev/tty1 desktop …`), written in the case's first boot; every other mode keeps the text console.

## Run log

- A1a, A1b (2026-11-30, sonnet high, 1 fix round): done; 3126 host tests in the full run before the last edit (one line of `registry.cpp`), the affected 263 after it; `quality.sh check`, KERNEL_TESTS builds of both; `COMPOSITOR COMPOSITOR_HOSTILE` on both, `SHELL` on x86-64. The design review's code holes (role-less grants, the user flag, sides 5 and 6, reader keys, document names) fixed before the report. The reviewer found 8 defects (cleaned text still refused, field ranges, broken files taking the registry's slots, bidi in names), all fixed; mutations K1 to K5 caught. Kept: an absent `rights=` is `all`, an empty one is refused; `ValidDisplayString` accepts bidi marks (a right-to-left file name must not end an app). One test failure of the first round was lost to a `tail` and not identified; every rerun passed. The matrix is owed at the part's end.
- A5a (2026-11-30, sonnet high): done on the merge with `feat/gui`; 3401 unit tests, `quality.sh check`, KERNEL_TESTS builds of both, `SHELL` on both. Expected results from the prototype's own script (`tools/gui/quill_oracle.mjs`); `pi*2`, `sqrt(16)` and `=2^0.5` left out of its queries because the calculator has no functions, pi or e (design 1.14), and non-exact answers are compared all but the last of six places. Mutation (prefix and word scores swapped) caught by three tests. Departures: `Command` has an argument, a plain `CommandContext` until A2a, no Auto mode, Compare Themes and Rendering. The candidate helper for an `AppEntry` is A5b's.
- A7a (2026-11-30, sonnet high): done; 3433 unit tests, `quality.sh check`, KERNEL_TESTS builds of both, `SHELL` on both. Every file call fails in turn and the power is cut at each, checking I21. Mutations 4/4 (Put Back by a plain rename was not caught at first; a test that creates the file in the instant before the move was added). Accepted: without hard links the instant between the last look and the rename can replace a file; trees deeper than 64 levels or past `PATH_MAX` stay; a stale info file after Restore until `empty`; Restore uses `$HOME` only when the old folder cannot be made. The matrix is owed at the part's end.
- A9a (2026-11-30, sonnet high): done; 3481 unit tests (the run after the last edit), `quality.sh check`, KERNEL_TESTS builds of both. Every file call fails in turn and the power is cut at each: the old or the new content is there. Mutations 2/2 (T21). One fs.core test failed in a loaded run and passed alone (flake). **Not met until S2a-4:** "the old mode is kept" (libc has no `chmod` or `fchmod`, and `open` ignores the mode), `Sync` is `sync()`, and `CurrentUser` is 0 until S6, so a saved file has the file system's default mode; `SetMode` returns `NotSupported`. Departures: the temporary `.NAME.PID.N.tmp` (a plain name would block saving when a PID repeats), long names cut inside it, `DocumentFactory::FromPath(path, is_new)`. Hard links are broken by a save.
- A1c1 (2026-12-01, sonnet high, 1 fix round): done; 3775 unit tests and `quality.sh check` on the final tree, Release build of x86-64, `IPC COMPOSITOR COMPOSITOR_HOSTILE` and `WM` (forcequit) on both, `SHELL` on x86-64 (all but `IPC` before the last change of a test's delay). The reviewer found F1 to F8, all fixed: a dead control channel spun `desktop` at 100 percent, inherited descriptors reached programs, a hung reader or settings app could not be ended, settings apps could take the kept places, a grant could sit behind a long queue, a stale gate, an environment over the kernel's limits, Ctrl+C in the text shell reached `desktop`. The first version had cut the hostile smoke's coverage; restored with tagged processes (30 roleless clients and 2 with a role, 143 windows): 32 roleless clients are impossible by I24. Mutations: 6 of 6 of the fix round by unit tests, 3 of 3 by the `IPC` smoke (the gate one only after the grant delay went from 300 to 1500 ms, `desktop --grant-delay`, a test hook). Accepted: if the text shell cannot start, `desktop` ends after 3 s and `init` starts it again, without end (D3).
- A1c2 (2026-12-01, sonnet high, 1 fix round): done; full unit tests, `quality.sh check`, KERNEL_TESTS builds of both, `IPC` on both and `SHELL` on x86-64 after the last edit; `COMPOSITOR` on both before the fix round. Found beside it: `desktop` spun while `--grant-delay` (a test hook) held a grant, missed by A1c1's CPU check; the smoke now checks loop rounds. The reviewer found one launch budget for all askers, so a stranger could refuse the Shell's launches (a ring each now, design 1.2 changed), `launch`'s usage error sharing exit code 2 (64 now), and an ignored listener error. Decided: a non-leader's restart answers 5, `EndSession` during an end 4. Accepted: reconnect floods compete for the kernel's backlog of 16. `SessionSockets` is tested by the IPC smoke only. T34's 32 hostile connections against the compositor are A1c1's. Mutations 3/3.
- P1 (2026-12-01, sonnet high, 0 fix rounds): done; `quality.sh check`, KERNEL_TESTS builds of both, `DESKTOP_TEST` on both, `SHELL` and `IPC` on x86-64. Only `desktop-disk.img` carries the preview (an init.d console for tty1 and its own registry); no other image or test changes. No hand session in a QEMU window; the macOS keys in the docs are M40's text, not tried. A killed compositor comes back with no windows (design). After a log out, Ctrl+Z in the text shell hung tty1 (A1c1's Opus review, finding 1), fixed in A1c1 round 2. No matrix case yet.
- A1c1's Opus review (2026-12-01; the plan's table asks for `opus`, a Sonnet reviewer had been used): no role escalation; two hangs (Ctrl+Z in the text shell, a hung compositor never noticed because the stall clock needs a full 64 KiB channel) and smaller ones, fixed in the round after P1. Accepted: no `Revoke` in Ending, the console not reclaimed from a group that takes it.
- Preview merge of the wm lane through M40 A7a and the client pointer shapes (`80e0f69`, 2026-12-01): 6 files, both lanes' additions. 4098 unit tests, both builds, `quality.sh check`, `WM` (nine parts) and `DESKTOP_TEST` on both, `ELEMENTS` on x86-64.
- Preview merge of the wm lane through M40 A6b (`0e9c5c3`, 2026-12-01): 11 files, both lanes' additions; `SetOutput` closes the switcher beside A1d1's shared `CancelGrab`. 4059 unit tests, both builds, `quality.sh check`, `WM` (eight parts) and `DESKTOP_TEST` on both, `IPC` and `COMPOSITOR_HOSTILE` on x86-64.
- A1d1 (2026-12-01, sonnet high, 1 fix round): done; 3979 unit tests, `quality.sh check`, KERNEL_TESTS builds of both, `WM` (all parts) on both and `COMPOSITOR_HOSTILE` on x86-64 after the last edit; `COMPOSITOR IPC` on both and `DESKTOP_TEST` on x86-64 before the fix round. `IsPopup` (11 sites, checked alone first: full unit tests, `WM` and `COMPOSITOR` on x86-64) is in the same commit. The reviewer found no lifetime bug; fixed: the layers of a connection that loses the shell role or is superseded end and its layer requests are `NotPermitted` (zones never add up), a zone change cancels a grab as an output change does, `LayerSurface` renamed. Cases 202 and 203. Ordinary programs share 128 of the 160 buffers (design 1.3), so the hostile stack went from 143 windows on 28 connections to 123 on 24. Departures: a layer gets no initial `Configure`; layer zones and `--reserve` merge by the larger side; a shell that destroys its layers first keeps no grace; popups on layers, modal layers and the keyboard are A1d2's. `guirender` does not draw `layer` lines. Mutations 6/6. Not run: `COMPOSITOR_HOSTILE` on AArch64, TSan.
- Merge of the wm lane through M40 A4b (`70fcc82`, 2026-12-01): unions of lists and help only; 3946 unit tests, both builds, `quality.sh check`, `WM` and `DESKTOP_TEST` on both, `IPC` and `COMPOSITOR_HOSTILE` on x86-64.
- Merge of the wm lane through M40 A3 (`89c0e79`, 2026-12-01): conflicts in `docs/development.md` and `server_tests.cpp` only; 3887 unit tests, both builds, `quality.sh check`, and on x86-64 `WM` (all parts), `IPC`, `COMPOSITOR_HOSTILE`, `DESKTOP_TEST`. AArch64 is the night's.
- A1c1 round 2 (2026-12-01, sonnet high, A1c2's worker): the Opus review's 1 to 7, 9 and 10 fixed (a ping every 4 s, back-off, the text shell continued after Ctrl+Z, late grants before a refusal, ungreeted role holders ended); full unit tests, `quality.sh check`, both KERNEL_TESTS builds, `IPC`, `COMPOSITOR_HOSTILE`, `DESKTOP_TEST` on both, `SHELL` on x86-64; design 1.2 changed. Mutations 5/5. A shell that does not lead its session now survives Ctrl+C in its own commands. Not testable on the host: the non-blocking `connect` (IPC only shows it connects). Accepted: `shutdown` and `reboot` refused in that text shell; findings 8 and 11.
- Night matrix (2026-12-01, `838f488`, through A9a and the wm merge): 165 of 166 in 1183 s. `75_aarch64_nvme` failed because `init`'s console line split the serial line `KERN/NVME: last sector written and read back` (the kernel's tests passed); it passed alone, unchanged (flake). `CheckHook` in the NVMe, storage-policy and USB storage cases matches exact lines, so the unlocked `KLogger` output (deferred.md) can split any of them.
- Night matrix (2026-12-02, `8a2a475`, through A1d1 and M40 A7c-3): 196 of 199 in 1938 s. `214_x86_64_wm_robust_release` (no transition held during a crash) and `22_aarch64_shell_programs` (300 s limit) passed unchanged alone (flakes). `154_x86_64_splash_handover_early` failed again alone, and alone on the wm build too: M38's test gate turns a latched `End::Owner` into `None` only in `SplashTickLocked`'s copy (`console.cpp:437`), so when a tick lands while a short-lived owner holds the screen after Holding began, the player's end stays Owner and the stall never fires; timing-dependent, test builds only. Fix on `feat/gui` (the player holds the owner end while the gate is armed).

## Quality log rows

| m42-A1a | M42 A1a and A1b: protocol version 3, registry, session messages | M42.md | sonnet (high) | 1 | 21/21 | | 21.9M wtok: agents sonnet 21.9M; coord - |
| m42-A5a | M42 A5a Quill commands, scoring, calculator | M42.md | sonnet (high) | 0 | 1/1 (T16) | | 2.6M wtok: agents sonnet 2.6M; coord - |
| m42-A7a | M42 A7a trash library and program | M42.md | sonnet (high) | 0 | 4/4 (T19) | | 2.3M wtok: agents sonnet 2.3M; coord - |
| m42-A9a | M42 A9a Document, safe save, lister | M42.md | sonnet (high) | 0 | 2/2 (T21) | | 1.8M wtok: agents sonnet 1.8M; coord - |
| m42-A1c1 | M42 A1c1 `desktop`, gate, roles by process | M42.md | sonnet (high) | 1 | 9/9 | | 17.6M wtok: agents sonnet 17.6M; coord - |
| m42-A1c2 | M42 A1c2 feather-session, launch | M42.md | sonnet (high) | 1 | 3/3 | | 5.7M wtok: agents sonnet 5.7M; coord - |
| m42-P1 | M42 P1 one-command desktop boot (preview) | - | sonnet (high) | 0 | - | | 2.0M wtok: agents sonnet 2.0M; coord - |
| m42-A1c1-r2 | M42 A1c1 round 2 after the Opus review (tokens in A1c2's row) | M42.md | sonnet (high) | 0 | 5/5 | | 12.7M wtok: agents sonnet 12.7M; coord - |
| m42-A1d1 | M42 A1d1 layer surfaces, zones, scrim | M42.md | sonnet (high) | 1 | 6/6 | | 14.4M wtok: agents sonnet 14.4M; coord - |
