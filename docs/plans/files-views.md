# Files: list view, toolbar and bottom bar, new window

Owner, 2026-12-16 (laptop notes). Files today shows folders and files as icons (`IconGrid`), with a path field and Back/Forward/Up buttons in the content (`src/user/apps/files/view.{h,cpp}`; `Services::NewWindow()` exists).

## Decisions (owner)

- 2026-12-17 (owner): the list view is the default.
- Keep the icon view. Add a **list view** with columns Name, Size, Date Added, Date Modified, sortable by clicking a header (the `TableView` of the Elements app, `src/user/ui/controls/table_view.{h,cpp}`: `SetOnSorted`, `SortBy`).
- A new **View** menu in the menu bar: "as Icons" and "as List" (checked item), plus sort items, plus show/hide items for the toolbar parts and bottom bar parts.
- The view mode is **one global setting**, saved with the Files app's own settings; every window and folder opens in the last mode. Sort column and direction: same setting.
- A generic **Toolbar** and **Bottombar** component pair in the toolkit (`src/user/ui/controls/`): Back, Forward and Up buttons aligned left in the toolbar, the path field filling the rest of the width.
- The bottom bar shows, each part switchable in the View menu: item count and selection ("12 items", "3 of 12 selected"), free space of the volume, a clickable path breadcrumb, and an icon-size slider (icon view only; hidden in list view).
- File > New Window in Files must open a **new window**; today it only activates the open one. Same bug class as Notes (fixed in `7e48852a`: a window of the same process via `View::SetOpensWindow`; `src/user/notes.cpp`). Reuse that mechanism.

## Assumptions (change if wrong)

- Date Added = the file's creation time if the filesystem has it, else shown as "--". Check `docs/limits.md` and the Feather Disk node fields; FAT and exFAT have creation times, our own fs may not. If missing, drop the column from that volume and say so in the plan's "As built".
- Sorting is stable, folders first (as in Finder "Keep folders on top"), case-insensitive names; a persisted sort applies to both views.
- Icon-size slider values are a few fixed steps (for example 48, 64, 96, 128 px at 100%).
- List rows carry the same context menu, selection, rename, drag and drop, and keyboard behaviour as icon cells; `Space`/Enter open, arrows move.
- Keyboard: `Super+1` icons, `Super+2` list (Finder uses Cmd+1, Cmd+2).

## Tasks

- [x] F1. (af9106f7 on `feat/files-views`; `Bar` base, `Toolbar`, `Bottombar`, hidden children, gallery, `bar_tests.cpp`; unit tests and lint only) `Toolbar` and `Bottombar` components (a row with leading, flexible-middle and trailing slots; separator; themes; scales 100-200%; accessibility roles), gallery entry and tests. No Files wiring.
- [x] F2. (e2539e5a: `Toolbar`, `Bottombar`, View menu, `files/preferences.{h,cpp}`, `~/Library/files/preferences`; unit tests and lint only) Files: move Back, Forward, Up and the path field into the toolbar (buttons left, field fills the rest), add the bottom bar (count/selection, free space, breadcrumb, icon-size slider) with its show/hide items in a new View menu; settings keys (for example `files.toolbar`, `files.statusbar`, `files.show_*`, `files.icon_size`) saved with Files' settings. Update the Files tests and goldens.
- [x] F3. (`246f8ac7`; Date Added omitted: no creation time in the inode; sort keys name, size, modified) Files list view: `TableView` over the same model (Name with icon, Size, Date Added, Date Modified), sorting from headers and from the View menu, selection kept when switching views, View > as Icons / as List with `Super+1/2`, mode and sort persisted globally. Both views share selection, activation and context menu code.
- [x] F4. (a0ec8d22: same-process window, `APPS_PART=filesnew` passes on x86_64; Super+click skipped, the grid callback has no modifiers) Files new window: File > New Window opens a second window; opening a folder in a new window (`Super+click` or menu) too; session and S8 confinement notes in `docs/design/open-running.md`. Test through the real launch entry point, as for Notes.
- [x] F5. Docs (`docs/design/GUI.md`, `M44.md` Files section, `desktop-map.md`, `docs/development/gui.md`) and the QEMU cases: an `APPS`/`SHELL_UI_TEST` case for the View menu switching to list and sorting by Size, and one for two Files windows.

## Order and lanes

F1 first (alone, toolkit). Then F2 and F4 in parallel worktrees (F2 touches the layout and View menu; F4 touches launch and window creation: small file overlap in `files_app.cpp` and `view.cpp` menus, so F4 takes the menu item only). F3 after F2 (same files). F5 last. Verification per task: unit tests and lint; one `APPS` mode at the end of F3; the matrix runs at night.

## Open questions

- Date Added on our own filesystem: is there a creation time in the inode? (F3 finds out.)
- Should the toolbar later also hold a search field? Not in this plan.

## Progress

- 2026-12-16: F1 committed. F2 and F4 run in parallel worktrees cut from `feat/files-views`; F3 waits for F2; F5 last. Squash-merges go back into `feat/files-views`. Only unit tests and lint so far; no QEMU, no matrix.
- 2026-12-16: F2 and F4 squash-merged into `feat/files-views`; full unit suite 6724/6724. Open for the matrix: `apps_files_usb`, `apps files` (toolbar shifted the grid by about 28 px), new case `apps_filesnew` (number to check in `tools/matrix.py`).
- 2026-12-17: F3 committed (`246f8ac7`, unit 6740/6740, lint clean, 200% stick built). `apps.py` `FilesSubmenu` needed a second Down since F4 added Open in New Window to folder menus; `APPS_PART=files` passes. F5 docs merged; the list-view QEMU case is still open.
- 2026-12-17: F5 done: `APPS_PART=fileslist` (458/459) chooses View > as List from the bar by key and sorts by the Size header; the bar has no submenus, so View > Sort By is disabled there. Both arches pass.
