# Folder grants and Full Disk Access for confined apps (design)

**Status:** design, 2026-12-13, written before the code. Parent: the owner's decisions in `docs/design/drag-and-drop.md` ("Next after drag and drop"), S4 views (`security-S4.md`), the S8 portal (`security-S8.md`). Security code: every part is reviewed as such.

## 1. What S4 views already give, and what they lack

- A view is fixed at spawn (V4) and a child's view must lie within its parent's (V1). So a grant can only reach an app through the view `desktop` builds at launch. **A grant added while the app runs applies at its next launch.** A grant taken away cannot shrink a running view: the app must end (section 7).
- Entries add up (union rule, S4 1.4). There is no way to say "all of the home but `~/Library`". Full Disk Access needs that, so S4 gains two entry kinds (section 3).
- At most 16 entries, four of them libc's devices (S4 1.10).

## 2. Decisions (conservative)

- **D1. `~/Library` is always hidden from every confined app, except its own folder.** Every confined view gets a hide entry for `<home>/Library`, and its own folder `<home>/Library/<id>` lifts it. No folder grant and no Full Disk Access ever reaches another app's data, and a folder grant whose path a link sends into `~/Library` finds nothing there (the hide is on the physical path the kernel resolved).
- **D2. Full Disk Access is the user's files, not the system.** Its entries are `/home` and `/media` (removable volumes), `r` or `rw`, never `x`. Not `/`, `/etc`, `/dev`, `/proc`, `/tmp`, `/system` beyond the default `rx`. With the hide of D1 it never reaches `~/Library`. Other users' homes stay behind their modes: a view never adds rights (S4 D1), so it never exceeds the user's own.
- **D3. Folder grants.** A granted path must be normal and absolute (no `.`, `..`, `//`, no trailing `/`), at most 223 bytes, inside the user's home or `/media/`, not the home itself, and not `~/Library` or inside it. Each grant is `r`, or `rw` when its "allow changes" switch is on. At most 6 per app.
- **D4. Downloads.** An app whose entry says `files=yes` (Notes, the test apps) has `~/Downloads:r` until the user changes its list; a removed default stays removed (a `nodefault` line). `desktop` makes `~/Downloads` as the user before such a launch, as it makes `~/Library` (S4 1.11).
- **D5. No shared temp.** A confined view never holds `/tmp`. An app that needs scratch space uses its own folder; `desktop` makes `<home>/Library/<id>/tmp` with it.
- **D6. Where grants live.** `/etc/grants/<uid>`, written only by `desktop` (uid 0): the directory is `root:root 0755`, the file `root:<user's group> 0640`, replaced whole through a temporary file and `rename`. The user's programs (Settings) read it; nobody but `desktop` writes it. A confined app cannot even read it: `/etc` is in no confined view. A group shared with other users lets them read (not change) the list; stated as a limit.
- **D7. Who may change grants.** Only Settings (the process `desktop` launched with `RoleSettings`), over the session socket, with `SessionOp::GrantChange`. Full Disk Access can also be turned on, read-only, by the portal (the process `desktop` started as its portal, `RolePortal`) after the user said yes in the portal's dialog. No other peer, and never an app, can change anything.
- **D8. The request dialog.** Full Disk Access is asked through the portal (`PortalOp::AskFullAccess`). The portal draws the dialog in its own window; it names the app from the registry after `desktop` confirmed the asking process is that app. The portal marks that one window as the Full Disk Access dialog (`SetGuarded`, which only a `RolePortal` or, for its widening confirmation, a `RoleSettings` client may send); the compositor refuses every injected input (the tester's, `InjectRefused`) and every accessibility action (`AccessRefused`) that would reach it, and nothing else of the portal (owner, 2026-12-13: only the dialog window, not every portal window). Real devices (and QEMU's, which are real to the guest) answer it. Against spoofing, overlays and timed clicks: only the portal's `SetFullAccess` read-only can grant, so a look-alike drawn by an app grants nothing; the dialog takes the focus when it maps; it takes no input for 1 s after it maps, nor while any surface that is not the portal's is drawn over any part of it, and the second starts again when it is clear; Deny is the default button and Escape and closing deny. Reading its accessibility tree stays allowed, so a screen reader can speak it.
- **D9. Revocation cuts what is held.** When a grant is removed, a switch turned off, or Full Disk Access revoked, `desktop` kills (SIGKILL) every process of that app's view origins, scanning `/proc` again until a pass finds none alive. The kernel gives each confined process a view origin (`ViewOrigin` in `/proc/<pid>/status`): the pid of the process an unconfined parent spawned with a view; every descendant keeps it, narrowed views included, and a confined parent that is gone cannot give a fresh one. `desktop` keeps the origin of each confined launch until a revocation ends it or its launch has ended with nothing of it left, so a revocation needs nothing read from the launched process and finds what is left of it while the kernel ends its subtree. Descriptors die with the processes. Widening (a new grant, a switch on) only applies at the next launch; Settings says so.

