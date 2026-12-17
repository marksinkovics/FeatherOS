# Drag and drop (M45b part A): design

**Status:** draft for the owner's review, 2026-12-12. No code. Base: `docs/design/M45.md` 1.2 and 1.3 (D5, D8 to D13). Written from reading the source; nothing was built or run.

## Owner decisions (2026-12-12; they override the sections below)

- **Clipboard:** unchanged. A confined app may see a copied file's path. R3 is dropped and step D0 with it. The clipboard never grants file access, because an app can read it without a user action.
- **Drops on confined apps are allowed.** The app accepts or refuses by file type. R1 is dropped. Only a completed drop grants access, to that one file, read-only, as an open from the dock does (S8 portal). This needs a `desktop`-to-portal request and an S8 addition, to be designed in D3 and reviewed as security code; it replaces R7 and the "refused" row in section 3. R2 and R4 to R6, R8 and R9 stay.
- **Volumes:** move within one, copy only across.
- **Scope:** desktop icons in; text drags last and cuttable.
- **Name clashes:** a dialog with Keep Both, Replace and Skip (not "name 2" alone). Replace adds an overwrite path, so D5 is risky filesystem code.
- **Order:** after apps surviving a compositor restart and toolkit submenus.

## Next after drag and drop: folder grants for confined apps (owner, 2026-12-12)

- Grants are per app, listed in Settings with Add and Remove. Downloads is the default for apps that open files.
- Read-only unless the folder's "allow changes" switch is on.
- No shared temp folder: an app that needs one gets a private one.
- A drop or "Open With" outside a granted folder still gives that one file, without changing any setting.
- **Full Disk Access:** any app may request it; only the user grants it, and can revoke it at any time in Settings. Two levels, like a folder grant: read-only by default, writing only with "allow changes" on. It never exceeds the user's own rights. The request dialog is drawn by the system, not the app, and injected input cannot answer it. Revoking must also cut what a running app already holds open (close or restart it).
- The user controls what Downloads holds: files can be moved out, and the download location chosen.
- Not yet designed; how much the S4 views already support this is unchecked.

## 0. Where M45 no longer matches the tree

- Files in the clipboard is already built (wire 11, kind 2, `UI::Clipboard::SetFiles`, `UI::DecodeFileList`). Only the confined-app rule (section 4) and Terminal paste remain.
- M45's request numbers 37 to 39 and events 144 to 147, 156 and 157 are taken.
- `PointerButton` has no serial, so D11's "serial of a press" cannot be done as written.
- Notes is confined (S8), so "drop a file on Notes opens it" needs a portal grant.
- There is no move operation in `apps/files/operations.h`.
- Selection is single, so a file drag carries one item. The format still allows 64.

## 1. Protocol (`Wire::Version` 11 to 12)

| Message | No. | Body |
|---|---|---|
| `DragStart` (request) | 45 | `{id, kind, actions (1 copy, 2 move), button}`; `id` chosen by the client |
| `DragAccept` (request, object = surface) | 46 | `{drag, action}`; 0 refuses |
| `DragCancel` (request) | 47 | `{id}` |
| `DragEnter` (event, object = surface) | 167 | `{drag, kind, actions, count, x, y}` |
| `DragMotion` | 168 | `{drag, x, y, modifiers}`, at most once a frame |
| `DragLeave` | 169 | `{drag}` |
| `DragDrop` | 170 | `{drag, kind, action, x, y, modifiers, flags}`; flag 1 = source is restricted |
| `DragEnd` (to source) | 171 | `{id, action}` |

- Content reuses `ClipboardSet` / `ClipboardData` with flag bit 4 ("drag"): 480-byte chunks, 64 KiB, the same validator. `serial` is the source's `id` going in and the compositor's `drag` going out.
- Drag content goes to a second `ClipboardStore` instance. A drag never touches the clipboard.
- Recheck free numbers at merge time.

## 2. Compositor

New `compositor/drag.{h,cpp}`, a pure state machine: Idle, Collecting, Dragging, then Dropped or Cancelled. Time is an argument.

