# D8: symbolised backtraces

## As built (kernel)

- `tools/embed_symbols.py` runs after the kernel link (a `POST_BUILD` step in `CMakeLists.txt`). It reads the linked `kernel.elf`, takes its function symbols (`FUNC` and `NOTYPE` in executable sections, no `$x` mapping symbols), sorts them and writes the table in place into `feather_symbol_table`, a `SymbolTableCapacity` byte array in `.rodata.symbols` that the linker already placed. No second link; the addresses cannot move.
- Table layout (`src/kernel/symbol_table.h`): header `{magic, count, base, strings_offset}`, `count` entries `{address - base, size, name_offset}` sorted by address, then NUL-terminated names. Names stay mangled. `Symbols::Lookup` checks every offset against the size, so a corrupt table gives "no symbol", not a fault.
- Limine loads the kernel at its link address (`kaslr: no` in both `limine.conf`), so no relocation is applied. A relocated kernel would subtract the load slide before the lookup.
- The kernel is built with `-fno-omit-frame-pointer` (C and C++ only). `Backtrace::WalkFrames` follows `[fp]` (saved frame pointer) and `[fp + 8]` (return address), which is the same layout on x86-64 and AArch64. It stops at 32 frames, a misaligned pointer, a pointer outside the stack window, or a chain that does not grow.
- The window is the pool stack that holds the frame pointer (guard page excluded, `Memory::KernelStackBounds`). Any other kernel stack (boot stack, double-fault stack) is limited to the page of the first frame pointer, so those traces are short.
- `Panic` prints `KERN/BACKTRACE #n <address> <name>+<offset>` after the reason, starting with `Panic` itself. A CPU exception prints the fault address first, then (AArch64) the link register, then the chain; it comes after the `KERN/EXCEPTION:` line and before the panic. Both end with `KERN/BACKTRACE end`. A second panic in the same boot prints no backtrace.
- Nothing allocates: the table is static, output goes through `Serial::Write`.
- Smoke: the `panic` and `exception` kernel test modes (matrix 1-4) call through `BacktraceTestOuter` and `BacktraceTestInner`; their cases require those names and end on the `end` line. Host tests: `tests/unit/kernel/backtrace_tests.cpp` (`[backtrace]`).

## User crashes

The kernel prints `KERN/USERFAULT` for a user process that dies on a CPU fault, with the program counter, stack pointer, fault address and up to 16 return addresses from the user frame-pointer chain, read through the user-copy path (no fault possible). User programs are built without frame pointers by default, so the chain is often one or two frames. The line also prints `image <base>`, where the program's image is loaded (random per spawn), so `symbolizer -e <program> <address minus image>` works on the device (`docs/plans/dev-ux.md`). Addresses are raw; symbolising them is a host or shell step.

Options for symbols of a user ELF, none built yet:

1. A `symbolize` user tool that reads `.symtab` from the program file (needs the unstripped ELF on the disk; the images keep it).
2. The kernel reads `.symtab` of the faulting program's ELF at crash time (a file read in the fault path: heavier and riskier than the kernel table).
3. Host side: `tools/` script reading the build's `programs/*.elf` with the printed addresses; no device cost.

Option 3 is the cheapest next step; 1 fits the on-device toolchain (L1) later.