## 3. Kernel: hide and lift entries (S4 addition)

`User::ViewHide = 8`, `User::ViewLift = 16`. A hide entry has access `ViewHide` alone. A lift entry has `ViewLift` with at least one of `r`, `w`, `x`. `CheckView(view, p, bits)`:

1. No view: `Allowed`.
2. `p` is **hidden** when some hide entry holds `p` and no lift entry that lies strictly inside that hide entry holds `p`.
3. Hidden `p`: with `bits == 0` and `p` above a lift entry inside the hide, `Allowed` (the walk to the app's own folder); otherwise `Outside` (`ENOENT`, as a name outside any view).
4. Otherwise the S4 rule over the non-hide entries (`Allowed`, `Denied` or `Outside`).

`ViewWithin(inner, outer)` adds: for each hide `H` of `outer`, either `inner` has a hide holding `H`, or no non-hide entry of `inner` holds `H`. Every non-hide entry of `inner` must pass `ViewAllows(outer, path, access & rwx)` as before; a hide entry of `inner` needs nothing. `FormatView` prints a hide as `h-- <path>` and a lift entry's letters in capitals (`RW- <path>`). libc and `ParseSpawnRequest` accept the two bits; the registry's `view=` grammar does not (only `desktop` makes them).

## 4. How a view is built at launch

`AppView` (pure, host-tested), for a confined app with a home:

| Entry | Access |
|---|---|
| `/system` | `rx` |
| `<home>/Library/<id>` | `rw` + lift |
| `<home>/Library` | hide |
| the entry's `view=` | as written |
| each folder grant | `r` or `rw` |
| Full Disk Access: `/home`, `/media` | `r` or `rw` |

plus libc's four devices. A launch whose view would pass 16 entries is refused (`CannotStart`); Settings refuses a seventh grant first. Folders made as the user first: `~/Library`, `~/Library/<id>`, `~/Library/<id>/tmp`, and `~/Downloads` when the app has the default. A grant whose folder is gone makes the spawn fail (`ENOENT` from the kernel's resolution), so `desktop` leaves out a grant whose path does not resolve as the user at launch and logs it; the record stays.

## 5. Path rules and links

- Settings sends the path the user picked in its folder dialog. `desktop` checks it lexically (D3) and stores it as given. The kernel resolves each entry at spawn, as uid 0 with no view, following links (S4 1.2).
- A link would let a confined app that may write under one grant send another grant (or, with Full Disk Access `rw`, any) anywhere the user may go at its next launch. So at launch `desktop` `lstat`s every component between the home (or `/media`) and a granted folder and leaves out, and logs, a grant that is a link or lies below one. The app waits at its gate after the spawn; `desktop` reads `/proc/<pid>/view` and ends it (`CannotStart`, logged) unless every granted path is there as given, which catches a link swapped in between the check and the kernel's resolution.
- `~/Library` stays out of reach whatever a path names (D1, the hide is applied after resolution).
## 6. Wire

- `SessionOp::GrantChange` (5): `kind` (`AddFolder`, `RemoveFolder`, `SetChanges`, `SetFullAccess`, `ClearFullAccess`, `RemoveDefault`), `changes` (0 or 1), `app_id`, `path`. Answer `Result` with `Started` or `Refused`. From a `RoleSettings` peer only; from a `RolePortal` peer only `SetFullAccess` with `changes` 0, and only after `desktop` matched the process (section 8).
- Before its dialog, the portal sends `GrantChange` with kind `FullAccessAsked`, the app id and the asking process; `desktop` answers `Started` only when that process is a running confined app of that id that has no Full Disk Access yet.
- `PortalOp::AskFullAccess` (app to portal): `app_id`. The portal asks `desktop` (`FullAccessAsked`), shows the dialog, and on Allow sends `SetFullAccess` for that app.

## 7. Failure cases

| Case | Result |
|---|---|
| `GrantChange` from any peer but Settings (or the portal, for its one kind) | `Refused`, nothing stored |
| A path not normal, relative, over 223 bytes, outside home and `/media`, the home itself, `~/Library` or inside it | `Refused` |
| A seventh grant | `Refused` |
| `/etc/grants/<uid>` unreadable or malformed | Treated as empty (defaults only), logged; a malformed line is skipped |
| Writing the file fails | `Refused`; the old file stays |
| A granted folder missing at launch | Left out of the view, logged; the app starts |
| Revoked while the app runs | All processes holding that view are killed |
| The portal's dialog while the tester injects | `InjectRefused`; the dialog stays |
| An app asks for Full Disk Access with another app's id | `desktop` refuses `FullAccessAsked`; no dialog |
| Full Disk Access asked again while a dialog is up, or already granted | Answered at once (`Refused` / already on); no second dialog |

