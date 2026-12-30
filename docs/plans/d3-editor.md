# D3 — code editor and project builds on the device

Status: design, not started. Goal: edit, build and run a C, C++ or Swift project on FeatherOS without leaving the desktop. Builds on the D2 (`ninja`), D5 (on-device builds) and L2-L4 (clang, ld.lld, swift-frontend) results in `docs/plans/on-device-dev.md`.

## Starting point

- GUI toolkit: `TextArea` (`src/user/ui/controls/text_area.cpp`, 1410 lines), `TextField`, `ScrollView`, file dialog, the `notes` app (`src/user/notes.cpp`) and the console `vi` (`src/user/vi_editor.cpp`). Whether `TextArea` can carry a code view (monospace grid, line numbers, large files, per-run colours) is the first thing to audit (E0).
- Builds: `ninja` runs a hand-written `build.ninja` on the device (matrix 720-725). `tools/feather` and the SDK's CMake toolchain file work on the host only. CMake itself is not on the device.
- Speed: a 40-line C++ compile takes 20-60 s under QEMU (`docs/limits.md`), so every design choice that adds compiler runs (CMake configure checks, an editor that compiles on every keystroke) costs minutes.

## The editor: `code`

One GUI app, `src/user/code.cpp` plus shared parts in `featheros_user_support`. A project is a directory; no project files of its own.

- **Document model** (host-testable, unit tests): piece table over the file bytes, line index, undo/redo tree, UTF-8 aware columns, CRLF/LF detection, tab/space settings per language, big-file mode (read-only plain view over 4 MiB).
- **Highlighting**: a line-oriented lexer per language with a small carried state per line (block comment, raw string, heredoc). Languages: C, C++, Swift, CMake, Make, Ninja, shell, Python, Markdown, JSON, TOML/INI, diff. Lexers are plain `.cpp` tables, no regex engine, so highlighting a screenful is microseconds even at `-O0`.
- **Views**: tabs, a project tree (reuses the directory lister), split pane (two views of one document), find/replace in file and in project (plain text and a minimal regex), go to line, a bottom panel for build output and a terminal tab (the existing terminal widget).
- **Editing**: macOS-like shortcuts (Super as Command, per `macos-like-gui`), bracket matching, auto-indent from the language, comment toggle, multi-cursor deferred.
- **Diagnostics**: the build panel parses `file:line:col: error:` lines from clang and swift-frontend and from `ld.lld`; click jumps, the gutter marks lines. After a successful build the panel shows the exit status and the page and time numbers `withpages` prints.
- **Run**: a "Run" action spawns the built program in the terminal tab.
- **Session**: open tabs, cursor and scroll saved per project under `~/.config/code/`.

## Builds: one interface, four backends

The editor never knows build systems; it talks to a `Builder` that is chosen from what is in the project directory:

| Found in the project | Backend | Command | Status |
|---|---|---|---|
| `build.ninja` | ninja | `ninja -C <dir>` | works today |
| `Makefile` | make | `make -C <dir>` | needs the make port (B1) |
| `CMakeLists.txt` | cmake | `cmake -S . -B build -G Ninja`, then ninja | needs the CMake port (B2) |
| `feather.build` (new) | feather | generates `build.ninja`, then ninja | B0, small |

`feather.build` is a short declarative file (targets, sources, flags, libraries, language) that a ~800-line on-device generator turns into `build.ninja` with the right `withpages` prefixes, include paths, `-fexceptions`, SDK libraries and link line. It is the fast path for new programs written on the device and for the editor's "New project" templates (console C, console C++, toolkit window app, Swift app). It mirrors what `tools/feather` already does on the host. It is not a CMake replacement and stays small on purpose.

## Can we port CMake?

Yes, with real costs. Findings from its source layout (not yet tried):

- **Build for FeatherOS by cross-compiling from the host** with a host `cmake` and the SDK's CMake toolchain file: this is also the best test of that file. CMake bundles its dependencies (libuv, libarchive, zlib, bzip2, liblzma, zstd, expat, jsoncpp, librhash, cppdap, curl); curl needs sockets but we have them; build with OpenSSL off.
- **Blockers, in order:**
  1. CMake needs C++ exceptions and RTTI and C++17 (`<filesystem>`, `<optional>`, `<variant>`). Our libcxx plus `libfeatheros_eh.a` covers exceptions; `<filesystem>` is one of the audit gaps of the C++ gaps lane (`feat/cxx-gaps`). The LLVM libc++ used for `lld` is built without exceptions, so it cannot be used unless rebuilt.
  2. libuv starts child processes with `fork`. FeatherOS has no `fork`; a `uv_spawn` branch on `posix_spawn` is needed, as the git patch did for `start_command` (`tools/git/git.patch`). libuv also needs `poll` or `epoll`, pipes with `O_CLOEXEC` and `getifaddrs`; most exist, the rest are stubs.
  3. `cmake -E`, `ctest` and `cpack` are the same binary: size 15-25 MB stripped, 30+ MB of `Modules/` and `Templates/` on the disk (`/opt/share/cmake`).
  4. A platform file `Modules/Platform/FeatherOS.cmake` and a compiler-id detection for our clang so `CMAKE_SYSTEM_NAME` works without `Generic`.
- **The user-visible cost is configure time.** A fresh configure runs about 6-10 `try_compile` steps (compiler id, ABI, features, `check_*` calls), each a full compile and link: at 20-60 s each that is 3-8 minutes before the first build. Mitigations: a toolchain file that presets `CMAKE_C_COMPILER_WORKS`, `CMAKE_CXX_COMPILER_WORKS`, `CMAKE_C_ABI_COMPILED` and the detection variables (CMake supports this), a cached `CMakeFiles/<version>/` seeded on the disk image, and the compile speed from the performance lane (`feat/ondevice-perf`). Realistic goal: under 60 s for a small project after the presets.
- **Memory**: configure + generate of a project with a few hundred targets needs maybe 100-200 MiB; the 262,144-page cap (1 GiB) is enough; untested.
- **Size**: M if the cross build compiles after the libcxx gaps and the libuv patch (about 2-3 days), L if `<filesystem>` has to be written first.

