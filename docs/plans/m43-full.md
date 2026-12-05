# M43: session: login, lock, power

Branch `feat/session` (queue item 11 in `docs/plans/gui-status.md`), cut from `feat/gui` once M42 is merged; the pure tasks (A1a, A1b, A3a, A3b, A3e) may start before, on M42's lane state. Requirements: `docs/roadmap.md` milestone 43 and M43 in `docs/plans/gui-plan.md`. Design: `docs/design/M43.md`: decisions D1-D21, "What makes this harder", the design by topic in section 1 (phases 1.1, the closed compositor 1.2, consoles and the keyboard 1.3, the hash and the password file 1.4, the check 1.5, the greeter 1.6, sessions 1.7, boot and the handover 1.8, differences 1.9, bounds 1.10, numbers 1.11), files per step in section 2, invariants I1-I22 in section 3, edge cases in section 4, the step table with what each needs of M42 and of the rights lane in section 5, tests T1-T26 and mutation checks in section 6, the matrix in section 7, what hostile programs and people can do in section 8, measurements in section 9, other lanes in section 10, the owner's questions in section 11. The rights lane's design is `docs/design/security.md` ("sec"), its plan `docs/plans/rights.md`.

The full matrix runs after A2b, after A3f, after A4c and at the end. Otherwise a task is verified by its unit tests, `quality.sh check` with both architectures built, and its smoke modes on both architectures.

**Rules for every task:**
- First bring `feat/gui` in and check the real names of what the step uses: M42 A1d2 to A10 and rights S2b to S7 were designs when this was written.
- The compositor opens only by `SetSession(Active)` from the control channel, and `desktop` sends that only after a `Right` verdict or the boot's one automatic login (I1). Nothing a client or the greeter sends, and no death or timeout, is a reason to open.
- Every failure ends closed: a dead greeter, compositor or `desktop`, a failed hold, an unreadable account file, a malformed hash. No path falls back to a shell (D11).
- A password is held in fixed buffers, wiped with `Auth::Wipe` after its use, and never logged, formatted, passed as an argument or put in the environment (I8). No log line prints a guess, a hash or a salt.
- Nothing from the greeter, a client or an account file is used as a size, index or count before it is checked; every list has its bound of design 1.10, and the bound has a test.
- Models (`auth/`, `session/` but the programs, `greeter/model`, `greeter/shake`) include no toolkit, system header or clock; time is an argument. Integers only in pixel and hash paths. No external code: SHA-256, HMAC and PBKDF2 are written here.
- `desktop` blocks only in `poll`, `posix_spawn` and the bounded account reads of design 1.5 (I10). Its descriptors stay close-on-exec and at 16 or above (M42 I4).
- A number from the prototype is cited by its function in the test that pins it. A deviation that design 1.9 does not list is a question, not a decision.
- No picture with text is pinned before X3 is merged. A changed sheet is looked at before its checksum is re-pinned.
- Each mutation is run, must fail the named test, and is reverted.

## Models

