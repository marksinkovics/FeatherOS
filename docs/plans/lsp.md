# LSP: language intelligence on the device

**Status:** design and P0 spike, 2026-12-25 (branch `feat/lsp-survey`). Inputs: `docs/plans/d3-editor.md` ("Language intelligence", E4/E5 result), `docs/plans/on-device-dev.md`, `docs/plans/l2-clang.md`, `docs/plans/l4-swift.md`, `docs/limits.md`. Sizes S, M, L as there.

## Verdict

- **C/C++: feasible.** `clang-tools-extra/clangd` is in the pinned tag (`swift-6.4.3-RELEASE`, 30 MB of sources in `clangd/`, 50 MB in `clang-tools-extra/`) and `/clang-tools-extra/` is a permanent path of the sparse checkout (owner decision 2026-12-25). The recipe of `clang` applies unchanged. **P0 spike passed on x86-64**: `clangd --version` and an `initialize`/`shutdown` exchange run in QEMU (section 1 numbers, spike log).
- **Swift: out of reach for now.** See section 2. Use `swift-frontend -typecheck` on save (E4) and an own symbol index.
- **Baseline stays:** E4 "check on save" (`clang -fsyntax-only` / `swiftc -typecheck`, matrix 808/809, built). clangd adds as-you-type diagnostics, completion, definition and hover; it does not replace the baseline, which is the fallback when clangd is absent or the memory is not there.

## 1. clangd for C/C++

### Build

- `./build.sh --arch <arch> clangd` (x86-64 spike): `tools/llvm/build_clang.sh` with `CLANGD=1` configures `deps/llvm/llvm` with `LLVM_ENABLE_PROJECTS="clang;clang-tools-extra"`, own folder `build/<arch>/clangd-work` (so `clang-work` stays valid), target `clangd`, stripped to `build/<arch>/clangd`. Off: `CLANGD_ENABLE_REMOTE` (gRPC), `CLANGD_BUILD_XPC`, `CLANGD_MALLOC_TRIM`, `CLANGD_TIDY_CHECKS` (clang-tidy checks inside clangd; a later option, it is large).
- Extra libraries over `clang`: `clangTooling*`, `clangIndex`, `clangFormat`, `clangToolingInclusions`, `clangDependencyScanning`, `clangdSupport`, `clangDaemon`, `clangIncludeCleaner`. Same `llvm.patch` applies; two source patches were needed (spike log).
- Host tools: the same `clang-tblgen`/`llvm-tblgen` as for `clang`; no extra generator with tidy checks off.
- Fetch: `build.sh` always lists `/clang-tools-extra/` in the sparse set (about 50 MB of blobs, owner decision 2026-12-25); `LLVM_CLANGD` no longer exists.

### Size and memory

Measured (x86-64, P0 spike): `build/x86_64/clangd` is **50,633,616 B stripped (about 12,360 pages)**, half of `clang` (99,198,408 B in this tree) because clangd links no code generators. Binary plus clang headers on the disk is under 60 MB; the stick needs no resize (`TOOLS_MIB=512`). Cold build with the clang libraries rebuilt: 10 min 39 s wall on 12 cores (2,117 ninja steps; an incremental rebuild after a one-file change is seconds). AArch64 not built.

- Resident memory on the host is 300-500 MB for a small project (d3-editor); most of it is the preamble AST and the background index. On the device the spawn page limit counts every resident page, so the limit must be set explicitly (`withpages`, or a `/opt/dev/clangd` launcher as dev-ux does for clang: clang is 65,536 pages, 256 MiB). Starting point: 98,304 pages (384 MiB) for the editor's clangd, `--background-index=false`, `--pch-storage=memory`, `-j=1`. To be measured in P1 (preamble build of a project header set).
- A preamble parse of `<vector>`/`<string>` C++ costs clang 26,800-29,500 pages (L3 slice 1), so a C++ file needs about 30,000 pages for the first parse plus the PCH (in memory, tens of MiB) plus the image. Real peak is a P1 measurement.
- Time: the device parses a 40-line C++ file with the STL in 20-37 s under QEMU on a loaded host (L3). clangd's first diagnostics for a C++ file will take about that long (preamble) and later edits reparse only the main file, 1-5 s. For C files it is faster (2-5 s). On real hardware (T480) expect 5-10 times faster than QEMU TCG.

### Runtime needs against the OS

