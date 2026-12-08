# GUI status board

What is done, running and next. Steps, tests and sizes are in `docs/plans/gui-plan.md`; a milestone's tasks are in its own plan. Update this file whenever a row changes state.

States: `done`, `running`, `ready` (can start now), `waiting` (needs the rows named), `conditional`, `deferred`.

## Now

| Track | Item | State | Where |
|---|---|---|---|
| Main | Stage 0: full matrix on `feat/gui` | done: 104 of 104 on 2026-11-26, at `95b0b34` | `build/check/matrix.log` |
| Main | Stage 0: fix the present regression below | done: full matrix 104 of 104 on 2026-11-28 | `feat/gui` |
| Second | M39 design and plan (`docs/design/M39.md`, `docs/plans/m39.md`) | written; the owner settled its two questions on 2026-11-28 | `feat/gui`, docs only |

## Queue

Approved by the owner on 2026-11-28. An item starts when the items it needs are merged into `feat/gui` and its plan is committed there. States as above.

| # | Lane | Item | Branch | Needs | Plan | State |
|---|---|---|---|---|---|---|
| 1 | Main | M36 A to C | `feat/shared-memory` | baseline | `m36.md` | done |
| 2 | Second | M39 A1, B1, B2 | `feat/compositor` | baseline | `m39.md` | done |
| 3 | Second | M35 D (`ramfb`) | `feat/ramfb` | 2 | `m35d.md` | done |
| 4 | Main | M39 B3 to D1 | `feat/compositor-server` | 1, 2 | `m39.md` | done (K2b to K2e after M40) |
| 5 | Second | M41 A1 to A4 | `feat/toolkit` | 3 | `m41.md` | done |
| – | Main | M39 D1's four decisions by the rules of M39 section 8, written up in `docs/plans/m39-decisions.md` for the owner to revisit (owner, 2026-11-29: no stop). Run-time resolution without a need from the frame times is decided after it | – | 4 | – | – |
| 6 | Third | M40 | `feat/window-management` | A1a to A1c: 5; A1d on: 4 (B3 to C2), and item 7's A5a and A5b merged before A1d | `m40.md` | done |
| 7 | Second | M41 A5 and A6 | `feat/toolkit-elements` (A5a, A5b: `feat/toolkit-windows`) | 4 (B3 to C2), 5; A5a and A5b are merged by themselves first | `m41.md` | done |
| 8 | Main | M42 | `feat/desktop-shell-keys` | 6, 7 | `m42.md` | done |
| 9 | Second | M38 | `feat/boot-splash` | A1a, A1b, A3a: 3; A3b on: 4 (B3 to C2) | `m38.md` | done |
| 10 | Second | M46 A, if the owner said yes | `feat/virtio-gpu` | 3, 4, the decisions | to write | conditional |
| 11 | Main | M43 | `feat/session` | 8, 9 | `m43.md` | done |

**Owner, 2026-11-29 (evening), to shorten the wait:** three lanes at most; M39 B3 to C2 is squashed into `feat/gui` right after C2's matrix and D1 follows by itself on the same branch (items 6 and 7 then need only B3 to C2; if D1 chooses `FB_MAP`, finished M40 work is adapted); M40 A1a to A1c run now on `feat/window-management`, M38 A1a, A1b and A3a on `feat/boot-splash`; one worker may take two or three small related tasks that are not risky; the full unit tests run once per commit, the coordinator checking that the log is newer than the last edit. D1's measurements still need an idle host: the other lanes pause. Later that evening: a fourth lane for M41 A5a, cut from M39's branch at C1 and landing after B3 to C2; the go-ahead for M42's design, which starts when M40 A1d has landed.

M44 and M45 followed. M45's lanes `feat/laptop`, `feat/polish-scale` and `feat/polish-states` are built; M46 waits for the merge into `main` and the hardware test (owner, 2026-12-07).