| Task | Worker | Design |
| --- | --- | --- |
| A3b, A3c2, A3d (risky: the lock's logic, keys while locked, passwords and process lifetimes) | `sonnet`, `effort: "high"`, `opus` reviewer | 1.1, 1.2, 1.3, 1.5 cover them; the Opus design pass is this design. On a second failed fix round, retry on `opus` |
| A1a, A2a, A3c1, A3f, A4a, A4c, A5a (risky: passwords, the boot order, what is on the screen, identities) | `sonnet`, `effort: "high"`, `sonnet` reviewer | 1.2, 1.4 to 1.8. On a second failed fix round, retry on `opus` |
| A1b, A3a, A3e, A4b, A5b | `sonnet`, `effort: "high"` | On a second failed fix round, retry on `opus` |
| A2b, A6 | `sonnet`, default effort | — |

## Before the start

- The owner answers design section 11 (ten questions) and sec questions 1, 8 and 9, which the design assumes answered as recommended. Questions 5, 7 and 8 change A3b, A3d and A4a; 6 changes A3d; 2 changes one constant in A1a.
- The rights lane agrees to R1 (the hold outlives its holder, in S3a-4), the second `sync` in `passwd` (S6c-1), `passwd --iterations` for real uid 0 and the hash's bounds (S6a-1), and to S7-3 shrinking to T30's uid cases (design section 10).
- Merged before the step that needs them (design section 5): M42 A1b for A1b; A1e3 for A3a; A1d2 and A1e1 for A3c1; A1g for A3c2; A1f and X3 for A3e; all of M42 for A3f, A4a, A4b, A5b. Rights S6a-1 for A1a and A1b; S6a-2 and S6a-3 for A2a; S6b-1, S6b-4 and S6c-1 for A2b; S1b-2 for A3c1; S3a-2 and S3a-4 for A3d; S3b, S7-1 for A3f; S7-2 for A4a; S6b-2 for A4c.
- The documents listed in design section 10 are corrected by the coordinator at the merge.

## Part A1: the hash's desktop side and the accounts

- [ ] A1a. `Auth::Verifier` (PBKDF2 in slices), `Backoff`, `Wipe`, `Equal`, and the iteration and length bounds in the `$fp1$` parser. If rights S6a-1 is not done, do its hash and parsers here first, to sec 4.7 and design 1.4, and say so in the run log so the rights plan drops it. Risky (passwords). Pure. Design 1.4, 1.5, D7, D14, invariants I8, I9, tests T1 and T2. About 10 files (18 with S6a-1's part). Unit tests `auth`. Smoke: none. Mutations: one rotation of the schedule off (T1); the HMAC state restarted at each slice (T2); an empty field accepting any password (T2).
- [ ] A1b. People, roles, the default person, `/etc/session` and the automatic-login table with its marker. Pure. Needs S6a-1's parsers. Design 1.7, D13, invariant I16, test T4. About 6 files. Unit tests `session`. Mutation: the marker ignored (T4).

## Part A2: the consoles and the boot's word

- [ ] A2a. `session=desktop` on the kernel command line, `init desktop`, `initramfs/init.desktop.conf` (the desktop on `tty1`, `login` on `tty2` to `tty4`, `restart=keep`), `SESSION=desktop|text` in `build.sh` with `text` still the default everywhere, `check_command_lines.py`. Risky (the boot order). Needs S6a-2, S6a-3. Design 1.3, 1.8, D15, test T15. About 12 files. Unit tests `boot options`, `init config`; CTest `build.command_lines`; smoke `SHELL ROOT NODISK SPLASH` on both (a text boot must be byte for byte as before). Mutations: `recovery` losing to `session=desktop` (T15); a missing `init.desktop.conf` leaving no console (T15).
- [ ] A2b. The mode `SESSION_TEST` and its part `console`; the test disk's `shadow` line made with `hashlib`; the guest's `passwd` checked from the image with `debugfs` and `hashlib`. Needs S6b-1, S6b-4, S6c-1. Design 1.3, 1.4, test T20 (and T3 if S6c-1 left it out). About 5 files. Smoke `SESSION` (`console`) and `SHELL` on both. Then the **full matrix** (kernel, init, the build, the disk image, the harness).

## Part A3: the lock and the greeter

- [ ] A3a. The wire: control ops 6, 104 and 106, `RoleLock` grantable to one process, the session's number in `Grant.flags`, `SetLayer.layer` 7, `QuitRefuse` (29), `ShellAction` `Lock`, `ShellState` flags 2 and 8, `ShellHint` 4, the greeter channel's frames; `Version` as design 1.11 says. Pure. Needs M42 A1e3. Design 1.2, 1.5, 1.11, test T5. About 12 files. Unit tests `wire`, `session`. Mutation: a second `RoleLock` holder accepted (T5).
- [ ] A3b. The phase machine `Session::Machine`: phases, events, commands and their order. Risky (the lock's logic). Pure. Design 1.1, D1, D8, D12, D13, invariants I1, I7, I16, I17, I19, test T6. About 5 files. Unit tests `session state`. Mutations: `SetSession(Active)` on a wrong verdict; `Hold(0)` before `SetSession(Active)`; no hold in `Greeting`; the session started before the verdict (all T6).
- [ ] A3c1. The closed compositor: the phase (born closed with `--session-fd`), `SetSession`, the scene layers `Lock` and `Veil`, the curtain with its two looks, lock layers and who may have them, the limits and the third kept connection, clients of another session dropped; `wintest --lock-layer`. No fade yet. Risky (what is on the screen while locked). Needs M42 A1d2, A1e1, S1b-2. Design 1.2, D2 to D4, invariants I3, I4, I14, I18, tests T7 and T8. About 13 files. Unit tests `scene`, `server`; smoke `COMPOSITOR WM SHELL_UI` on both. Mutations: born `Active` with a session descriptor (T8); layer 7 allowed to the Shell role (T8); the curtain below `Modal` (T7).
- [ ] A3c2. Input while closed: the keyboard owner, pointer events, the shortcut tables left out, `Super+L` and `Ctrl+Super+Q` as the compositor's own keys (closing first, then `LockAsked`), `ShellAction` `Lock`, grabs, views and popups at closing, `KeyLeave` and `KeyEnter`, the greeter's `Stuck` key, the access relay, the shell's flags; `wintest --key-color`. Risky (keys while locked). Needs M42 A1e3, A1g. Design 1.2, D5, invariants I2, I5, I6, tests T9 and T12. About 11 files. Unit tests `desk`, `seat`, `server`, `access relay`; smoke `COMPOSITOR WM SHELL_UI ACCESS` on both. Mutations: a key to the focused window while closed; M42's shortcut table consulted while closed; the lock key sending `LockAsked` without closing (all T9).
- [ ] A3d. `desktop` and the greeter: the `Greeter` kind with D12's delays, the greeter channel and its refusals, the check in slices with `Backoff`, the bounded account reads, the hold (`console_keeper`), `tty1` deaf and flushed, the fallback `login`, the machine of A3b carried out; `--user`, `--greeter-user`; M42's cases get `--user root`. Verify first where a serial byte goes while `tty1` has an owner (design, "What makes this harder"). Risky (passwords, process lifetimes). Needs S3a-2, S3a-4 with R1, S6c-1's `tcflush`. Design 1.1, 1.3, 1.5, D6 to D12, D19, invariants I7, I8, I10 to I13, I15, I22, test T10. About 13 files. Unit tests `supervisor`, `greeter link`; smoke `COMPOSITOR SHELL_UI IPC` on both. Mutations: `tty1` left with echo, or no flush before `login`; a second `Attempt` during a check queued; `Backoff` reset by a greeter's restart (all T10).
- [ ] A3e. The greeter's model and view, `ShakeOffset`, `TextField::Wipe`, `guirender session`. Pure but for the view. Needs M42 A1f and X3. Design 1.6, D17, D20, invariant I21, test T11. About 12 files. Unit tests `greeter`; smoke `PIXELS ELEMENTS` on both (the field's change).
- [ ] A3f. The `greeter` program (`add-program` skill) with its layers, channel and wipes; the test service `sessiontest`; the mode's part `lock`. Risky (passwords). Needs all of M42, S3b, S6a-2 (`_greeter`), S7-1. Design 1.5, 1.6, invariants I2, I8, I13, test T21. About 9 files. Smoke `SESSION` (`lock`), `SHELL_UI`, `COMPOSITOR` on both. Mutations: the field's buffer not wiped at submit (T11's tree and T21's log search); a press outside the lock layers delivered (T21). Then the **full matrix**.

## Part A4: sessions and power

- [ ] A4a. Sessions in `desktop`: a login or the automatic login starts the shell and apps as the person (`SpawnWith`, the environment, the home), session numbers, log out back to the greeter, restart and shut down through `Ending`, `Power` from the greeter, `QuitRefused`. Risky (process lifetimes, identities). Needs S7-2. Design 1.1, 1.7, D10, D13, D18, invariants I15 to I19, test T10 and part of T22. About 10 files. Unit tests `supervisor`, `session`; smoke `SESSION` (`lock`), `SHELL_UI`, `POWER` on both. Mutations: `reboot` before `sync`; a refusal from the greeter's path cancelling; the greeter's fifth death ending the session (all T10).
- [ ] A4b. Quitting: `UI::Application::OnQuitRequested`, `QuitRefuse` in the client library and its relay; the shell's Lock Screen, Log Out, Restart and Shut Down rows and commands, Sleep's reason, the notification for a cancelled end; `wintest --refuse-quit`; the mode's part `session`. Design 1.7, tests T13, T14 and T22. About 14 files. Unit tests `hub`, `feather`, `server`; smoke `SESSION` (`session`), `SHELL_UI`, `ELEMENTS` on both. Mutation: clients of the old session kept (T8, T22).
- [ ] A4c. The default: `SESSION=desktop` for `iso`, `run`, `debug` and `all`, `text` wherever a test runs; M42's `./build.sh desktop` preview and `DESKTOP_TEST` removed; `docs/development.md`. Risky (the boot order of every interactive image). Needs S6b-2. Design 1.8, test T25. About 6 files. CTest `build.command_lines`; smoke `SHELL POWER SPLASH SESSION` on both. Mutation: the word written for a test's command line (T25). Then the **full matrix** (the build).

## Part A5: the handover

- [ ] A5a. The veil (`--boot-veil`, `FinalState` as the first frame, the rule that lifts it, 240 ms), the 200 ms fade of the `Lock` layer, the dark look, `--hold-veil`, `guirender session handover`; `boot_picture`'s state without bar and stage line if the painter has none. Risky (the screen at boot). Design 1.2, 1.8, D16, invariants I20, I21, tests T7 and T16. About 12 files. Unit tests `veil`, `scene`; smoke `COMPOSITOR SPLASH SESSION` (`lock`) on both. Mutations: the first frame painted without the bar (T7); the veil lifting at `Shown` without the rule (T16).
- [ ] A5b. The shell's entrance (bar slide, dock fade), the ending screen, the mode's part `handover` with held and free-running dumps. Design 1.6, 1.8, tests T14 and T23. About 9 files. Unit tests `bar`, `dock`, `greeter`; smoke `SESSION` (`handover`), `SHELL_UI` on both. Mutation: the entrance after an unlock (T14).

## Part A6: the end

- [ ] A6. The part `robust`, the 1920x1080 and Release cases, measurements on an idle host, docs: `docs/development.md` (the session, `SESSION`, `sessiontest`, `/etc/session`), `docs/posix.md` (nothing new expected), the roadmap's M43 summary and "Complete when", `docs/deferred.md` (idle lock, the trusted dialog, pictures as avatars), CLAUDE.md Status, Layout and Commands. Design 7, 8, 9, tests T24 and T26; sec T30 in `SECURITY` with the rights lane. Smoke `SESSION SHELL_UI ACCESS WM COMPOSITOR SPLASH SECURITY POWER IPC SHELL` on both. Then the final **full matrix**. **Stop:** the owner boots the interactive image, sets a password, locks, and reviews design 1.9.

## Left to other milestones

The Users pane, automatic login and the password from a window, the trusted dialog: M44 C2 (sec Q12). "Show on lock screen" and a lock after idle time: M44 C1. Sleep: after ACPI sleep exists. First-run setup, the error screens, keyboard layouts, the laptop run: M45. Blur on the card: M46.

## Smoke modes and the matrix

- `SESSION_TEST` with `SESSION_PART=console|lock|session|handover|robust`: both architectures at 1024x768 (10 cases); `handover` and `lock`, short, at 1920x1080 per architecture (2); `lock` in Release on x86-64 (1). Thirteen new cases, the next free numbers at the merge; `matrix.py` clears the new variables elsewhere, weight 3.
- The desktop is started by `session=desktop` (A2a); the first boot of a case writes `/etc/init.d` lines for `sessiontest` and the test apps and sets the password where the part wants one. Every other mode keeps the text console and uid 0.
- Keys go in by QMP, pictures come out by `screendump` and are compared with `guirender session` (build it with `./build.sh unit-test` first); commands and process lists go through `sessiontest` on the serial console.
- T20 is the part `console`, T21 `lock`, T22 `session`, T23 `handover`, T24 `robust`; T25 is CTest `build.command_lines` and the `SHELL` mode; sec T30 runs in `SECURITY`.

## Run log
