# A document or note for a running app (M51.2)

Builds the `docs/deferred.md` M44 row "a note or document for a running app". Replaces the reserved
`ShellOpen`/`OpenNote` pair of M44.md 1.1: delivery is decided by `desktop`, which already sees every
`Launch` (shell, Files and programs), so the shell needs no new request.

## Decisions

- **Opt in.** An `.app` file with `flags=deliver` takes deliveries: Notes, Viewer, Files. A launch
  with a document or note while such an app runs goes to the running process, also when the launch
  asked for a new instance, and is answered `Started` with that process. A launch with neither is
  unchanged (New Window stays a new process).
- **One process, many windows.** The app opens a window per delivery. Its menus follow the active
  window; closing a window ends its view, the last one ends the app.
- **Unconfined targets** (Viewer, Files) get the text: the note, or the document's absolute path,
  which the app opens with its own rights. `desktop` first checks that the path names the node of the
  asker's descriptor.
- **Confined targets** (Notes) never get a path or text. `desktop` records a portal grant (S8, the
  drop grant of drag-and-drop.md 9) under a number of its own (high bit set, so it never meets a
  compositor drag number) and the app takes a read-only descriptor with `TakeDrop`; the portal's answer carries the file's last component, which titles the document (`DocumentFactory::FromHeld`). A note cannot be
  delivered to a confined app.
- **Fallback.** Anything that cannot be delivered (path of 240 bytes or more for a confined app, no
  portal, a stale path, a process that is ending) is launched as before.

## Wire

- Session control, `desktop` to compositor: op 9 `Deliver` {process, grant, flags `GrantByUser`,
  asker, `text[256]`}. Exactly one of `grant` and `text` is set.
- Desktop protocol, version 15: event 139 `OpenDocument` {grant, reserved, `text[256]`}; app flag
  `AppTakesDocuments`. The compositor holds at most 8 deliveries for a process that has not sent the
  flag yet, for 60 s.

## Review fixes

A confined asker (kernel peer credentials) is never delivered for: it is answered as a launch, so a
reply says nothing about a path. A delivery's portal record lives 65 s, past the compositor's 60 s.
Each mapped window uses up one delivery, and request 42 `DocumentDropped` gives one up when the app
opens no window. Known: an unconfined app opens a delivered path by name after `desktop` checked it
against the asker's descriptor; passing the descriptor would need one on the control channel.

## Focus

A delivery lets the app's next window take the keyboard under the rule of a first window (4bde1fa8):
the launch was the user's (shell), or the asker had the focus at the delivery and still has it.

## Limits

An app holds at most 8 windows (`Application::MaxWindows`); a delivery past that is dropped by the
app. `desktop` picks the oldest running process of the app. Settings (a pane note) and Terminal are
not changed.

Files' New Window and Open in New Window open a window of the same process (`Session::NewWindow`), not a new one; at the 8-window cap Files asks the launcher, which activates the running Files.

## As built

Notes called `LaunchDocuments()` before `SocketPeer::Connect`, which is what passes the gate, so a
launched document never showed; it now asks after connecting. `APPS_PART=deliver` (matrix 520,
521) covers Notes and the Viewer from Files. A folder note to a running Files has host tests of the
delivery path only, no smoke.
