# Administrator's actions in Task Manager and Settings (design)

Branch `feat/admin-ui`, cut from `main` (2026-12-12). Follow-up to M44 C2a (`init`'s control socket, `service`) and C2b (`sysconf`, the administrator's dialog, `sudo -S`, `PasswordFeed`). Those exist, but no row or button uses them. Scope: the `docs/deferred.md` row "M44: the administrator's actions from Settings ...": Services, Sharing, Users (password, automatic login), Date & Time, and the Network pane's DHCP and DNS rows. Eject in Disks is out (Q14). Paths are under `src/user/` unless they start with another folder. Background: `docs/design/M44.md` 1.6, 1.7, D27, D28, D36.

## What exists (main at 8722cbec)

- `apps/settings/admin.{h,cpp}`: fixed table `AdminAction` (8 rows), `BuildAdminCommand` (`/system/sudo -S <program> <verb> <value|fixed>`), `AdminMeaning`, `RootKindOf`, `AdminAvailabilityOf`, `AdminConclude`, `AdminRunner`; `SystemAdminRunner` in `admin_host.cpp` (`posix_spawn`, two pipes, 15 s timeout, 512 bytes of output). `admin_dialog.{h,cpp}`: `AdminDialog(UI::Window&, AdminRunner&)`, `Ask(action, value, Done)`, one `SecretField`, "Not changed" plus Try Again, 50 ms poll. Tests: `tests/unit/user/apps/settings_admin_tests.cpp` `[admin]`.
- `service list|start|stop|restart|enable|disable [NAME]` (`/system/service`). Exit codes: 0 ok, 1 refused or bad answer, 2 usage, 3 `init did not answer within 5 s`. `List` is open to anyone; changes need uid 0. Enable and Disable apply from the next boot and only to built-in services.
- `sysconf autologin NAME|off | dns ADDRESS | dhcp on|off` (uid 0). `passwd -S` reads the old password (unless real uid is 0) and the new one, a line each, from standard input.
- Task Manager's Services tab is built from `/system/init.conf`, `/etc/init.disabled`, `/etc/init.d` (`apps/tasks/services`). Restart is disabled with "Restart needs the administrator's actions (not built)."
- Settings panes `sharing`, `users`, `services` show "Not available yet"; `network` and `datetime` are information panes. 8722cbec made it a rule that a pane has rows or information, not both (`settings T17`).
- `init.conf` and `init.desktop.conf` have no `httpd` or `ntp` service. `ntp` sets the clock once and exits. Accounts `_ntp` (11), `_httpd` (12) exist; `feather` (password `feather`) is in `admin`.
- Nothing reads `autologin=` in `/etc/session` (the deferred M43 reader).

## Owner decisions (2026-12-12)

All design recommendations accepted. Explicit answers:

- Q9: panes may have information and rows (facts first). Update `settings T17` accordingly: the rule becomes "a pane has rows or information or a sentence" only for panes without administrator rows.
- Q10: **build the automatic-login reader in this item** (changes the earlier "disabled" recommendation). Step C4 below; it needs its own short design from the worker before code, because it touches the session and login.
- Q6 to Q8: `httpd` and `ntp` as built-ins, off by default.
- Q12: rows stay enabled for a person outside `admin`.

## Decisions

1. Command table in `admin_actions.{h,cpp}` (`User::Admin`); dialog and runner in `ui/`.
2. Task Manager's list comes from `init`'s `List`; columns Name, State, At boot.
3. Task Manager starts, stops and restarts now; Settings switches on or off, now and at boot.
4. New `service on|off NAME`: one password prompt for Enable plus Start.
5. DHCP row uses `service on|off dhcp`; `sysconf dhcp` stays for the console; `DhcpOn`/`DhcpOff` leave the table.
6. `httpd` and `ntp` off by default via a shipped `/etc/init.disabled` (disk image and RAM root); no new `init.conf` keyword (PID 1 code).
7. `httpd` serves `/srv/www` on port 80 (uid 0, 0755, `index.html`).
8. `ntp -r 3600` repeat mode, 60 s retry after a failure, as a `respawn` service.
9. Panes with information and rows allowed (see above).
10. Automatic login reader built (see above).
11. Settings gets a Services pane with switches; core services have no control.
12. Rows enabled for non-admins; hint ends "Needs an administrator's password."
13. Change Password extends `UI::AdminDialog` with a three-field form (one wipe path).
14. Eject in Disks out of this item.
15. `sysconf dns auto` returns DNS to DHCP's; an empty DNS field means auto.
16. After Stop, ask `init` again at once and at 2200 ms.
17. Full matrix only at D1.
18. Smokes type the password into the real dialog by keys; no test hook.

