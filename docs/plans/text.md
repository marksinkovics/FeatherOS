# Text and accessibility groundwork: X1 and Y1

Branch `feat/text-groundwork`, cut from `feat/gui` at `c40b855` (M41 A5a and A5b in it); merged before M41 A6a pins the gallery. Design: `docs/design/ui-text-accessibility.md`, steps in its section 8, tests in 6, invariants in 3 of Part 1 and Part 2; the rows X1 and Y1 and "Other lanes" there bind. The later X and Y steps are planned when their turn comes.

**Rules:**
- **No pixel changes in X1:** every pinned sheet of M40 and M41 keeps its checksum (T15). If one moves, stop and report; it is not re-pinned.
- Only add to `widget.h`, `host.h`, `event.h`, `window.{h,cpp}` and the CMake lists (virtual functions with defaults, enumerators at the end): M41 A5c to A5e edit them beside this lane. `src/user/desktop/` is not touched.
- Integers only. Nothing uses the interfaces for 1.4.1 and 1.11 yet.
- The matrix runs once, after Y1.

| Task | Worker |
| --- | --- |
| X1a, X1b, Y1a, Y1b | `sonnet`, `effort: "high"` |

## Tasks

- [x] X1a. The text library with today's behaviour: `Text::Style`, `FontSet`, `Shape`, `Layout`, `Flow`, `Foreign` in `src/user/text/`, `StyleOf(role, scale)`; `Canvas`, `Surface` and `Font::MeasureText` on them; `Style::language`, `Text::Face` and the decorations as unused interfaces. Design 1.1 to 1.7, 1.4.1 and 1.11 (what X1 reserves). Tests T11, T12, T13 as far as today's behaviour goes, T15.
- [x] X1b. Every control on the library, `TextBuffer`'s display view and preedit, `Widget::OnCommit`, `OnPreedit`, `TextInput`, `Host::SetTextInput`, the two host events. Design 1.6, 1.11. Tests T15, T38.
- [x] Y1a. `Widget::Id`, `Describe`, `SemanticChildren`, `Perform`, `OnContextMenu`, `Notify`; item keys; one `Activate` per control. Design 2.2 to 2.4. Tests T19 to T22.
- [x] Y1b. The table's sort key, `TextField::SetProtected`, `DumpTree`, `elements.tree`. Design 2.2, 2.10. Tests T25 and the rest. Then the full matrix.

## Run log
- X1a (2026-11-30, sonnet high): done; 3120 unit tests after the last edit (log checked; 3079 before), `quality.sh check`, both architectures and a Release build, `PIXELS FONTS` on both green; no pinned sheet moved (T15). Mutations 6/6, two of them after the worker added or tightened a test. Departures: `Unit::Paragraph`; `Shape` takes a `Policy`; `Layout` on a shared base `Lines`; `Text::Point` and `Text::Size` of its own; no spans until X2. For X1b: Label and TextArea differ for a paragraph that starts with spaces and whose first word is wider than the line (Label breaks inside the word, `Layout` puts the spaces on a line of their own); `Layout` allocates on every `DrawTextEllipsis`; a fallback glyph in a monospace set keeps its own advance.
- X1b (2026-11-30, sonnet high): done; 3129 unit tests after the last edit (log checked), `quality.sh check`, both architectures Debug and Release, `PIXELS FONTS` on both and `SHELL` on x86-64 green; no pinned sheet moved (T15). Mutations 2/2. The worker reported no failed run; its transcript has failing runs of its own new tests while iterating, and it adjusted two of those tests: the Label oracle no longer keeps the spaces of a spaces-only line (`Label::Lines` leaves them out, they draw nothing), and an edit check now starts from the text the operation worked on. Departures: `leading_spaces_stay` keeps Label's wrapping, `IconGrid` calls `NextLineStart`, `Widget::OnPreeditEnd`. Accepted: the text scale is not applied to lists and tables; `TextArea` rebuilds its line index on every preedit change; decorations are stored, not drawn.
- Y1a and Y1b, one task (2026-11-30, sonnet high): done but for what needs the `elements` lane; 3162 unit tests after the last edit (log checked), `quality.sh check`, Debug and Release of both, `PIXELS` on both and `SHELL` on x86-64 green; no pinned sheet moved. Mutations 3/3. While iterating seven kinds of failures are in the worker's report: one oracle of the old table (Left and Right are now taken, the design's sort key), the rest its own new tests or missing events. Left for the merge with `feat/toolkit-elements`: the golden `elements.tree` over the `elements` window, its `ELEMENTS` comparison, the window's role and label, and a name for every focusable control there (I14). Departures: `OnContextMenu` forwards to the parent; scroll and table internals are not nodes; `DumpTree` takes `with_bounds`. Accepted: no event for a `Clipped` flip alone; a table describes its first 255 columns.
- Merge (2026-11-30): the full matrix on `feat/text-groundwork`, 120 of 120 in 646 s at low priority with 4 jobs, 3309 unit tests; squashed into `feat/gui`. `elements.tree` and what Y1 left are in M41 A6a.