| Need | State | Action |
|---|---|---|
| Threads | `pthread_create`, mutexes, condvars work (clang `ThreadPool`, lld use them). clangd starts a worker pool (`AsyncTaskRunner`, `-j`) and a thread per request queue | none; `-j=1` limits memory |
| Pipes, stdin/stdout JSON-RPC | `pipe`, `pipe2`, `poll`, `read`/`write` exist; clangd reads stdin with `read` in its own loop (`JSONTransport`) | none expected; the editor side needs a bidirectional spawn (below) |
| Thread priority | `setpriority`, `pthread_setschedparam`, `pthread_setname_np` are not declared (grep of `src/libc/include`). LLVM's `set_thread_priority` falls back to no-ops when `HAVE_PTHREAD_SETNAME_NP` is 0 in `config/<arch>/config.h` | check config.h flags; stubs (S) if the link fails |
| File watching | clang's `DirectoryWatcher` has `linux` (inotify), `mac`, `windows`, `default` (unsupported: `createDirectoryWatcher` returns null). No `inotify` here, so the `default` implementation is used and clangd re-reads `compile_commands.json` and headers on request, not on change | none; the editor sends `didChangeWatchedFiles` after a save |
| `mmap` of files | not supported (`docs/posix.md`); `MemoryBuffer` falls back to `read`; every header is one heap copy | none; counted in memory |
| `std::filesystem` | clang already uses it only through `llvm::sys::fs`; clangd uses `llvm::sys::fs` too | none expected |
| JSON | `llvm::json` (LLVM Support, no external library) | none |
| iostream/regex/sstream | LLVM libc++ is built without localization (`std::regex`, `std::stringstream`, `std::ifstream` do not link). clangd itself needed none; one clang file did (`CrossTranslationUnit.cpp`, patched) | done in the spike |
| `rlimit`, `getrusage`, `sigaction`, `SIGPIPE` | present or stubs (zeros) | `SIGPIPE` behaviour on write to a dead editor: check in P0 |
| Temp files, cache | `/tmp` is 4 MiB; clangd's cache is `~/.cache/clangd` (background index off) | `--background-index=false`, no disk cache |
| File locks | record locks always granted (`posix.md`) | harmless with one clangd |
| Process exit | clangd's `exit` notification and `shutdown` end the process; `SIGTERM` handled by `sys::SetInterruptFunction` | editor kills with `kill` after 2 s |

What blocks it: nothing. The build needed two small source patches and no libc or kernel change; the open risk is the memory of C++ preambles (P1 measures it).

### Compile flags

clangd needs a command per file: the project's `compile_commands.json` (CMake `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`, `ninja -t compdb`) via `--compile-commands-dir`, else a `compile_flags.txt` or `.clangd` the editor writes with `-isystem /opt/include`, `-resource-dir=/opt/lib/clang/21`, the target and `-ffreestanding` as in `/opt/bin/clang.cfg`. clangd runs the clang driver in process to find system includes: it must find `/opt/bin/clang` (`argv[0]` lookup patch from L2c; clangd needs `--query-driver` off, so the flags must be explicit).

## 2. sourcekit-lsp for Swift

Not feasible on the device now, and not worth a staged plan:

- `sourcekit-lsp` is a separate Swift package (`swiftlang/sourcekit-lsp`, not in `deps/llvm`) built with SwiftPM against Foundation, Dispatch, swift-syntax, swift-tools-support-core, swift-argument-parser, swift-crypto, swift-collections and SwiftPM itself (for the build settings). The device has the Embedded and full Swift stdlib (L4) but no Foundation, no Dispatch and no SwiftPM; each is a port larger than L4 stage 1.
- It talks to `sourcekitd` through `dlopen` of `libsourcekitdInProc` or an XPC service; `dlopen` always fails here (`posix.md`). `sourcekitd` itself (swift `tools/SourceKit`, `lib/IDE`) is not in the sparse `deps/swift`; it needs the full compiler tree (L4 stage 2) plus the IDE libraries, another 40-80 MB of binary on top of `swift-frontend`'s 101 MB, and the frontend already needs 39,000-98,304 pages for a hello file.
- Cross-file features (definition, references) need an index store (`-index-store-path`, `indexstore-db`, a C++ library with LMDB) built by a full `swift build`; the on-device build produces none today.
- Cheapest useful path for Swift: (a) `swift-frontend -typecheck` on save (E4, built, diagnostics only), (b) the editor's own symbol index (a regex/lexer based ctags-style index of `func`, `struct`, `class`, `enum`, `protocol`, `extension`) for go-to-definition, (c) completion from the same index and the open buffer's words. Revisit sourcekit-lsp only after Foundation and Dispatch exist on the device (no plan for either).

## 3. Editor side

Today (E2/E4/E5, `src/user/editor/`): `ProcessRun` starts one child with a non-blocking output pipe (stdout and stderr merged), `BackgroundCommand` wraps it for the timer-driven UI thread, `Checker` runs the syntax check on save, `diagnostics.{h,cpp}` parses `file:line:col: severity: message` into `Diagnostic` for the Problems list and the gutter. The UI thread is single and timer-polled; no second thread.