## (a) The move

| From | To | Namespace |
|---|---|---|
| `apps/settings/admin.{h,cpp}` (table, validation, meaning, root kind) | `admin_actions.{h,cpp}` | `FeatherOS::User::Admin` |
| `admin.h` `AdminResult`, `AdminConclude`, `AdminRunner`, `SystemAdminRunner`; `admin_host.cpp` | `ui/admin_runner.{h,cpp}` | `FeatherOS::UI` |
| `apps/settings/admin_dialog.{h,cpp}` | `ui/admin_dialog.{h,cpp}` | `FeatherOS::UI` |
| `tests/unit/user/apps/settings_admin_tests.cpp` | `tests/unit/user/ui/admin_tests.cpp` (tags kept) | |

`src/user/CMakeLists.txt` and `tests/unit/CMakeLists.txt` list the new sources; `docs/design/desktop-map.md` gains two lines. No behaviour change: A1's test is the old suite, edited only for paths and names.

New table rows (A3a), argv exact; `elevated == false` means no `sudo -S` in front:

| Action | argv | persistent | elevated |
|---|---|---|---|
| StartService / StopService / RestartService | `/system/sudo -S /system/service start|stop|restart NAME` | no | yes |
| ServiceOn / ServiceOff | `/system/sudo -S /system/service on|off NAME` | yes | yes |
| AutologinSet / AutologinOff | `/system/sudo -S /system/sysconf autologin NAME|off` | yes | yes |
| DnsSet / DnsAutomatic | `/system/sudo -S /system/sysconf dns ADDRESS|auto` | yes | yes |
| ChangePassword | `/system/passwd -S` | no | no |

Change Password form: three `SecretField`s ("Current password", "New password", "New password again"), title "Change Password". OK feeds the current password with `Add` and the new one with `AddNew`, then wipes all three. Errors "The new passwords differ.", "The new password is empty.", "The password is too long." send nothing and keep the dialog open.

## A list from `init` that never waits (A2)

New `init_query.{h,cpp}` (`User::Init`), in `featheros_user_support` and the unit tests; `init_control.cpp` (PID 1) is not changed. `ReplyReader::Feed(bytes, n)` returns More, Whole or Malformed (uses `ReplyTotal`) and `Entries()` decodes with `DecodeEntry`. `Lister` has `Begin(now_ms)`, `Poll(now_ms, entries)` (Pending, Done, Failed) and `Cancel()`. `SocketLister` connects to abstract `feather-init` with `SOCK_NONBLOCK`, retries `EAGAIN` at the next `Poll`, and fails after `ListDeadlineMs = 2000`. Callers poll from a 50 ms window timer that exists only while a list is outstanding.

## `service on|off` (A3a)

`on NAME` sends `Enable`, then `Start`, on separate connections, under one 5 s deadline. `off NAME` sends `Disable`, then `Stop`. Pure `OnOffExit(first, second)` returns 0 only when each is `Done` or `Already`. On 1 it prints `service: NAME: <StatusText of the first failure>`; a failed second step after a done first prints `service: NAME: at start now, but <reason>` (on) or `service: NAME: not at start now, but <reason>` (off). Usage becomes `usage: service list|start|stop|restart|enable|disable|on|off [NAME]`; `tools/smoke/cases/shell/services.py` matches it exactly and changes with it. `sysconf dns auto` removes every `nameserver` line.

## Built-in `httpd` and `ntp` (A3b)

`initramfs/init.conf` and `init.desktop.conf`, after `dhcp`:

```
respawn user=_httpd rights=net-server httpd -p 80 /srv/www
respawn user=_ntp rights=net-client,time ntp -r 3600
```

