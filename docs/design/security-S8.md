# Security S8: the portal and the first confined apps (design)

Step S8 of `docs/plans/rights.md`; `docs/design/security.md` (1.11, 5.10, D3, D11, I2, I20, T32, question 3), M44 D3 and M45 D12 are the parents. Lines checked at `7ea095c2`. Paths are below `src/user/` unless named otherwise. Written by an Opus design pass; shorter than S4's, and the questions at the end are the owner's.

**Needs merged first:** S4 in full (S4-1 to S4-5: views and `dhcp`'s), S5 (a confined app is held to half its user's limits), M44 (Notes, Files and launch documents).

**What stays unchanged.** uid 0, the shells, Terminal, Files, Settings and Task Manager: unconfined, and their dialogs keep the path inside (`RawPath` stays for Terminal and Files). The `Document` interface does not change (owner, 2026-11-30): apps call `ShowFileDialog`, `Read` and `Save` as now. Only the inside, `ui/document_path.cpp`, gains a second form. An app with no view never talks to the portal.

## 1. What is settled

**1. The portal is a program.** `/system/portal`, started by `desktop` after login as the session's user, with the rights `service` and no view (5.10). `desktop` restarts it when it dies, as it does the compositor. It is a client of the compositor and draws the dialogs in its own windows, placed over the asking app's window.

**2. Its name.** It binds `feather-user-portal-<uid>` (D11: a `feather-user-` name needs `Service` alone). An app connects to the name of its real uid; it checks with `SO_PEERCRED_FEATHER` that the listener holds `Service`, has its uid and no view, and gives up otherwise. The portal checks the same of each peer: same real uid, and a view (an unconfined peer has no reason to ask). Only uid 0 programs and the portal hold `Service`, so no app can take the name first.

**3. The app never sends a path.** Requests carry a title, a list of extensions and, for a save, a suggested name. The portal opens only what the user chose in its own dialog. So `notes.txt` linked to `~/.secret` in the app's folder, or any name the app makes up, is never opened on the app's word (T32).

**4. Open.** The portal shows `ShowFileDialog` with `SystemDocumentFiles`. When the user picks a file, it opens it read-only with `O_NOFOLLOW`, then compares `fstat` of the descriptor with the device and node it listed. A mismatch (a directory swapped for a link after the listing, T32) closes it and the dialog says the file changed. On a match it sends the descriptor and a grant number.

**5. Save.** The portal keeps a grant per chosen file for the life of the app's connection: the physical folder (resolved when the user chose it), the name, and the identity listed. The app sends the bytes over the connection (up to `DocumentReadLimit`, 4 MiB, in chunks); the portal re-resolves the folder, checks its identity, and runs `Document::Save` there (I20: old file or new, whole). A save name is taken as field text: a `/`, `.` or `..` in it is refused, so a suggested `../` name names nothing (T32).

**6. Grants end with the connection.** An app that exits, or reconnects, has no grant left; a document it reopens goes through the dialog again.

**7. The portal does not list `~/Library`.** Apps' private folders are reached by the apps themselves through their views. The dialog shows `~/Library` neither in its places nor in a listing, so a confined app cannot plant a link there for the user to pick. Links elsewhere are listed and followed only when the user opens a folder, never at the last component (item 4).

**8. Launch documents.** M44 D3 hands an app a descriptor and its absolute path. A confined app gets the descriptor alone: `desktop` sends "/" plus the last component only (owner, 2026-12-16: an empty name made Notes show "Untitled"), and `FromDescriptor` makes a read-only document (Save becomes Save As through the portal). Question 2 asks whether the portal should grant the file instead.

**9. The first confined apps** (question 3 of `security.md`, recommended there): Notes, Calculator, `featherfall`, `wickdeep` and `elements`. Their `.app` files get `rights=` at most `signal ipc` and a `view=` that `desktop` widens with `/system:rx` and `~/Library/<id>:rw` (S4, section 1, item 9):

| App | `view=` | Why |
|---|---|---|
| Notes | (empty, the defaults only) | Files through the portal |
| Calculator | (empty) | Nothing on disk |
| `featherfall`, `wickdeep` | (empty) | Scores in its own folder |
| `elements` | (empty) | Nothing on disk |

