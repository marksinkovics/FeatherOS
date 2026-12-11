# Handover: the night run of 2026-12-10 (`feat/taskmanager`)

Morning summary. Plan: `docs/plans/taskmanager.md`. Delete this file once the branch is merged and the "Check by hand" list is done.

## What works

Three lanes, squash-merged into `feat/taskmanager` (on top of `feat/screenshot`, b064ebfb); `git log -3`:

- **Lane B, shell** (`dddbc13e`): the clock's calendar popover and `dock.position` left and right (`docs/deferred.md` rows 122 and 125 struck).
- **Lane C, games in windows** (`5810012e`): `SetFullscreen`, the full-screen layer, pointer shape `None`, the window `DisplayBackend`, `featherfall` and `wickdeep` registry entries, `GAMES_DESKTOP=ON`. Matrix 340 to 345.
- **Lane A, Task Manager** (`5d8269cc`): `/proc/diskstats` and `/proc/netstat`, shared samples and model, `UI::Sparkline`, End Task, the grantable `Tasks` role (refused while the desk is closed), a read-only Services tab, smoke part `tasks` with T46 End Task. Matrix 320 and 321. `desktop_main`'s `Split` now accepts single quotes.
- Wire `Version` 9 (lanes A and C combined). Formats: diskstats `name sector_bytes read_sectors written_sectors`; netstat `name up rx_bytes rx_packets tx_bytes tx_packets rx_dropped`.

## Failed, left out, limits

- **Services is read only:** Restart is disabled because the administrator's actions (C2a) are not built.
- **T46 is incomplete:** "minimized 5 s, read counter unchanged" is not checked.
- **`top` changed behaviour:** a counter that goes backwards is no use; a changed start time is a new process (it used to wrap to a huge number).
- **`quality.sh --fix` hung once** in `clang-tidy --fix` on aarch64; a re-run was fine.
- The Task Manager's pictures were in the removed lane worktree `FeatherOS-tasks-app/build/pictures/tasks/`, which is gone. Regenerate them with `FEATHEROS_PICTURE_OUT=dir build/unit-tests-ninja/featheros_unit_tests "harness: the task manager*"`.
- Games need 1024x768 of logical screen: at 200% scale they say the screen is too small.

## Matrix result

Full matrix on feat/taskmanager (both arches): 259/260 (318 re-run and fixed afterwards). The one failure, `318_aarch64_screenshot`, was a harness problem: the 5 s toast timed out and the first tablet event on aarch64 is lost, so the click on Show never landed. `screenshot.py` now keeps the toast (`notify.seconds=0`) and moves the pointer before the click. The first-event loss on aarch64 may be a real kernel or compositor bug; not investigated. Re-run of 318 alone passed 3 times, 317 still passes; the rest of the matrix was not re-run after that test-only change.

## Pictures

`/Users/marksinkovics/workspace/workspace_os/FeatherOS-tasks/build/pictures/shell/`: `clock_calendar.png`, `dock_bottom.png`, `dock_left.png`, `dock_left_tip.png`, `dock_right.png`. Task Manager: see above (regenerate).

## Check by hand

- Clock: press it, see the calendar; press the bell, Quill or elsewhere, it closes.
- Settings, Dock: position left and right; the work area, tips and arrow keys follow.
- Task Manager (dock or menu): all three tabs; End Task on a busy program (SIGTERM, then a kill after 2 s); other users' processes and pid 1 are refused; Performance graphs move; a minimized window stops reading (not tested).
- Games from the Games menu: full screen, no pointer, `Super+Tab` away and back, Esc closes.
- `top` in a Terminal.

## Branches

`feat/tasks`, `feat/shell-extras` and `feat/games-window` are merged and can be deleted. Next: `git rebase --onto main <feat/screenshot tip> feat/taskmanager` after `feat/screenshot` reaches `main`.
