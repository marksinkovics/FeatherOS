# Keyboard layouts and key repeat (M45b F1, M44 settings)

**Scope.** Layouts US, UK (`gb`) and Hungarian (`hu`) with a third level on Right Alt and dead keys; the kernel word `keymap=us|gb|hu`; the desktop's layout (a Settings key, `/etc/session` for the login screen); key repeat delay and rate; the Keyboard pane in Settings. Not here: a person's list of up to four layouts, `Ctrl+Space`, the bar's layout code, `/etc/keymap`, the terminal control and `sysconf keymap`, the generator and CLDR check of M45 1.11 (`docs/design/M45.md`).

**Where the layout lives.** One pure library, `src/user/keymap/` (`Keymap::Lookup`, `Compose`, `Type`), compiled into the kernel and the toolkit. A key's code never changes with the layout; only the text does (I18). Clients translate (D50): the compositor only says which layout, as bits 4 to 7 of `Theme.flags` (no new opcode, no `Version` change), sent to every client at its start and at a change; `WindowHost` hands it to `UI::SetKeyboardLayout`. `UI::KeyToCodePoint` stays pure; `Window` types through `UI::KeyToText`, which holds the one dead key waiting (per process).

**Right Alt.** The kernel reports Right Alt as Alt and a new bit 32, `FB_MOD_ALTGR`. A client with a layout that has a third level takes it as AltGr alone; any other client drops bit 32. Consoles: the same rule with the kernel's layout, and Alt+F1 to F4 are the left key's there.

**Passwords.** The greeter and lock screen are clients, so a password is decoded by the same layout as any text: the compositor starts with `--keymap` (from a `keymap=` line of `/etc/session`, which `desktop` reads like `scale=`; `build.sh` does not stage it), and the shell's `keyboard.layout` takes over once it has attached.

**Repeat.** `SetLook.flags` bits 8 to 15 (delay in tens of ms, 100 to 2000) and 16 to 23 (rate, 1 to 60 a second); 0 keeps the keyboard's own repeats. When set, `Seat` drops the keyboard's repeats and sends its own from `Seat::Tick`, at the compositor's real time; modifiers and lock keys never repeat.

**Settings.** `keyboard.layout`, `keyboard.repeat_delay`, `keyboard.repeat_rate` in `desktop.conf` and the settings relay; the Keyboard pane has three choice rows.

**Tests.** Unit: `keymap_tests` (library), kernel `keyboard_tests` and `boot_options_tests`, UI `keymap_tests`, `seat_tests`, `settings_tests`, `wire_tests`, `settings_view_tests`. Smoke: `KEYMAP_TEST=ON` (`KERNEL_KEYMAP=gb|hu`), matrix 370 to 373.

## As built

The UK and Hungarian tables are checked against xkeyboard-config 2.49 (`gb` basic, `hu` 102_qwertz_comma_dead, both with `latin` underneath), every key and level; `tests/unit/user/keymap/keymap_reference.inc` holds the reference values. The latin dead keys hook, horn, macron and below dot are not implemented and read as nothing; UK AltGr+vowel gives no acute (that is `gb(extd)`). Dead-key pairs match Unicode canonical compositions.

Matrix 370 to 373 (`KEYMAP_TEST`, gb and hu on both architectures) pass; the desktop path (Theme bits, `Seat` repeat, Settings pane) is checked by unit tests only. `ApplyAskedSettings` in `shell/shell_app.cpp` sends `SetLook` only when a field it lists changed, so a changed `keyboard.*` key reaches the compositor at the next shell start until that condition also compares the three keys (for example by comparing `LookOf(before)` and `LookOf(m_settings)` bytewise).