**Rights lane merged (2026-12-07):** `feat/rights` is squashed into `feat/gui` (matrix 214 of 217, the three harness failures fixed and re-run; the review fixes were checked with unit tests and affected smoke only). M43 B3 and B6 and M44 B2 are unblocked. Merge notes:

- **M43** (`feat/session`), on taking `feat/gui`: keep rights' `Server::Accept` (wider: `user`, `real_user`, `set_id`) and its `RolesNeedingService` in `session/control.h`, `RightsToStart` and `SetsRightsOnStart`, and drop M43's duplicates; port the `SETID | PAIR` exclusion; AND `JudgeLockSurface` into `LayerPermitted`, `HoldsLayers` and `RoleLock` (never in place of them); `Kind::Greeter` there against B6's greeter (start as `_greeter`, no rights, `/system:r`; `docs/design/security.md` S7-3 lists the four owed items).
- **M44** (`feat/apps-*`): `Reserved91` becomes `Access = 91` with `Handler(Access)`; keep 92 and `LastSyscallNumber`; update `tests/unit/kernel/syscall/syscall_tests.cpp`. M44's Mount and Unmount wait for S7-4's wire op (`docs/deferred.md`).

**Plans** are written in the docs-only worktree `../FeatherOS-design` (branch `feat/gui-design`), one milestone ahead, in this order: M35 D; the M41 review and plan; M40, after M39 B2 shows the code; then the next ones as the queue needs them.

## Milestones

| Milestone | Design | Plan | State |
|---|---|---|---|
| M35 A to C, screen and input | done | done | done, on `feat/gui` |
| M35 D, `ramfb` for AArch64 | done (`M35-D.md`) | done | done, on `feat/gui` |
| M36, shared memory and sockets | done | done | done, on `feat/gui` |
| M37, pixels and artwork | done | done | done, on `feat/gui`, T21 included |
| M38, boot splash | done | done | done, on `feat/gui` |
| M39 A1, B1, B2, wire, scene, first pixels | done | done | done, on `feat/gui` |
| M39 B3 to D1, server, clients, measurement | done | done | done, on `feat/gui` |
| M40, window management | done | done | done, on `feat/gui` |
| M41 A1 to A4, toolkit | done | done | done, on `feat/gui` |
| M41 A5, A6 | done | done | done, on `feat/gui` |
| M42, desktop shell | done | done | done, on `feat/gui` |
| M43, session | done (`M43.md`) | done (`m43.md`, reduced scope) | done, on `feat/gui`; owner's interactive check open |
| M44, core apps | done (`M44.md`) | done (`m44.md`, reduced scope) | done, on `feat/gui`; owner's review of the apps open |
| M45, polish and hardware | done (`M45.md`) | done (`m45.md`, reduced scope) | built, on `feat/gui` after W1's merge; the owner's laptop run (L2) and the full matrix open |
| M46 A, virtio-gpu 2D and run-time modes | – | – | conditional: M39 D1 |
| M46 B, GPU tier | – | – | waiting: M45 (the laptop run) |
| M47, games that fill the screen | – | – | deferred |

## Present regression (found and fixed 2026-11-28)

The rebase onto the review fixes undid most of M35's step C3b: `PresentFramebuffer` copied through `Memory::UserCopy::CopyIn`, whose `memcpy` was a byte loop. `memcpy` and the framebuffer now share `String::CopyForward` (`src/kernel/string/copy_forward.cpp`), which replaces `CopyPixelBytes`. Full 1024x768, `fbbench --quick`, in us:

| Target | M35 after C3b | After the rebase | Fixed |
|---|---|---|---|
| x86-64 Debug | 7005 | 29648 | 8365 |
| AArch64 Debug | 3800 | 18435 | 6666 |
| x86-64 Release (in the matrix) | 2134 | 8145 | 3000 |
| AArch64 Release (in the matrix) | 1243 | 6296 | 2653 |

What is left is not explained; the per-page locking of `UserCopy` is a guess. M39 D1 measures presents again. Full matrix on the fix: 104 of 104 in 665 s (870 s before).