The test disk (`tools/create_test_disk.py`) and the RAM root (`initramfs/etc/`) ship `/etc/init.disabled` with `httpd` and `ntp`, plus `/srv/www/index.html` (0644, uid 0, in a 0755 directory). `ntp -r SECONDS` (30 to 86400) sets the clock, sleeps, asks again; after a failure it retries in 60 s and never exits by itself. Without `-r` it behaves as today. `services.py`'s `cat /etc/init.disabled` checks expect `httpd`, `ntp`, then `dhcp`.

As built: the pure parts are `ntp_schedule.{h,cpp}` (`ParseRepeat`, `NextWaitSeconds`). The shipped files live once, in `initramfs/etc/init.disabled` and `initramfs/srv/www/index.html` (the archive gains `srv`). `UseRootEtc` copies `init.disabled` onto a writable root that lacks it, `MountRamRoot` seeds `/srv/www` on the RAM root, and `create_test_disk.py` copies both into the test disk, not into the storage disks. The STORAGE kernel test and `storage.py` expect the shipped file and replace it with `httpd`, `ntp`, `dhcp`; `sysconf.py` expects the same three lines.

## (b) Task Manager Services (B1)

`apps/tasks/system.h` drops `ReadServices`; gains `User::Init::Lister* Services()` (null: lists nothing) and `UI::AdminRunner* Runner()` (null: buttons disabled). `apps/tasks/services.{h,cpp}` becomes pure: `ServiceInfo` from an `Entry` (name, state word, at boot, core) and `ButtonsFor(const ServiceInfo*)` returns `{start, stop, restart, reason}`. State words: Running, Stopped, Ran at start, Failed, Off. At boot: Yes, No, "Needed by the system" (core).

| Selected row | Start | Stop | Restart | Reason |
|---|---|---|---|---|
| none | off | off | off | "Select a service." |
| core | off | off | off | "Needed by the system." |
| Running | off | on | on | |
| Stopped, Ran at start, Failed, Off | on | off | off | |
| request in progress | off | off | off | "Waiting for the administrator's answer." |
| list failed | off | off | off | "init did not answer." |

A click calls `AdminDialog::Ask(Start|Stop|RestartService, name, done)`. The dialog is owned by `View`, built only when `Runner()` is set. Selection is kept by name. After a success the view asks for the list at once and again after 2200 ms. A list is asked for when the tab is shown and every 5 s while shown (`ServicesPeriodMs`), never hidden. `tasks_app.cpp`'s `SystemHost` returns a `SocketLister` and a `SystemAdminRunner`; its help text changes accordingly.

## (c) Settings rows (C1 to C3)

