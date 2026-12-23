# D5: building a C++ project on the device

**Status:** first slice and second slice (real `src/user` programs) built, 2026-12-23 (`docs/plans/on-device-dev.md`, row D5). Matrix cases 720 and 721 (`ONDEVICE_BUILD_TEST`, case `ondevice-build`, 900 s).

## What runs

`tests/ondevice/` has seven files: `geom.h`, `parse.h`, `vec.cpp`, `shape.cpp` (both in `libgeom.a`), `parse.cpp` (throws `runtime_error` and `logic_error`), `area_main.cpp` and `parse_main.cpp` (two programs; the second is built with `-fexceptions -frtti` and `libfeatheros_eh.a`). `tools/smoke/ondevice_project.py` writes the `build.ninja` on the host: `cxx` (`clang++ -c -MD -MF $out.d`, `deps = gcc`), `ar` (`llvm-ar rcs`) and `link` (`ld.lld @$out.rsp`, `rspfile_content` from ninja) with absolute `/opt` paths. The toolchain disk carries ninja, clang, `ld.lld`, `llvm-ar`, the SDK and the project in `/opt/work`.

The case runs `ninja -j1` (8 steps), both programs, `ninja` again (`no work to do`), an append to `parse.h` (3 steps: `parse.o`, `parse_main.o`, the link; nothing else), an append to `geom.h` (all 8), and `ninja -t deps parse_main.o` (48 headers recorded in `.ninja_deps`). `.ninja_log`, `.ninja_deps`, depfile parsing and the response file all worked unchanged; ext mtimes are fine once a second passes between build and edit (the case sleeps 2 s).

## Page limits of ninja's children

A plain spawn gives the child the default limit (16384 pages); the raised limit of the parent is not inherited (`docs/limits.md`). Clang needs about 27,000. Options:

1. A `withpages N` prefix in the rule's command (done). No kernel or libc change; the limit is visible in the manifest and per rule. Needs the Identity right, which the shell session has.
2. Inherit the parent's limit in `posix_spawn`: silently raises every grandchild; rejected.
3. A shell `ulimit -v`-like builtin: more code, same effect as 1.

`withpages` now also prints the most pages the child held at a 20 ms sample (`Pages` plus `ObjectPages` of `/proc/<pid>/status`), so a short spike can be missed; the figures are a floor, not a bisected limit.

## Numbers (QEMU, other lanes running, so times vary by 2-3x)

| | x86-64 | AArch64 |
|---|---|---|
| compile peak (sampled) | 26,889 pages | 25,117 pages |
| link peak (sampled) | 16,027 pages | 15,028 pages |
| `ninja -j1`, 8 steps | 144 s | 101 s |
| edit `parse.h`, 3 steps | 40 s | 26 s |
| edit `geom.h`, 8 steps | 126 s | 98 s |
| no-op `ninja` | under 2 s | under 2 s |

Limits used (the lowest passing limits of the single-file cases plus 5 percent): compile 30,900 (x86-64) and 29,300 (AArch64), link 17,650 and 16,550. `-j2` on AArch64 (one boot): the first build took the same 101 s, the `geom.h` rebuild 41 s instead of 98 s; steps ran out of order and the results were identical. QEMU gives the guest more than one CPU, so `-j2` is real parallelism; `ONDEVICE_BUILD_JOBS=2` sets it.

## Gaps

- `touch` does not change times (no `utimensat`); the case edits with `echo >> file`. A Ninja `-t restat` or generator rule is not exercised.
- Our `<stdexcept>` has only `logic_error` and `runtime_error` (no `length_error`), and `<string>` does not provide a global `size_t`; the project uses `std::size_t` from `<cstddef>`.
- No CMake: the manifest is generated on the host.
- Compiles run at `-O0`; every compile takes 7-60 s, so a real `src/user` program is minutes.

## Second slice: real src/user programs (matrix 722/723, `ONDEVICE_REAL_TEST`, case `ondevice-real`, 1200 s)

`tools/smoke/ondevice_real.py` writes the `build.ninja` on the host: for each program it takes the main source from `FEATHEROS_PROGRAMS` in `src/user/CMakeLists.txt` and the support sources from a small table, which it checks against the `featheros_user_support` list. The flags are the user flags of `src/CMakeLists.txt` (`-Wall -Wextra -Werror`, no exceptions, no RTTI) at `ONDEVICE_REAL_OPT` (default `-O1`). Three programs, compiled from the real files copied to `/opt/work`: `wc` (`wc.cpp`, `text_tools.cpp`), `calc` (`calc.cpp`, `calculator.cpp`) and `cppbench` (1078 lines, `<vector>`, `<utility>`); `command_line.cpp` is shared. 6 compiles and 3 links, one `ninja` run. The case runs each built program next to the kernel image's `/bin` program (gcc-built) and compares: `calc` prints the same, `wc` the same counts, `cppbench` the same `check` values for `sieve sort json`. An edit of `command_line.h` reruns 7 of 9 steps (not `text_tools.o`, `calculator.o`).

