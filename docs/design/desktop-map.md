# Desktop source map

## `src/user/desktop/` (compositor, window policy, client library)

- `wire/` — protocol: `messages` (opcodes, bodies, limits, layout table), `encoder`, `decoder`, `descriptor_slot`.
- `client/access_provider`, `static_tree`, `access_reader` — a program answers access queries (budget 512 per 100 ms); a fixed tree for tests; the reading side.
- `scene/scene` — layered node tree and painting.
- `placement` — where a popup goes (pure).
- `client/connection`, `window`, `popup` — window library; `peer.h` is its system interface, `socket_peer` the real one, `test_pattern` what `wintest` draws.
- `compositor/compositor.cpp` — the program and its loop.
- `compositor/round` — the loop's order (`Round`, `RoundHost`, `ReadBudget`), shared by `compositor.cpp` and the host test harness (`tests/unit/scene/`).
- `compositor/pacer`, `time_policy`, `server_time` — compositor time for test builds (virtual `now`, the quiescence rule, the Tester's `Advance`); `Round::Pace`. `wire/time_messages` — `Wait`, `Advance`, `Time`, `Advanced`.
- `compositor/server_access`, `access_relay` — the compositor's answers to the access protocol; relay of queries to the owning program. `compositor/start_role` — `--start-role tester PROG`.
- `compositor/server`, `transport` — protocol server; sockets and memory objects.
- `compositor/server_capture`, `capture_policy` — screen capture: checks, who may; drawn by `Round::RunCapture`, window nodes from `Desk::CaptureNodes`. `wire/capture_messages` — `Capture`, `Captured`.
- `compositor/injector`, `server_inject` — test builds: the Tester's keys and pointer reports into `Seat`; `InjectPermitted` is in `time_policy`. `wire/inject_messages` — `InjectKey`, `InjectPointer`, `Injected`.
- `compositor/desk` — window policy's seat: drives `wm`, decorations, effects, log.
- `compositor/seat` — pointer and keyboard routing.
- `compositor/clipboard`, `settings_relay` — the session's one text clipboard; setting asks between Settings and the shell. `wire/clipboard_messages` — chunk check and assembly, both ends.
- `settings/panes` — the pane and row table of Settings, also Quill's setting results.
- `compositor/curtain`, `veil` — what covers a closed screen; the splash's last picture and its fade.
- `compositor/output`, `stage`, `cursor`, `clock` — `/dev/fb0`, composition, pointer sprite, frame pacing.
- `compositor/decoration`, `effects`, `frame_menu`, `switcher_view`, `overview_view`, `thumbnails` — painted nodes.
- `compositor/drag` (the drag state machine), `server_drag` (its wiring in the server), `drag_image` (the picture under the pointer).
- `compositor/scene_file`, `frame_stats`, `log_budget` — `--log`/`guirender --scene` text, `--stats`, log rate limit.
- `wm/` — pure policy: `geometry`, `manager`, `resize`, `menu`, `shortcuts`, `animation`, `switcher`, `overview`.
- `session/` (M43 parts; `desktop`'s side, program `src/user/desktop_main.cpp`) — `session_state` (phase machine), `session_config` (`/etc/session`: the scale), `supervisor` (carries it out), `accounts` (the one person), `greeter_wire`, `greeter_link` (channel and password check), `console_keeper` (`tty1` deaf, switch hold), `session_server` (`feather-session`).
- `shell/` — the desktop shell's models and views (program `src/user/shell_main.cpp`); `disk_watch` reads `/proc/fsstat` for the almost-full notice; `capture_overlay` is the screenshot selection layer (`CaptureSelection`, `CaptureOverlay`).
- `greeter/` — login and lock screens: `model`, `view`, `app`, `shake`; program `src/user/greeter_main.cpp`. The password's `verifier` and `backoff` are in `src/user/auth/`; the test service is `src/user/sessiontest.cpp`.

## `src/user/graphics/` (PNG, M49)

- `png`, `deflate` — PNG writer and its fixed-Huffman zlib stream; `ByteSink`.

## `src/user/screenshot/` (M49; program `src/user/screenshot.cpp`)

- `note` — the launch note and the folder choice; `run` — capture, encode, one notice; `saver` — file name, part file, reservation and rename.

## `src/user/ui/` (toolkit, namespace of M41)

- `application` — event loop of a program.
- `host.h`, `window_host`, `offscreen_host` — screen interface; compositor-backed and off-screen.
- `window`, `root`, `widget`, `layout` — focus and frames; tree, layers, damage; widget base; containers.
- `event.h`, `keymap`, `text_input.h`, `geometry.h` — input and basic types.
- `popup_surface`, `menu`, `tooltip`, `dialog`, `toast` — popups and overlays.
- `controls/` — `button`, `label`, `simple` (badge, separator, glyph, app tile), `toggle`, `slider`, `sparkline` (the history graph), `segmented`, `combo_box` (drop-down over the window menu), `navigation_stack` (screens pushed under a bar with a back button; Settings' panes), `progress`, `scroll_view`, `list_view`, `table_view`, `icon_grid`, `bar`, `toolbar`, `bottombar` (`bar.{h,cpp}`, `toolbar.{h,cpp}`, `bottombar.{h,cpp}`: Files' top and bottom bars), `tabs`, `tab_view`, `text_field`, `text_area`, `panel` (E1b: `Panel` filled box with an edge line, `Overlay` floating children at the top right, `DashedChip`), `activity_button` (44 px glyph button, selected or planned), `doc_tab` (editor tab with dirty dot and close x), `code_view` (E1: the code editor's view over `Editor::Document`: gutter, token colours, caret, selection, undo, brackets, match highlights; E2: `SetDiagnostics` marks, `SetShowGutter`, `SetLineTone` for the build output).
- `admin_dialog`, `admin_runner` — the administrator's password dialog, and the program runner (`AdminRunner`, `SystemAdminRunner`) it uses.
- `semantic` — accessibility tree.
- `clock.h` — the `Clock` seam (real, fake, `CompositorClock`); `window_access` — the window's tree as access nodes.
- `text_buffer`, `text_cache`, `clipboard`, `fonts` — text editing and fonts.
- `animation`, `timer`, `fade` — time and disabled drawing.
- `tokens`, `art`, `glyph_ids.h`, `pointer_ids.h` — design tokens and outlines (partly generated by `tools/gui/`; do not edit those).
- `card` — test card (`uicard`, `guirender`); `gallery` — the `elements` program's content.
- `drag` — drag and drop as widgets see it; `src/user/dragtest.cpp` is its test program.

## `src/user/apps/` (M44; programs are `src/user/{terminal_app,files_app,settings_app,calculator_app,notes,tasks_app}.cpp`; `tasks_app.cpp` builds `/system/taskmanager`)

- `terminal/` — `session` (pty traffic), `app` (view, menus, keys), `emulator` (screen and scrollback), `grid_view`, `palette`.
- `files/` — `model`, `operations`, `places`, `format`, `open_with`, `view`, `preferences.{h,cpp}` (Files' own settings file), `file_info.h` (system interfaces), `host_files` (the real ones).
- `settings/` — `model`, `view`, `facts` (read-only panes). `src/user/admin_actions` (`User::Admin`) — the fixed table of administrator commands, their validation and wording.
- `notes/` — `model` (document), `view`. `code/` — `model` (tabs, titles, status parts, saved-ago, session file), `tree` (`FileTree`: lazy recursive folder model, file kinds), `tree_view` (`TreeView` and `TreeRowView`: the side panel's rows and keys), `view` (window: title strip, activity bar, side panel, tab strip, find overlay, go to line, build panel with Build and Problems tabs, Build and Run, status bar; `src/user/code.cpp` is the program, `initramfs/apps/code.app` its entry). `src/user/editor/` — `document` (piece table, undo), `lexer`, `highlight` (per-line state cache), `search` (find, replace all), `commands` (indent, comment, brackets, word moves), `diagnostics` (compiler and ninja output parser), `builder` (backend detection, run target), `process_run` (spawn with a pipe, poll, kill), `build_session` (one build or run, output and diagnostics; E2). `calc/` — `keypad` (machine), `view`. `docs/` — the documentation viewer: `book` (index and Markdown-subset parser, search, settings), `library` (books under `/system/share/doc`), `samples` (copy a shipped sample into `/opt/work`), `rich_text` (wrapping text widget with links), `view` (window); `src/user/docs.cpp` is the program, `initramfs/apps/docs.app` its entry, `docs/books/<book>/` the book sources (`docs/design/docs-viewer.md`).
- `tasks/` — `samples` (`/proc` reads), `model` (rows, rates, rings), `sampler` (the frame-driven read, I21), `view` (Processes, Performance), `app` (window, menus).

## UI tests

- `src/user/uitest/` — backend-neutral finder (`path`, `finder`, `backend`) shared by the host `Scene` and the guest; `guest_backend`, `commands`, `run`; `chord` (the injected messages of a chord, click and drag, shared with the host). Program `src/user/uitest.cpp`.

## M45 programs

- `src/user/df.cpp` over `statvfs`; `src/user/hwreport.cpp` with `hardware_report` (the report's pure parts).

## `src/user/vt/` (shared with the kernel's console)

- `screen` (parser and cells), `features.h`, `scrollback`, `selection`, `keys` (key encoding), `paste` (filter).