An empty `view=` today means "no view". S8 adds `confined=yes` to the registry (question 1), since an empty view cannot also mean "only the defaults".

## 2. Signatures

`ui/portal_wire.h` (new, shared by the portal and the toolkit; fixed-size records as `session_wire.h`):

```cpp
enum class PortalOp : uint32_t { Open = 1, SaveAs = 2, SaveBegin = 3, SaveChunk = 4,
                                 SaveEnd = 5, Answer = 6 };
struct PortalOpen   { char title[128]; char extensions[128]; };
struct PortalSaveAs { char title[128]; char extensions[128]; char name[256]; };
struct PortalSaveBegin { uint32_t grant; uint32_t bytes; };
struct PortalAnswer { uint32_t grant; uint32_t error; char name[256]; };  // Open: one descriptor
```

`ui/document_path.cpp`: when `ReadCredentials` says `view_count > 0` (asked once per process, never an environment variable), `ShowFileDialog` and `Document::Save` go to `PortalDocumentFiles` (new, `ui/portal_client.{h,cpp}`), a `DocumentFiles` whose `Read` uses the descriptor and whose `Save` streams to the grant. `RawPath::Of` returns false for such a document.

`desktop/portal/` (new): `portal_main.cpp`, `server.{h,cpp}` (connections, grants), `grants.{h,cpp}` (pure: the name rule, the identity check, the `Library` filter; host-tested).

`desktop/session/registry.{h,cpp}`: `AppEntry::confined`. `desktop_main.cpp`: starts the portal after login; sends an empty name with launch documents to a confined app.

## 3. Invariants

- **P1** (I2, D3) The portal hands an app only a descriptor of a file the user picked in the portal's dialog, or writes only where the user chose.
- **P2** The file handed over is the node listed (device and node compared after the open).
- **P3** (I20) A save through the portal leaves the old file or the whole new one.
- **P4** No path from an app is opened, resolved or listed by the portal.
- **P5** A grant lives no longer than the connection that got it.

## 4. Edge cases

| Case | Result |
|---|---|
| Peer of another uid, or without a view | Connection closed |
| Listener without `Service`, another uid, or with a view | The app's dialog fails with `NotPermitted` |
| Directory swapped for a link between listing and open | Refused; the dialog says the file changed |
| The picked name is a link | Not opened (`O_NOFOLLOW`); the dialog says so |
| Suggested save name `../x`, `/etc/x`, `.` | The field starts empty |
| A save of more than 4 MiB | `TooLarge`, nothing written |
| The portal not running | `Failed`; `desktop` restarts it |
| Save to a grant of an earlier connection | `NotFound` |
| Launch document to a confined app | Read-only document |

## 5. Tests

**S8-1** (host; `tests/unit/user/portal_tests.cpp`, new; tag `[portal]`):
1. The name rule: `/`, `.`, `..`, empty, 256 bytes.
2. The identity check: same node; another node after a swap; a link at the last component.
3. The `Library` filter on places and listings.
4. The peer check: uid, view, `Service`, each missing.

