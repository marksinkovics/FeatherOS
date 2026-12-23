# L3, first slice: `clang` compiles C++ against our libcxx

**Status:** slice 1 built and measured 2026-12-22 (branch `feat/l3-clangxx`); slice 2 (`clang++`, optimisation levels, a real program) 2026-12-23. Parent: `docs/plans/on-device-dev.md` (L3), `docs/plans/l2-clang.md`.

## Built

- The L2 binary already carries the C++ front end; no rebuild option changed and `llvm.patch` is unchanged.
- `create_toolchain_disk.py --sdk-dir` now also copies the SDK's `include/c++` (our `src/libcxx/include`) to `/opt/include/c++` and `libfeatheros_cxx.a` to `/opt/lib`.
- Matrix 616/617 (`CLANGXX_TEST=ON`, case `clangxx`, both architectures): `clang @c.rsp` compiles a file with a class, `std::vector`, `std::string` and a lambda (`-x c++ -std=c++20 -O0 -fno-builtin -fno-exceptions -fno-rtti`; `clang.cfg` adds the target, `-nostdinc++ -isystem /opt/include/c++`), `ld.lld` links `crt0.o hello.o libfeatheros_cxx.a libfeatheros_c.a`, the program prints. Passed on x86-64 and AArch64 on the first run with our headers.
- The case reads `CLANGXX_PAGES`, `CLANGXX_LINK_PAGES` and `CLANGXX_SOURCE` for measuring; the matrix sets none.

## Findings

- `-ffreestanding` must not be used for C++: clang then treats `main` as an ordinary function and mangles it (`_Z4mainv`), and `crt0.o` fails to link. `-fno-builtin` gives the same code without that.
- No libc, libcxx or kernel gap showed up for this file or for the larger one below. No change to `docs/posix.md`.
- `withpages` prints the time but not the peak; the figures below are bisected limits.
- Slice 1 used `clang -x c++`; slice 2 uses `clang++` (see below).

## Numbers (x86-64, host loaded by other builds, so times vary 2-3x)

Image: `clang` 93,242,752 B (about 22,800 pages), `ld.lld` 55,850,264 B (about 13,650 pages).

| Step | Fails at | Passes at | Above the image | Time |
|---|---|---|---|---|
| `clang --version` | | 23,500 | | 4-15 s |
| compile, small file (`<vector>`, `<string>`, lambda) | 26,000 | 26,800 | about 3,500-4,000 pages (15 MiB) | 10-40 s |
| compile, larger file (`<map>`, `<set>`, `<unordered_map>`, `<algorithm>`, `<functional>`, `<memory>`, `<optional>`, templates, 20 lines of use) | 28,000 | 29,500 | about 5,500-6,500 pages (24 MiB) | 25-55 s |
| link of the small file (`ld.lld`, `libfeatheros_cxx.a`, `libfeatheros_c.a`) | 15,500 | 16,200 | about 2,000-2,500 pages | 8-25 s |

The larger file compiled, linked and ran (`big 570 7 20 owned 57`) with the 262,144-page limit, well under 1 GiB. Not measured: AArch64 numbers, `-O1`/`-O2` for C++, files over 100 lines, templates beyond the standard containers.

## Memory ceiling (owner decided 2026-12-22)

- Keep the per-spawn limit at 262,144 pages (1 GiB); the real need is far below it.
- Run `clang` under 65,536 pages (256 MiB) and `ld.lld` under 32,768 pages (128 MiB). The owner approved 49,152 for clang and allowed going higher; it is 65,536 because of the host comparison below.
- Host comparison, the larger file (`<map>`, `<set>`, `<unordered_map>`, ...) with Homebrew clang 23 on macOS, peak resident set: `-O0` compile 123 MiB, `-O2` compile 142 MiB, link 43 MiB, `--version` 31 MiB. The device peak for the same compile at `-O0` is 29,500 pages (115 MiB), so the device and the Mac agree, and `-O2` adds about 15%. 49,152 pages (192 MiB) would leave only about 1.4x over `-O2`; 65,536 leaves about 1.8x. Linux was not measured here; a `-O0` compile of a similar file is usually in the same range there, and a large template-heavy file or an optimised build grows past 300 MiB, so the 65,536 ceiling is for small programs and the ceiling is revisited with the first real program.
- Revisit with real programs (the calculator, L3 second slice): memory grows with headers and template instantiations, and each input is read whole.

## Slice 2 (2026-12-23, branch `feat/l3-opt`)

- `clang++`: `create_toolchain_disk.py` adds a symlink `/opt/bin/clang++` -> `clang` (the ext volume and the exec path follow it). The driver takes C++ mode from argv[0], so `.cpp` needs no `-x c++`; with `-c` it never looks for a C++ library. It reads `clang++.cfg`, not `clang.cfg`, so the cases write both (`-nostdinc++ -isystem /opt/include/c++`). Matrix 616/617 use `clang++`.
- Optimisation: -O1, -O2, -O3, -Os and -g compile, link and run on both architectures (matrix 618/619, `CLANGXX_OPT_TEST`, levels swept in one boot; `CLANGXX_OPT_PAGES`, `CLANGXX_OPT_LINK_PAGES` and `CLANGXX_OPT_LEVELS` are comma lists for measuring). The page limits do not depend on the level for this size of file; numbers in `docs/limits.md`. `-g` object 194 KB against 7 KB, binary 1.0 MB against 0.8 MB. No `llvm.patch` change, no libc gap.
- Real program: `calc` (`src/user/calculator.cpp` + `calc.cpp` + `command_line.cpp`, about 850 lines, no libcxx use) built with `clang++ -O2` against the disk's headers, linked and run (matrix 680/681, `CLANGXX_REAL_TEST`, `CLANGXX_REAL_PAGES`, `CLANGXX_REAL_LINK_PAGES`); it prints 7 and 20. No header had to be added to the disk. A program that uses `<vector>`/`<map>` heavily is the larger measure (see slice 1 numbers).
- Exceptions and RTTI: not supported, and not a flag. `src/libcxx` has no `<typeinfo>`, `<stdexcept>`, `exception_ptr`, `type_info`, `__cxa_throw`/`__cxa_begin_catch`, personality routine or `__dynamic_cast`; `linker_*.ld` discards `.eh_frame` and `libfeatheros_c.a` has no `dl_iterate_phdr`; the LLVM runtime of L1 was built with `LIBCXX_ENABLE_EXCEPTIONS=OFF`, `RTTI=OFF`. clang itself accepts `-fexceptions -frtti`; the gap is the runtime. Sources for it are in `deps/llvm` (`libunwind`, `libcxxabi` `cxa_exception.cpp`, `cxa_personality.cpp`, `private_typeinfo.cpp`): size of the work is a few days: keep `.eh_frame` and a `PT_GNU_EH_FRAME` header in the linker script, build libunwind and libc++abi with exceptions for user space (the L1 script, new flags), add the missing headers to `src/libcxx`. Not started.
