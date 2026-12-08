# Handover: the desktop GUI (M35-M47), 2026-11-28

Written when the owner switched accounts. Read `CLAUDE.md` first, then this file. Delete this file once its "Next steps" are done or moved into a plan.

## Where things stand

- **Branch `feat/gui`** (worktree `FeatherOS-gui`) is the GUI integration branch, rebased onto `main` at `4b5ac68` (the review fixes). On top of `main`, in order:
  1. Four docs commits: the design (`docs/design/GUI.md`, `docs/design/gui/` with the prototype, `HANDOFF.md` and the pointer artwork), the plan (`docs/plans/gui-plan.md`), and the M35, M36 and M37 designs and plans.
  2. `59a59a5` M37, pixels, design tokens and live artwork (squashed from `feat/gui-pixels`).
  3. `09440b5` M35, screen size from the bootloader, compositor input, fine clock (squashed from `feat/screen-input`).
  4. `171ff54` the M36 design without the user-copy drain (the review fixes on `main` already copy each user page under `memory_lock`).
  5. `d5ba159` `fontview`'s glyph pages on any screen size (the `--card` still needs 1024x768).
  6. `95b0b34` M47, games that fill the screen, planned at the end of the roadmap.
- **Verified after the rebase:** both architectures build, `quality.sh check` passes, all 2146 unit tests pass, `FONTS` passes on x86-64.
- **Full matrix after the rebase:** passed, 104 of 104, on 2026-11-28 with the wide kernel `memcpy` (`docs/plans/gui-status.md`, "Present regression").
- **Uncommitted on purpose:** `docs/design/M41.md`, a first draft of the toolkit design, in the design worktree `../FeatherOS-design` (branch `feat/gui-design`), where it is reviewed. It is not linked from any plan.
- **Old branches:** `feat/gui-pixels` and `feat/screen-input` are superseded by the squashes on `feat/gui`; their worktrees are gone.

## How the work is run

- Designs are written one milestone ahead per track, never further, on `feat/gui`. Each milestone has `docs/design/M<n>.md` (decisions, design, files per step, invariants, edge cases, tests) and `docs/plans/m<n>.md` (tasks for autopilot).
- Implementation runs with `/autopilot docs/plans/m<n>.md` in its own worktree on a `feat/<topic>` branch cut from `feat/gui`, coordinator on Opus, Sonnet workers. Finished milestones are squash-merged into `feat/gui`; `feat/gui` goes to `main` when the owner chooses.
- Only one QEMU matrix at a time across worktrees.
- The owner's global rules: Angular commit messages, no Co-Authored-By line, track everything in repo markdown (no GitLab, Linear or Claude artifacts), keep `CLAUDE.md` lean.

## Decisions the owner made (do not reopen without asking)

- 2026-11-25: kernel work first and every app a separate process (D1); C++ throughout (D2); any screen size early, tested at 1024x768 and 1920x1080 (D3); one user with one real password (D4).
- 2026-11-26: artwork is drawn live from outlines, not pre-rendered (D12); only the boot animation's frames are pre-rendered.
- 2026-11-28: the GUI comes first; M47 (games that fill the screen) is deferred.
- The boot animation in `docs/design/gui/HANDOFF.md` is final.

## Next steps

Moved to `docs/plans/gui-plan.md`, "Order from 2026-11-28", and tracked in `docs/plans/gui-status.md`. Next: the queue there. M39's design inputs: `docs/design/M35.md` section 7 (present cost), `docs/design/M36.md`, M37's `src/user/graphics/canvas.h` and `src/user/ui/art.h`, and the plan's D6-D10.

## Facts found along the way

- AArch64 under QEMU has no screen above 1024x768: the `ramfb` firmware lists only 640x480, 800x600 and 1024x768. A virtio-gpu driver is in `docs/ideas.md`.
- `featherfall` and `wickdeep` centre their 1024x768 layouts on larger screens; M47 changes that.
- When rebasing `feat/gui` onto a new `main`, `CLAUDE.md` conflicts in almost every commit (long single lines). Resolving word by word with `git merge-file` on space-split copies of the three index stages keeps both sides' edits; the status lines and the Autopilot line need picking by hand.