**Start** needs all of: the named button is held and its press was delivered to a surface of this client; the desk is open; no drag, compositor grab or popup grab is active. The content must then arrive whole and valid within `ClipboardSetMs` while the button is still down. A release before that is an ordinary click. Every refused or failed start answers `DragEnd{id, 0}`.

**Grab.** New `Seat::TakeGrab()` turns the client's implicit capture into a compositor grab. The source gets `PointerLeave`, and the release is swallowed. No surface gets ordinary pointer events during the drag.

**Drag image.** One scene node at the pointer, drawn by the compositor (D9): kind glyph, then the basename or first line (at most 24 clusters, as `Text::Foreign`), plus "+ n". Removed in the same frame as the end. No fly-back animation.

**Targets.** The topmost surface under the pointer, including shell layers, gets Enter, Motion and Leave. Accept state is cleared on every Leave, and an accept from any other surface is ignored. The cursor is `Moving` when accepted, else `NotAllowed`. A window hovered for 700 ms is raised, not focused. `Super+Tab` keeps working; the overview and window menu are unavailable.

**End.** Release over an accepting surface: `DragDrop`, then the content in chunks, then `DragEnd{id, action}` to the source. Everything else ends with action 0: Esc, `DragCancel`, release elsewhere, lock or idle, console switch, source or target gone, lost input.

## 3. Client and toolkit

- `Widget`: `virtual std::optional<DragData> DragContent(Point)`, `uint32_t OnDragOver(const DragInfo&, Point)` (returns the action), `void OnDragLeave()`, `bool OnDrop(const DropData&, Point, uint32_t action)`.
- `Root` starts a drag after 4 design pixels of movement with the press captured, hit-tests drag events, bubbles them like pointer events, and sends `DragAccept` only when the answer changes. The target paints its own `accent` border.
- `application.cpp` assembles the chunks and runs `DecodeFileList` again. A bad set delivers nothing.
- `IconGrid`, `ListView`, `TableView` gain item-at-point and per-item drop highlight. `TextField` and `TextArea` gain selection drag and a drop caret. Protected fields are never a source.
- A drag within one window takes the same compositor path.

| Source | Target | Result |
|---|---|---|
| Files item | folder, place, path bar, another Files window | same volume: move; other volume: copy; Alt: copy |
| Files or desktop item | Trash (dock, desktop, place) | existing trash put |
| Files item | dock icon of an app that takes the type | launch with the document |
| Files item | Viewer window | open it |
| Files item | Terminal | type the quoted path, never a newline |
| Files item | a confined app's window | refused |
| Text | text field or area, Terminal | insert (copy); within one widget: move, Alt copies |

- The target decides move or copy at drop time from the volume numbers, so the drag image shows no copy or move badge.
- Move is a new `Operations::Move`: identity check with `lstat`, then a no-replace rename. A name clash gives "name 2". A drop on its own folder does nothing. A folder into itself or a protected item is refused.
- There is no cross-volume move, so there is no new delete path.
- Open reuses `Session::LaunchWith`. A confined app gets a read-only descriptor and the file's last component as its name, never the path (S8 item 8, 2026-12-16). Accepted types reuse `open_with` `Classify`.
- Text between windows is copy only, so a dying target cannot lose the source's text.

## 4. Security rules

A client is **trusted** only if the kernel attested it, it has no `FEATHER_CREDENTIAL_CONFINED` and no `SETID` flag, and its real uid is the session's. Everything else is **restricted**, including unattested peers. `transport.cpp` already reads these flags and needs to keep `confined`.

| # | Rule |
|---|---|
| R1 | A restricted client gets no `DragEnter`, `DragMotion` or `DragDrop` for a files drag. |
| R2 | A restricted client cannot start a files drag, or it could label a path "holiday.jpg" and have the user drop it on the Trash. |
| R3 | The same two rules for the existing clipboard: a restricted `ClipboardGet` of a Files kind answers empty text, and a restricted Files `ClipboardSet` is dropped. |
| R4 | Content goes only to the surface that accepted and is under the pointer at release. Before that: kind and count only. |
| R5 | A drag exists only while the user holds the button that the source received. |
| R6 | The receiver acts only when `lstat` matches volume and node. Links are not followed. |
| R7 | A drop grants no rights, and no descriptor crosses the compositor. |
| R8 | No drag exists while the screen is closed. The greeter and lock never receive one. |
| R9 | Terminal filters dropped text with `Vt::FilterPaste`, strips trailing newlines on an unbracketed drop, and refuses a multi-line drop from a restricted source. |