## Coordination

The owner asked on 2026-11-28 for one coordinator to run the GUI work: worktrees, squash merges and matrix runs. It runs as `/autopilot parallel` from this worktree; the skill's `parallel.md` holds the mechanics, and what follows is specific to this repo:

`/autopilot parallel docs/plans/m36.md "docs/plans/m39.md A1-B2"`

- **Coordinator:** one session in `FeatherOS-gui`. It owns this file, `feat/gui` and the matrix. At most six tracks (owner, 2026-12-05; three before), one worker each, each in its own worktree; first M36 in `../FeatherOS-shared-memory` (`feat/shared-memory`), M39 in `../FeatherOS-compositor` (`feat/compositor`).
- **Night matrices (owner, 2026-11-30):** lanes' full matrices run at night, one lane after another at full speed, in a separate worktree at each lane's HEAD; by day a lane runs its unit tests, lint and affected smoke modes without holding the others. A milestone's final matrix before its squash still runs when it is due. Priority until Friday's preview (2026-12-04): M40, then M42's preview steps, then the rights lane.
- **Matrix:** one at a time across all worktrees. A worker never starts one; it asks, and the coordinator runs it. `tools/matrix.py` also takes a lock shared by all worktrees (`featheros-matrix.lock` in the common git folder): a second run waits and says for whom. A waiting track goes on with work that needs no matrix.
- **Performance numbers** are taken on an idle host only.
- **Shared files** (`CLAUDE.md`, `docs/roadmap.md`, this file, `libctest` counts) are edited by the coordinator at the merge where possible, so the tracks do not conflict.
- **Merging into `feat/gui`:** a track brings the newest `feat/gui` into its branch, its full matrix is green on that result, and the coordinator has reviewed the diff; then one squash commit with an Angular message and no co-author line. The board and the docs are updated in it.
- **Cleanup:** after the merge the worktree is removed, except the design one, only when `git status` there is clean and everything in the branch is in the squash. The old branch is kept until the owner deletes it or asks.
- **Stops and asks the owner:** a design decision not in the plan, M35 D1 failing, new kernel work that a rule of M39 section 8 calls for beyond M36 D1, a task that fails its second fix round on `opus`, and anything that would push, touch `main`, or rewrite or delete commits.

## Decisions still open

| Decision | When |
|---|---|
| `ramfb` from the kernel works, or reconsider virtio-gpu | M35 D1 |
| `FB_MAP`, finer `poll` timeouts, `-O2` desktop binaries, M46 Part A | M39 D1 |
| Choosing a resolution for the next boot | M45 |

## Log