Verdict: port it, but after the editor and after `make`, because the editor works with ninja and `feather.build` on day one and CMake changes nothing for it except which button runs.

## Make

GNU make 4.4 is about 1 MB of C, builds with the SDK C compiler, and already has a `posix_spawn` path (`USE_POSIX_SPAWN`); it needs `/bin/sh` (done: `sh`) and `wait`/job slots. Estimate S-M (a day). It unlocks most third-party sources that ship a Makefile and bootstraps things CMake does not (the `feather` bootstrap, Lua, QuickJS in L5). Do it before CMake.

**B1 result (built):** GNU make 4.4.1 (`./build.sh --arch <arch> make`, `MAKE_TEST=ON`, matrix 804/805) runs on both architectures: 430,512 bytes (x86-64) / 418,904 (AArch64), stripped, under the default 16384-page limit with no `toolrun.conf` entry. A Makefile with variables, a pattern rule, `$(wildcard)`, `$(patsubst)`, `$@ $< $^` and `.PHONY` builds a three-file C program with `cc`, rebuilds only the touched file, and `make -j2` runs two recipes concurrently without a jobserver. Recipe shell: `$(...)`, `&&`, `||`, redirects, `cd x && y`, `for`, `case`, `read`, `test`, `[`, `export`, `$?` and `$$` work in `sh`. Gap: the spawn ABI joins arguments into one string, so an argument holding `"` fails with `EINVAL`; `job.c` runs such a recipe from a self-deleting `/tmp/makeXXXXXX` script, but `sh -c 'test "$X"'` inside a recipe, and `cc -DX=\"a\"`, still fail. Here documents are not checked in a recipe. `rm` gained `-f` and `mkdir` `-p` (the usual `clean` and `mkdir` recipes).