**R3 closes a gap that exists today:** a confined app holding keyboard focus can ask for the clipboard and receive the copied file's full path as text. It cannot open the file, but it sees its name and location.

A restricted app can still receive dropped text. That is the user's intent, as with paste.

## 5. Failure cases

| Case | Result |
|---|---|
| Release before content is complete | click; `DragEnd` 0 |
| Invalid, oversized or late content | dropped whole; `DragEnd` 0 |
| Source exits after content is stored | drag cancelled |
| Target hangs or exits mid-send | never accepts, or data discarded; source unaffected |
| Release races the accept | target re-evaluates at the drop position |
| Item replaced or removed since drag start | `Changed` sentence, nothing done |
| Destination read-only, full or removed | existing `Describe` sentences and copy report |
| Rename returns other-volume | report `OtherVolume` |
| Drop while a copy job runs | refused at hover |
| Lock, idle or Esc mid-drag | cancelled; the later release goes nowhere |
| Second mouse button mid-drag | ignored |
| Text moved within one widget | offsets adjusted; one undo step |
| Old client (version 11) | refused at `Hello` |

## 6. Test plan

**Host:** `[wire]` (opcodes, sizes, flag bit 4 refused outside a drag); `[drag]` (every state and end reason, release before content, stale accept, timeouts, random sequences asserting R4, R5 and at most one `DragEnd` per `DragStart`); `server_tests` (trust matrix against source, target, clipboard get and set); `seat` (`TakeGrab`, swallowed release, cancel on hide); `[ui]`; `[files]` (`Move`); `[dock]`, `[terminal]`; `guirender` pictures of the drag image and highlights at scale 1 and 2.

**Smoke, both architectures** (`POLISH_PART=drag`): move to a folder and Alt-copy; between two Files windows; to a second volume; to the dock Trash; to the Notes dock icon and to Terminal; text drags; `wintest_hostile` (bad content, drag without a press, confined source and target, source killed, lock mid-drag).

Then `APPS SHELL SHELL_UI SESSION COMPOSITOR COMPOSITOR_HOSTILE WM ELEMENTS SECURITY` on both, and the full matrix once.

**Mutations:** drop the trust check on `DragEnter`; deliver content without an accept.

## 7. Steps (one worker each, in order)

| Step | Content | Check |
|---|---|---|
| D0 | R1 to R3 for the existing clipboard (useful alone) | unit, `APPS` |
| D1 | Wire messages, version 12 (`add-protocol-request` skill) | `[wire]` |
| D2 | `compositor/drag.*` and `Seat::TakeGrab` | `[drag]`, `[seat]` |
| D3 | Server wiring, drag image, cursor, raise, curtain cancel | server tests, `COMPOSITOR WM` |
| D4 | Client and toolkit API, one test program | `[ui]`, `ELEMENTS` |
| D5 | `Operations::Move` | `[files]` |
| D6 | Files source and targets, two windows | `APPS` |
| D7 | Dock and Trash targets, desktop icons | `SHELL SHELL_UI` |
| D8 | Terminal and Viewer file drops | `APPS` |
| D9 | Text drags (may be cut) | `ELEMENTS` |
| D10 | Hostile cases, matrix, docs | both architectures, matrix |

D0 to D3 are security relevant and need a review pass.

## 8. Open questions for the owner

1. Apply R3 to confined apps and the file clipboard? Recommended: yes. Pasting a copied file into a confined app then gives nothing.
2. Dropping a file on a confined app's window? Recommended: refuse for now; the dock icon opens it read-only.
3. Across volumes, copy only? Recommended: yes.
4. Text drags now or cut? Recommended: last step, cuttable.
5. Terminal newlines as in R9? Recommended: as written.
6. Desktop icons in scope? Recommended: yes.
7. Folder-clash questions (Keep Both, Replace, Skip)? Recommended: no, keep "name 2".