- 2026-12-05: M42 complete and squashed into `feat/gui` after the owner tried it ("it is perfect") and a full matrix of 206 on the lane: 204 passed; `36_aarch64_network` (300 s cap) and `225_aarch64_shell_ui_dock` (hung-shell bound, 15.7 s against 14) ran beside another lane's checks and passed on an idle re-run.
- 2026-12-04: the text groundwork X3 (X3a to X3e: pair kerning in the shaper, combining marks, tabular forms, picture-dump hook, `tools/text/repin.py`, kerning matrices in the sans fonts and the one re-pin of text pictures) squashed into `feat/gui` from `feat/text-groundwork`; full matrix 197 of 197 after re-running seven cases (six pinned the old `gfxcheck` checksum, fixed; `68_x86_64_usb_storage_hotplug` flaked once). Unblocks M42 A2a, A2b+A4, A5b+A7b and A6b.
- 2026-12-03: M40 complete and squashed into `feat/gui` after a full matrix of 197 of 197 on the lane with `feat/gui` merged in. The robust check's held flake was the harness's pump ending an open inside its 60 ms hold, fixed in the harness. M42 A1d2 running on `feat/desktop-shell-keys`.
- 2026-11-30: the owner: one full matrix per lane a night instead of one per part by day; the Mac stays on every night unless they say otherwise; rights keep running at the lowest priority. The goal for Friday is a preview: move, resize, snap, minimize and workspaces in a booted desktop. M40's A1 part passed its matrix (166 of 166) with libc's word-wise `memcpy` and `-O2` painting in Debug.
- 2026-11-30: M39 complete (D1, K2a, K3, K4; K2b to K2e after M40) and merged into `feat/gui` after a matrix of 159 of 159. M42 A1a and A1b done on `feat/desktop-shell`; the rights lane `feat/rights` started with S1a-1.
- 2026-11-30: M38 complete and merged into `feat/gui` after a matrix of 157 of 157 (M41 in it). M42's design revised after an attack review (`M42.md`, `m42.md` on `feat/gui-design`); the rights work planned (`rights.md`, same branch).
- 2026-11-30: M41 complete (A5c to A6b; the owner: the gallery "looks alright") and merged into `feat/gui` after a matrix of 124 of 124. K3 measured (x86-64 Debug 105 and 116 frames to 195 and 194; AArch64 lower, not explained); M38 A4c done.
- 2026-11-30: the text groundwork (X1 and Y1) merged into `feat/gui` after a matrix of 120 of 120; M41 A6a (the gallery) was built on the merge and is on `feat/toolkit-elements`.
- 2026-11-30: M42 designed and planned (`M42.md`, `m42.md`); the owner's answers: only real apps in the dock before M44; apps end with a compositor restart for now, kept in `docs/deferred.md`; any program may notify and open windows behind. A1a and A1b start before M40 is done.
- 2026-11-30: the owner chose setuid over the `elevate` broker (question 2 of `docs/design/security.md`): not to build something that would be replaced soon. The design is being revised for it; the rights work (S1 to S3, S6) stays before M43.
- 2026-11-30: the owner: kernel timers K2b to K2e after M40 (their own lane), since K2's design found D1's lateness mostly in the compositor; the frame gap counted from a frame's start, as its own step (K3) after K2a is measured; setuid or `elevate` was still later.
- 2026-11-30: M41 A5a and A5b merged into `feat/gui` after a matrix of 120 of 120. K2's design (`docs/design/M39-K2.md`, on `feat/compositor-server`) found D1's lateness mostly in the compositor's rounding: K2a first, the kernel steps wait for the owner's answer. The owner asked for more parallel work: four lanes (A1d, A3c, A5c, K2a).
- 2026-11-30: M39 D1 measured (three runs of 8 combinations). The owner chose finer kernel timers now (M39 K2, risky, own design and matrix) and not M46 A for now.
- 2026-11-30: the owner accepted the boot splash's edges (M38 A2: 29 levels against a limit of 24, 0.01% of edge pixels), and wants the rights work (S1 to S3 and S6 of `docs/design/security.md`) before M43. Setuid or `elevate` is decided later. File dialogs return a toolkit `Document` (name, read, safe save) that hides a path now and a descriptor or grant later, as on macOS the sandbox hides behind a URL. It comes with the first file dialog (M42); M41 A5d and A5e have none. Text: kerning at every size (X3, before M42 pins more pictures) and Y2 with M42 A1. Unicode data files are committed, all of them; the East Asian font is a 16 px strike plus outlines, shared by `fontd` with a sealing syscall, and is generated at build, not committed. No audits for now. Open: text questions 1, 4 to 6, 8 and 9, security 1 to 5 and 7 to 10.
- 2026-11-30: M39 B3 to C2 and K1 merged into `feat/gui` after a matrix of 119 of 120 and the failed case passing on an unchanged re-run, plus a review on Fable whose three findings were fixed and re-verified; D1 goes on alone on the same branch.
- 2026-11-30: text design answers (owner, 2026-11-29): Chinese, Japanese and Korean shown, typing designed now and built after M45 (Korean first), Simplified Chinese forms first; steps X1 and Y1 in their own lane after M41 A5b, merged before A6a. Pre-check answers: CPUs stopped at a panic, the 64 KiB output limit kept, no tooltips without the focus. The pre-check's findings are in `M38.md`, `M40.md` and `M41.md`. `docs/design/security.md` and `ui-text-accessibility.md` are proposals with open owner questions; postponed work is listed in `docs/deferred.md`, to be kept current.
- 2026-11-29: M41 A1 to A4 and M37's T21 merged into `feat/gui` after a matrix of 116 of 116 in shards; the second lane waits for item 4 (M39).
- 2026-11-29: M38 designed and planned (`M38.md`, `m38.md`); the owner answered its questions, and wants every panic on the screen, not only one behind the splash; item 9 needs item 7 (shared files).
- 2026-11-29: the owner: design M38 now; no stop after M39 D1, apply the rules and document the decisions; run-time resolution decided after D1; add M37's T21.
- 2026-11-29: at the owner's request, between tasks: the high-contrast states inverted (M41 A3c), and two older kernel races fixed on the M39 lane (K1: the shutdown with `init` respawning, `ReleaseStackSlot` before its shootdown).
- 2026-11-29: M36 merged; M39 B3 to D1 started.
- 2026-11-29: the owner answered M40's questions: `Super` drag stays; closing does not quit an app, Force Quit in the window menu (M40) and the dock (M42), apps may opt out; the window menu gets `Super+F5`; `Super+Space`, `Super+Shift+Space` and `Super+L` do not count for M40; queue items 6 and 7 get the needs above.
- 2026-11-29: M40 designed and planned (`M40.md`, `m40.md`).
- 2026-11-29: the owner decided M41 questions 1 and 2: toasts are an in-window control, the gallery gets a thirteenth section (table, icon grid, text area).
- 2026-11-29: the owner decided M41 question 3: dialogs are in-window only for now, M40 A7 loses its modal dialogs; and approved a design agent for M40 (`M40.md`, `m40.md`), run from the coordinator.
- 2026-11-29: the owner decided M41 question 4: keypad digits always type digits.
- 2026-11-29: M35 Part D merged, matrix 111 of 111.
- 2026-11-29: M39 A1 to B2 merged, matrix 108 of 108; M35 Part D started. M36 Part A done, its matrix 104 of 104.
- 2026-11-28: M35 Part D designed and planned, M41 reviewed and planned, on `feat/gui-design`; lanes started (M36 and M39 A1 to B2).
- 2026-11-28: GUI first, M47 deferred; M35 Part D and M46 Part A added; M39 A1 and B1 moved beside M36.
- 2026-11-28: present regression fixed, full matrix green; baseline for the lanes. M39 designed and planned.
- 2026-11-28: the matrix of 2026-11-26 15:45 turned out to have run at `95b0b34` (no source changed since), so it was not repeated; its `fbbench` output showed the present regression.
- 2026-12-05: `feat/rights-pure` squashed into `feat/gui` (S6a, S6b-3/-4, S6c-1/-2 and what they build on; S6b-1 not ticked) after a matrix of 204 of 211 under load and the 7 failed cases passing on an unchanged re-run. `feat/rights` (S3b-5 rest) still has to take `feat/gui` in.
- 2026-12-07: the rights lane squashed into `feat/gui` (matrix 214 of 217; the three harness failures fixed and re-run). Merge notes for M43 and M44 under the Queue.
- 2026-12-07: M44 done in its reduced scope (full matrix 220 of 226, the six harness failures fixed and re-run; later review fixes checked by unit tests and the apps and shell UI cases only). Open gaps in `docs/milestones/M44.md`.
- 2026-12-07: M43 done in its reduced scope on `feat/session` (full matrix 229 of 231; the two `compositor_hostile` cases were a stale expectation, fixed and re-run; no second full matrix). Open: the owner sets a password and locks on an interactive image and reviews the design's Scope; P2, sec T30; `--hold-veil` and the desktop-target handover not run in QEMU (`docs/milestones/M43.md`).