C1 groundwork:
- `desktop/settings/panes.h`: `Control` gains `Action` and `Entry` (field plus Apply); `Row` gains `std::string_view admin`; the shell relay ignores rows without a key. `Info` gains `Users`, `Services`. A pane may have `info` and `rows` (facts, rows, sentence).
- Pure `apps/settings/system_rows.{h,cpp}`: `SystemFacts` (service entries, root kind, first `nameserver`, the person's name, full name, admin membership, `autologin=`), `RowValue`, `RowRequest`.
- `Link` gains `Services()` and `Runner()` (null defaults); `Facts` gains the texts of `/etc/resolv.conf`, `/etc/passwd`, `/etc/group`, `/etc/session`.
- `View` owns one `UI::AdminDialog` and refreshes system rows on the existing 2 s facts timer plus a list when the pane shows services.

| Pane | Row (id) | Control | Runs |
|---|---|---|---|
| Network | DHCP (`dhcp`) | Switch | ServiceOn/Off `dhcp` |
| Network | DNS server (`dns`) | Entry, Apply; empty means "From DHCP" | DnsSet / DnsAutomatic |
| Sharing | Web server (`httpd`), hint "Serves /srv/www on port 80" | Switch | ServiceOn/Off `httpd` |
| Sharing | Remote shell | disabled, "Planned" | |
| Date & Time | Set automatically (`ntp`), hint "Asks pool.ntp.org every hour" | Switch | ServiceOn/Off `ntp` |
| Services | one row per non-core entry (`service:NAME`) | Switch, hint is the state word | ServiceOn/Off NAME |
| Services | core entries | no control, "Needed by the system" | |
| Users | the person: name, full name, Administrator or Standard | facts | |
| Users | Change Password (`password`), hint "Asks for your current password." | Action | ChangePassword (persistent: it writes `/etc/shadow`) |
| Users | Automatic login (`autologin`) | Switch | AutologinSet NAME / AutologinOff |
| Users | Add a user | disabled button, "Use sudo useradd in Terminal" | |

Rules: a switch shows the asked value only while the dialog runs; after success, Cancel or failure a read follows and the row shows what it says. A service without an entry is disabled ("The service NAME is not installed."); while the list fails, service rows are disabled ("init did not answer."). A DNS value is checked with `ValidValue(Address)` first ("Not an IPv4 or IPv6 address."), no dialog. A persistent row on a read-only root is disabled ("The system disk is read only, so the change is refused."); on a RAM root a note says the change is lost on restart. Every elevated row's hint ends "Needs an administrator's password." `settings_app.cpp` supplies a `SocketLister`, a `SystemAdminRunner` and the file texts.

As built (C3): Change Password is `AdminDialog`'s second form (Current password, New password, New password again); Enter moves on and the last field's Enter is OK. Nothing enters the feed until both new fields are equal, not empty and fit; all three fields are wiped on OK. `passwd` exiting non-zero after "passwd: password updated" (old `sudo` tickets left) is shown as the warning "Changed" and counts as success. An account below uid 1000 has both Users rows disabled (`passwd -S` as root reads no current password). Automatic login is enabled only for the lowest uid from 1000, and the switch reads `/etc/session` with the session's own `ParseAutologin`. A command that did not finish adds "Too many wrong passwords? Use sudo in Terminal once." ("passwd" for Change Password); the 15 s limit stays.

## C4: the automatic-login reader (M43 deferred row)

Not designed yet. The worker first writes a short design (`docs/design/admin-ui-autologin.md`): who reads `autologin=` (greeter or session start), a once-per-boot marker so logging out does not log in again, behaviour for an unknown or locked account, and the tests. It is risky (login). The Users row stays disabled until C4 lands, then the switch enables.

## Invariants

- **I1** Every process the apps start comes from `Admin::BuildCommand`: fixed program path, fixed verb, at most one value its parser accepted. No field or `init` text reaches a command line or the environment.
- **I2** A password goes from a field to the feed to the pipe and is wiped on every path (OK, Cancel, Escape, window closed, dialog destroyed, refused start, short write). Never in argv, environment, a log, a test pin or a `Label`. Asked every time.
- **I3** One request at a time per window; while `Busy()` every administrator's control is disabled and `Ask` returns false.
- **I4** A core service never has an enabled control; `init` refuses it too (status 2).
- **I5** No window waits on `init` or a child. Lists and runs are polled every 50 ms; a list gives up after 2000 ms, a run after 15000 ms.
- **I6** A hidden or undrawn Services tab or pane asks `init` nothing (M44 I21).
- **I7** What a row shows comes from `init`'s list or the files, never from the request alone.
- **I8** Change Password runs `/system/passwd -S` as the person, without `sudo`; its feed is exactly two lines, only when both new fields are equal and not empty.
- **I9** A persistent action on a read-only root starts no dialog and no process.
- **I10** Without a `Runner` or `Lister`, every administrator's control is disabled and nothing is spawned.
- **I11** `service on|off` exits 0 only when both requests were `Done` or `Already`.
- **I12** A fresh image runs neither `httpd` nor `ntp`; both are listed as `Off`.

## Tests

| Test | Where | Checks |
|---|---|---|
| T1 | `tests/unit/user/ui/admin_tests.cpp` | the old `[admin]` suite unchanged apart from names |
| T2 | same | each new row's argv exactly; hostile values never reach argv; elevated rows only with `sudo -S`; ChangePassword argv is `{"/system/passwd","-S"}` (I1) |
| T3 | same, `[admin][ui]` | Change Password: differing, empty, too-long send nothing and show the error; OK gives feed `cur\nnew\n`; afterwards feed and fields are zero (I2, I8) |
| T4 | `tests/unit/user/init_query_tests.cpp` `[init-query]` | `ReplyReader` byte by byte, halves, too long, wrong size, 32 entries; `SocketLister` with a fake transport: `EAGAIN`, closed peer, 2000 ms deadline under a trickle (I5) |
| T5 | `tests/unit/user/service_tests.cpp` | `OnOffExit` for all 36 status pairs (I11) |
| T6 | `tasks_view_tests.cpp` `[tasks]` | `ButtonsFor` per table row; core never enabled (I4); no `Runner` means all disabled (I10) |
| T7 | same | Stop asks "Stop the service dhcp", fake runner gets exact argv, success lists at once and at 2200 ms; failure shows "Not changed" and the line; Cancel spawns nothing (I3, I7) |
| T8 | same | list failure disables all; hidden tab or no frame means zero `Begin` calls (I6) |
| T9 | `settings_view_tests.cpp` `[settings]` | Sharing on gives `service on httpd`; Cancel restores the switch; a list saying at boot turns it on; missing entry gives the "not installed" sentence |
| T10 | same | DNS `1.2.3` gives the field error and no dialog (I1); `192.0.2.53` gives `sysconf dns 192.0.2.53`; empty gives `dns auto` |
| T11 | same | read-only root disables persistent rows (I9); RAM root shows the note; Services lists core rows without a control; panes with info and rows pass the updated `T17` |
| T12 | `tests/unit/user/apps/ntp_tests.cpp` | `-r` limits 30 to 86400; retry 60 s after a failure |
| T13 | `SHELL`, `tools/smoke/cases/shell/services.py` | new usage line; `service on httpd` then `service list` shows running at boot; `service off httpd` shows stopped, not at boot; fresh boot lists `httpd`, `ntp` as `disabled` (I12) |
| T14 | `APPS_PART=tasks-admin` | Services tab: select `dhcp`, Stop, type `feather`, Return; serial `service list` shows `dhcp stopped`; Start brings it back; Stop with `wrong` shows "Not changed" and `sudo: wrong password` |
| T15 | `APPS_PART=settings-admin` | Sharing Web server on, `feather`; serial `fetch http://127.0.0.1/` returns the index; Change Password `feather` to `feather2`, `echo feather2 \| sudo -S id` as `feather` succeeds and the old one is refused (there is no `true` program), then change back in a second session and verify; DNS `192.0.2.53` read back with `debugfs` |

Mutation checks (risky steps, at most two): B1, a core row's Stop enabled (T6); C3, the feed sent when the new passwords differ (T3).

Matrix numbers above 400: `407_x86_64_apps_tasks_admin`, `408_aarch64_apps_tasks_admin`, `405_x86_64_apps_settings_admin`, `406_aarch64_apps_settings_admin` (403 and 404 are `session_autologin`), weight 3 each, a `Both(...)` line in `tools/matrix.py` next to the `apps_*` lines. Both modes need the test disk.

## Steps

About 100 worker calls each; "||" means parallel (shared file: `CMakeLists.txt`, merges easily).

| # | Step | Needs | Risky | Unit tests | Smoke (both arches) |
|---|---|---|---|---|---|
| 1 | **A1** the move, CMake, `desktop-map.md` | | no | T1 | `APPS` settings |
| 1 | \|\| **A2** `init_query` | | no | T4 | |
| 1 | \|\| **A3b** `ntp -r`, built-ins, `init.disabled`, `/srv/www` | | yes (PID 1 config, clock) | T12 | `SHELL NETWORK` |
| 2 | **A3a** `service on/off`, new rows, `sysconf dns auto`, `services.py` | A1, A3b | no | T2, T5 | `SHELL` (T13) |
| 3 | **B1** Task Manager Services, `tasks-admin` | A1, A2, A3a | yes | T6 to T8 | `APPS` tasks, tasks-admin |
| 3 | \|\| **C1** panes groundwork, `system_rows`, dialog in `View` | A1, A2, A3a | no | parts of T9 to T11 | `APPS` settings |
| 4 | **C2** Network, Sharing, Date & Time, Services panes | C1, A3b | no | T9 to T11 | `APPS` settings |
| 4 | \|\| **C4** automatic-login reader (own design first) | | yes (login) | its own | `SESSION` |
| 5 | **C3** Users pane, Change Password, autologin row | C1, C2, C4 | yes (passwords) | T3 | `APPS` settings, `SESSION` |
| 6 | **D1** `settings-admin`, `finish-step` docs, `deferred.md` rows struck | all | no | | full matrix |

The full matrix runs once, at D1. Other steps: unit tests, `quality.sh check` with both arches built, and their smoke modes.
