# L3, first slice: `clang` compiles C++ against our libcxx

**Status:** built and measured, 2026-12-22 (branch `feat/l3-clangxx`). Parent: `docs/plans/on-device-dev.md` (L3), `docs/plans/l2-clang.md`.

## Built

- The L2 binary already carries the C++ front end; no rebuild option changed and `llvm.patch` is unchanged.
- `create_toolchain_disk.py --sdk-dir` now also copies the SDK's `include/c++` (our `src/libcxx/include`) to `/opt/include/c++` and `libfeatheros_cxx.a` to `/opt/lib`.
- Matrix 616/617 (`CLANGXX_TEST=ON`, case `clangxx`, both architectures): `clang @c.rsp` compiles a file with a class, `std::vector`, `std::string` and a lambda (`-x c++ -std=c++20 -O0 -fno-builtin -fno-exceptions -fno-rtti`; `clang.cfg` adds the target, `-nostdinc++ -isystem /opt/include/c++`), `ld.lld` links `crt0.o hello.o libfeatheros_cxx.a libfeatheros_c.a`, the program prints. Passed on x86-64 and AArch64 on the first run with our headers.
- The case reads `CLANGXX_PAGES`, `CLANGXX_LINK_PAGES` and `CLANGXX_SOURCE` for measuring; the matrix sets none.

## Findings

- `-ffreestanding` must not be used for C++: clang then treats `main` as an ordinary function and mangles it (`_Z4mainv`), and `crt0.o` fails to link. `-fno-builtin` gives the same code without that.
- No libc, libcxx or kernel gap showed up for this file or for the larger one below. No change to `docs/posix.md`.
- `withpages` prints the time but not the peak; the figures below are bisected limits.
- The binary is named `clang`; the `clang++` driver name (it would add `-lc++` style link flags) was not tried; `-x c++` is used.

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
