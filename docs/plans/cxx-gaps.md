# C++ gaps: the header sweep

Goal: ordinary C++17/20 programs compile and link on the device. `tests/cxx/` holds 49 small programs (each prints `<name>: ok`); `tests/cxx/sweep.sh <arch> <outdir> [names]` compiles them on the host with the cross GCC against `src/libcxx/include` (`LINK=1 LIBS=build/<arch>/sdk/lib` also links, with `libfeatheros_eh.a`).

## Sweep (AArch64 and x86-64 compile, AArch64 link)

| Group | Programs | Result |
|---|---|---|
| Containers and algorithms: vector, deque, map/set, unordered, array/span, bitset, tuple, hash | 12 | passed at first |
| `<list>`, `<forward_list>` | list_forward | fixed (new headers) |
| `<any>`, `std::bind` | any_basic, function_bind | fixed (new header, `bind` in `<functional>`) |
| `<iostream>`, `<sstream>`, `<fstream>`, `<iomanip>`, `<locale>`, `<clocale>` | 12 | fixed (new, `src/libcxx/src/iostream.cpp`) |
| `<random>` | random_basic, shuffle, sort_stable_big | fixed (engines, distributions) |
| `std::nan` | numeric_ops | fixed (`nan`, `nanf` in libc) |
| Library exceptions (`out_of_range`, `length_error`, `bad_optional_access`, `bad_variant_access`, `bad_function_call`, `bad_weak_ptr`, `bad_any_cast`, `bad_array_new_length`) | exceptions_std | fixed: thrown under `-fexceptions` (strong `std::__detail::Throw*` in `libfeatheros_eh.a`), abort otherwise |
| `<filesystem>` (filesystem_basic, path_ops), `<future>` (future_async), `<regex>` (regex_basic) | 3 | built (cxx2 lane): compile, link and run on the device on both arches |
| `<ranges>` (ranges_basic) | 1 | built (common subset), in cxx_corpus |

Not run: the programs only compile and link on the host; the device run is the `cxx_corpus` case (matrix 780/781, `CXX_CORPUS_TEST=ON`, 14 programs, `tools/smoke/cases/cxx_corpus.py`).

## Design notes

- The iostream classes are narrow-character, non-template classes (`std::ostream`, not `basic_ostream<char>`). `std::wostream` and the `basic_*` names do not exist. Only the "C" locale exists; `std::locale` is a stub. They carry RTTI, so a program using them links `libfeatheros_eh.a` (the SDK toolchain now enables exceptions by default whenever the SDK has it).
- `cin`, `cout`, `cerr` and `clog` wrap `stdin`, `stdout` and `stderr`, so output stays ordered with `printf`.
- `<iomanip>` has `setw`, `setfill`, `setprecision`, `setbase`, `setiosflags`, `resetiosflags`, `put_time`, `get_time` (own parser: `%Y %y %m %d %e %H %M %S %b %B %T %%`) and `quoted`.

## Not done

- `<ranges>`, wide streams, `std::locale` facets.
- `.eh_frame_hdr` and a binary-searched FDE table: a throw still costs a linear FDE search (about 15 ms at -O0); not measured again.
- `operator new` still returns null without exceptions' runtime; the throwing variant is the one in `libfeatheros_eh.a`.
- The on-device `clang++` configuration (`clang++.cfg`) is unchanged; programs pass `-fexceptions -frtti` and link `libfeatheros_eh.a` explicitly, as `cxx_eh_device` does.
- The corpus has not run on the device.

## cxx2 lane notes

`<filesystem>` (POSIX only, `src/libcxx/src/filesystem.cpp`), `<system_error>`, `<future>` (on thread, mutex and condition_variable) and `<regex>` (ECMAScript, char only, backtracking, `src/libcxx/src/regex.cpp`; contiguous iterators only) are built, with host tests in `tests/unit/libcxx/`. Their throw sites are in `libfeatheros_eh.a` (`eh/library_errors.cpp`) with weak aborting fallbacks in `src/libc/cxx_throw_fallback.cpp`. The four programs were added to the `cxx_corpus` case. Still open in this lane: `<ranges>`, device numbers for the corpus, `.eh_frame_hdr`, and the toolchain-template check.

### Corpus on the device (cases 780/781, -O0, x86-64 QEMU TCG, run alone)

All 18 programs compile with `clang++ -fexceptions -frtti`, link with `ld.lld` and run `ok` on both arches. Peak pages (x86-64 / AArch64): compile 25665-30184 (map_set, the largest) / 23709-28198; link 17031-17675 / 15802-16502. Time per file: compile 2.8-21.2 s (median about 10 s) on x86-64, 2.1-17.6 s on AArch64; link 2.4-8.9 s on x86-64, 1.6-7.0 s on AArch64. Case limits are floor+5% of the largest peak: 31700 pages to compile, 18560 to link (`PAGES`, `LINK_PAGES` in `tools/smoke/cases/cxx_corpus.py`).

Fixed by the run: `std::string::at` out of range aborted instead of throwing (the library objects had no unwind tables; `featheros_cxx` is now built with `-fasynchronous-unwind-tables`); `std::stoi` and friends aborted on bad input and now throw `invalid_argument` or `out_of_range` (`ThrowStringConversion`); `sstream_float` expected the default fill and float format after sticky manipulators.

### Exceptions rest (cxx2 lane)

Checked on the device on both arches in `exceptions_std`: `operator new` of a huge size throws `std::bad_alloc` (it did already, `eh/new_throw.cpp`), and an `exception_ptr` made in a `std::thread` rethrows in the joining thread. The uncaught-exception `terminate` message was already in place. Not done: `.eh_frame_hdr`. The linker scripts define `__eh_frame_hdr_start/end` as 0, so libunwind searches linearly; a section there is only right when every link passes `--eh-frame-hdr` (the scripts cannot test for the section), and the links are spread over the build, the SDK toolchain file, the smoke cases, `tools/llvm/` and the on-device `clang.cfg`. It needs its own change with a full matrix. `<ranges>` is not done either.