**To verify at implementation:** that the desktop-icons layer receives pointer events the way the dock does; how a dock launch behaves when the app already runs; that the no-replace rename is reachable through `OperationFiles` (`docs/design/rename-noreplace.md`).

## As built

### D1 and D2 (wire and state machine; no server wiring, no UI)

- `Wire::Version` 12, requests 45 to 47, events 167 to 171 as in section 1; bodies in `wire/drag_messages.h`. A chunk with flag 0x10 is valid only through `ValidDragChunk`, so until D3 the server ends a client that sends one, or a drag request, with a protocol error.
- R1 and R7 do not apply (owner decisions). The machine treats every target alike; the portal grant is D3's. R2 is checked at `Start` from `DragGate::restricted`, which D3 must set from the transport's flags.
- "Target gone" (section 2) is read as the surface that accepted and is under the pointer, or its client. A surface that goes while only hovered does not end the drag.
- A source surface that goes ends the drag, not only a source client.
- Empty text is invalid content.
- Additions to the design: `Seat::PressSurface` (the start check), `DragHost::DragGrab` (the machine enters Dragging only when the seat took the grab), `DragRaise` with the 700 ms timer.
- Left to D3: calling `Over` also when the scene changes and `Release` with the surface under the pointer at that moment; mapping `GrabEnd(false)` to `Release` and `GrabEnd(true)` to `Cancel`; a release while Collecting arrives as `PointerButton`; motion at most once a frame; Esc; the second `ClipboardStore` is the one inside `Drag`.

### D3 (server wiring, drag image, cursor, raise, curtain cancel)

- The portal grant for drops on confined apps is not built. Until it is, R1 stands as written: a restricted client is told nothing of a files drag, so it is not raised by the hover either. Text reaches it.
- "Restricted": no kernel credentials, confined, set-id, or a real uid other than the shell's. With no shell attached every client is restricted. The credentials are those of `accept`; a later `exec` is not seen.
- A drag start is also refused while any popup is mapped, a view or the window menu is open, or the seat or the desk has a grab.
- While a modal layer is mapped, only it and its popups are targets.
- `DragStart` needs the seat the server last applied actions to; the drag image is the desk's (`compositor/drag_image.*`), in the Top layer, without input.
- Esc is taken while a drag is collecting or going on.

### D4 (client, toolkit, `dragtest`)

- The content is assembled and checked in `UI::ConnectionHub`, not in `application.cpp`, so a program without an `Application` takes drops too. `DecodeFileList` runs again there; a bad set delivers nothing.
- The toolkit does not filter files. A receiver checks each entry with `UI::FileStillThere` before acting on it (R6).
- Drags start from the left button only, from the window's own widgets; popups are neither source nor target. A program has one drag of its own at a time.
- The source is told nothing of the outcome beyond `HostEvent::DragEnd`; no widget hook yet.
- Per-item highlight in `IconGrid`, `ListView`, `TableView` and the text controls' drag are not in this step (D6, D9).
- `dragtest` drags text within one window; the `ELEMENTS` smoke runs it (drop, then Escape).

### D5 (move and replace)

- `Operations` has `PlanDrop` (changes nothing), `Move` (one volume), and for a copy that replaces: `Stage`, `CommitStaged`, `DiscardStage`. A copy is the existing `CopyJob`; Keep Both names "name copy" as a paste does, not "name 2".
- A file or link replaces a file or link in one `rename` (`OperationFiles::Replace`, the only call that can destroy data by name). On FAT16 that is not atomic (`docs/posix.md`).
- A folder replaces a folder whole, not merged: the old one is renamed to `.replaced-N`, the new one takes its name, then the old one is deleted. A failed delete leaves `.replaced-N` and says so.
- A replacing copy is made in `.replacing-N` in the destination and swapped in only when whole, with nothing left out or renamed. A crash can leave either hidden folder; nothing is lost.
- Replace is refused for a folder and a non-folder, for an item that holds the source, for another name of the source, for protected places and mount points, and when the item is no longer the one the question named.

