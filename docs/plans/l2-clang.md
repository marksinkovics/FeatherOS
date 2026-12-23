# L2: `clang -c` of C on the device

**Status:** plan, 2026-12-22. Inputs: `docs/plans/l1-lld.md` (the recipe and its run notes), `docs/plans/on-device-dev.md` (L2 row). Sizes S, M, L as there.

## Decisions

- Same recipe as `ld.lld`: `deps/llvm` (Swift's LLVM fork, pinned), `tools/llvm/llvm.patch`, the LLVM libc++ runtime, our libc, the pinned clang-21 on the host as the cross compiler. The sparse checkout gains `/clang/`.
- C only: no ARCMT, static analyzer, ObjC rewriter, plugins, HLSL, CIR. X86 and AArch64 targets stay (a device compiles for its own architecture, but the code generators are shared with the hosts' libraries and the cross check is cheap).
- The driver runs `cc1` in process (no `fork` of itself); `-cc1` is also available to bypass the driver.
- The tool lives on the `FEATHERTOOLS` volume (`/opt/bin`), not in the default image.

## Scope

- `clang -c a.c -o a.o` with `-O0`, `-ffreestanding`, `-nostdinc` and explicit `-isystem` for our libc headers (on the disk), both architectures, in QEMU. The object links with the on-device `ld.lld` (L1) and runs.
- Out of scope: C++ (L3), `-O2` and above as a goal (measured, not required), LTO, sanitizers, modules, PCH, the integrated assembler for inline asm beyond what the code generators already carry, `clang` as a linker driver (L3).
- Success: `clang --version` runs (L2b); `clang -c` of a one-function file produces an object (L2c); a hello program compiles, links and runs on the device (L2d).

## Tasks

| ID | Task | Size | Depends |
|---|---|---|---|
| L2a | `./build.sh --arch <arch> clang` (`tools/llvm/build_clang.sh`, `cfg-clang.sh`): C-only clang, stripped to `build/<arch>/clang`; host `clang-tblgen`; record sizes and unresolved symbols; patch what the build needs | M | L1 |
| L2b | `clang --version` from the toolchain disk under `withpages`; matrix 612/613 (`CLANG_TEST=ON`, `BuildLlvmTools` builds it); libc and kernel gaps found go to R4 or a small fix | S | L2a |
| L2c | `clang -cc1`/driver `-c -O0 -ffreestanding` of one function; peak pages and time (bisect `withpages`); fix the first-run findings (temp files, `getrusage`, `wait4`, `fork`/`exec` paths, `realpath`, `getcwd`) | M | L2b, R4 libc gaps merged |
| L2d | Headers on the disk (`/opt/include`: our libc, clang's resource headers `stddef.h`, `stdint.h`, `stdarg.h`); compile, link with `ld.lld`, run; matrix cases both architectures | M | L2c |
| L2e | `-O1`/`-O2`, larger inputs (the `libctest` C part), peak memory and time numbers; limits in `docs/limits.md`; docs (`docs/development/`, handover) | M | L2d |

## Memory and size budget

- Clang plus its code generators is larger than lld: expect 90-130 MB stripped (not measured until L2a). The default 16,384-page limit (64 MiB) cannot hold the image; the per-spawn limit of 262144 pages (1 GiB) from L1 is required, and the image may need most of 25,000-35,000 pages before the first allocation.
- Parsing and codegen of a one-function file adds tens of MiB; a big translation unit at `-O0` a few hundred MiB. Real figures come from L2c and L2e.
- Inputs are read whole (no file `mmap`, R2): every header costs one heap copy. `/tmp` is 4 MiB; work in `/opt/work`.

## Risks

- Size and page-in time: a cold first run reads the whole binary from the ext volume (L1: 0.3 s/MB cold); the smoke limit is 300 s.
- Clang's driver wants `fork`/`exec`, `getrusage`, `wait4`, `sigaltstack`, `F_SETLK`, `gethostname`, `readv`/`writev` (R4 lane, `feat/r4-libc`); the cc1 in-process path avoids `exec` but not the rest.
- `Process::FindInEnvPath`, `realpath`, `getcwd` and resource-dir lookup use the executable path: `/proc/self/exe` or `argv[0]` must resolve; the resource dir has to be given with `-resource-dir` if not.
- Threads: clang itself starts none for one TU, but LLVM's `ThreadPool` and the crash recovery context may; `LLVM_ENABLE_CRASH_OVERRIDES=OFF` already.
- Host build of `clang-tblgen` needs the full clang source tree in `deps/llvm`, so the first fetch is larger (the sparse list grows by `/clang/`, about 150 MB of blobs).
- Version bumps: `llvm.patch` conflicts in `llvm/lib/Support/Unix/*.inc` (as in L1); new clang patches stay small.

## Tests

- Matrix: `clang` (612/613, `CLANG_TEST=ON`): `--version` first; later a compile, link and run. Unit tests for each libc addition (R4 lane).
- Cadence per CLAUDE.md: the affected case while working; the full matrix at the end of L2.

## Run notes

- L2a (2026-12-22): `./build.sh --arch <arch> clang` (`build_clang.sh`, `cfg-clang.sh`; work dir `build/<arch>/clang-work`, host `clang-tblgen` in `build/clang-host`) builds a C-only clang, stripped: 93,242,752 B x86-64, 85,578,656 B aarch64 (about 22,800 and 20,900 pages). Cold build about 6-10 min on 12 cores. `llvm.patch` grew by: `PPMacroExpansion.cpp` (`__TIMESTAMP__` without `std::put_time`), the ThreadSafety headers (`llvm::raw_ostream` instead of `std::ostream`; libc++ has no localization), `HLSL.cpp` (no `std::regex`), `DylibReader.cpp` (no `std::stringstream`), `LayoutOverrideSource.cpp` and `CompilerInvocation.cpp` (no `std::ifstream`), and a stub for the CAS depscan daemon (`cc1depscan_stub.cpp`; needs sockets and `flock`). One libc gap: `lround`, `llround` (added to `math.cpp`).
- L2b/L2c (2026-12-22): matrix 612/613 (`CLANG_TEST=ON`): `clang --version` and `clang -c -O0 -ffreestanding -nostdinc -target <triple> t.c` (one `int add(int, int)`) run under `withpages` on both architectures with no further libc or kernel change; the driver runs `cc1` in process. The object is written (792 B x86-64). Wall time: `--version` 13-25 s cold (loaded host, image read from the ext volume), the compile 0.5-3 s warm. Both still pass with the limit at 23,500 pages (the image alone is about 22,800), so the peak above the image is under about 700 pages for one function; larger inputs are L2e's. `InstalledDir` is empty (no `/proc/self/exe`); the resource dir is not needed for `-nostdinc`.
- L2c/L2d/L2e (2026-12-22): matrix 614/615 (`CLANG_LINK_TEST=ON`, case `clang_link`): `clang @c.rsp` compiles a C file that includes `<stdint.h>`, `<stddef.h>` and `<stdio.h>` (`-isystem /opt/include`, no `-nostdinc`), `ld.lld @/opt/lib/link.rsp` links it with `crt0.o` and `libfeatheros_c.a`, the program prints; both architectures. The disk carries the SDK's `include/c` (`/opt/include`), `libfeatheros_c.a`, `crt0.o`, `linker.ld` (`/opt/lib`) and the freestanding resource headers (`/opt/lib/clang/21/include`, a whitelist of clang's `lib/Headers`) through `create_toolchain_disk.py --sdk-dir/--clang-headers` (`make_usb_stick.sh` passes them when built). `InstalledDir` fixed: `driver.cpp` finds the binary through `argv[0]` and `PATH` (patch), so the resource dir is `/opt/lib/clang/21` and `/opt/bin/clang.cfg` (target, `-mno-red-zone`, ...) is read. Numbers (x86-64, loaded host): compile 2.2-7 s (4.8 s first run), link 4-18 s, `-O2` of the same file 10 s; the compile fails with `out of memory` at 23,400 pages and passes at 23,600 (the image is about 22,800, so about 700 pages above it). No libc or kernel change was needed.
- L2 follow-ups (2026-12-22): `clang_link` limits bisected with `CLANG_COMPILE_PAGES`/`CLANG_LINK_PAGES` (comma lists sweep several limits in one boot): lowest passing compile 23,750 x86-64 / 22,000 AArch64, link 15,500 / 14,500 (a 250-page step lower fails; the case uses these plus 5 %: 25,000/23,100 and 16,300/15,250). Matrix 650/651 `clang_big` (`CLANG_BIG_TEST=ON`): 2000 generated functions, compile 45 s x86-64 / 75 s AArch64, link 6 s / 20 s, peak between 25,000 and 28,000 pages; the program prints the host-computed sum. Matrix 652 (`USB_STICK_PART=clang`, x86-64 UEFI): the stick built with `TOOLS_MIB=512` and `LLVM_TOOLS_DIR` carries clang, `ld.lld`, the SDK and headers; `clang --version`, compile, link and run from it pass. The shell strips quotes, so the stick case spells its string as character codes. The stick sizing needed no change.
