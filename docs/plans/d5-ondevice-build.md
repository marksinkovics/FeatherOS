# D5: building a C++ project on the device

**Status:** first slice built, 2026-12-23 (`docs/plans/on-device-dev.md`, row D5). Matrix cases 720 and 721 (`ONDEVICE_BUILD_TEST`, case `ondevice-build`, 900 s).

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

## Next

Build a real `src/user` program (several files, our libc headers from the SDK) on the device from a manifest exported by CMake on the host, then the shared `featheros_user_support` library.
