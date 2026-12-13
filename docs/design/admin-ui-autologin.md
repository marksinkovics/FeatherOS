# C4: the automatic-login reader (design)

Step C4 of `docs/design/admin-ui.md` (owner decision Q10). It builds the `docs/deferred.md` M43 row "the automatic-login setting", but only the `autologin=` key and the marker. `user=` and more than one person stay deferred. Parents: `docs/design/M43.md` 1.1, 1.7, D13, I1, I16; `security-S8.md` (S8-0 views). Paths are under `src/user/` unless named otherwise.

## What exists

- `sysconf autologin NAME|off` (uid 0) writes one `autologin=` line into `/etc/session` (`sysconf_files.cpp` `SetAutologin`). NAME passes `Auth::ValidName` and is a `passwd` line with uid 1000 or more.
- `desktop_main.cpp` (about lines 1264-1283): `LoadPerson(KeepId)` returns the lowest uid from 1000. `Startup{uid, passwordless, forced}` goes to `Machine::Start`, which opens a session at once when `passwordless` or `forced` is set (`session_state.cpp`). This happens once per `desktop` process. Nothing reads `autologin=`, and there is no marker.
- `session_config.cpp` `ReadConfig`: `O_NOFOLLOW`, a regular file, uid 0's, at most 1 KiB. Used for `scale=` and `keymap=`.
- The greeter's view is `/system:rx` only (`GreeterView()`, `desktop/session/launch_plan.cpp`), so only `desktop` (uid 0, no view) can read `/etc/session`.
- init restarts `desktop` (`restart=keep` in `init.desktop.conf`), so a crash re-runs `Machine::Start`. A log out never re-runs `Start`. init already makes `/tmp/.auth` with mode `0700` (`MakeAuthDirectory`); the marker name `session` does not collide with the ticket names `<uid>` and `<uid>.<session>`.

## Decisions

1. **Who reads it: `desktop`, at start-up, as uid 0, without a view.** It reads before the compositor and before any greeter. The greeter is never told about the setting; it is simply not started when the automatic login applies. A `--user` run neither reads the key nor touches the marker.
2. **The marker: `/tmp/.auth/session`.** `desktop` creates it with `O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC`, mode `0600`, via `openat` in the directory opened with `O_DIRECTORY|O_NOFOLLOW`. The directory must pass `fstat`: uid 0 and no group or other bits.
   - Creating it is the first step of a non-`--user` start, whatever the setting says.
   - Created by this process means "first desktop of the boot". `EEXIST`, a missing or foreign directory, or any other error means "later". Every failure means no automatic login.
   - The marker is never removed. It is in RAM, so a reboot clears it.
   - A crash of `desktop` after the create, before or after the session started, gives the greeter on restart. The cost is one password entry; nobody is logged in twice.
   - A user cannot make or remove the marker, because the directory is uid 0's `0700`.
3. **Decision table.** "First" and "later" refer to the marker. "Later" always gives the greeter.

