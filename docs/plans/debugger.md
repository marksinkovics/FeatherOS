# Debugger: `fdb` on the device

**Status:** proposal, 2026-12-25, branch `feat/debugger` (cut from `feat/on-device-dev`). D0 is built (see "As built"); D1 to D4 are planned. Sizes: S (about one session), M (two to four), L (five or more).

## Why, and what exists

`clang -g` runs on the device (`docs/plans/l2-clang.md`), the `code` editor exists (`docs/plans/d3-editor.md`), and a crash prints `KERN/USERFAULT` with raw addresses (`docs/plans/d8-backtraces.md`, "User crashes"). Nothing lets a program be stopped, inspected or stepped. Pieces to reuse:

- Job-control stop: `SetStoppedLocked`, `HoldWhileStopped` and `ReportToParentLocked` in `src/kernel/process.cpp` stop every thread of a process on its way back to user mode, and `Wait` with `WaitStopped` reports it to the parent. Every return to ring 3 or EL0 passes `DeliverSignals` in `arch/<arch>/exceptions.cpp`, which holds the saved register frame (`ExceptionContext` on x86-64).
- `CopyFromUser`/`CopyToUser` with a `ProcessRecord`: reads and writes another process's memory page by page under its memory lock, faulting in lazy ELF pages (`Memory::UserCopy`).
- `Security::MaySignal` style pure rules in `src/kernel/security/`, host-tested.
- Symbol side: `symbolizer`, `nm`, `readelf` and the rest of the binary tools run on the device (`docs/plans/dev-ux.md`). The pinned LLVM in `deps/llvm` has `llvm/lib/DebugInfo/{DWARF,Symbolize}` and `llvm/include/llvm/DebugInfo`, already built for user space by `tools/llvm/build_tools.sh`. It has **no `lldb/` directory** (only `clang`, `lld`, `llvm`, runtimes, `libc`, `third-party`).

## Options

| | Own `fdb` over a new trace syscall | Port lldb | gdbserver-style remote |
| --- | --- | --- | --- |
| Kernel | one syscall, about 600 lines both arches | the same syscall, plus what a `Process` plugin needs (`waitpid`-like events for every thread, thread lists, `/proc` maps, signals) | the same syscall |
| User space | `fdb`, C++, about 4-6 kLOC with LLVM DebugInfo linked in | lldb is about 1.5 M lines, needs a new 150 MB source pin, Python or no scripting, libedit/ncurses terminal code, `std::filesystem`, `<thread>`, `mmap`, sockets, plugin dlopen (no `dlopen` here), and a FeatherOS `Host`/`Process` plugin | `fdbserver` (small) plus a gdb remote protocol; the client is gdb or lldb on a host |
| Host debugging (QEMU) | none, on-device only | on-device only | works from the host over the existing hostfwd network: the one real gain |
| Risk | low: we own both ends | very high: size, build time (a link of lldb exceeds the limits measured for `ld.lld`, `docs/plans/l1-lld.md`), libc gaps | medium: protocol work, and still needs the same kernel pieces |
| Size | M (kernel D0, D1) + M (D2) + L (D3) + M (D4) | XL, with an unknown tail | M on top of `fdb`'s core |