## 8. Steps

1. Kernel hide and lift, unit `[security][view]`, libc bits.
2. `desktop/session/grant_store.{h,cpp}` (pure: parse, format, change, the view entries), unit `[grants]`; `AppView` with grants, D1, D4, D5; registry `files=yes`.
3. `desktop`: load the file at launch, `GrantChange` from Settings, the file write, revocation kill.
4. Settings: a "Privacy" pane with each confined app, its folders, Add, Remove, "allow changes", Full Disk Access.
5. Portal: `AskFullAccess`, the dialog, `RolePortal`, the compositor's refusal of injection.
6. Smoke `APPS_PART=grants` (matrix 500/501).

## As built (steps 1 to 3 and 6; 2026-12-13)

- Kernel: `User::ViewHide`, `ViewLift`, `ValidViewAccess` (`syscall_abi.h`); `CheckView`, `ViewWithin` and `FormatView` in `security/view.cpp` as section 3; libc `FEATHER_VIEW_HIDE`, `FEATHER_VIEW_LIFT`. Unit `view 9`, `view 10`; `viewtest` refuses access 32, a hide with `r` and a lift alone.
- `desktop/session/grant_store.{h,cpp}` (unit `[grants]`), `AppGrants` and `AppView` (registry `flags=files`, `MaxViewEntries` 9), `SessionOp::GrantChange` (5) with `MayRequest`, `DesktopBackend::ChangeGrant`, `Supervisor::ChangeGrant`, `RolePortal` (128, the portal's), `SystemHost::LoadGrants`, `SaveGrants`, `PathExists`, `EndViewHolders`.
- `grantprobe` and smoke `APPS_PART=grants` (matrix 500/501): the view of a confined app with a default Downloads, a `rw` grant, a grant through a link into `~/Library` and Full Disk Access read-only.
- **Not built then** (both built since; step 5 below): step 4 (the Settings pane: nothing sends `GrantChange` yet, so grants are changed only by editing `/etc/grants/<uid>` as root) and step 5 (the portal's `AskFullAccess`, its dialog and the compositor's refusal of injected input while it shows). `RolePortal` is granted but nothing in the compositor reads it yet.

## As built (step 5; 2026-12-13)

- Wire: `PortalOp::AskFullAccess` (9, `PortalAskFullAccess`, answered by an `Answer` with no grant: `None` allowed, `Cancelled` denied, `NotPermitted` refused or another dialog up, `Failed`); `UI::AskFullAccess` for apps; compositor request `SetGuarded` (36, empty, `RolePortal` only), `InjectRefused` (4).
- Portal: `desktop/portal/full_access.{h,cpp}` (`RequestedAppId`, `AskFullAccess`, `FullAccessDesk`; unit `[portal][grants]`); `portal --apps DIR` (from `desktop`'s `--apps`) names the app; the dialog is `Application::OpenGuardedWindow`.
- Compositor: `server_guard.cpp` (`GuardedInputDelayMs` 1000, `Scene::Overlapped`), injected reports refused before they are applied (`Injector::Next`, `Skip`) and dropped at delivery as well; `OnAccessAction` refuses; a guarded window takes the focus on map. Unit `[guard]`; smoke `APPS_PART=fullaccess` (matrix 502/503).
- Limits: an overlapped dialog shows but takes no input until it is clear for 1 s; while it is up a second request is refused at once.

## As built (security review fixes; 2026-12-13)

- D9: kernel `ProcessRecord::view_origin`, set at link time (the child's pid when an unconfined parent chose its view, else the parent's; a confined parent that is gone fails the spawn), shown as `ViewOrigin` in `/proc/<pid>/status`. `Supervisor` keeps `(app id, origin)` per confined launch; `Host::EndViewHolders(origin)` kills until a scan finds no live (non-zombie) process of it (at most 10000 passes 1 ms apart, then logged), `HasViewHolders` prunes ended launches. `viewtest proc` checks that a narrower grandchild keeps its confined parent's origin; unit `[supervisor][grants]`.
- Section 5: `Host::CheckGrantFolder` (`lstat` walk) and `Host::ViewHolds` (the gate-time check of `/proc/<pid>/view`); unit `[supervisor][grants]`.
- D8 for Settings: a change that widens a grant (`WidensGrant`: Add, Allow changes on, Full Disk Access on or to read and write) is confirmed first in a guarded window of Settings (`Link::ConfirmGrant`, Deny the default); the compositor accepts `SetGuarded` from `RoleSettings` as well as `RolePortal`. Narrowing needs no confirmation. Unit `[settings][grants]`.
