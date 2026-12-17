# Laptop observations, 2026-12-16

Owner's notes from a run on the T480. One worktree each; scope to be set when picked up.

- [x] 1. (91c8dbfc; elements/access Tab counts moved to 20/22, re-run in the matrix) Combobox (dropdown) control; replace segmented controls in Settings where options are many or long.
- [x] 2. (6626eb5e; overview ×, bar menu item; Settings pane count dropdown still cuts from the end) Workspaces: no way to remove one; add a remove button.
- [x] 3. (N1-N4 on `feat/nav-controller`; N5 QEMU case open) Navigation controller (iOS style, optional push/pop animation) replacing the "All settings" button and title in Settings. Build a sample first and validate it with the owner before implementing.
- [x] 4. (83e7887c; popup shadow margin was hit-tested) Menu bar: with one menu open, clicking another item to its right does not switch; to its left it does.
- [x] 5. (580be9c1; `IconGrid::SetWholeWords`; 125/150/200% unchecked) Settings: card titles such as "Workspaces" and "Notifications" wrap the last letter to a new line in the default state, not when searched. Make the width dynamic (other languages later).
- [x] 6. (c9ae601c on `feat/hw-fixes`; portal gives the base name, owner OK 2026-12-16) Files: double-click on `changes.txt` opens Notes, but Notes shows "Untitled".
- [x] 7. (line numbers, wrap toggle, .md highlight; options not persisted) Notes: line numbers, Markdown syntax highlighting (no rendering), word-wrap toggle (`TextArea` always wraps; needs horizontal scroll).
- [x] 8. Feather menu search vs `Super+Space` (Quill): leave as is (owner, 2026-12-16).
- [x] 9. (1478a47d; key `bar.battery_percent`) Battery bar item: toggle for the percentage.

Order (owner-approved small items first): 6, 5, 4, 9, 2; then 1; then 7; then 3 (sample first).

Done on `feat/hw-fixes` 2026-12-16: 4, 5, 6, 9, 8 (no change). Unit tests and lint only; no QEMU, no matrix (runs tonight). Next: 2, 1, 7, 3.
Plan for item 3: `docs/plans/nav-controller.md`. Item 7 merged.

Second laptop round, 2026-12-16 (stick of 8cb6da6e):
- [x] A1. Settings: the search field belongs in the first page's content (above the grid), not above the bar for every screen.
- [x] A2. (c4533458: `Window::OpenPopupMenu` closed the old popup before placing the new one, so the compositor returned the keyboard to the app and the bar closed the new menu; not seen on the laptop yet) Menu bar: with a menu open, hovering another title closes it and opens the hovered one (macOS), not only on click.
- [x] B1. Notes: double-click on `changes.txt` still shows "Untitled".
- [x] B2. Notes: line numbers not visible (View menu toggle; check the menu reaches the bar and the toggle works on the laptop).
- [x] B3. Notes: File > New does not open a new window; two documents must be editable at once.

Files items (list view, toolbar, bottom bar, new window): `docs/plans/files-views.md`.