**Recommendation: own `fdb`, a gdb-like CLI, over a new `Trace` syscall.** It uses what the device has (job-control stop, user copy, LLVM's DWARF library), keeps the kernel part small enough to review line by line, and gives the editor (D4) a simple library: a `src/user/debug/` core (`Tracee`, breakpoints, symbols) that both the CLI and the editor link. A gdb-protocol server is a possible later step on top of that core (host `lldb`/`gdb` against the QEMU guest); it is not planned now. lldb is rejected: it needs a source pin that is not in `deps/`, far more libc and C++ support than the device has, and its link would be the largest on the device.

## Kernel ABI

One syscall, `Trace = 98`: `(request, process_id, TraceBlock*) -> value`, `SyscallNumber::Trace`, `LastSyscallNumber` moves to it. The rights table (`kernel/security/rights.cpp`) declares it `Handler`: the rule is `Security::MayTrace` plus state checks inside the handler. The block is read and written with `CopyFromUser`/`CopyToUser`:

```
struct TraceBlock { uint64_t address; uint64_t buffer; uint64_t length; uint64_t value; uint32_t thread; uint32_t reserved; };
```

| Request | Stage | Meaning |
| --- | --- | --- |
| `TraceAttach` | D0 | Stop a running child (a stop like `SIGSTOP`, restarting an interrupted blocking call); it becomes traced. Reported to the parent by `Wait` with `WaitStopped`, `status` = the stop signal |
| `TraceDetach` | D0 | The child is untraced and continues |
| `TraceContinue` | D0 | `value` is a signal to deliver (0 none); the stopped child runs |
| `TraceStep` | D1 | Continue, stop again after one instruction |
| `TraceGetRegisters` / `TraceSetRegisters` | D0 | `buffer` points at `TraceRegisters` (below); `thread` 0 = main thread |
| `TraceReadMemory` / `TraceWriteMemory` | D0 | `address`, `buffer`, `length` (at most 4096). Write respects page protections in D0; D1 adds `TraceForce` in `value` to write read-only text for breakpoints (the page must be private to the tracee: lazy ELF pages are copied on first touch, to be confirmed in D1) |
| `TraceThreads` | D1 | `buffer` receives up to `length` thread IDs, returns the count |

A child may also start traced: `SpawnTraced = 1 << 8` in the flags of `Spawn` and `SpawnWith`. It stops before its first instruction and the parent's `Wait(WaitStopped)` reports it. Registers are unavailable (`SyscallErrorBusy`) until the first trap or step, because no frame exists yet; memory is. This is how `fdb prog` starts without a race, as `PTRACE_TRACEME` does.

`TraceRegisters` is `uint64_t values[34]` on both architectures with per-architecture indices: x86-64 uses 18 (rax, rbx, rcx, rdx, rsi, rdi, rbp, rsp, r8-r15, rip, rflags); AArch64 uses 34 (x0-x30, sp, pc, pstate). Set sanitises like `ReturnFromSignal` does: rip/pc and sp below `UserAddressLimit`, only the user flag bits (`UserFlags`, no TF/IF/IOPL on x86-64; the user NZCV bits and nothing else of `pstate` on AArch64). Floating-point registers: a later `TraceGetFpRegisters` (D3, for variable display).

**Stop notification:** the existing report. A trace stop sets `stopped`, `stop_signal` (`SIGTRAP`, new number 5, for traps and steps; the stop signal for an attach) and reports `Stopped` to the parent. The tracer is always the parent, so no new wait path exists. A traced process's `SIGCONT` does not resume it (only `TraceContinue`/`TraceDetach`, or `SIGKILL`). Exit and death reach the tracer through the normal `Wait`. A tracer that exits kills its traced children, as for every child.

**Traps (D1):**
- x86-64: `int3` needs IDT vector 3 at DPL 3 (`0xEE`, now `0x8E`: `int3` is `#GP` today). Single step sets TF in the saved flags; `#DB` (vector 1) from ring 3 of a traced process becomes a trace stop and clears TF. A signal handler frame already clears TF (`EnterHandler`).
- AArch64: `BRK` (EC 0x3C) from EL0 becomes a trace stop; `pc` stays at the `BRK`, the tracer advances it. Single step needs `MDSCR_EL1.SS` and `SPSR_EL1.SS`; `MDSCR_EL1` is per CPU, so it is written on every return to EL0 from the one `DeliverSignals` path (SS only for the stepping thread; otherwise a step-enabled CPU would trap the next task, whose `SPSR.SS` is 0). Software-step exceptions (EC 0x32) from EL0 become a trace stop. Debug exceptions from EL0 are not masked by `PSTATE.D` while the target is EL1.
- Neither architecture changes behaviour for a process with no tracer: the exception ends it as today.

**Threads:** a trace stop stops the whole process; each thread holds when it next returns to user mode (one tick at most on another CPU). The register request for a thread whose frame is not published yet waits for it (bounded, then `SyscallErrorTimedOut`). `HoldWhileStopped` publishes the frame under `process_lock` and clears it under the same lock, so a request never reads a frame that has gone.

## Rights and who may trace whom

No new right bit in D0: `RightCount` is a documented 14 and a new bit touches the credential, derive and table tests for no gain, since the rule below is stricter than `RightSignal`. A narrow `RightTrace` can be added later if the owner wants sandboxed apps unable to debug their own children (the child's right set can already be restricted with `Restrict`).

`Security::MayTrace` (pure, `src/kernel/security/trace_rule.*`, host-tested), all of:

1. The tracee is a **direct child** of the caller, and not the caller. This also excludes the compositor, init, the shell's parent and every process the caller did not start. Attaching to an arbitrary pid (`gdb -p`) is out of scope: it would need a tracer wait path beside `Wait`.
2. The tracee's real, effective and saved uid equal the caller's effective uid. A set-uid child (real differs from effective) is refused, so a user cannot use a root-owned set-uid program through its memory. A caller that is not uid 0 never traces uid 0.
3. The tracee's rights are a subset of the caller's.
4. Not already traced (`SyscallErrorBusy`), and the caller is not itself in a trace stop.

Root debugging its own uid 0 children is allowed (on this system the smoke sessions run as root). "No root" in the task is read as no elevation, not as no uid 0; to confirm with the owner. Errors: `SyscallErrorNotChild` (rule 1), `SyscallErrorNotPermitted` (2, 3), `SyscallErrorBusy`, `SyscallErrorInvalidArgument` (request, length), `SyscallErrorBadAddress` (the caller's or the tracee's memory), `SyscallErrorWouldBlock` (the tracee is not stopped).

## Symbol side

- D2: `fdb` reads the ELF `.symtab` of the program (the images keep it) with `symbolizer`'s ELF support, the tracee's image base (the `image <base>` of `KERN/USERFAULT`; from a new `/proc/<pid>` field or a Trace request, decided in D2). Function names, `break main`, `bt` through frame pointers (`-fno-omit-frame-pointer`, as the D8 walk), `x/` memory, `info registers`, `disas` through `llvm-objdump`.
- D3: DWARF from `clang -g`: line tables (`break file.cpp:12`, `list`), locals and parameters (location lists, `DW_OP_fbreg`), types for `print`. Use LLVM's `DWARFContext` and `LLVMSymbolizer` from the pinned tree; link size and the lazy-ELF page cost of reading `.debug_*` are the risks (a `-g` binary of a few MB; measure with the `ld.lld` link limits). `.eh_frame_hdr` is not emitted yet (`docs/plans/on-device-dev.md`, open list), so unwinding stays frame-pointer based until it is.
- Source of line/column for the editor comes from the same library.

## Stages

| Stage | What | Size |
| --- | --- | --- |
| D0 | `Trace` syscall on both arches: attach, detach, continue, registers, memory, `SpawnTraced`; `MayTrace`; unit tests; user test program `tracetest`; smoke case | M |
| D1 | `int3`/`BRK` stop, single step (TF; `MDSCR_EL1.SS`), `TraceForce` text write, `TraceThreads`, `SIGTRAP`; tests: breakpoint hit, step count, text restore | M |
| D2 | `fdb` CLI: run, break, continue, step, bt, regs, x, symbols from `.symtab`; tests on the device with a tiny C program | M |
| D3 | DWARF lines, locals, types, `print`, `finish`/`next` with line steps | L |
| D4 | `code` editor: breakpoint gutter, Debug button, a debug pane over the shared debug core | M |

Order: D0, D1, D2, then D3 and D4 in either order. `fdb` and the editor share the core library from D2 on.

## Risks

- Register frame lifetime across `HoldWhileStopped` (published and cleared under `process_lock`); the first review item.
- AArch64 step state (`MDSCR_EL1` per CPU against the shared return path); QEMU TCG implements software step, real hardware may differ (not tested).
- A tracee that dies while the tracer reads its memory: `CopyToUser`'s lock rules already cover the address space, and the record is pinned by `ProcessPin`.
- Lazy ELF pages: a read faults the page in as the owner would; a text write in D1 must not reach a page cache or file frame shared with another process (verify before D1 ships).
- Security: tracing is arbitrary code execution inside the tracee. The rule limits it to children with the caller's own uid and a rights subset, so it adds no authority; `Restrict`ed callers still cannot grow rights through a child.

## Types

Probe of custom and library types (host cross toolchain, g++ and Swift 6.4.2 DWARF; not run on the device).

Before: inheritance ignored (base members missing); multi-dimensional arrays not indexable or expandable; pointers to members "<unknown type>"; signed bit-fields unsigned; rvalue references printed as `&`; vector, unique_ptr, shared_ptr, optional, map showed raw members; every Swift struct printed `{}` and Double/Bool printed empty (no `DW_AT_byte_size`).

After (`src/user/debug/value_formatters.cpp`, table keyed on the type's base name, caps: 1<<20 elements, 256 walked tree or hash nodes, 128 tree climb steps, 12 preview elements; a garbage image gives `<invalid>`):

- C++ custom: base classes (`<Base> = {...}`), unions, anonymous members, bit-fields (sign-extended), enum class, rvalue references, multi-dimensional arrays, void* and function pointers; pointer to member "unsupported: pointer to member".
- libcxx: vector (`size=N {..}`), unique_ptr, shared_ptr and weak_ptr (`use_count`), optional, map/set, unordered_*; std::string from the `feat/editor-ux4` formatter.
- Swift: Int/UInt/Float/Double/Bool, String (small and large; foreign "unsupported"), Array (count and element rows), Optional (tag byte, or zero word for Array/class; String? nil as object word 0 is unverified), Dictionary/Set as `count=N` only.

Swift DWARF has no member DIEs for structs, classes or enums (only mangled names and sizes), so custom Swift types, payload enums (no variant part), tuples, closures and existentials show "unsupported: <kind>". Real fields need `swift5_fieldmd` reflection plus a demangler.

Probe on the device (cases 918 and 917): `d` (struct with base class), `nums` (vector<int>), `owner` (unique_ptr), `maybe` (optional) and the `words` rows show as in the table above; Swift `name` (small String), `probeText` (large String), `probeNumbers` (Array) and `probeMaybe` (Optional) show their values.

Swift fields, as built (`src/user/debug/swift_reflection.cpp`). `DwarfInfo::Load` records the allocated sections and the `swift5_fieldmd` range; `DwarfInfo::Type` calls `SwiftReflection::Complete` after parsing a Swift struct type with no members, and `FillObject` for a class's object layout. The FieldDescriptors are indexed once, lazily, by the type's core name (the linkage name without `$s` and `D`); a descriptor's own name is rebuilt from its context chain (symbolic references of kind 1 direct, kind 2 through a pointer slot). A small demangler decodes field types: Int/UInt families, `Sd`, `Sf`, `Sb`, `SS`, `Sa`/`SD`/`Sh` of those, `Sg` Optional, raw pointers, labelled tuples, and nominal types by symbolic reference. Fields are laid out sequentially with natural alignment and the total must equal the DWARF size, else `unsupported: layout`. A class stays a pointer; its object (fields after the 16-byte header, superclass first) is a lazily filled struct, so rows expand on demand and cycles cannot loop, and `box.value` works. No-payload enums show the case name; a single-payload enum is read with an extra tag byte, or with extra inhabitants for class/Array/Dictionary/Set/Bool payloads. Caps: 4096 synthetic types, 256 fields, 65536 descriptors, 64 KB objects, 512-byte mangled names; corrupt metadata gives `<invalid>` or `unsupported: ...`, covered by a byte-flip test. Gaps: generic user types, multi-payload and indirect enums, other extra-inhabitant payloads, closures, existentials, weak and Foundation field types print `unsupported: <mangled>` or `unsupported: enum payload`; classes show no inline field preview; the kind-2 slot needs a static (non-relocated) image; class layout is unchecked on the device.

Gaps: std::tuple, list, deque, string_view, span, variant, vector<bool>; Swift Dictionary entries; aarch64 and device runs.

## As built

D0, 2026-12-25: syscall 98 `Trace` (attach, detach, continue, get and set registers, read and write memory) and `SpawnTraced` (flag 1<<8 of `Spawn` and `SpawnWith`) on both architectures. A trace stop is the job-control stop, reported through `Wait(WaitStopped)` with `SignalTrap` (5) at a traced spawn and `SignalStop` after an attach; a traced child's SIGCONT does not resume it. No new right bit: `Security::MayTrace` (`src/kernel/security/trace_rule.cpp`) allows a direct child only, never init, with all three uids equal to the caller's effective uid and rights a subset of the caller's. Registers are valid only while the thread holds in `HoldWhileStopped` on its way back to user mode (`UserExecutionContext::trace_frame`); a request in between polls up to one second (`SyscallErrorTimedOut`), and a traced child before its first instruction is `SyscallErrorBusy`. A tracer that moves the pc cancels the restart of an interrupted syscall. Memory goes through `CopyToUser`/`CopyFromUser`, so writes respect page protections (text writes need `TraceForce`, below). Tests: `[trace]` unit tests, `tracetest` (matrix 892/893, `TRACE_TEST=ON`).

D1 and D2, 2026-12-25: `Trace` gained `Step` (8), `ImageBase` (9) and `TraceForce` (the `value` of `WriteMemory`: writes read-only pages through a resolver that ignores page writability; program pages are private frames). x86-64: vector 3 gate at DPL 3, TF set through `Arch::Trace::SetStep`, vectors 1 and 3 from ring 3 of a traced process call `Process::TraceTrap` (stop with `SignalTrap`), TF is cleared and rip rewound by 1 after `int3`. AArch64: EC 0x3C (BRK) and EC 0x32 (software step) go through the same hook; `MDSCR_EL1.SS` is per CPU, so `DeliverSignals` rewrites it on every EL0 return, and a stale step exception of a thread that is not stepping clears it and retries. An untraced trap is still a fault. `fdb` (`src/user/fdb.cpp`; logic in `src/user/debug/`: `Debugger` over a `Tracee` interface, `SystemTracee` over the syscall, `SymbolTable` for `.symtab`): `fdb <program> [args]`; commands run, break <symbol|addr>, delete, continue, step/stepi, finish, bt, regs, x/<n><b|h|w|g><x|d|u>, info breakpoints, help, quit. Symbol breakpoints are link-time offsets plus the image base; a typed number is a runtime address. A trap fdb did not set is skipped on resuming. `bt` walks frame pointers (x86-64 handles the push/mov prologue, AArch64 leaf functions and entry via x30, and the instruction after a pre-index `stp x29, x30`; build targets with `-fno-omit-frame-pointer`). `fdb` is in the initramfs `/bin`; the dev stick gets a stripped `/opt/bin/fdb` and `/opt/bin/fdbtarget` (symbols kept; the initramfs one keeps them too). Not built: `TraceThreads`. Tests: `[debugger]` unit tests (fake tracee), `tracetest` breakpoint and step cases, matrix 896/897 (`FDB_TEST=ON`, `tools/smoke/cases/fdb.py`).

D3, 2026-12-25: DWARF in fdb, user space only. An own reader instead of LLVM's `DebugInfo/DWARF` (a few thousand lines, no link cost, host-testable): `src/user/debug/dwarf.{h,cpp}` reads the ELF's `.debug_line` (v2-5), `.debug_info`/`.debug_abbrev` (v2-5, including clang's `strx`/`addrx` forms through `.debug_str_offsets` and `.debug_addr`), `.debug_str`, `.debug_line_str` and the CFA rules of `.eh_frame`; `expression.{h,cpp}` evaluates DWARF locations (`DW_OP_addr`, `fbreg`, `breg*`, `reg*`, `call_frame_cfa` and the stack ops) and the `print` expression language (variables, `*p`, `&x`, `a[i]`, `s.f`, `p->f`, integer, char and float arithmetic, `$reg`, casts are not supported). GCC (the cross compiler) and clang both emit DWARF 5 with `DW_OP_call_frame_cfa` frame bases; the CFA is `reg+offset` from `.eh_frame` or `.debug_frame` (GCC emits the latter for C++ without unwind tables), so AArch64 (where it is not `x29+16`) works. Not supported: location lists (`-O0` has none), `.debug_rnglists`-only functions, split DWARF, compressed sections, `.eh_frame` rules beyond register+offset CFA, function calls in expressions. `Debugger` gained `SetDebugInfo`/`SetSourceReader` (`src/user/debug/debugger_source.cpp`): `break file:line` (a function's first line goes past the prologue; `break <function>` stays at the symbol address), `list [N|file:N|function]`, `info line [spec]`, `info locals`, `info args` (frame 0 only), `print[/x|/d] <expr>` with `$N` numbering, `next` (steps by instruction within the line, breaks on the return address of a call, stops at a new line or in the caller), `directory <dir>`, `file:line` in stops, `bt`, `finish`. `finish` does not print the return value. Source lookup: the DWARF path, each `directory` plus the base name, then the base name in the current directory. fdb keeps the whole target file in memory while loading and then the parsed tables only; a `-g` program of a few MB loads in seconds on the device (not measured). Tests: fixtures `tests/unit/user/dwarf/` (GCC and Apple clang DWARF 5 for x86-64 and AArch64; `build_fixtures.sh`), `[dwarf]` and `[debugger]` unit tests, matrix 898/899 (`FDB_SOURCE_TEST=ON`, `tools/smoke/cases/fdbsource.py`; `fdbtarget` is built `-g -O0` in every build type and its source is in `/system`).

D5, 2026-12-28: threads and non-child attach. `Trace` gained `Threads` (10: `buffer` receives up to `length` uint32 thread IDs, 1 is the main thread, returns the count) and `Status` (11: returns `TraceRunning`/`TraceStopped`/`TraceGone`, `value` = stop signal or exit status, `thread` = thread of the last trap, for a tracer that is not the parent and so gets no `Wait` report). `Continue` and `Step` take `address = TraceOnlyThread` (1): only the thread in `thread` runs and the others stay held (scheduler locking; a stepped thread that waits for a held one does not return). Without it a resume is all-stop. `Security::MayTrace` now allows a process that is not a child when the same uid/rights rules hold and the caller has `RightSignal` and the target is not an ancestor of the caller (init and the caller itself stay `SyscallErrorNotChild`); the stop of a traced non-child is not reported to its parent (`ReportToParentLocked`), and a tracer that exits detaches and resumes such tracees (`RunProcess`). A pid that does not exist is still `SyscallErrorNotChild`. No new right bit: `RightSignal` already gates acting on processes the caller did not start, and the uid and subset rules make it stricter than a kill. Question for the owner: a dedicated `RightTrace` would let a sandbox keep `RightSignal` but not debugging; not added. fdb: `fdb -p <pid> <program>` (the program only supplies symbols), `attach <pid>`, `detach`, `info threads`, `thread <n>`; a stop selects the trapping thread; `quit` detaches an attached process (breakpoints removed first). Breakpoint step-over lets other threads run (a race on a hit in another thread) unless a thread was chosen with `thread`. AArch64: fdb matrix 897/899 already covered stepping, breakpoints (`brk`), `next`, `finish`, registers; the new cases 930/931 (`FDB_ATTACH_TEST`, `tools/smoke/cases/fdbattach.py`) and the `tracetest` thread, non-child and tracer-exit checks run on both architectures. Tests: `[trace]` rule tests, `[debugger]` attach test (fake tracee), `tracetest` (892/893), 930/931.
D4 watch lane, 2026-12-28 (x86-64 run; AArch64 only built): the Debug tab gained a Watch column, expansion, hover values, go to definition and pending breakpoints. Watches: `DebugSession::AddWatch/RemoveWatch/SetWatches`, evaluated by the worker with `Debugger::EvaluateExpression` at each stop and frame selection, persisted one expression a line in `.code/watches` (`ParseWatches`, at most 64, 400 characters each). Expansion: `src/user/debug/debugger_values.cpp` builds child expressions (`(e).m`, `(e)->m`, `(e)[i]`, `*(e)`) and `src/user/editor/value_tree.{h,cpp}` holds the lazy rows; caps: 32 children a page ("... N more" row), depth 6, 400 rows, values clipped at 240 characters, no multi-dimensional arrays, no char pointers or void and function pointers. Changed values are marked (warn tone) against the previous stop's baseline, kept across Running refreshes. A new `m_backend_lock` serialises worker and editor-thread use of the backend; the editor thread try-locks for 50 ms and gives up while the program runs. Hover and go to definition: `DW_AT_decl_file/line` for variables and globals, the line table for functions; `CodeView::SetOnWordHover/SetOnWordClick` (ctrl or cmd click), tooltip only while Stopped. Breakpoints toggled while running were already queued; they now show hollow in the gutter until applied (`DebugSession::Pending`) and a "N breakpoint change(s) pending" note. Matrix 918 covers watches, expansion and the changed value; hover, ctrl-click and the running toggle are unit-tested only (the uitest has no hover verb and the program is too short to toggle while running). Gaps: go to definition has no types or members; a hover tooltip is not retargeted while the pointer stays on one word; the changed mark is skipped for frames other than 0.

## Stage status

- D0: built (above).
- D1: built (above). It needed the vector 3 gate at DPL 3 (0xEE; it is 0x8E now, so `int3` from user is `#GP`), TF in the `UserFlags` mask (0x0CD5 excludes it) and a debug-exception path that stops with `SignalTrap`. AArch64 needs BRK (EC 0x3C) and software step (EC 0x32) with `MDSCR_EL1.SS` written on every return to EL0 and `SPSR.SS`. Text writes through `WriteMemory` need a rule for read-only pages.
- D2: built (above): the `fdb` CLI with symbols from the ELF symbol tables, as `backtrace` reads them.
- D3: built (below), with an own DWARF reader instead of LLVM's.
- D4, not started: editor integration, a breakpoint gutter and a Debug button.