**B2 result (built):** CMake 3.31.12 (`./build.sh --arch <arch> cmake`, `CMAKE_TEST=ON` matrix 806/807, `CMAKE_C_TEST=ON` matrix 832/833; the plan's 808/809 belong to E4) is cross-built from the pinned release tarball (`deps/cmake-src`, sha256 in `build.sh`) with a host CMake and `tools/cmake/cross-toolchain.cmake`; `tools/cmake/cmake.patch` holds the changes, `tools/cmake/compat/` the missing libc functions. On the device `cmake -G Ninja -S . -B build && ninja -C build` configures and builds a C++ project (static library, executable, `add_custom_command`) and a C project, the program runs and a second `ninja` has nothing to do. Changes that were needed: kwsys `ProcessUNIX.c` and libuv `process.c` start children with `posix_spawn` (no `fork`); `cmake` finds its data at `/opt/share/cmake-3.31` and loads `featheros-device.cmake` (compilers `/opt/dev/cc` and `/opt/dev/c++`, `ar`, `ranlib`, C11/C++20, no rpath, `CMAKE_<LANG>_COMPILER_WORKS` preset) when no toolchain file is given; the Platform file `FeatherOS.cmake` turns shared libraries off. Two fixes outside CMake: our `std::ofstream` left `ios` without a buffer when a class derived from it (`cmGeneratedFileStream`) constructed it, so every cache save failed (`src/libcxx/include/fstream` now attaches the buffer in the constructor body); `std::function` accepted a move-only callable only through a constraint that recursed (`functional`). Ninja now runs rules with `/bin/sh -c`, since `/system/shell -c` has no `&&` and CMake's rules are `cd dir && command`. Not done: the `cmake` backend in the editor's `Builder` stays the existing stub (`Backend::CMake`, note "CMake not available yet"), a single argv cannot express configure then build without a shell and the editor is another lane's.

## Language intelligence

- **Now**: syntax colours and bracket matching, no semantic features.
- **E4, cheap**: "check on save" runs `clang -fsyntax-only` (or `swift-frontend -typecheck`) on the current file with the project's flags (from `compile_commands.json` if CMake or ninja produced one, `ninja -t compdb` already exists) and shows diagnostics in the gutter. A 40-line file takes 15-30 s: acceptable on save, not per keystroke.
- **Later**: `clangd` from the LLVM build. It needs clang's tooling libraries (about 150 MB binary), roughly 300-500 MB of resident memory for a small project, and the page cap raised; revisit after the performance lane and real-hardware memory numbers. A symbol index of our own (ctags-style, written in the editor) is a smaller step toward "go to definition".

## Swift diagnostics and symbol index (As built, `feat/swift-diag`)

sourcekit-lsp cannot run on the device (it needs Foundation, Dispatch, SwiftPM and dlopen), so Swift language intelligence is `swift-frontend -typecheck` on save plus an own symbol index. Both are plain C++ in `src/user/swiftdiag/` (`FeatherOS::SwiftDiag`, no editor dependency); host tests are tagged `[swiftdiag]`; the QEMU case is `SWIFTDIAG_TEST=ON` (matrix 970/971, `swiftdiag_probe`).

Measured on the device (x86-64, QEMU TCG on a loaded host, so the times are upper bounds), `-typecheck` with the flags of Build (`compile.rsp` minus `-c`, `-o`, `-g`):

| project | time | peak pages |
| --- | --- | --- |
| hello-swift (full Swift, one file) | 11.3-12.6 s | 26,169-26,366 |
| hello-ui-swift (C++ interop, toolkit module) | 409 s and 881 s on two runs | 64,123 |

hello-ui-swift is slow because importing the toolkit header through C++ interop dominates, not the one source file; a check on every save of a UI project is too expensive until that import is cached (a precompiled module in `-module-cache-path` is the first thing to try). hello-swift is cheap enough to check on save. The limit of `swift-frontend` on the toolchain disk (98,304 pages) holds with 34 percent headroom for the UI project.

Adapter map for the `LanguageService` of `feat/lsp-client` (all in `src/user/swiftdiag/`):

- Diagnostics: `PlanFromResponseFile(compile.rsp text, project dir)` or `PlanFromSources(...)`, `SwiftChecker::Request(plan, nowMs)` on save, `Tick(nowMs)` from a timer, `TakeResult(&result)` for `SwiftCheckResult::diagnostics` (`SwiftDiagnostic`: file, line, column 1-based, severity, message, notes, fix-its); `Cancel()` on close; `ParseSwiftDiagnostics(text)` for any captured output. `DefaultCheckProcessFactory()` runs it through `Editor::ProcessRun` and the toolrun link (`/opt/dev`), so the page limit applies; a second `Request` kills a running check and restarts the 500 ms debounce.
- Definition: `SwiftIndex::Definition(path, line, column)` (`std::vector<Symbol>`), after `SetFile(path, text)` for each project file and on each edit or save, `RemoveFile` on delete.
- References: `SwiftIndex::References(path, line, column, includeDeclaration)`.
- Outline: `SwiftIndex::Outline(path)` (tree) or `DocumentSymbols(path)` (flat); workspace symbols: `Search(query, limit)`; `IdentifierAt(path, line, column)` for hover text and rename prompts. Hover has no type information: use `Symbol::detail` (signature or declared type) and the diagnostics' notes.

The index is a token scanner (comments, strings, raw and multi-line strings, nested comments are skipped) with no type inference: member access on a value of unknown type returns every member of that name, and both branches of `#if` are scanned.

## Stages and numbers

| Stage | Content | Size | Matrix |
|---|---|---|---|
| E0 | Audit `TextArea` and the toolkit for a code view; decide reuse or a new `CodeView` | S | no |
| E1 | Document model, lexers, `CodeView`, tabs, find/replace, `code` app, host unit tests and a UI-test scene (`tests/unit/scene`) | L | 800/801 |
| E2 | Build panel: `Builder` interface, ninja and `feather.build` backends, diagnostics parser, templates, Run | M | 802/803 |
| B1 | GNU make for FeatherOS (SDK C build, `posix_spawn`), toolchain disk, matrix | S-M | 804/805 |
| E3 | `feather.build` generator hardened, "New project" templates | S | with E2 |
| B2 | CMake cross-built, libuv `posix_spawn` patch, Platform file, presets, a CMake hello project built on the device | M-L | 806/807 |
| E4 | Check on save, compile database use, go to definition via an own index | M | 808/809 |

Order: E0 and B1 in parallel now; E1; E2 and B2 in parallel; E4 last. The numbers 800-809 are reserved here.

## E0 result

Decision: a new `CodeView` control (`src/user/ui/controls/code_view.{h,cpp}`) over the new `Editor::Document`; `TextArea` stays as it is. `CodeView` reuses the pieces around it: `ScrollView`, `TextCache`, `TypeRole::Mono`, `TextInputInfo`/`OnCommit`/`OnPreedit` for IME, `Clipboard`, the caret blink, drag auto-scroll and the semantic `Describe`/`Perform` shape of `TextArea`.

Audit of `TextArea` (1410 lines):

- Has: a Mono type role (16-32 px sizes), line numbers with a gutter, a `Styler` callback run for visible lines only, wrapping off, word and line selection, IME preedit, clipboard, drag auto-scroll, semantic actions.
- Missing: undo/redo (none in `TextArea` or `TextBuffer`); Tab (it moves the focus and is not insertable); auto-indent; bracket matching.
- Does not scale: the text is one `std::string` inside `TextBuffer` with `AreaLimit` 256 KiB, so every edit is a memmove of the tail and a 4 MiB file does not fit; the visual line index is a `Text::Flow` built over the whole text (glyph measuring for every line, also with wrapping off), so a 100k-line file costs a full measure pass at `-O0`.
- Colour: `StyleSpan` carries a `Tone` (8 values, theme-mapped). Enough for keyword, type, string, number, comment, preprocessor and error; no bold or italic. `CodeView` maps `Token` to `Tone` in one table and can take theme colours later.
- A monospace code view does not need shaping: one advance per code point (tab to the next stop), so columns, hit testing and the caret are arithmetic and cost O(visible lines), not O(text).

`CodeView` interface sketch:

- `SetDocument(Editor::Document*)`, `SetLanguage(Language)`, `SetTabWidth(int)`, `SetShowLineNumbers(bool)`, `SetReadOnly(bool)`.
- Cursor and selection are byte offsets in the document (`Caret()`, `Anchor()`, `SetCaret(offset, extend)`), a goal column for Up/Down; later a vector of them for multi-cursor.
- Lexing: per-line `LexState` kept in a vector by line, valid up to a high-water line; an edit on line N re-lexes from N until a line's new state equals the stored one; painting lexes only down to the last visible line.
- Paint: the visible lines from `Document::Lines`, spans from the lexer coloured through `Tone`, gutter, current-line highlight, selection, caret, bracket-match highlight through a hook `SetBracketMatch(offset, offset)`.
- Keys: the `TextArea` set plus Tab/Shift+Tab (indent, outdent), Enter with auto-indent, Super+Z/Shift+Z for undo/redo, Super+/ comment toggle; commands call `Document::BeginGroup/EndGroup`, typing uses `Kind::Typing`.
- Soft wrap is off in v1 (scroll sideways); it can come later as a per-line wrap count over the same line index.
- Tests: the host scene harness (`tests/unit/scene`) drives keys and pointer events and compares frames; the model, lexer and key commands are tested without it.

Risks: hit testing and IME caret placement are new code (TextArea's are tied to `Text::Flow`); focus order with Tab inserted needs a documented escape (Escape then Tab, as in other editors); the per-line state vector costs 28 bytes a line (3 MB at 100k lines), acceptable.

As built (E1 start): `src/user/editor/document.{h,cpp}` (piece table over loaded and added buffers, flattened past 1024 pieces; undo history stored as text edits so flattening never touches it; line index patched per edit) and `src/user/editor/lexer.{h,cpp}` (C, C++, Swift, CMake, Make, shell, Markdown, JSON; Python, Ninja, TOML, Diff are plain stubs), tests in `tests/unit/user/editor/`. Line lookup is O(log lines); an edit shifts the later line starts, O(lines after the edit).

E1 result: `CodeView` (`ui/controls/code_view.{h,cpp}`, role TextArea so `uitest` can set its text), `editor/{search,commands,highlight}`, the `code` app (`src/user/code.cpp`, `apps/code/{model,view}`, `initramfs/apps/code.app`, `rights=all`, `flags=deliver`) and smoke case `code_editor` (800/801, `CODE_EDITOR_TEST=ON`). Tests: `featheros_unit_tests "[editor]"` and `"[code]"`. Kept simple: the tab bar is rebuilt on a change (no remove in `TabBar`); the session file `~/.config/code/session` is tab-separated text; a regex find is reserved in `SearchOptions` and finds nothing; no soft wrap; no host scene test (the unit tests drive the control and the app through `UITest::Driver`).

## Layout (E1b)

The owner-approved mockup, at 100% (design pixels; each scales with the interface scale):

- Window 1040 x 680. Title strip 40 (file name, inert Build and Run buttons until E2). Status bar 30, full width.
- Activity bar 44 wide: Code (selected: raised background, 3 px accent bar at the left), Search, Git, Bookmarks (planned: dimmed, tooltip "planned").
- Side panel 280 wide: header "PROJECT <folder>" and a parent-folder button, then the tree (rows 24 high, chevron, language swatch, name). The open file is raised with an accent bar; the keyboard cursor row is accent-soft.
- Editor column: tab strip 34 (dirty dot, close x), the code view, then the build panel slot 176 high (shown by default; Build, Terminal, Problems labels and a dashed "planned, E2" chip; Cmd-J and a status bar button toggle it).
- Find is a floating card at the top right of the editor, 430 wide: find field, "N of M", previous and next, replace field, Replace, All, Aa, Whole word. Cmd-F opens, Escape closes; all matches are marked, the current one stronger.
- All colours are theme tokens.

## E1b result

Built: the layout above; `FileTree` (pure, lazy, folders first, hidden entries shown dimmed and never auto-expanded); `TreeView`; `Panel`, `Overlay`, `DashedChip`, `ActivityButton`, `DocTab`; glyphs code, git, bookmark, chevdown; `CodeView::SetCurrentMatch`; status parts and "saved N min ago". Departures: the ".." row became a parent-folder button; the window is 1040 x 680; the title strip is inside the window (the compositor owns the real title bar); the disabled ".* soon" toggle is not built. Tests: `code_tree_tests.cpp` (tree model), `scene/code_layout_scene_tests.cpp` (both scales), smoke case 800/801 extended (tree row, tab, "1 of 1").

## E2 result

Built: `src/user/editor/{diagnostics,builder,process_run,build_session}`: the parser (gcc/clang/swiftc `file:line:col: severity: message`, ninja `[n/m]` and `FAILED:`, ANSI stripped, paths resolved against the project folder), backend detection (`build.ninja` -> ninja, `Makefile` -> make, `feather.build` -> "generator not available yet" until E3, `CMakeLists.txt` -> "CMake not available yet", else "nothing to build"), run target (`.code/run` first word, else `.code/target`, else "no run target: create .code/run"), and a `BuildSession` that spawns through `posix_spawnp` with a pipe, polled from a 100 ms window timer (no thread), Stop by SIGKILL, exit status, elapsed time, output capped at 1 MiB, `/opt/dev:/opt/bin` appended to the child's PATH when missing. The panel has Build and Problems tabs (Terminal stays inert), chips (backend, errors, warnings, elapsed, state), a read-only gutterless `CodeView` as the output pane with per-line tones (`SetLineTone`), a Problems `ListView`; a click on an output error line or a Problems row opens the file and puts the caret on line:col. `CodeView::SetDiagnostics`: red gutter dot, message in red at the line end, wavy underline from the column to the token end; an edit drops the marks from its line down, a new build or a reload all. Build (Cmd-B) saves dirty files; Run (Cmd-R) builds then runs; Stop (Cmd-.); a Build menu. The panel's open state is in the session file (`panel`).

Departures: the message is regular, not italic (the font table has no italic face); marks are applied when the build ends, not while it runs; clicking the same output line twice does not jump twice (the caret does not move). The semantic node of a `CodeView` with marks gets the Invalid state and the description "N marked", which is what uitest sees.

Tests: `diagnostics_tests.cpp` and `build_session_tests.cpp` (`[editor]`, the latter against a host `make`), `code_view_tests.cpp` (decorations), `code_layout_scene_tests.cpp` ("code build ..." at 100% and 200%), smoke 802/803 (`CODE_BUILD_TEST=ON`, `tools/smoke/cases/code_build.py`).

## E4 and E5 result

Built: `src/user/editor/{background_command,checker,project_search,git_status,bookmarks}` and the `code` view. Saving a C, C++ or Swift file (setting "Check on save" in the build panel header, kept in the session file as `check`) starts one syntax-only compile in the background: the `compile_commands.json` entry of the file in the project folder (flags kept, `-c`, `-o` and dependency options dropped, `-fsyntax-only` added) or else `cc -fsyntax-only`, `c++ -fsyntax-only`, `swiftc -typecheck`; headers without an entry are not checked. The next save kills and restarts it; Build kills it. The output goes through the E2 parser into gutter dots, squiggles and the Problems list (which now shows the source that finished last); the chips show "Checking x" and "Checked x". The activity bar switches the side panel: Search (project text search in 128 KiB slices from the window timer, skipping `.git`, `build`, binary files and files over 1 MiB, at most 1000 hits, an indeterminate bar, click jumps and selects the match), Git (`git status --porcelain=v1 -uall` run through `BackgroundCommand`, rows `M  path`, refreshed on open and after a save while the panel is shown), Bookmarks (Super+F2 or the Toggle button, an accent bar in the gutter, the list jumps, kept in the session file as `mark` lines and written at each toggle). The session is read for bookmarks and the check setting also when files are named on the command line.

Departures: the search runs in time slices on the UI thread, not in a second thread (no locks, same responsiveness at one slice per 100 ms); git paths are taken relative to the opened folder, which must be the repository root; a bookmark keeps its line number when text above it changes; the check setting is the build panel toggle only. Tests: `checker_tests.cpp`, `project_search_tests.cpp`, `git_status_tests.cpp`, `bookmarks_tests.cpp`, `background_command_tests.cpp` (`[editor]`), `code_tests.cpp` (`[code]`), `code_layout_scene_tests.cpp` ("code panels ..." at 100% and 200%), smoke 808/809 (`CODE_CHECK_TEST=ON`, `tools/smoke/cases/code_check.py`).

## Language service library (LSP phase 1, 2026-12-30)

Built on the P1 client of `docs/plans/lsp.md` (`src/user/editor/lsp/`: `Json`, framing, `LspProcess`, `LspClient`), not beside it. New code in `src/user/lsp/`:

- `language_service.h`: plain `LanguageService` interface (1-based line and byte column; `Diagnostic`, `CompletionItem`, `Location`, `ServiceState`, `RequestStatus` Ok/TimedOut/Unavailable/Error). Never blocks; answers arrive from `Tick`; one callback per request; `Cancel(id)` drops it. A Swift service implements the same interface.
- `clangd_service.{h,cpp}`: `ClangdService`. Starts `/opt/dev/clangd` (else `/opt/bin/clangd`) with `--background-index=false --pch-storage=memory -j=1`, converts UTF-8 byte columns to the protocol's UTF-16 units and back, full-document `didChange`, completion, hover (markdown fences stripped), definition (`Location` and `LocationLink`). Request timeouts (completion and hover 8 s, definition 15 s) send `$/cancelRequest`. A crash or malformed stream fails the pending requests, restarts once and reopens the documents; the second failure is final (`ServiceState::Failed`, status text "Language server: Failed (why)"); `Start` with no `/opt/bin/clangd` stays `Off`.
- `clang_flags.{h,cpp}`: no `compile_commands.json` generator. CMake projects: `AddCompileDbFlag` adds `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON` to the configure step, and `PrepareFlags` passes `--compile-commands-dir=<folder>/<build|build-release>`. Other projects: a generated `.clangd` (target, resource dir, `-isystem /opt/include`, C++ `-nostdinc++ -isystem /opt/include/c++`, one fragment for `.c`, one for C++ files and headers) with a marker first line; a project's own `.clangd`, `compile_flags.txt` or compile database is never touched. Read-only folder: a note, clangd runs on its defaults.
- `src/user/lsp_probe.cpp` (`/system/lsp_probe <folder> <file> <line> <column>`), matrix **960** `lsp_probe` (`LSP_PROBE_TEST=ON`, x86-64 only, `tools/smoke/cases/lsp_probe.py`).
- Page ceiling of `/opt/dev/clangd`: 98,304 pages (was 32,768), `tools/create_toolchain_disk.py`.
- Unit tests `[lsp][service]`, `[lsp][flags]` (fake server: initialize, positions with non-ASCII text, versions, completion/hover/definition, timeout and cancel, one restart then give up, garbage stream, failed start, stop; flags: generated, CMake directory, own files kept, refresh, read-only, quoting). Framing, partial reads and malformed input stay in `[lsp]` (`tests/unit/user/editor/lsp_tests.cpp`).

Measured (x86-64 QEMU TCG, 40-line C++ file with `<vector>`, probe case 960): ready 1.2 s after start, first diagnostics 13.7 s after start (preamble parse), hover and definition answered at once after that, **peak 12,445 pages** (about 49 MiB), far under the 98,304 ceiling; a bigger project with several open files will need more, re-measure with the probe.

### Integration plan for the editor (after the multi-root lane merges)

Hooks needed, none done:

1. `CodeApp` owns one `ClangdService` per project root (replaces `LspSession`'s role; `LspSession` can stay as the diagnostics path until then). `Start(root)` on open of the first C/C++ file, `Stop` on root change, `Tick` from the window timer (it already runs `LspSession::Tick`). Multi-root: one service per root.
2. `AddCompileDbFlag` in `editor/builder.cpp` where the CMake `prepare` command is built, and `SetBuildFolder(plan.build_name)` so the Debug/Release folder's database is used. After a configure, restart the service (clangd reads the database at start).
3. Document hooks in `view.cpp`: open (`Open`), edit (`Change`, 300 ms debounce), save (`Save`), close (`Close`); `SetDiagnosticsHandler` fills the Problems list and gutter (convert `Lsp::Diagnostic` to `Editor::Diagnostic`).
4. Completion popup: Ctrl+Space calls `Complete` with the caret line and byte column; `Cancel(id)` when the caret moves; insert `insert_text` over the word before the caret.
5. F12 and Cmd+click call `Definition` and open `Location.path` at line and column; hover calls `Hover` after a 700 ms mouse rest and shows the text in a tooltip.
6. Status chip from `StatusText()`; the check-on-save baseline runs whenever `State()` is not `Ready`.
7. `.gitignore` of a project: the generated `.clangd` appears in the project root; Code should offer to ignore it or write it only on first C/C++ open.

Not done: Swift service (same interface), `didChangeWatchedFiles` after a build, incremental sync, signature help.

## Decisions for the owner

1. Name and form: `code` as a new app next to `notes`, the console `vi` stays. Recommended: yes.
2. `feather.build` as our own minimal project format, with CMake imported later as a second path. Recommended: yes; the alternative is to wait for CMake before the editor builds anything beyond a hand-written `build.ninja`.
3. `clangd` later, not in this milestone. Recommended: yes.

Project folder: File > Open Folder... (Super+Shift+O) opens a folders-only file dialog (`Window::ShowFolderDialog`, in-process only, never via the portal) and sets the tree root and the build folder, so build and run resolve there. A file opened through Open or on the command line from outside the current folder moves the folder to its project root (`Editor::FolderForFile` in `editor/project_root.*`: the nearest directory up to `/` with `build.ninja`, `Makefile`, `feather.build`, `CMakeLists.txt` or `.git`, else the file's directory); a file inside the folder, jumps to diagnostics and session restore never move it. Without a backend the chip reads `nothing to build in <folder>`. The session file already stored `folder`.

## Risks

- `TextArea` may not scale to a code view; a new control is the larger E1 (L becomes XL).
- Slow compiles make the build panel feel dead; progress lines and a visible elapsed timer are part of E2, not polish.
- CMake configure time can stay above 60 s on QEMU even with presets; measure on the T480 before judging.

As built (CMake backend): `DetectBackend` returns a `cmake` plan for a folder with only `CMakeLists.txt`: `BuildPlan::prepare` is `cmake -G Ninja -S <folder> -B <folder>/build`, run first when `build/build.ninja` is missing or older than `CMakeLists.txt` (a `NewerFn`, `stat` mtime in `code`), then `ninja -C <folder>/build`; diagnostics paths resolve against `build/` (`BuildPlan::directory`). A failed configure reads "Configure failed". Run uses `.code/run`, `.code/target`, else the first `*_EXECUTABLE_LINKER__*` target of `build/build.ninja`. `BuildSession::Clean` and Build > Clean remove `build/` (CMake only). A `build.ninja` or `Makefile` in the folder still wins over `CMakeLists.txt`. Tests: `diagnostics_tests.cpp`, `build_session_tests.cpp` (fake `cmake` and `ninja` scripts), smoke `code-cmake` (matrix 894/895, `CODE_CMAKE_TEST=ON`: Run on hello-cpp). Not covered by smoke: Clean through the menu, the reconfigure after editing `CMakeLists.txt`.

## Editor UX pass (owner device test, 2026-12-25)

Decision, build activity: the build output stays in the bottom panel (tabs Build, Terminal, Problems, the backend chip, "Check on save"); the toolbar in the title strip only carries the commands (Build, Run, Stop while a build runs, Clean); everything that is the state of a build moved to the status bar, like Xcode's activity strip: error and warning counts, the state ("Building 3/12", "Done", "Failed", "Stopped"), a progress bar while a build runs (determinate once ninja reports `[n/m]`, else indeterminate) and the elapsed seconds. Build, Run and Clean are disabled while a build runs.

As built: (1) File > Open Folder... and Super+Shift+O were already there; now also a folder button in the side panel header and a welcome card ("Open Folder...", "Open File...") while the only tab is an empty Untitled and no project was chosen. In folders-only mode the folder selected in the list wins over the shown folder: Choose opens it, and the status line says which. (2) The shared file dialog (`ui/file_dialog.*`, used by every program, not only `code`) has the Files layout: a toolbar with Back, Forward, Up, the path field, a filter field and New Folder, a Places sidebar (Home, Root, System, Temporary and the mounted volumes of `/proc/mounts`, `ui/file_places.*`) and the list. Files' own place model (`apps/files/places.*`) needs the trash and removable-disk code and stays in the Files program; the dialog shares its glyphs, widgets and row order. New Folder makes "New Folder" (numbered if taken) and selects it; renaming is in Files. (3) `code` is a default dock item (after Terminal) with the `code` glyph; the window title bar uses it too (`decoration.cpp`). Existing users keep their saved dock list. (4) Opening a file replaces an empty Untitled tab; one with text stays. (5) see the decision above. (6) `BuildSession::Clean` removes `build/` for a CMake project and runs `make -C <folder> clean` or `ninja -C <folder> -t clean` for the others; Build > Clean Build Folder, Super+Shift+K, the toolbar button. (7) The tree never hid `build/` (only `.code` and other dotfiles are dimmed); it was a cached listing. The tree is listed again every 1.5 s while a build runs and when a build or clean ends.

Tests: `build_session_tests.cpp` (make and ninja clean), `file_dialog_tests.cpp` (sidebar, history, New Folder, filter, selected folder), `scene/code_layout_scene_tests.cpp` ("code editor ux" at 100% and 200%).

## Editor UX pass 2 (owner device test, 2026-12-26)

As built: the hello samples build into `build/` (`build/hello`, `-g -O0` for the C++ ones) and `.code/run` points there. Open Folder on the welcome card now hides the card (`OpenFolderDialog` was missing `Refresh()` after `SetFolder`; case `apps_codefolder`, matrix 904/905). `code` is not confined (`initramfs/apps/code.app` has no `confined=yes`), so no portal folder operation was needed.

Debug (D4 slice): the Debug button, F5 and Build > Debug write `debug.fdb` (`break main`, one `break file:line` per gutter breakpoint, `run`) and start `/system/terminal --run fdb -x debug.fdb <target>`; `fdb -x` runs a command file. A gutter click toggles a red-dot breakpoint, kept per session. Not built (D4 remainder): a locals panel, step and continue controls inside the editor, breakpoints that survive a restart, AArch64 (fdb stepping is partial there), and a smoke case that checks the stop at `main` (`code_build` only checks that the Terminal window opens).

Focus: the first window of a program that descends (up to 8 levels, parent from `/proc/<pid>/status`) from the focused app's process and connects within 60 s takes focus and comes to the front (`Server::FocusOnMap`). It does not take focus when the user clicked another window in between.

As built (in-process debugger, branch `feat/editor-debug`): the Debug tab of the bottom panel (`apps/code/debug_panel.*`) drives `Editor::DebugSession` (`editor/debug_session.*`, a worker thread owning a `DebugBackend`; the UI polls `Tick()` every 50 ms), over `SystemDebugBackend` (`editor/system_debug_backend.*`: the `Debug::Debugger` library, `SpawnTraced`, stdout and stderr through pipes, stdin from the input line). `Debugger` gained structured calls (`Frames`, `Variables(frame)`, `RegisterValues`, `StepInto`, `StepOver`, `FinishFrame`, `RunToLine`, `AddLineBreakpoint`, `Stop`); the text commands are unchanged. The editor shows a current-line arrow and tint (`CodeView::SetExecutionLine`). Debug menu: F5 start or continue, F10, F11, Shift+F11, Shift+F5, F9 toggles a breakpoint, Run to Cursor, Restart, Debug in Terminal (the old fdb route). Breakpoints persist in `<folder>/.code/breakpoints` and in the session. Matrix case 906 (x86-64): breakpoint from the file, stop, call stack, locals, two Step Overs, exit status.
As built (debugger fix): a CMake project configured with no build type has no `-g`, so a gutter breakpoint never resolved and the program just ran (C console and UI alike). The device's compiler config also defaults to `-O1`, which folded locals and moved lines. `DetectBackend` now configures with `-DCMAKE_BUILD_TYPE=Debug` and `CMAKE_{C,CXX}_FLAGS_DEBUG=-O0 -g -fno-omit-frame-pointer`, and reconfigures a build folder whose cache has an empty type (new `ReadFn` argument). `SystemDebugBackend` reports "No line information ... build with -g"; `DebugSession::Unverified()` lists breakpoints that could not be placed and the Debug status line shows "N breakpoints not set (see Output)". Matrix 908 (`CODE_DEBUG_CPP_TEST=ON`, x86-64): Debug on hello-cpp stops at a breakpoint.
D4 remainder: breakpoints toggled while the program runs free apply at the next stop (no asynchronous int3 insertion); outer-frame locals use the frame pointer as the frame base (exact at -O0 with frame pointers); no struct expansion, hover or ctrl-click; no gutter-click step in the QEMU case (the unit and scene tests cover the click, the case loads the breakpoint from `.code/breakpoints`); AArch64 not run (fdb stepping is partial there), the case is x86-64 only.
Step fix (2026-12-27): Step Over from a line with a libc++ call ran the program to its end: `Debugger::Next` took a line-0 row between two calls of one statement (hello-cpp line 15) for "no line information" and continued; line 0 inside the stepped function now keeps stepping. Step Into stops at the first `prologue_end` row of the entered function (a one-line function no longer runs through). The Output area shows `[step]` lines (every single-step, call run-to-return, stop pc and line) for the owner's reports; unit tests in `debugger_tests.cpp`; matrix 914 (`CODE_DEBUG_STEP_TEST`, hello-cpp gained `Square`): Step Over 15 to 18 and the loop, Step Into, Finish, Continue.

## Editor UX pass 3 (owner device test, 2026-12-26)

As built: the gutter is wider (`CodeView::BreakpointRoom`) and a breakpoint is an Xcode-style tag (rounded body narrowing to a point, red with a darker border, white number) around the line number; no hover or unverified state was built. The folder dialog's path field follows the folder selected in the list (Choose already opened it). `View::OpenProject` (File > Open Folder) closes every tab through the save prompt, stops the debug session, clears breakpoints and bookmarks and loads the new folder's `.code/breakpoints`; search and git lists are cleared. File > "Reopen Last Project on Launch" (default on, `reopen` row of `~/.config/code/session`): off starts in the home folder with an empty tab; a command-line folder or file never reads the session. Tests: `code_tests.cpp`, `file_dialog_tests.cpp`.
As built (Debug / Release): a ComboBox in the toolbar and a status-bar cell choose the configuration, stored per project in `.code/config`. Debug is `build/` with `-O0 -g -fno-omit-frame-pointer`; Release is CMake only, `build-release/` with `-O2 -DNDEBUG`, and ninja or make projects say in the label that the build file decides. The Debug button always builds Debug (it flips a Release choice and says so) and does not start when the build fails. The Debug tab shows the configuration, target, "N of M breakpoints set" and the reason a breakpoint was not set or the binary has no line info; `ClearProject` now syncs the empty breakpoint set to the session. Matrix 912 (stick layout: build.ninja, Makefile, `.code/run`; Build, Clean, a real gutter click, Debug stops) and 913 (Release selected, Debug still stops) pass; the owner's failure did not reproduce in QEMU. Gutter click coordinates are screen pixels: the code window sits at 17,45, and the first attempts at x=334 landed in the side panel.
As built (Swift UI crash, owner device test 2026-12-27): Debug on hello-ui-swift made `code` abort with "operator new: out of memory": the `.symtab` of a Swift GUI binary (hundreds of thousands of long mangled names) did not fit the editor's 64 MiB default page limit as `std::string`s. `SymbolTable` now keeps at most 100000 symbols (functions first, names cut at 96 characters), `Dropped()` counts the rest and the Debug tab says "symbols truncated". The sample's `compile.rsp` had no `-g`, so main.swift had no line rows; "No line N in file" now adds the file's line range or "none for that file". Matrix 917 (`CODE_SWIFT_UI_TEST=ON`): builds hello-ui-swift on the device, runs it, Debug stops at a main.swift breakpoint.

As built (owner hardware feedback, UX pass 4): (1) `char*`, `const char*` and char arrays already printed their content; the value formatter now also prints `std::string` as its quoted content (our libcxx `m_storage`/`m_size`/`m_capacity` and libstdc++ `_M_dataplus`/`_M_string_length`, `ReadLibraryString` in `debug/expression.cpp`, clipped at 200 bytes) so the change highlight, which compares the value text, fires on a content change under the same pointer. libc++ (`__r_`) is not decoded. A Swift `String` (struct `String` with `_guts`) shows "<Swift String: unsupported>". (2) `PanelDivider` (`apps/code/divider.*`, 5 px bar with the vertical-resize pointer) between editor and bottom panel; `ClampPanelHeight` keeps the panel at 96 px or more and the editor at 120 px or more; the height is the `height` row of the session file and applies to every tab (unset: 176, Debug tab 240). (3) Stop (label "Stop Debug") and Restart moved from the Debug tab to the toolbar after Debug, enabled while a session exists (Restart also needs a previous run). (4) The Clean toolbar button is gone; Build > Clean Build Folder stays. (5) `View::ClearProject` calls `DebugPanel::ClearProject` (watches, expanded rows, baselines, last run) and `LoadWatches` sets an empty list when the new folder has no `.code/watches`. Tests: `code_tests.cpp`, `value_tree_tests.cpp`, scene `code_layout_scene_tests.cpp` (divider drag with the pointer).

String watch fix: user code sees our `std::string` only as a declaration (the explicit instantiation lives in the library), so the DWARF reader gives `basic_string<char...>` declarations a 32-byte size and `DecodeFeatherString` (`src/user/debug/expression.cpp`) reads the local buffer or heap pointer, size and capacity. Case 918 asserts the quoted text of a watched `std::string`.

As built (build timing, `feat/build-timing`): `editor/build_timing.*` times each step from when its output line arrives (a ninja `[n/m]` line takes the gap since the previous one, a make-style compiler line runs until the next; the CMake configure is one step; with `-j` the times are gaps between completions) and `BuildSession` ends every build with a "Build times for <project> (<config>)" block: total, steps, machine facts (CPUs and busy share from `/proc/stat`, bytes read and written from `/proc/diskstats`, battery from `/proc/battery`, all as deltas or the state at the end), steps of 1 s or more in run order with the slowest three marked, the rest as a count and sum. No per-process counters: `getrusage` and `wait4` still return zeros and the kernel keeps no per-process fault or I/O counts, so the facts are machine-wide. The same data goes to the kernel log through the new `/dev/kmsg` (mode 0622; a write logs up to 8 lines of 200 printable characters as `KERN/I:`) as `build: <project> <config> total=<s>.<ms> steps=<n> slowest=<label>:<s> battery=<0|1|?> [cpus= busy=] [status=failed]` plus `build: slow <label> <s>.<ms> status=` per step over 5 s, so `hwreport` and dmesg carry it, and appended to `<project>/.code/build-times.log` (cut at 128 KiB). The elapsed chip is a `PhaseClock`: build seconds while building, from zero when the program starts (or the debugger launches it), then `ran 12.3 s`; a muted chip beside it shows `built in 190 s`. Tests: `build_timing_tests.cpp`, `build_session_tests.cpp`, the `/dev/kmsg` case in `virtual_files_tests.cpp`, smoke 802/803 (the output block, the kernel line, both chips).

## Postponed

- Multiple folders at once (owner, 2026-12-29): built on `feat/multi-root`, see "As built (multi-folder workspace)" below.

As built (multi-folder workspace, `feat/multi-root`): `editor/workspace.*` (`Editor::Workspace`) holds the roots, the selected root, the breakpoints split per root (files under no root keep their own group) and the persistence text (`root<TAB>path` lines, a missing root is skipped). `View` keeps `m_folder` as the active root, so Build, Run, Debug, Clean, the Debug/Release choice (`.code/config`), watches, the build-time log and the LSP folder are unchanged code acting on it. The active root is the root of the focused tab's file, else the selected root (set by a tree click or by the focused file), else the first; it does not change while a build or debug session runs. With two or more roots the tree (`FileTree::SetRoots`) shows each root as a top-level node (open when added) and an "Other files" node for open files under no root; the side header says "N folders", the backend chip reads "<root>: <chip>" and every build starts with a "Root: <name>" line (`BuildSession::SetLabel`); per-root build history was not built, the output is the last build's. File > Add Folder to Workspace... adds a root (it replaces the default home folder when no project was chosen), File > Close Folder closes the selected root: asks about its unsaved tabs, closes them, drops its breakpoints, bookmarks and watches, stops a build or debug session running in it; closing the last root closes the project. Open Folder still replaces the whole workspace. Breakpoints of all roots stay in the gutter and in `.code/breakpoints` of each root; the debugger gets only the active root's. A single root behaves as before (no root node, the folder still follows the opened file). The command line takes several folders (`code a b file`). The session file stores the roots (`root`/`selected` lines, only with two or more) next to the open tabs. Up (parent folder) does nothing with several roots. Tests: `workspace_tests.cpp`, `code_tests.cpp`; smoke `code-workspace` (matrix 950/951, `CODE_WORKSPACE_TEST=ON`: two projects and a loose file, Run builds the focused file's root, a tab switch changes the chip, Close Folder drops the root and its tab). Not covered by smoke: the Add Folder dialog, the restore across a restart (unit test only), breakpoints of a closed root (unit test only).

As built (several windows, `feat/code-multiwindow`): one `code` process owns up to 8 windows (the `Application` limit, as Files and Terminal), one `View` per project, each with its own build session, debugger, LSP, output and `.code/` state; File > New Window (Super+N, as Terminal; New Tab stays Super+T) and Open Folder in New Window... open one, a project open in a window is not opened twice (Open Folder or Add Folder to it shows an alert; a Files delivery of it is ignored), the title reads "file - project - Code" only with two or more windows, and the process ends with the last window. State: `~/.config/code/windows` (`WindowSet`: the open projects, the shared "reopen" flag) and one file per project in `~/.config/code/projects/` (`ProjectSessionFile`: tabs, bookmarks, breakpoints, panel); the old `session` file is read once when no list exists. A window closed by the user leaves the list except the last one; a quit keeps all of them. Not built: raising the window of an already open project and a Window menu (the wire has no client request to raise a window; adding one is a compositor change), and Files "open folder" (a document must be a file; notes are Shell-role only). Smoke `code-windows` (matrix 952/953, `CODE_WINDOWS_TEST=ON`).

Known gap: raising the window of an already open project (and a Window menu) needs one new client request, `RaiseWindow { window_id: u32 }` plus a 4-byte reserved field (8 bytes), handled by the compositor. Not built. Smoke 952/953 does not test the restart persistence of the window list (the case's session has no usable HOME; unit tests cover `WindowSet` and the project files).