### Design

- `src/user/editor/lsp/`: `json_rpc.{h,cpp}` (Content-Length framing over two non-blocking descriptors, incremental parser, no blocking read; uses `llvm`-free own JSON value type or a small `Json` in `src/user` shared code, host-tested), `lsp_client.{h,cpp}` (the state machine: Stopped, Starting, Initialising, Ready, ShuttingDown; request ids, callbacks by id, notifications), `lsp_process.{h,cpp}` (a bidirectional child: `ProcessRun` has only the output side; this adds a stdin pipe through `posix_spawn_file_actions_adddup2`, a write queue and `poll` for `POLLOUT`), `lsp_session.{h,cpp}` (per project: which server for which language, start on first open of a C/C++ file, stop on project close or after 10 minutes idle, restart on a crash up to 3 times).
- Driven from the window timer like `BackgroundCommand::Tick`: `Tick(now_ms)` reads what is there, parses whole messages, calls handlers, writes what fits. No threads in the editor.
- Text sync: `didOpen` on open, `didChange` (full-document sync first, incremental later; clangd supports both) debounced 300 ms after the last edit, `didSave` after a save, `didClose`. Documents have versions.
- Diagnostics: `textDocument/publishDiagnostics` converts to the existing `Diagnostic` list (`Severity` from the LSP severity, 0-based lines to 1-based) and replaces the entries of that file in the Problems list and the gutter; the E4 checker stays as the fallback when `Ready` is not reached, and is skipped for a file whose diagnostics came from the server within the last save.
- Completion: Ctrl+Space (and after `.`, `->`, `::` later) sends `textDocument/completion`; a popup list under the caret (toolkit list view, 12 rows, filter by typed prefix on the client, Tab or Enter inserts `insertText` or `textEdit`, Esc closes). Responses are cancelled with `$/cancelRequest` when the caret moves.
- Definition and hover: `textDocument/definition` on F12 or Cmd+click opens the file (a new tab) at the range; `textDocument/hover` on a 700 ms mouse rest or Ctrl+K I shows a tooltip with the markdown reduced to plain text and a code line.
- Settings: `lsp` in the session file (on, off), the server path (`/opt/bin/clangd`), the page limit; "Language server" chip in the status bar: Starting, Ready, Failed (click shows `Error()`).
- Memory protection: the launcher (`/opt/dev/clangd`) fixes the page limit like the other tools; when the spawn fails with `ENOMEM` the chip shows "needs N MiB" and the E4 baseline stays on.

### Stages

| Stage | Task | Size | Matrix |
|---|---|---|---|
| P0 | `clangd` builds for user space and runs: `clangd --version`, then a scripted `initialize` and `shutdown` over a pipe on the device (a small test program speaks the framing) | M | 940/941 reserved |
| P1 | Editor LSP client (`json_rpc`, `lsp_process`, `lsp_client`, `lsp_session`), host unit tests with a fake server, didOpen/didChange/didSave, diagnostics into the Problems list and gutter, status chip, setting, launcher with page limit; measure peak pages and time for a C file and a C++ file with `<vector>` | L | 942/943 |
| P2 | Completion popup, cancel, prefix filtering, UI scene tests at 100 % and 200 % | M | 944/945 |
| P3 | Go to definition (tab open at range), hover tooltip, signature help optional; `compile_commands.json` handling and the `.clangd` writer | M | 946/947 |
| P4 | Swift: own symbol index for definition and completion in the editor (no server); sourcekit-lsp only when its prerequisites exist | M (index), not planned (server) | 948/949 |

Estimates in working days of one worker lane: P0 1-2 after the spike builds, P1 4-5, P2 2-3, P3 2-3, P4 3. Matrix numbers 940-949 are proposed (up to 891 is taken in `tools/matrix.py`); check before use.

### Risks

- Memory: a C++ preamble costs 30,000 pages; with the clangd image a project needs more than 100,000 pages (390 MiB). Fine on the 2 GiB QEMU configuration and on a T480 with 8-16 GiB, tight with 1 GiB.
- Speed under QEMU TCG: first diagnostics 30-60 s for C++; usable on hardware. C is quick.
- Stdin handling: clangd reads stdin on a thread that blocks in `read`; `exit` must end it (the editor closes the pipe and kills after 2 s).
- The `ProcessRun` merge of stdout and stderr is wrong for LSP (stderr is logs): `lsp_process` keeps them apart.

### As built (P0b, 2026-12-25)

