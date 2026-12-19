# A4: resolution menu in Settings

M46 Part A step A4, branch `feat/gpu-settings`. CPU rendering only. The kernel side (`FB_GET_MODES`, `FB_SET_MODE`, `Resized`) is A2/A3 on `feat/gpu-display` ("Interfaces for A4" in `docs/plans/g0-g1.md`); this step codes against `ModeControl` and adds the kernel adapter last.

## Wire (`src/user/desktop/wire/display_messages.{h,cpp}`, wire `Version` 16)

- Requests, Settings role only: `ModesGet` 67 (bare), `ModeSet` 68 `{width, height}`, `ModeAnswer` 69 `{keep}` (1 keep, 0 revert).
- Events: `Modes` 172 `{width, height, flags, count, modes[16]}` (`ModesChangeable`), `ModeResult` 173 `{status, width, height, timeout_ms}`.
- `ModeResult::status`: `ModeTrial` (applied, waiting for an answer), `ModeKept`, `ModeReverted` (answer, timeout or the asker left), `ModeRefused` (not changeable, not in the list, same as now), `ModeFailed` (backend refused; screen unchanged), `ModeBusy` (a trial is pending).

## Compositor

- `compositor/mode_control.h`: `ModeControl` (abstract: `Modes`, `Changeable`, `Current`, `Apply`); `compositor/mode_switch.{h,cpp}`: pure state machine with the revert rule. A trial is one at a time; it holds the previous mode, the asker and a deadline of `Wire::ModeConfirmMs` (15 s). `Keep` ends it, `Revert`, the deadline or the asker's disconnect applies the previous mode. A failed revert is reported as `ModeFailed`.
- `server_display.cpp`: handlers `OnModesGet`, `OnModeSet`, `OnModeAnswer`; `Tick`/`NextDeadline`/client drop call `ModeSwitch`. `Server::SetModeControl`. Without a control (or one mode) the list has one entry and `ModeSet` is refused.
- Last: `compositor.cpp` adapter over `/dev/fb0` (`FB_GET_MODES`, `FB_SET_MODE`), after A2 is in the tree. The re-layout on `Resized` is A3's.

## Settings

- `Control::Resolution` row in the Display pane (no key; the program talks to the compositor). Drop-down of modes + Apply; one mode or not changeable: disabled with a note ("This display has one resolution."). `Link` gains `Modes`/`SetMode`/`AnswerMode` seams (fake in tests); the view shows a "Keep this resolution?" dialog with a countdown, Keep / Revert; no answer for the timeout is a revert by the compositor, the dialog closes on `ModeResult`.

## Tests

- Host: `mode_switch_tests` (trial, keep, revert, timeout, disconnect, busy, failed apply, failed revert); wire tests (opcodes, round trip, bad values); server tests (role, round trip); client test; Settings scene test (disabled on one mode; apply, keep, revert, timeout in virtual time).
- QEMU (matrix 875-878 (875/876 ramfb, 877/878 virtio-gpu)): `apps_settings_display_ramfb` on both arches checks the disabled state; `DISPLAY_DEVICE=virtio-gpu` apply and revert once the adapter is in.