### D6 (Files as source and target)

- Source: a grid item, not in the Trash. Targets: a folder's cell, else the folder shown (grid, path bar, folder frame), and a places row; the Trash's row is the existing trash put.
- Alt copies; otherwise the drop moves within a volume and copies across (decided at the drop). Refused at hover: read-only volume, the Trash view, a copy or drop under way, an open dialog.
- A taken name asks Keep Both, Replace or Skip, per item; Escape drops the remaining items. A move reloads the window shown; the other window follows by its folder watch.
- `apps_files_drag` (matrix 450) drags by the tablet: `uitest drag` lets go in the same batch, so a target in another program has not answered yet and the drag ends unaccepted.

### D7 (dock and Trash targets, desktop icons; built on D4)

- Targets: the dock's and the desk's Trash (files, move), and Notes and Viewer in the dock (files, copy; `shell/drops.cpp`). The hover says nothing about names, so both apps light up for any files drag; a type they do not take is refused at the drop with a notice.
- Sources: the desk's Home icon, copy only. System and Trash carry nothing.
- The desk's Home takes files as a move within its volume; a taken name keeps both, and another volume is refused with a notice (no copy job in the shell).
- Confined Notes declares `txt md log conf` and opens the granted file read-only and unnamed; it asks first if its text changed. The Viewer is not confined, so its D8 drop needs no grant.
- Not built: a drop on a hidden auto-hiding dock (it is not revealed by a drag).
- `dragtest FILE...` offers files, for the `shell_ui_drag` smoke (matrix 460, 461).

### D8 (Terminal and Viewer file drops)

- Terminal types `"PATH" ` for each entry. The shell has only double quotes and no escape, so a drop with a `"` or non-text bytes in a path, or with an entry that changed, is refused whole with a toast.
- R9 for a restricted source: any line break left after filtering refuses the drop, so bracketed `text\n` is refused too.
- The Viewer opens the first entry with a picture's name that `FileStillThere` accepts. A confined Viewer gets no files drag until the grant step.

## 9. Single-file grant on drop for confined apps (D3b; owner decision at the top)