- Matrix 940/941 (`clangd`) pass on both architectures. It now also runs `clangd --check` on hello-cpp's `main.cpp` (`<iostream>`, `<string>`, `<vector>`) against `/opt/include` and `/opt/lib/clang/21`: 0 errors, about 77 s under QEMU TCG.
- clangd derives a relative `-resource-dir=lib/clang/21` from `/opt/bin/clangd`, which finds no `stdint.h`; every start passes `--resource-dir=/opt/lib/clang/21`.
- Peak (`PeakPages`/`withpages` high-water, lazy ELF loading charges pages at the fault): `--version` 1,809 / 1,793, initialize exchange 2,261 / 2,199, `--check` of hello-cpp 13,128 / 13,243 (x86-64 / AArch64). Ceiling = 13,243 + 25 % rounded up to 16384 = **32,768 pages** (`/opt/dev/clangd` in `tools/create_toolchain_disk.py`). Larger translation units or several open files may need more; measure again with `CLANGD_CHECK_PAGES=<n>`.
- Size stripped: x86-64 50,633,616 B, AArch64 46,097,312 B.
- Dropping the static analyzer (`-DCLANG_TIDY_ENABLE_STATIC_ANALYZER=OFF -DCLANG_ENABLE_STATIC_ANALYZER=OFF`) saves 16 KB of 50.6 MB (clangd's `CLANGD_TIDY_CHECKS=OFF` already leaves it out): not adopted.
- Stick: `DEV_STICK=1 CLANGD=1 tools/make_usb_stick.sh` adds `/opt/bin/clangd` (the part `USB_STICK_PART=devclangd` runs `--check` on the stick); without `CLANGD=1` the stick is unchanged and the code app keeps the check-on-save fallback.

### As built (P1, 2026-12-25)

- `src/user/editor/lsp/`: `Json`, Content-Length framing, `LspProcess` (pipes, non-blocking, `Kill()` also closes stdin so clangd ends when the `toolrun` launcher is SIGKILLed), `LspClient` (state machine, request queue, server requests answered), `LspSession` (per folder, starts `/opt/dev/clangd` or `/opt/bin/clangd` only if present, per-file flags from `compile_commands.json` in the folder or `build/`, else `/opt/bin/clang[++]` defaults; restarts up to 3 times). Unit tests `[lsp]` (20 cases).
- The code app opens, changes (300 ms debounce) and saves files through the session; `publishDiagnostics` fill the same list and gutter as the check on save. With no clangd or a failed session the old check runs.
- Matrix 942 `code_lsp` passes on both architectures (chip "Checked main.c (clangd)", error row in Problems). Completion (P2) not started.


1. Is the clangd binary on the tools disk acceptable (size above), as an optional download like the other tools, not in the default image?
2. Page ceiling for clangd (proposal 98,304 pages), like the 65,536 decision for clang.
3. Make `/clang-tools-extra/` a permanent sparse path (about 50 MB) when P0 passes?
4. Swift: accept "diagnostics on save plus own index" as the end state for now?

## Spike log

- Source: the tag already contains `clang-tools-extra/clangd` (and `include-cleaner`, `clang-tidy`); `/clang-tools-extra/` (50 MB, clangd 30 MB) is now in the permanent sparse list of `build.sh`.
- Build changes: `tools/llvm/build_clang.sh` and `cfg-clang.sh` take `CLANGD=1` (own work folder `clangd-work`, `CLANG_WORK` variable); `build.sh` action `clangd`. Two source patches in `tools/llvm/llvm.patch`: `CrossTranslationUnit.cpp` read its index with `std::ifstream` (no libc++ localization; now `MemoryBuffer` and `line_iterator`), and `ClangdToolMain.cpp` needs `extern "C" int main` (freestanding build mangles `main`). No other compile error; no libc or kernel change. `clangd` still links clang-tidy and, through it, the static analyzer libraries (compiled although `CLANG_ENABLE_STATIC_ANALYZER=OFF`); a size cut is possible with a patch to `clangd/CMakeLists.txt`, not tried.
- Matrix 940/941 (`CLANGD_TEST=ON`, `tools/smoke/cases/clangd.py`, case `clangd`): from a FEATHERTOOLS disk under `withpages 262144`, `clangd --version` prints `clangd version 21.1.6` and `clangd < req.txt` (initialize, initialized, shutdown, exit as `Content-Length` frames from a file) answers the `initialize` request with a 2,071-byte result (completion, definition, hover, formatting, code action, call hierarchy providers) and a `shutdown` reply, and exits. x86-64 passes (`CLANGD_TEST=ON ./build.sh --arch x86_64 test`); the AArch64 case is registered, not run.
- Not measured: peak pages, a `didOpen` with a real file and `publishDiagnostics`, time to first diagnostics, `SIGPIPE`, background index off flags.
