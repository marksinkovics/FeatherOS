# Apps survive a compositor restart

Changes M39 3.1, M42 D1 and question 2, and M43's "apps are gone (M42)".

## What survives

The programs `desktop` launched keep running when the compositor ends. A program on the toolkit's
`Application` (or one that calls `Connection::SetReconnect`) connects to the new compositor and
recreates its windows: same surface numbers, title, size limits, pointer shape, fullscreen wish
and the last committed picture. The shell, the assistive reader, the portal and the greeter are
still ended and started again (the portal turns reconnect off). A program without reconnect sees the end of file and behaves as
before.

## Identity, roles, views

- Reconnecting is not a privilege. To the compositor it is a new connection, identified only by the
  kernel's peer credentials, exactly as at first. It sends nothing that names an earlier
  connection, window or role, so no client can claim another's. Surface and buffer numbers are per
  connection.
- Roles and the app id come from `desktop` alone. It keeps them for each child it has not reaped
  (so the process id cannot have been reused) and grants them again to the new compositor, with the
  same flags and session number. They are queued after `SetSession`. A program that connects before
  its grant arrives has no role until it does.
- A program's view and rights are the kernel's and do not change.
- The client refuses to reconnect:
  - to a server whose user differs from the first one's (another user cannot bind the abstract
    name while the compositor is down and receive an app's pictures and keys);
  - when its parent process has changed: `desktop` is gone, so the old session's apps must not show
    up on the next desktop's screen;
  - after an `Error` event (the compositor ended it on purpose) or its own `Close`;
  - with a layer surface or after `ShellAttach` or `TasksAttach` (their state is not restorable).

## Lock invariant

Nothing may appear over a locked session. This rests on M43 D2 and I14, which do not change: the
new compositor is born closed, the curtain covers the normal layers, keys and pointer reach only
the lock's surfaces, and only `desktop`'s `SetSession` opens it. A restored window is an ordinary
window, so it is mapped under the curtain. A restored client cannot create a lock layer without the
lock role.

## Bounds

- Client: retries at 0, 50, 100, 200, 400, 800 ms, then every second, for 30 s, then the program is
  told the connection ended, as before. At most 3 losses in 60 s.
- `desktop`: unchanged, a third compositor end in 60 s gives the text shell; surviving apps are then
  ended, as they are when the compositor cannot be started. A log out, restart or shut down asked
  for while the compositor is down is answered Busy, as before.
- With a session channel the compositor no longer sends `Close` to windows when it is told to end,
  or a hung-compositor restart would close every app.

## What is lost

| Thing | After the restart |
|---|---|
| Popups, menus, tooltips | Ended: the program gets `PopupDone` |
| A drag, a held button or key | The program gets pointer and key leave |
| Window position, stacking, maximized, minimized, focus | The new compositor places the windows afresh |
| Clipboard | Empty (it lives in the compositor); a paste in flight gets no answer |
| Menu bar list, app flags | Sent again by the toolkit; a changed item state is that of the list |
| Layers (shell, lock) | Their programs are restarted |
| Notifications, a setting change in flight, an open portal dialog | Lost |

## Steps

1. Done: client reconnect and window restore; toolkit; `desktop` keeps and re-grants apps; no
   `Close` on a supervised shutdown.
2. Later: keep window placement and state (`desktop` or the client would have to carry it; the
   client's word could only be a hint).
3. Later: restore the clipboard, attention and menu item states; reconnect Task Manager.
4. Later: programs on the client library without the toolkit (games, Swift).