Reviewed as security code. Base: the owner decisions above, S8 (`docs/design/security-S8.md`, section 8 holds the portal's half). R1 is replaced for **confined** targets only; every other restricted client (unattested, set-id, another real uid) still gets nothing of a files drag. R2, R4 to R6, R8 and R9 stay.

**G1. Who asks.** Only `desktop` asks the portal. The chain is compositor, then `desktop` over the inherited control channel (`ControlOp::DropGrant`, compositor to `desktop`; no app holds that socket pair), then the portal over `feather-user-portal-<uid>`. Neither the target app nor the source ever names a file to the portal: the target only asks for "my drop number N" (`PortalOp::TakeDrop`), and the source's role ends at the compositor.

**G2. How a drop is authenticated.** A `DropGrant` is made in one place: the compositor's `DragDrop` host call, which the drag machine makes only on the seat's grab end (the user's release of the button the source got, R5) over the surface that accepted (R4). Esc, lock, a lost grab, a cancel by the source or a release elsewhere make none. The clipboard has no path to it: `ClipboardSet` and `ClipboardGet` never touch the drag machine. Injected pointer input needs `RoleTester` or `RoleAssistive`, both of which need `Service`, which no app holds.
- `desktop` acts on a `DropGrant` only while the session is `Active`, only for a process it launched itself as an app from a `confined=yes` entry, and only for a normal absolute path. Anything else is logged and dropped.
- The portal takes a `DropGrant` only on a connection whose peer is its parent process (`getppid()`, i.e. `desktop`), holds `Service` and has no view. The same op from any other peer closes that connection.
- A grant is the record (process, drag number, volume, node, path). Process ids are 64-bit and never reused. A `TakeDrop` is matched against the asking connection's own `SO_PEERCRED_FEATHER` process, so an app cannot name another's drop. A record is used once (replay finds nothing), replaced by a newer record of the same process and number, and forgotten 5 s after it arrived. A `TakeDrop` with no record waits up to 2 s for `desktop`'s (the two travel separately), then gets `NotFound`. Drag numbers start again with a new compositor, but the portal ends with the compositor it was started for (`SetReconnect(false)`), so no record outlives the compositor that numbered it.

**G3. What a confined app learns before the drop.** It declares the file types it takes with `DragTypes` (request 35, on its surface: up to 128 bytes of extensions, the grammar of `PortalOpen`). A files drag is offered to a confined surface only when it carries exactly one file whose name ends in `.<ext>` for one of the declared extensions (compared without regard to case), and its path fits a `DropGrant` (at most 239 bytes). Then the surface gets `DragEnter` (kind Files, count 1), `DragMotion`, `DragLeave` and a `DragDrop` with `DragGrantDrop` set and **no content**. So the app learns only "one file of one of my types": not which type, not the name, not the folder, and nothing at all of a drag it would not take.

**G4. TOCTOU.** The portal opens the path as the user, `O_RDONLY | O_NOFOLLOW`, and compares `fstat` of the descriptor with the volume and node the source put in the list (`SameNode`, so FAT drops are refused, as in S8). Only a regular file is handed over. The descriptor is read-only and carries no save grant (grant 0) and no path; the answer gives the base name only (owner, 2026-12-16), so the app can title the document: a save becomes Save As through the dialog, as for a launch document.

**G5. Links.** A link at the last component is never followed (refused as `Link`). The folder's real path is resolved; a file whose resolved folder is in `<home>/Library` is refused, as the dialog never lists it.

**G6. Revocation.** Nothing outlives the descriptor: no grant number, no record in the `GrantBook`, nothing in Settings. The descriptor ends when the app closes it or exits; an unclaimed record ends after 5 s.

**G7. Failure cases.**

| Case | Result |
|---|---|
| Two or more files, a type not declared, no `DragTypes`, a path over 239 bytes | Not a target; the app is told nothing |
| Restricted but not confined (unattested, set-id, other uid) | Not a target (R1 as before) |
| Release, then lock before `desktop` reads the `DropGrant` | `desktop` drops it; the app's `TakeDrop` ends `NotFound` |
| Target not `desktop`'s confined app (a pid it did not launch, or unconfined) | Dropped and logged |
| Portal not running | The app's connect fails; nothing delivered |
| File replaced, removed, a link, a folder, on FAT, or in `Library` | `Changed`, `Link`, `NotFound` or `NotPermitted`; nothing delivered |
| `TakeDrop` of a number never dropped on it, or a second time | `NotFound` after at most 2 s |
| `DropGrant` from an app's connection | That connection is closed |

**G8. Steps.** One worker (this one): the portal records and checks (`desktop/portal/drops.{h,cpp}`, host-tested), `ControlOp::DropGrant`, `desktop`'s checks and its portal connection, the compositor's target rule and `DragTypes`, the toolkit's `TakeDrop` and `Window::SetDropTypes`, `portaltest --drop` and `dragtest --file`, unit `[portal]` `[session]` `[drag]`, smoke `APPS_PART=portaldrop` on both architectures.

### D3b (single-file grant on drop; section 9)

- Built as G1 to G7: `desktop/portal/drops.{h,cpp}` (records, peer roles, `OpenDropped`), `PortalOp::DropGrant` and `TakeDrop`, `ControlOp::DropGrant` (107), `Supervisor::OnDropGrant` and `SystemHost::GrantDrop`, `Wire::DragTypes` (request 35) and `DragGrantDrop`, `Server::TakesDrop`, `UI::TakeDroppedFile`, `Window::SetDropTypes`, `DropData::granted`; `portaltest --drop`, `dragtest --file PATH`.
- The toolkit waits for the portal's answer in the drop (at most `DropAnswerMs`, 2.5 s); a portal that never answers freezes the app's loop that long.
- A drop while the app waits on a portal dialog delivers nothing.
- Smoke `APPS_PART=portaldrop` (matrix 470/471; `apps_portal` 472/473 added with it): the harness drags with QMP, since `uitest drag` releases before the source's content arrives.
