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
| `<filesystem>` (filesystem_basic, path_ops), `<future>` (future_async), `<ranges>` (ranges_basic), `<regex>` (regex_basic) | 4 | remaining: header missing |

Not run: the programs only compile and link on the host; the device run is the `cxx_corpus` case (matrix 780/781, `CXX_CORPUS_TEST=ON`, 14 programs, `tools/smoke/cases/cxx_corpus.py`).

## Design notes

- The iostream classes are narrow-character, non-template classes (`std::ostream`, not `basic_ostream<char>`). `std::wostream` and the `basic_*` names do not exist. Only the "C" locale exists; `std::locale` is a stub. They carry RTTI, so a program using them links `libfeatheros_eh.a` (the SDK toolchain now enables exceptions by default whenever the SDK has it).
- `cin`, `cout`, `cerr` and `clog` wrap `stdin`, `stdout` and `stderr`, so output stays ordered with `printf`.
- `<iomanip>` has `setw`, `setfill`, `setprecision`, `setbase`, `setiosflags`, `resetiosflags`, `put_time`, `get_time` (own parser: `%Y %y %m %d %e %H %M %S %b %B %T %%`) and `quoted`.

## Not done

- `<filesystem>`, `<future>`, `<ranges>`, `<regex>`, wide streams, `std::locale` facets.
- `.eh_frame_hdr` and a binary-searched FDE table: a throw still costs a linear FDE search (about 15 ms at -O0); not measured again.
- `operator new` still returns null without exceptions' runtime; the throwing variant is the one in `libfeatheros_eh.a`.
- The on-device `clang++` configuration (`clang++.cfg`) is unchanged; programs pass `-fexceptions -frtti` and link `libfeatheros_eh.a` explicitly, as `cxx_eh_device` does.
- The corpus has not run on the device.
