# UI testing: host scene harness, then `uitest` in the guest

Written 2026-12-08. Branch `feat/uitests`. No milestone number yet.

## Goal

Check a UI change in seconds: act on an element by name, assert its state, and look at pictures and animations, without booting QEMU. Later, the same in the guest.

Background: the semantic tree (`src/user/ui/semantic.h`, step Y1) is built. The access protocol's messages exist, but the compositor answers them `NotPermitted` (M42b). Design: `docs/design/ui-text-accessibility.md` 2.1 to 2.4 and 2.10. The model is Dear ImGui Test Engine and XCUITest: in-process tests, elements by path, real input, controlled time.

## What the code gives and lacks

Read on 2026-12-08, signatures and the main loop only.

| Piece | State |
| --- | --- |
| `Desktop::Server` over `Transport`, with time as an argument | Host-built already |
| `Desktop::Peer`, which the client library does all its I/O and timing through | Host-built; `Wait` is the only call that may block |
| `Desk`, `Seat`, `Stage`, `FrameClock`, `ShellLink` | Host-built |
| `FakeTransport`, `FakePeer` (`tests/unit/user/desktop/`) | Each fakes one end; nothing joins a real client to the real server |
| The order that ties them together (`Apply`, `Settle`, `Feed`, `Frame`, the loop) | Private to `compositor.cpp`, with system calls around it |
| `UI::Application` | Only the blocking `Run` |
| `elements` | Setup is inside `main`; the page itself is `UI::BuildGallery` |

## Spike (S0)

**Question:** can one host process run the real compositor core and a real toolkit client, click a button and read the result? What must be refactored?

