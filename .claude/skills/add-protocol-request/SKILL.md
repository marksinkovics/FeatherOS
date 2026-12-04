---
name: add-protocol-request
description: Checklist of the files to touch to add or change a request or event of the desktop wire protocol between the compositor and its clients (src/user/desktop/wire), including client library, server, fakes and tests. Use when adding an opcode, a message body or a protocol field.
---

# Adding a request or event

Design: `docs/design/M39.md` section 1. `PlacePopup` (request with a body) and `PopupDone` (bare event) are good models: `grep -rn` them over `src/user` and `tests/unit`.

## 1. Wire (`src/user/desktop/wire/`)

- `messages.h`: `Opcode` value (requests below 100, events from 101; numbers never change or get reused); body struct with `static constexpr Opcode Op` and a `static_assert` of size and every offset; member in `union Body`. An empty body has no struct: add it to the comment that lists those.
- `messages.h`: new constants, limits or `ErrorCode`; a `Valid...` function for each enumerated field (definition in `messages.cpp`).
- `messages.cpp`: row in `Layouts` (direction, `ObjectRule`, body size, the one fixed string), requests and events each in their group.
- `messages.h`: decide whether `Version` goes up (client and server require an exact match).
- `encoder`/`decoder` are table-driven; `descriptor_slot` and `server.cpp`'s descriptor check matter only if the message carries a descriptor.

## 2. Server (`src/user/desktop/compositor/`)

- Request: `case` in the dispatch of `server.cpp` (note the earlier checks: not greeted, stray descriptor, ended popup), an `On<Name>` handler declared in `server.h`. Validate every field; a bad one is a protocol error. Bound anything a client can make the server keep or log.
- Event: send with `QueueBare` or `Append`; decide what happens to unmapped, ended and unresponsive clients, and to a full output queue (`MaxQueuedOutput`).
- If the policy must hear of it: `WindowObserver` in `server.h`, implemented by `desk.{h,cpp}` (and the observers in the tests).

## 3. Client (`src/user/desktop/client/`)

- Request: method in `window.{h,cpp}`, `popup.cpp` or `connection.{h,cpp}`.
- Event: `case` and `Handle<Name>` in `connection.cpp`; `Listener` method with an empty default in `connection.h`. Ignore events for surfaces that are gone.
- Toolkit use: `src/user/ui/window_host.{h,cpp}`, `host.h`, `event.h`, `offscreen_host.{h,cpp}`, `window.cpp`.
- Programs: `wintest.cpp`; hostile cases in `wintest_hostile.cpp`.

## 4. Tests (`tests/unit/user/`)

- `desktop/wire_tests.cpp`: `AllOpcodes` (size and order), `RequestCount`, round trip with field order, direction and bad-value cases.
- `desktop/server_tests.cpp`: behaviour, every error path, and the random-request simulation.
- `desktop/fake_peer.h` (scripted server: handles the request, records violations) and `desktop/client_tests.cpp`.
- `desktop/desk_tests.cpp` for policy effects; `desktop/fake_transport.h` if `Transport` changes.
- `ui/window_host_tests.cpp`, `ui/event_tests.cpp`, `ui/menu_tests.cpp` when the toolkit sees it.
- A new source file goes in `src/user/CMakeLists.txt` and `tests/unit/CMakeLists.txt`.
- Smoke: the `COMPOSITOR` or `WM` mode that covers the behaviour (`tools/smoke/cases/`).