**T32, S8-2** (QEMU; `portaltest`, new, confined, driven by the smoke script through the portal's dialog):
5. A confined app's `notes.txt` linked to `~/.secret`: the portal never opens it (the app cannot name it, and `~/Library` is not listed).
6. A directory swapped for a link after the listing: refused.
7. A suggested save name with `../`: nothing outside the chosen folder.
8. An open and a save round trip; the old file whole after a save killed half way (I20).

**S8-3** (QEMU): Notes, Calculator, the games and `elements` confined; `APPS`, `SHELL_UI`, `GAMES_DESKTOP` and `SESSION` pass; Notes opens and saves through the portal; `/proc/<pid>/view` of Notes shows its view.

**Mutations** (at most two per task): S8-1: the identity compared before the open instead of after (2, 6). S8-2: the save name not checked for `/` (7).

## 6. Files and steps

- **S8-0** (7 files; moved from S4-6, owner 2026-12-11; risky: every GUI mode runs through it): `desktop_main.cpp` (greeter, compositor and app views, the data folder of S4 section 1, item 11), `desktop/session/launch_plan.{h,cpp}`, `desktop/session/registry.cpp` (the 10-entry limit), `tools/create_test_disk.py` (one test entry with a view); tests `supervisor_tests.cpp`, `session_tests.cpp`. Needs `ParseView` and `feather_view_with_devices` from S4-5 and S4-3. Smoke `SESSION COMPOSITOR SHELL_UI APPS`, then the full matrix. **Verify first:** every `open` reachable from the compositor and the greeter (fonts, `boot.ffbp`, `outlines.fvo`, `/dev/fb0`, `/dev/mouse`, `/proc`) is inside the views below; `COMPOSITOR_HOSTILE`, `COMPOSITOR_STATS`, `WM` and `SCREENSHOT` still pass. Views (S4 section 1, item 9): greeter `/system:rx`; compositor `/system:rx,/proc:r,/dev/fb0:rw,/dev/mouse:r`; an app `/system:rx`, `~/Library/<app id>:rw` and the entry's; each with libc's four devices. Tests 25 and 26 of S4's section 7 (the S8-0 parts) belong here.
- **S8-1** (7 files): `desktop/portal/grants.{h,cpp}`, `ui/portal_wire.h`, `desktop/session/registry.{h,cpp}` (`confined`), tests `portal_tests.cpp`, `tests/unit/CMakeLists.txt`. Unit `[portal]`, `[session]`.
- **S8-2** (8 files): `desktop/portal/portal_main.cpp`, `desktop/portal/server.{h,cpp}`, `ui/portal_client.{h,cpp}`, `ui/document_path.cpp`, `desktop_main.cpp` (start the portal), `src/user/CMakeLists.txt`. Smoke `SESSION APPS`.
- **S8-3** (8 files): `initramfs/apps/{notes,calculator,featherfall,wickdeep,elements}.app`, `desktop_main.cpp` (launch documents), `src/user/portaltest.cpp`, `tools/smoke/cases/security.py`. Smoke `APPS SHELL_UI GAMES_DESKTOP SECURITY`, then the full matrix. **Verify first:** each of the five opens nothing outside `/system`, its folder and the four devices (grep its sources and the toolkit's, as S8-0 does for the compositor).

## 7. Where security.md and the plan are wrong about the code

1. **An empty `view=` cannot confine.** 5.10 says a confined app's view is `/system:rx`, its folder and the entry's; but the registry and S7-2's `AppRights` treat an empty `view` as unconfined (`launch_plan.cpp:86`). Notes needs no entry of its own, so it needs `confined=yes`.
2. **1.11 leaves "a descriptor the portal opened, or a grant of that one file" open.** A descriptor alone cannot be saved safely (M44 D3), and a grant to the view cannot happen, since a view never changes (I2). So: a descriptor to read, and the portal writes.
3. **5.10 gives a confined app "rights at most unconfined without elevate".** A game or Notes needs no `net-client`, `net-server` or `power`; this design gives `signal ipc` (question 4).
4. **5.10's greeter and compositor views lack `x`** (found in S4's design, section 8, item 2; they move here). A program is opened as the child's credentials (S3c, K6), so `/system:r` makes `/system/greeter` and `/system/compositor` `ENOENT`. Both get `/system:rx`.
5. **5.10's compositor view lacks `/proc`** (S4 section 8, item 3). It reads `/proc/self/maps` (`compositor.cpp:468`), `/proc/<pid>/status` (`transport.cpp:467`, Force Quit) and `/proc/meminfo` (`proc_values.cpp`). It gets `/proc:r`.
6. **`dhcp` runs from `/sbin` on a disk boot** (S4 section 8, item 4; built in S4-5, not here): `/system:rx` alone fails every disk mode at `dhcp: leased`, so S4-5 gives it `/sbin:rx`. Noted here because 5.10's table is the source of all three.

## Questions for the owner

1. **`confined=yes` in the registry, or a non-empty default view?** **Owner decided 2026-12-11: `confined=yes`.** Recommended: `confined=yes`. *Cost of the other:* every confined entry must repeat a path the launcher already adds.
2. **Launch documents to a confined app: read-only, or a portal grant?** **Owner decided 2026-12-11: read-only.** Recommended: read-only in S8, a grant later. *You would notice:* Notes opened from Files says "Save As" for that file. *Cost of a grant:* `desktop` must register each document with the portal, a second protocol.
3. **Are links at the last component ever opened by the portal?** **Owner decided 2026-12-11: no, never.** Recommended: no. *You would notice:* a link in your home cannot be picked; its folder can be opened and the target picked. *Cost of following:* the identity check must use the target, and T32's first case gets subtler.
4. **Confined apps' rights: `signal ipc` or the full unconfined set less `elevate`?** **Owner decided 2026-12-11: `signal ipc`.** Recommended: `signal ipc`. *Cost:* an app that later needs the network says so in its entry.

## As built (S8-0 to S8-3)

Branch `feat/rights-s4`, commits `c1761cf9`, `03411f97`, `6fad1650`, `3385ce38`. Departures from this design:

- **`AppRights` and `LaunchPlan::Confined` read `entry.confined`**, not the view (`launch_plan.cpp`); an entry with `confined=yes` is confined even with an empty `view=`, as question 1 decided. A registry load refuses more than 10 view entries (`MaxViewEntries`), so the launcher's own entries still fit in 16.
- **The portal runs as a supervisor `Service` of `Kind::Reader`** in `desktop`, with `service` and no view, restarted like the compositor; it is not a separate launch path.
- **`SameNode` refuses inode 0.** FAT has no stable inode, so a file on FAT cannot be opened or saved through the portal (the dialog's identity check cannot hold); ext2 and tmpfs files work.
- **The dialog opens unfocused**, below the app's window; a click on the part the app does not cover raises it before keys go to it (`portaltest`'s script does this).
- **`Application::WatchReaders`** was added to the toolkit so the portal client's descriptor is polled in the app's loop (20 ms poll while an answer is pending).
- **`CurrentUser()` uses `getuid()`**, not the environment, since a confined app has no usable `$USER`.
- **The compositor view gets `/tmp:r` in test builds only**, and only for `--start-role tester`, so `uitest` can read its script under the compositor's view.
- **Launch-document names are cleared in `supervisor.cpp`** before a confined app starts, so a name never reaches an app that cannot open it; launch documents stay read-only (question 2).
- **Games use `$HOME/Library/<id>` when it exists, else `$HOME`**, with no migration of old data. `featherfall` and `wickdeep` are confined with data in `~/Library/<id>`; Notes, Calculator and `elements` too. `desktop` makes the folder as the user (question 4 of S8-0).
- **`Document::Save` refuses a file not owned by `CurrentUser`.** The Notes smoke's `chown` must use the numeric id 1000, not a name.
- Tests: unit `[portal]`, `[session]`; smoke `APPS_PART=portal` (`portaltest`, T32) and `APPS_PART=portalnotes` (Notes saves through a grant), `APPS_PART=games`, `SECURITY`. **Not verified:** the full matrix, TSan, real hardware, the shipped games confined in a real session, the portal's link swap and kill-mid-save (unit tests only). `portal` and `portalnotes` have no `tools/matrix.py` case yet.

## 8. Drops on confined apps (addition, 2026-12-13)

The owner's decision in `docs/design/drag-and-drop.md` (top) lets a confined app take a dropped file; section 9 there is the whole design (G1 to G8). The portal's half:

- **P6** The portal hands a confined app a dropped file only on a `DropGrant` from `desktop` for that app's process, and only once.
- **P7** `desktop` is the peer whose process is the portal's parent, with `Service` and no view; no other peer may send `DropGrant`.
- **P4 still holds for apps:** `TakeDrop` carries a drop number, never a path. The path comes from `desktop`, which had it from the compositor, which had it from a trusted source (R2).
- P2 is checked against the source's volume and node; P5 needs no change, since a drop gives a descriptor and no grant.

```cpp
// ui/portal_wire.h
enum class PortalOp : uint32_t { ..., DropGrant = 7, TakeDrop = 8 };
struct PortalDropGrant { uint64_t process; uint64_t volume; uint64_t node; uint32_t drag;
                         uint32_t reserved; char path[240]; };   // desktop only
struct PortalTakeDrop  { uint32_t drag; };                      // answered by PortalAnswer
```

| Case | Result |
|---|---|
| `DropGrant` from a peer that is not the parent, lacks `Service` or has a view | Connection closed |
| `TakeDrop` from a connection opened by `desktop` | Connection closed |
| `TakeDrop` with no record for the peer's process and number | `NotFound` after 2 s |
| A second `TakeDrop` of the same number | `NotFound` |
