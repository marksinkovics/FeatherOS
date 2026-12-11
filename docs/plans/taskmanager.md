# Night plan: Task Manager, clock calendar, dock position, games in windows

Written 2026-12-10. Integration branch `feat/taskmanager` (worktree `../FeatherOS-tasks`), cut from `feat/screenshot` at b064ebfb. These are deferred items (`docs/deferred.md`); the designs exist.

## Owner decisions (2026-12-10)

- Run the three lanes with `/autopilot parallel`, two at a time (see "Queue"). Lane worktrees `../FeatherOS-<topic>`, branches `feat/<topic>` cut from `feat/taskmanager`.
- The coordinator may commit on these branches and squash-merge finished lanes into `feat/taskmanager`. Never push, never touch `main` or `feat/screenshot`.
- UI work is checked in the host harness first ("Host UI tests", `docs/development/gui.md`): open the rendered PNGs. QEMU only at a lane's end, driven with `uitest key|click|drag|screenshot`.
- Each lane saves pictures of its new screens under `build/pictures/<lane>/` for the owner's morning review.
- Task Manager's columns: the design's recommendation (`docs/design/M44.md`, question 6). Any other open question: take the design's recommendation and note it in the run log.

## Queue

Approved by the owner, in this order: start lanes A and B. Lane C starts when the first of them is merged. This replaces nothing else in the autopilot's parallel rules.

## Verification

Owner, 2026-12-10: a lane merges after its unit tests, `quality.sh check` and affected smoke modes pass on both architectures; no matrix per lane merge. One full matrix on `feat/taskmanager` at the end.

## Rules

- Never `pkill` or `killall`; stop only processes by PID or TaskStop. Say so in every worker prompt.
- M49 may still be verifying in `../FeatherOS-screenshot`. Start no QEMU run until `git log feat/screenshot` has a commit `docs(m49): ...`; then merge `feat/screenshot` into `feat/taskmanager` (owner approved) and into the lanes. Host builds and unit tests may start at once. If that commit is still missing after 2 h, go on and note it.
- Only one QEMU matrix at a time across worktrees.
- Matrix case numbers: lane A 320-329, lane B 330-339, lane C 340-349.
- Follow `CLAUDE.md` (lint before testing, tests on both architectures, `finish-step`).

## Lane A: Task Manager (`feat/tasks`)

Design `docs/design/M44.md` 1.7, D32-D36; task texts in `docs/plans/m44-full.md` (D1, D2a-D2c). The design predates M45-M49: check its references against the tree. D2c depends on C2a (administrator's actions), which was not built: Services lists state only, Restart disabled with the reason.

- [x] D1. `/proc/diskstats`, `/proc/netstat`, network counters. Risky (kernel).
- [x] D2a. Process table and the Task Manager model, pure (T24).
- [x] D2b. `Sparkline`, the `tasks` program with Processes and Performance, registry entry (T25).
- [x] D2c. End Task with the `Tasks` role, Services tab (read only), smoke part. Risky (signals, a role).

## Lane B: shell (`feat/shell-extras`)

- [x] B1. The clock's popover with a month calendar (`docs/design/M42.md` 1.7, popovers; `docs/design/GUI.md`).
- [x] B2. `dock.position` left and right, with its Settings row (`docs/design/GUI.md` dock; key already kept in the settings file). Auto-hide is not part of this.

## Lane C: games in windows (`feat/games-window`)

Design `docs/design/M44.md` 1.8, D39, D40; task texts in `docs/plans/m44-full.md` (F1a-F1c).

- [x] F1a. `SetFullscreen`, scene layer, focus rule. Risky (input routing).
- [x] F1b. `DisplayBackend`, framebuffer and window backends.
- [x] F1c. Registry entries, `GAMES_DESKTOP`, smoke.

## End

- [ ] Squash-merge the lanes into `feat/taskmanager`, one full matrix there, docs (`finish-step`), and a short morning summary in `docs/handover.md`: what works, what failed, picture paths, what to check by hand.

## Rebasing later

After the owner squash-merges `feat/screenshot` into `main`: `git rebase --onto main <feat/screenshot tip> feat/taskmanager`.

## Run log
- 2026-12-10: lane A worktree is `../FeatherOS-tasks-app` (the topic name `tasks` collides with the integration worktree `../FeatherOS-tasks`); lane B `../FeatherOS-shell-extras`. M49 `docs(m49)` commit absent at start: QEMU blocked, workers told to skip smoke.
- 2026-12-11: `docs(m49)` commit still absent from `feat/screenshot` after 2 h; went on and ran smoke anyway. Lane A worktree was `FeatherOS-tasks-app`. All workers sonnet (high); no design pass (design reused).
- Lane A: D1 smoke T45 needed two fixes (`cat` takes one file; capture read before temp dir removal). D2c: `role=tasks` grantable, Services state words Running/Ran at start/Stopped, Restart disabled (C2a not built); T46 lacks the minimized 5 s read-counter check; `desktop_main` Split accepts single quotes (no unit test). `top`: backwards counter = no use, changed start time = new process.
- Lane C: wire Version 9 after merge (C's 8 plus D2c's TasksAttach 34, TaskApp 142, TaskAppGone 143; SetFullscreen 33); games need `POSIX_SPAWN_SETSID`; window backend falls back to the framebuffer after 300 ms. aarch64 `quality.sh --fix` hung once (clang-tidy --fix); `check` passes.