**Build** in `tests/unit/scene/`, tag `[harness]` (`[scene]` is the scene library's):

1. `BridgeLink`: a `Transport` and a `Peer` over the same in-memory byte queues. `CreateMemory` and `Map` give the same pixels; each side closes its own descriptor.
2. `Scene`: owns `Server`, `Stage`, `Desk`, `Seat`, `FrameClock` and one virtual clock. `Pump()` runs one round in the order of `Compositor::Run`. The order is copied here for the spike only.
3. `BridgePeer::Wait` calls `Pump()`, so `Connection::Open` and other waiting calls finish on one thread.
4. `Application::Step()`: one pass of the `Run` loop that does not block; `Run` is rebuilt on it.
5. The client is `BuildGallery` in an `Application`.

**Test:** open the gallery, find `Button "Primary"` with `WalkTree`, move the pointer to its centre on the screen through `Seat`, press and release, pump until nothing is queued. Then:

- the gallery's log callback reports `activated Primary`;
- the node is focused;
- the composed screen equals `guirender desktop` for the same scene, byte for byte;
- a covered button receives nothing when a second window lies over it;
- the same run twice gives the same bytes;
- ASan reports nothing.

**Done when** the test passes, or the obstacle is written down. Record in this file:

- which clocks, globals or system calls escaped the virtual clock and the fakes;
- how a window's position on the screen was obtained;
- whether `Scene` can keep its own copy of the loop order, or S1 must first move it out of `compositor.cpp` (recommended if it can: a copy drifts, and then the tests prove the copy);
- run time of the test;
- the revised size of S1 to S3.

**Limit:** one session. Stop and report if it needs changes in `Server` or `Desk`.

**Checks:** `./build.sh unit-test`; both architectures built with `KERNEL_TESTS=ON`; `quality.sh check`; `ELEMENTS` smoke on both, because `Run` changes.

**Stop for the owner after S0.**

## S0 result (2026-12-08)

Works: one process, the real compositor core and a real `UI::Application`, a click through `Seat` on `Button "Primary"`. `Server` and `Desk` are unchanged. The four `[harness]` tests pass under ASan; the picture test was seen to fail against another theme's reference.

- **Escapes from the virtual clock and the fakes:** `WindowHost` reads `CLOCK_MONOTONIC` only when a frame observer is set (measurements; the harness sets none). `UI::FileDialog` reads `HOME` (not exercised). Process globals: `Desk::SetClock` takes a plain function, so the scene's time is a global and only one `Scene` may exist at a time; `UI::SetFontDirectory` and `UI::LoadArt` are set by each `Scene` and not restored.
- **Window position:** from `DeskLog::WindowMapped` (the content's top-left), plus the node's bounds from `WalkTree`. It is not updated when a window moves; S2 should ask `Desk::SurfaceOrigin` at the time of the click.
- **Loop order:** move it out of `compositor.cpp` (S1). The copy in `tests/unit/scene/scene.cpp` already leaves out the veil, `TakeLook`, the read limit per wake, popups' end on `Hidden`, the deadlines of `Timeout` and role reports, and nothing would notice a change of order in the compositor. `Settle`, `Feed`, `Frame` and the round after the reads are the part to share; polling, devices and logging stay.
- **Idle, as built:** two rounds in a row with no byte queued, no frame due and no event dispatched. Time steps 20 ms a round. A running repeating timer (a caret without `SetStill`) would keep it busy; S2 must implement the rule under "Rules".
- **Run time:** 0.1 to 0.2 s a test for a click; 1.5 s with the `guirender` comparison; under 3 s for the four, Debug with ASan.
- **Not tried:** keys, popups, a second screen size, shell layers, a program with its own descriptors (`Application::Watch`), disconnects.
- **Revised sizes:** S1 S, S2 M (idle and moving windows are the work), S3 S.

## S0b result (2026-12-08)

Everything S0 had not tried works, with `Server`, `Desk` and `src/` unchanged. Ten `[harness]` cases; each new check was seen to fail once with the thing it checks broken in the harness or the test.

| Item | Result |
| --- | --- |
| Keys | Tab and Enter work a button. `Super+M` is taken by `Desk::TakeKey` and minimizes. The caller of `Scene::Key` gives the modifier bits, which the kernel computes in the guest |
| Popup | The gallery's menu opens at 256x205, and a row is chosen by a click and by Down and Enter |
| Shell | `Shell::ShellApp` runs unchanged with `Server::GrantRole` and the Service right. The bar maps, reserves 28 px, and a click on "Notifications" opens a second layer |
| Disconnect | The window goes and the screen is the bare desktop again |
| Screen sizes | Click and `guirender` comparison pass at 1024x768, 1920x1080 and 800x600 |

Findings:

- **Menus are not in the semantic tree.** `WalkTree` of the window leaves out its popups, and `Menu` describes no rows. The test uses `Window::OpenedMenu` and `Menu::RowRectangle`. Design 2.1 (a menu as the root's last child, `PopupOf`) is not built; S2 needs it before paths can name a menu row. Tooltips were not looked at and are probably the same.
- The harness hears when a popup is placed, not when it ends (`DeskLog` has no such call).
- A layer's place comes from `Desk::Describe`, and nothing links a layer's number to an `Application` window. The test relies on the order; S2 needs a real link.
- The shell reads `$HOME` (unset by the test), `/proc/fsstat` (absent on the host) and the system clock (fixed by `ShellOptions::clock`). There is no `desktop` process, so launching, ending a session and the settings channel need fakes in S5.
- The bridge dropped a dead client's link and made a new one at the program's next write. Fixed: the link stays, marked gone.

Revised sizes: S1 S, S2 M (the larger end: popup nodes in the toolkit, idle, layers and popups in paths), S3 S, S4 S, S5 M (the bar cost little; the fakes for `desktop` and files are the work).

Not tried: the dock, Quill and the shell's other layers, launching, dialogs, tooltips, drag and scroll, a screen picture with a popup or the bar compared with `guirender`.

## Steps

Sizes after S0b (S one session, M two to four). Tasks are for the `autopilot` skill: one worker each, in order.

| Step | Content | Tasks | Size |
| --- | --- | --- | --- |
| S1 | The loop order shared by `compositor.cpp` and the harness | T1 | S |
| S2 | Harness API | T2 to T5 | M, larger end |
| S3 | Pictures | T6 | S |
| S4 | Test IDs | T7 | S |
| S5 | Shell and one app (optional, after the stop) | T8, T9 | M |
| S6, S7 | Guest `uitest`, guest screenshots and injection | R2, C0 to C5 planned; S7 later | see "Next, planned" |

**Scope of the autopilot run:** T1 to T7, then W, then stop.

### Models

| Task | Worker | Why |
| --- | --- | --- |
| T1 | `sonnet`, `effort: "high"`, `sonnet` reviewer | A wrong order is a user-visible desktop bug. No design pass: it moves existing code |
| T2 to T9 | `sonnet`, `effort: "high"`, no reviewer, no mutations | Toolkit and test code with direct test feedback |
| W | `sonnet`, default effort | Docs |

### Rules for every task

- Read "Rules", "S0 result", "S0b result" and the task; not the rest of this file.
- A new check is seen to fail once with the thing it checks broken, then restored. This replaces mutation checks outside T1.
- `./build.sh unit-test` passes and `quality.sh check` passes with both architectures built (`KERNEL_TESTS=ON`).
- A task that changes `src/` runs its smoke modes on x86-64; the last task of a step runs them on both.
- `Server` and `Desk` may gain `const` queries only. Any other change to them stops the task.

### S1: shared loop order

- [x] T1. Move `Settle`, `Feed`, `Frame` and the round after the reads from `compositor.cpp` into a host-built unit (`compositor/round.{h,cpp}`) behind a small interface for present, log and theme; polling, devices, signals and log text stay. The harness uses it and loses its copy. The veil, `TakeLook` and the per-wake read limit come with it. Behaviour and log lines unchanged. Mutations (reviewer task): no `Settle` between two input events; frame composed before the reads. Each must fail a `[harness]` test; if none does, add one. Smoke `COMPOSITOR WM ELEMENTS SHELL_UI SESSION` on both architectures.

### S2: harness API

- [x] T2. Menus and tooltips in the semantic tree, as design `ui-text-accessibility.md` 2.1 and 2.2: the popup as the root's last child with `PopupOf`, a node per menu row with name, shortcut, `Enabled`, `Selected`. Goldens updated and the diff read. Done when `WalkTree` of a window with an open menu lists its rows. Smoke `ELEMENTS`.
- [x] T3. Element paths and positions: `scene.Find("elements/Button:Primary")`, also through popups and layers; the screen position is asked at the time of use (`Desk::SurfaceOrigin`), so a moved window works; a link from a surface or layer to its `Application` window that does not rely on order; the harness learns when a popup ends. An ambiguous or missing path fails with the tree printed. Done when the S0b tests use paths only.
- [x] T4. Input and waiting: click, right click, drag, scroll, hover, keys by name with the modifier bits the harness computes; `WaitIdle` by the rule under "Rules" (a repeating timer does not count, so a caret without `SetStill` becomes idle); `WaitFor` a state with a limit in virtual time. May add a query to the toolkit that tells a repeating timer from a one-shot.
- [x] T5. Split:
  - [x] T5a. Tree asserts and golden diffs: `ExpectTree`, a readable line diff, an environment variable that rewrites goldens.
  - [x] T5b. Host twins of the `ELEMENTS` keyboard and menu sessions in `tools/smoke/cases/elements.py`, with the same steps and the same expected log lines. Dialog and toast included. The smoke cases stay. End of S2: smoke `ELEMENTS` on both architectures.

### S3: pictures

- [x] T6. `Screenshot` of the screen or one window, `FilmStrip` over a time step with motion on, and on a picture mismatch expected, actual and difference PNGs, with the paths in the failure message. Output under `build/unit-tests-ninja/scene/`. Done when one window animation reads as one image, and a picture comparison with an open popup and one with the bar equal `guirender`.

### S4: test IDs

- [x] T7. `Widget::SetTestId` (bounded at 255 bytes), shown by `DumpTree` only when set, accepted in paths as `#id`. Items of a collection get none. Not on the wire (S6). Done when a renamed label keeps a test by ID passing. Smoke `ELEMENTS`.

### End of the run

- [ ] W. Docs: a "Host UI tests" section in `docs/development/gui.md` (API, rules, how to read a failure), one line in `docs/development/testing.md`, `docs/design/desktop-map.md` for the new compositor unit, CLAUDE.md Status and Layout. Then the **full matrix**.

**Stop after W. The run ends here.** The owner judges the framework: script style, paths by name or by test ID, what to assert by default, whether a failure message explains itself, speed and flakiness. Then decides whether T8 and T9 are built now or when a UI change needs them.

### S5, shell and one app (owner approved 2026-12-09, run next on `feat/uitests`)

Order: T8, then T9. One worker each, `sonnet`, `effort: "high"`, no reviewer; unit tests and one smoke mode per task, the matrix only at the end of both.

- [x] T8. The shell in the harness: dock, menu bar menus and Quill driven by path; a fake for the `desktop` process that records launches and session requests and can start a program in the scene; no read of the host's `$HOME`, `/proc` or clock. Smoke `SHELL_UI` only if `src/` changed.
- [x] T9. Calculator in the harness: its setup moved from `main` into a function both call; a test that computes by clicks and by keys, and one that opens it from the dock. Smoke `APPS` (`APPS_PART=notes`) on both architectures.

### Next, planned 2026-12-09 (owner decisions: compositor time, identifier on the wire, extract first)

Owner decisions: the guest gets time from the compositor (not a kernel clock): the UI stays retained-mode, a program asks for a frame or a wake only when it has something to do. Identifier on the wire always, 255 bytes. Guest time stays real until C3 lands. Order: R2 now, then C0 to C5; T8 and T9 may run after R2.

- [x] R1. Rename `TestId` to `Identifier` (`SetIdentifier`, 255 bytes, `#id` paths). Done in the tree 2026-12-09; commit after `check.sh --arch x86_64 --modes ELEMENTS`.
- [x] R2. Extract the backend-neutral part of `Scene`: path parsing and matching, `Find`/`Search`/`Exists` rules, `WaitFor`, `WaitForState` failure messages, tree-diff asserts, behind a small `Backend` interface (tree snapshot with element bounds and states, perform input, advance or wait). The host `Scene` implements it. Lives in a host-built unit shared later with the guest `uitest` (`src/user/uitest/`, listed in `tests/unit/CMakeLists.txt`). Done when every `[harness]` test passes unchanged and the unit has no include of `Server`, `Desk` or `Scene`. Sonnet high, unit tests only.
- [x] C0. Design pass (Opus `Plan` agent), saved as `docs/design/compositor-time.md`: the tick model; which timers follow compositor time (animations, tooltip, toast, caret, one-shots); the wire messages (reuse `RequestFrame` and `Frame{time}`; a wake request with a deadline; in test mode an `Advance` and an ack carrying the program's next deadline, so the compositor knows when every program is quiet); who may send `Advance` (compile-time test builds only, like screenshots); what a stalled or dead client does to the clock; how idle desktop stays idle (ticks on request only); invariants and numbered tests. The owner reviews it before C1.
- [x] C1. Time seam: one `Clock` behind `Host::NowMs`/`ConnectionHub::NowMs` in the toolkit, real by default, no behaviour change; the host harness's programs use it. Smoke `ELEMENTS` both arches.
- [x] C2a/C2b. Wire and compositor (split, see the design, section 9; both done 2026-12-09): the messages of C0, the compositor's virtual `now` and quiescence rule in `Round`, test-build only. `add-protocol-request` skill; fakes, client library and server updated. Risky (wire, ABI): Opus design from C0, then Sonnet with mutation checks on two invariants.
- [x] C3. Toolkit side (C3a toolkit, C3b harness, both done 2026-12-09): in a test build, a program takes its time from the compositor, timers fire on it, and its wait blocks until a message. The host harness runs the same compositor-time messages (owner, 2026-12-09), so protocol bugs show on the host; its `Clock` seam from C1 still lets plain tests use the fake clock. Smoke `ELEMENTS` and `COMPOSITOR` both arches.
- [x] C4. Split: [x] C4a, the compositor answers the access messages (M42b A1g) and `SemanticNode`/`AccessNode` carry the identifier (wire `Version` 6, merged from lane `feat/uitests-access` on 2026-12-09); [x] C4b, the client side (M42b A1h without `uitest`: `AccessProvider`, `StaticTree`, `WindowHost`'s provider, unit tests `access client`, smoke `ACCESS ELEMENTS`). Owner-approved lane: worktree `../FeatherOS-access`, squash-merged by the coordinator, never pushed. Risky (security): design M42 1.15 and `ui-text-accessibility.md` 2.3, 2.4; reviewer.
- [x] C5. Guest `uitest` program (`dump`, `wait`, `do`, `focus`, `text`; paths from R2's unit) and mode `ACCESS_TEST`: one QEMU case per architecture acts by name on `elements` with virtual time, a toast ends without a real wait. Full matrix at the end.
- [ ] Later: S7, guest screenshots and injection (needs a design amendment); frame-paced animation for all programs (production use of compositor time).

Risks: C2 and C3 change the toolkit's timer path and the wire; a program that never acks would stall `Advance` (C0 decides the limit). C4 changes who may drive other programs.

### Not in this run

- S7 as above. T8 and T9 stay optional (shell and Calculator in the harness).

## Run log

- T1: sonnet high, reviewer clean, mutations 2/2 caught (two new `[harness]` tests). Unit, lint, smoke COMPOSITOR WM ELEMENTS SHELL_UI SESSION both arches. `RoundHost` is wider than planned (time, input, client read, roles); no theme hook, `Round` applies the look. Ignored-shortcut counter now updates without `--log`; veil destroyed earlier at exit. No test covers veil, `TakeLook` or the read limit.
- T2: sonnet high, affected only (unit full, lint, ELEMENTS x86-64; aarch64 at T5). Popups come after layers in `WalkTree`; row `Press` through access not built; goldens unchanged. Popup node bounds' coordinate space unchecked (T3).
- T3: sonnet high, affected only (`[harness]` 18 cases, lint; tests only). Path `APP/Role:Name/...`, any depth, `Search`/`Find`/`Exists`/`MoveWindow`; surface link via `HostOf(window)` + `Server::FindSurface`; popup end by `Server::PopupEnded`. `Find` fails via Catch `FAIL`, so ambiguity is tested through `Search`. `#id` for T7. Popup bounds are in the popup's pixels.
- T4: sonnet high, affected only (`[harness]` 28, full unit 5425, lint; tests only, no toolkit query: a one-shot always runs in `Step`). `RunUntilIdle` became `WaitIdle`; `WaitFor`, `WaitForState`, `RightClick`, `Drag`, `Scroll`, `Hover`, `Key("Ctrl+Shift+A")`. A caret blinks only after `SetReduceMotion(false)` (the scene's theme reduces motion).
- T5a: sonnet high, affected only (full unit 5440, lint; tests only). `ExpectTree`, `ExpectNoElement`, `ExpectState`, `LineDiff`, goldens in `tests/unit/scene/golden/`; rewrite with `FEATHEROS_UI_UPDATE_TREE=1` (existing variable). Missing-golden path tested through `CompareGolden` only.
- T5b: sonnet high (full unit 5444, lint; tests only; new tests ~1 s). Twins of runs 1, 3, 4, 5; not twinned: theme pictures, no-compositor run, timing, scanout; run 1 compares to the first frame, not guirender. Accepted limit: the walk's file-dialog stops read the real `$HOME`.
- T6: sonnet high (full unit 5456, lint; tests only). `Screenshot`, `FilmStrip` (max 12 frames), `ExpectPicture` with three PNGs on mismatch; popup and bar screens equal `guirender`. A `SetStill` program keeps motion reduced, so film tests use an unstill gallery. The difference PNG's content is not checked, only written.
- T7: sonnet high (full unit 5463, lint, ELEMENTS x86-64; aarch64 by the coordinator). `Widget::SetTestId` (255 bytes), `WalkedNode::test_id` (not in `SemanticNode`, so not on the wire), ` #"id"` in `DumpTree` only when set, `#id` path segment. A node is not below itself. The gallery sets no ids.
- W: docs done. Full matrix on cfcd8fe1: 247/248 in 2860 s; `136_aarch64_panic_late` hit the 240 s limit under load and passed alone in 11 s (flake). T7 aarch64 `ELEMENTS` ok.
- R1 (2026-12-09, owner): `TestId` renamed `Identifier` (`SetIdentifier`, `#id` paths unchanged, 255 bytes). Decided: it goes on the wire always, as a `SemanticNode` field, in S6. Guest time: from the compositor (C0 to C3, "Next, planned 2026-12-09"). Next: R2.
- R2: sonnet high (full unit 5479/5480 then the one own test fixed, `[uitest],[harness]` 79 pass, lint; no smoke). Unit in `src/user/uitest/` (`FeatherOS::UITestCore`: `Backend`, `ParsePath`, `Finder` functions), 17 `[uitest]` cases on a FakeBackend; `DumpNodeLine` extracted from `DumpTree` (output unchanged). Mutations 2/2 caught.
- C0: Opus design `docs/design/compositor-time.md`; owner decisions Q1, Q2, Q5, Q8 taken, the rest defaults (section "Decided"). C2 is large: split C2a (wire, pacer, server, client library) and C2b (Round, `compositor.cpp`, `Timeout`).
- C1: sonnet high (full unit 5481, lint, ELEMENTS both arches). `Clock`/`PeerClock` in `src/user/ui/clock.h`; hub, `WindowHost` and `Application` forward `NowMs`; harness programs use a `SceneClock`. Two new checks seen to fail.
- C2a-pacer: sonnet high, affected only (`[pacer]` 9 cases, lint, both arches built; full unit not run, the run at C2a covers it). `Pacer` (Follow/Held, `Set`, `RealOf`) in `compositor/pacer.{h,cpp}`, 8 mutations caught.
- C4a (lane): sonnet high, one fix round after a security review (5 findings: `ValidAccessNode` enum checks, late replies, hidden windows at a point, re-attach flags, duplicate constant; the fallback window list order accepted as a limit). Mutations 2/2 caught. Smoke COMPOSITOR WM ELEMENTS SHELL_UI SESSION both arches, lint, full unit; no matrix (owner, 2026-12-09: the matrix runs once after C5). Not checked: window 0 ring path (unit only), lock-phase reachability (rule 8) has no test; the C4b encoder must cut an identifier on a UTF-8 boundary.
- C2a: sonnet high, one fix round after a review (3 findings: motion coalescing before `Time`, `SendWait` clamp, timed guard). Wire messages 37, 38, 144, 145; `RoleTester`; `FEATHEROS_TEST_BUILD` with `KERNEL_TESTS`; client `Time`/`Wait`/`Advance`; refusal half tested by `featheros_time_production_tests`. Mutations 2/2 caught plus four more. Lint, full unit, COMPOSITOR x86-64. Departure: refusal and role check live in `time_policy`. C2b next: `Round::Pace` and the compositor's ui time.
- C2b: sonnet high, one fix round after a review (2 bugs, 3 risks: thumbnail wake in the wrong time domain, advance stuck on a full queue, due wake before Done, veil start stamp, thumbnail frame owed at Done). `Round::Tick/Pace/Timeout` on ui time; held-mode throttle bypass. Mutations I3, I4 caught, stall and step limits caught. Lint, full unit 5528, COMPOSITOR WM x86-64; aarch64 smoke at the end of the compositor-time part. Not unit-testable: the veil stamp, `Compositor::Timeout`'s transport and log terms.
- C4b (lane): sonnet high, one fix round and a small follow-up after a review (5 findings: provider actions queued, reentrancy guard, control characters, protected byte length, surface 0). `AccessProvider`, `StaticTree`, `WindowAccess` (toolkit), `SetAccessProvider`; 24 access-client tests plus one harness test with a `Scene::Reader`. Action text keeps layout for text areas (owner-less decision, coordinator). Verified: full unit, lint, COMPOSITOR ELEMENTS both arches on the lane. Left for C5: `uitest` program and `ACCESS_TEST`, wiring non-toolkit programs, the reader-side client.
- C3a: sonnet high, no reviewer (plan). `CompositorClock`, hub `SetWake` and `Wait` announcements, blocking with -1 or 0, shell (17 sites) and settings on `Application::NowMs`. Lint, full unit 5556, ELEMENTS SHELL_UI x86-64; aarch64 and the matrix at the end. I5 mutation caught plus two more. C3b next: the harness driver.
- C3b: sonnet high, no reviewer. `Scene` runs on compositor time through a Tester connection; `Advance`, `WatchArea`; no existing assertion edited, goldens and film strips unchanged; 4 new `[harness][time]` tests (toast, caret 9 blinks, tooltip +500, 5000 ms in under 1 s real). Real bug found: a polling `Application::Step` never announced `Wait` (hub fixed). `[harness]` takes about 19 s. Lint, full unit 5560, ELEMENTS x86-64.
- Stage check of C2a to C3b (2026-12-09): lint, full unit, COMPOSITOR WM ELEMENTS SHELL_UI SESSION both arches green. `WM` aarch64 failed once (`no point of sd's content is clear of the others`): the case assumes the three `--start` windows map in a fixed order (`tools/smoke/cases/wm.py` ~3190); under load `sa` mapped first and covered `sd`. Passed on re-run; test fix (start windows one at a time) not done, a latent flake.
- C5a (lane): sonnet high, one fix round after a review (8 findings: walk bound, int overflow, Advance failures lost, path escaping, SetText cut, window cap, `--` literal, exit code 2). `AccessReader`, `GuestBackend`, `TesterClock`, program `uitest` (dump, wait, do, focus, text), commands parser; window 0 now answers the app id as description. Two mutations caught. Full unit 5584, lint, both arches link `uitest`. C5b next: `desktop` grants `RoleAssistive|RoleTester` to `uitest` in test builds, `ACCESS_TEST` smoke mode, QEMU cases both arches.
- C5b: sonnet high, one fix round after a review (6 findings and a nit: forged `--script` framing through window titles, role grant not revoked at reap, ignored grant failure, unbounded script, `advance` cap, smoke case hang on a non-zero step). `--start-role tester PROG` (test builds only, by spawned pid), `uitest --script FILE` and `uitest advance MS`, `ACCESS_TEST` with matrix cases 315, 316; the toast step takes 0.4 s real on both arches. Full verification on the final tree: lint, full unit, full matrix green (2026-12-09, `build/matrix` removed). The fix-round report never reached the coordinator; its tree was verified by the matrix instead.
- Run end (2026-12-09): R1 to C5 done. Not built: S7 (guest screenshots and input injection), T8 and T9.
- WM flake fix (2026-12-09): `wintest --delay ms`; the case starts `sd` at once, `sa` after 1.5 s and `sb` after 3 s so `sd` maps first. Lint, unit, WM green on both arches. Fixed delays can still lose to a very loaded machine.
- T8 (2026-12-10, sonnet high, 0 fix rounds): sonnet high, no reviewer. `ShellScene`/`FakeDesktop`, 5 tests; seams `ShellOptions::desktop`/`disk_stats`, `Application::Ended`. Full unit, lint, SHELL_UI x86-64 (aarch64 at the end). Trash emptying not faked; gui.md 'Not built' line stale until docs.
- T9 (2026-12-10, sonnet high, 0 fix rounds): sonnet high. `CalcApp::Open` in `apps/calc/app`; harness revokes an exited program's role. Full unit 5606, lint, APPS notes both arches. Carried: the display label's name 'Display' is lost after the first key (`Label::SetText`), unfixed.

## Rules

- The harness uses the code the guest runs. A fake replaces only the system: sockets, memory objects, clock, input devices, files, processes.
- No sleeps and no wall clock. A wait has a limit in virtual time and fails with the tree printed.
- Idle means: no queued bytes, no pending frame, no running transition, no due one-shot timer. Repeating timers (caret, clock) do not count.
- Input goes through `Seat`, never straight to a widget. `PerformAction` is only for testing the access path itself.
- Assert on trees; compare pixels only where drawing is what changed.
- QEMU cases stay for kernel, drivers, scanout, real IPC, timing and robustness. None is removed before its host twin has proved stable.
- No external code.

## Security (S4 to S7)

- Screenshots and input injection are compiled only into test builds. A runtime flag is not enough. Design rule 2.3 allows no message that reads pixels, keys or protected values, so the design needs an amendment before S7.
- A test ID, like every string of a client, is untrusted and bounded at 255 bytes.
- Under the session lock the access rules of 2.3 (rule 8) apply to test builds too.
- A protected field's value stays empty in dumps.

## Open

- Milestone number, and its row in `docs/roadmap.md`.
- Whether S6 is wanted before or after the next UI work.
