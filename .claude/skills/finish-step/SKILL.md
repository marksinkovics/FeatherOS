---
name: finish-step
description: Update FeatherOS's docs when a milestone step, part or whole milestone is done - docs/milestones/, docs/roadmap.md, docs/development/, docs/posix.md, docs/status.md, docs/limits.md and CLAUDE.md's Status - in the house style. Use when the user says a step or part is finished, or asks to update the docs or the handover.
---

# Finishing a step, part or milestone

The user clears the conversation between steps, so these docs are the handover. The next session must be able to continue from CLAUDE.md's Status, docs/status.md and the milestone's file alone.

## 1. Check it is really done

- Tests for the work pass on **both** architectures at the level the cadence asks for: unit tests and the affected smoke mode for a step, the full matrix (`tools/check.sh --matrix` or `./build.sh test-all`) for a part that changes shared code (kernel, libc, the build, the disk image or the test harness) and for every finished milestone. If something was not run, say so and do not mark it done.
- `bash tools/quality.sh check` passes.
- Any limitation left behind is written down (step 4) and not lost.

## 2. `docs/milestones/M<N>.md` and `docs/roadmap.md`

- Open the milestone's file (`# <N>. <Title>`). Its parts are bullets of the form `- **Part K: <name> (done).** <what was built>`.
- For a finished part: add ` (done)` inside the bold label and replace the plan text with what was actually built. Name the files, types and functions a later reader needs to find it (`src/...`, `Namespace::Function`), say which test checks it (smoke mode, matrix case, CTest name), and record decisions and anything that turned out differently from the plan. Write in full sentences, past or present tense, no marketing.
- For a step inside a part, add it to that part's text in the same way (`step N done: ...`).
- Work that was moved out goes to `docs/ideas.md` or another milestone, with a note where it went.
- For a finished milestone: change the heading to `# <N>. <Title> (Complete)` and the status on its line in `docs/roadmap.md`, add a `**Summary:**` paragraph right under the heading (what the milestone gives the system, in a few sentences), and check the milestone's **Complete when** list item by item.

## 3. `docs/development/` and `docs/posix.md`

- `docs/development/<area>.md` (a new `##` or `###` section also gets a row in `docs/development.md`) is for users and developers: new programs and their options, test modes and environment toggles, syscalls (the syscall table), build options, how a subsystem behaves. Put each item into the existing section it belongs to. Do not write a changelog.
- Every new or changed libc function or header goes in `docs/posix.md`, including how it differs from POSIX and what is left out.

## 4. `CLAUDE.md` Status, `docs/status.md`, `docs/limits.md`

- `CLAUDE.md` Status stays at a few short lines: milestone numbers on `main`, on `feat/gui`, in progress, planned. Never add detail there.
- Per-milestone summaries go in `docs/status.md` (a finished milestone is one bullet; the one in progress gets one bullet with its branch, finished parts and `Next:`).
- A changed limit goes in `docs/limits.md`. Update `CLAUDE.md`'s Branches section when a branch is cut or merged.

## 5. Memory and handover

- Do not write `docs/handover.md` unless work is left unfinished in the middle of a step; then say exactly what is half done and how to continue.
- Save a memory only for something non-obvious that the docs and code do not record (a testing gotcha, a user preference).

## 6. Report

Tell the user which files were updated, the test status the docs claim, and suggest a commit message in the repo's style (`feat(<area>): ...`, `docs(roadmap): ...`). Never commit; the user commits.