| `autologin` | The person's shadow field | First | Log line |
|---|---|---|---|
| absent (or file missing, not uid 0's, a link, past 1 KiB) | empty | session at once | none |
| absent | set or `*` | greeter | none |
| `off` | any | greeter (an empty password: Enter opens) | none |
| the person's name | empty or set | session at once for that person | `desktop: automatic login of NAME` |
| the person's name | `*` (locked), or no shadow line | greeter | `desktop: autologin=NAME ignored: the account is locked` |
| another person, a service or system account, an unknown name | any | greeter | `... ignored: not the person of this desktop` |
| malformed: empty value, fails `ValidName`, a CR, more than one `autologin=` line | any | greeter | `desktop: autologin= ignored: malformed` |
| any value, but `LoadPerson` fails | any | greeter | `... ignored: the accounts could not be read` |

   - "The person" is the one M43 logs in: the lowest uid from 1000 (`LoadPerson(KeepId)`). The name must match exactly.
   - `OpenSession`'s `LoadIdentity` check (uid not 0, primary group not 0) still applies. If it fails, the session is ended and the greeter is shown, as today.
4. **No new way into `Active`.** `Machine` keeps its single start-up path. `Startup.passwordless` is renamed `automatic` ("the start-up login applies"), because a person with a password can now arrive by it. Lock, log out, a compositor restart and a greeter restart are unchanged. After an automatic login the lock screen asks for the person's password; with an empty password `CantLock` stays as today.
5. **Settings is not changed here.** A change takes effect at the next boot, because the marker already exists for the running boot. C3's row shows the hint "From the next start".

## Files, types and signatures

- `desktop/session/autologin.{h,cpp}` (new, pure, host-built; added to `src/user/CMakeLists.txt` and `tests/unit/CMakeLists.txt`):

```cpp
namespace FeatherOS::Desktop::Session {
enum class AutologinKey : uint8_t { Absent, Off, Name, Malformed };
struct AutologinSetting { AutologinKey key = AutologinKey::Absent;
                          char name[User::Auth::MaximumNameLength + 1] = {}; };
AutologinSetting ParseAutologin(std::string_view text);   // whole file text
enum class StartupLogin : uint8_t { Greeter, Automatic };
enum class AutologinNote : uint8_t { None, Named, Locked, NotThePerson, Malformed, NoAccounts };
StartupLogin DecideStartup(const AutologinSetting& setting, bool person_loaded,
                           const Person& person, bool first_of_boot, AutologinNote* note);
// true only if this call created <directory>/<name>; directory must be the owner's, mode & 077 == 0
bool ClaimBootMarker(const char* directory, const char* name, uint32_t owner);
}
```

- `session_config.{h,cpp}`: `AutologinSetting ReadSessionAutologin(const char* path)` reuses `ReadConfig`. A file that is unreadable, missing or not uid 0's gives `Absent`.
- `desktop_main.cpp`: when `options.user` is empty, start-up runs `ClaimBootMarker(Auth::AuthDirectory, "session", 0)`, then `ReadSessionAutologin`, then `DecideStartup`. It logs the note and sets `config.startup = {person.account.uid, decision == Automatic, false}`. The person is zeroed as now.
- `session_state.{h,cpp}`, `supervisor.cpp` and their tests: rename `passwordless` to `automatic`. No change to the logic.
- `tools/create_test_disk.py`, `tools/smoke/cases/session.py`: new part `autologin`. `tools/matrix.py`: new rows.
- Docs: `docs/deferred.md` (the M43 row keeps only `user=`); a note in `docs/design/M43.md` Scope that I16 is now as designed.

## Invariants

- **I1.** Only `desktop` reads `autologin=`: uid 0, no view, not in a `--user` run. No client, greeter or compositor message sets or reads it.
- **I2.** At most one automatic login per boot. It happens only in the `desktop` process that created the marker, inside a directory owned by uid 0 with no group or other bits. Every error means the greeter.
- **I3.** The marker exists before the compositor is spawned and before any `StartSession`. `desktop` never removes it.
- **I4.** An automatic login is only for the person, with an exact name match, a shadow field that is not `*`, and accounts read whole. `LoadIdentity`'s checks still decide whether the session can start.
- **I5.** `off`, a malformed value, a duplicate key, a locked or unknown account, another person, and a system or service account each give the greeter. An unusable file behaves as absent: only the empty-password row can log in.
- **I6.** M43 I1 stands. `SetSession(Active)` comes only after a `Right` verdict or from `Start` with `automatic`. Log out, lock, and a compositor or greeter restart never log anyone in.
- **I7.** No password is read, stored or logged for an automatic login. The log carries only the name.

## Tests

Host tests are tagged `[autologin]` in `tests/unit/user/desktop/autologin_tests.cpp` (new).

- **T1** `ParseAutologin`: absent key; `autologin=off`; `autologin=anna`. Malformed: an empty value; `anna!`; a 32-character name; `anna\r`; two lines, the same or different. Absent: `#autologin=anna`, `autologin =anna` (a different key), text past 1 KiB. Other keys around it (`scale=`, `keymap=`, `user=`) are ignored.
- **T2** `DecideStartup`: every row of the table, crossed with first and later, and with `person_loaded` false. The note is checked for each. "Later" is `Greeter` in every case.
- **T3** `ClaimBootMarker` in a temp directory with `owner = getuid()`: first call true, second false; false for a missing directory, a directory with mode `0755`, a mismatched owner, the directory given as a symlink, and the marker already present as a file, a directory or a symlink.
- **T4** `SetAutologin` output fed to `ParseAutologin` (`sysconf T21`'s inputs): the writer and reader agree on `Name` and `Off`. Lines that are not `autologin=` keep the result unchanged.
- **T5** `Machine` (extends `session_state` T6): after `Start{automatic}`, a log out gives `Greeting`, and no later event yields `SetSession(Active)` without a `Right` verdict. In the 100 000-order random model, "the one automatic login" means `Startup.automatic`.
- **T6** SESSION smoke, `SESSION_PART=autologin`. The disk has the default accounts (`feather`, password `feather`) and `etc/session` with `autologin=feather`.
  1. Boot: the log has `desktop: automatic login of feather`, no greeter starts, and the window shows.
  2. `Super+L` gives the lock picture. A wrong guess, then `feather`, gives the window again.
  3. Log out from the Feather menu: the login picture, and no deskshell start within 10 s.
  4. Type `feather`: the window.
  5. `sessiontest` `kill desktop`: init restarts `desktop`, the login picture shows and no automatic-login line appears (I2).
  6. Type `feather`, then Restart from the menu: the second boot logs in by itself again, because the marker was in RAM.
- **Matrix:** `*Both(NNN, "session_autologin", SESSION_TEST=ON, SESSION_PART="autologin")` on both arches. Also re-run `session_lock`, `session_end` and `session_idle` on both arches, since `Startup` changed and the empty-password row must still go straight in.

## Owner decisions (answered 2026-12-12)

1. The marker also gates the empty-password default: one rule.
2. Only the person (the lowest uid from 1000) may log in automatically.
3. `autologin=off` overrides an empty password.

## As built

- `ClaimBootMarker` checks the directory with `lstat` and creates the marker with a path `open` (`O_CREAT|O_EXCL|O_NOFOLLOW`): the C library cannot open a directory, and `openat` takes `AT_FDCWD` only. No user can swap the directory between the two calls, because it is uid 0's with mode `0700`.
- `DecideStartup` gives no note for a later desktop; a malformed value gives its note also when `LoadPerson` failed; `autologin=off` and an absent key give none.
- T6 logs out and restarts through Quill's commands (`log out`, `restart`), as `session_end` does, and checks the lock and login screens for the absence of the window, not against pictures (the shell runs).