No libc, libcxx or header gap showed: all three compile with `-Werror` and link against `libfeatheros_cxx.a` and `libfeatheros_c.a` unchanged. Toolkit programs are not attempted: the SDK ships `libfeatheros_user.a` (all of `featheros_user_support`, about 6,400 functions) but compiling the toolkit's sources on the device is hundreds of files at 10-60 s each; linking a toolkit app against the SDK libraries is the next step.

## Numbers (QEMU, x86-64, other lanes running)

Peak pages are the sampled `withpages` figures (a floor); times are wall clock with other lanes running, so a step varies by 2-4x between runs (a repeated `cppbench.o` took 108-138 s on x86-64 and 110-172 s on AArch64 at -O1).

| `-O1` | x86-64 | AArch64 |
|---|---|---|
| `wc.o`, `text_tools.o`, `command_line.o`, `calc.o`, `calculator.o` peak | 23,681-23,970 | 22,130-22,644 |
| `cppbench.o` peak | 26,631 | 24,986 |
| `cppbench.o` time | 108-138 s | 110-172 s |
| each link peak | 15,642-15,651 | 14,587-14,614 |
| link time | 2-11 s | 4-14 s |
| small compiles | 3-24 s | 2-11 s |

`-O0` (x86-64 only): the same peaks within 1 percent (cppbench 26,551), `cppbench.o` 35-62 s, the others 2-25 s. So `-O1` costs about 2x the time of `-O0` on the 1078-line file and nothing in pages. The matrix limits of the first slice (30,900 / 29,300 compile, 17,650 / 16,550 link) hold for all three programs with 4,300 pages of headroom on `cppbench.o`. The whole first build, 9 steps at `-j1`, is about 4-5 minutes. The programs work: `calc` prints `7` and `2.5` like `/bin/calc`, `wc` the same counts for a file of the SDK's own source, `cppbench` the same `check` values.

## Third slice: a toolkit app (matrix 724/725, `ONDEVICE_TOOLKIT_TEST`, case `ondevice-toolkit`, 1800 s)

`tools/smoke/ondevice_toolkit.py` writes a `build.ninja` for the GUI template of the SDK (`tools/sdk/templates/gui/main.cpp`, 57 lines, window `sdk_gui` with a label and a button): one compile at `-O1` and one link of `main.o` against `libfeatheros_user.a`, `libfeatheros_cxx.a` and `libfeatheros_c.a`. The toolchain disk gained `--sdk-toolkit` (`tools/create_toolchain_disk.py`): `include/user` to `/opt/include/user` and `libfeatheros_user.a` to `/opt/lib`, with the debug sections removed by the host's `<arch>-elf-strip` (113 MB to 37 MB; the disk is 448 MiB). The link pulls 86 members of the user library (a host link with GNU ld: 1.2 MB of code). The same boot then runs `compositor --log --dev --start /opt/work/sdk_gui_dev --start-role tester "uitest --script ..."`, the script of `sdk_gui` (622/623): the case expects `Window "sdk_gui"`, `Label "Clicked 0 times"` and, after the press, `Label "Clicked 1 times"`. So the desktop session and the toolchain disk fit in one case (one NVMe disk, 2 GiB guest); the host-built app is not run in the same boot, the device-built one must match the same dump.

The test build matters: `--start-role tester` exists only with `KERNEL_TESTS=ON` user programs; a ninja port step that reconfigures without it turns the hook off and the compositor prints its usage.

## Numbers of the third slice

See `docs/limits.md`. The compile of `main.cpp` is the heaviest of all slices (30,410 pages on x86-64: the toolkit headers), and the link maps the 37 MB archive, so it needs 27,926 pages instead of 15,000; at the old 17,650 limit lld fails with `cannot open /opt/lib/libfeatheros_user.a: Out of memory`. Measured (x86-64 / AArch64, `ninja -j1`, whole build about 50 s unloaded): compile 30,410 / 29,875 pages, 27-68 s; link 27,926 / 27,795 pages, 18-39 s; the app is 4.8 MB. Case limits: x86-64 31,950 compile and 29,400 link, AArch64 31,350 and 29,200 (peaks plus 5 percent). Gap: the host-built `sdk_gui` is not run in the same boot; the device-built app passes the same dump expectations.

## Next

A larger toolkit app (`calculator_app.cpp` with its support sources), then a CMake-exported manifest instead of the table.
