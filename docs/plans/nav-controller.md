# Navigation controller (item 3 of `hw-observations-2026-12-16.md`)

Owner, 2026-12-16. Sample approved: header, slide animation and back button as in the artifact "FeatherOS navigation controller sample". Settings first; the control is generic.

## Decisions (owner)

- A generic toolkit control, `NavigationStack`, in `src/user/ui/controls/`.
- Any widget pushes with one call (`Push(screen)`): the Settings icon grid keeps its icons and navigates with the slide; list rows, buttons and links work the same.
- Pop: back button, `Esc`, `Super+[`, mouse back button (button 4), and a window-menu "Back" item (disabled at the root).
- Settings search: the field stays in the bar; typing pops to the root and shows results; picking a result pushes its pane.

## Assumptions (change if wrong)

- Animation follows the Appearance "animations" row and reduce-motion: off means an instant swap. Duration about 240 ms, ease-out, from a toolkit token.
- The incoming screen slides in from the right; the outgoing one moves left about 30% and fades. Pop is the reverse.
- The bar is a centered title with the back button naming the previous screen (the root's title for the first level); no back button at the root.
- Focus: after a push the first focusable widget of the new screen; after a pop the widget that pushed.
- Accessibility: back button is a real button with the previous title in its name; the stack announces the new title.

## Tasks

- [x] N1. `NavigationStack` control: screen stack (`Push`, `Pop`, `PopToRoot`, `Depth`, titles), bar (title, back button), slide animation on the `animation.h` clock, instant mode, `Esc`/`Super+[`/mouse-back, focus handling, accessibility names. Gallery entry. Unit and host scene tests (stack logic, animation frames at t = 0, mid, end; reduce-motion; keyboard).
- [x] N2. Window-menu "Back" item and mouse button 4 plumbing through `Application`/`MenuBarModel` (button 4 may need an input event in the compositor wire; check `docs/design/M40.md` input list before adding).
- [x] N3. Settings: replace the "All Settings" button and title row with the stack. Root = category grid (icons unchanged), pane = pushed screen. Deep links (`ShowPane(id)`, launch with a pane id) push directly, without animation. Search per the decision above.
- [x] N4. (none: no Settings pane has a sub-page) Second-level screens where a pane has a sub-page today (Privacy per app, Services detail, admin dialogs stay modal), if any; otherwise none.
- [x] N5. Docs: `docs/design/GUI.md` Settings section, `desktop-map.md`, `docs/development/gui.md` control list; matrix cases `elements`/`access` (Tab counts change) and a `SHELL_UI_TEST` case for push, pop and `Esc` on both architectures.

## Order and lanes

N1 first (alone). Then N2 and N3 in parallel worktrees (N3 needs only N1's API; N2 touches input and menus). N5 last. Verification: unit tests and lint per task; QEMU modes at the end of N3; the matrix runs at night.

## Open questions

- Mouse button 4: answered, forwarded already; the client dropped it (`Button::Back`). PS/2 mice report 3 buttons only.
- Should Files and Task Manager adopt the stack later? Not in this plan.

As built: Settings search field sits in the root page above the grid, absent in panes (2026-12-16). N3b added the Go > Back row. N5 left: the QEMU case for push, pop and Esc, and the matrix re-baseline (Tab counts, `Back to Settings` in `tools/smoke/cases/apps.py`).

N5 done 2026-12-17: `APPS_PART=settings-nav` (462/463, an `APPS` case, as `uitest` runs there) pops by the back button, Go > Back and `Esc`; `settings-admin` opens panes by search (the System group is below the fold), `settings-more` opens the screen-off drop-down by key. Both arches pass.
