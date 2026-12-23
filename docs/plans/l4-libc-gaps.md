# L4: libc gaps found by the Swift compiler's C++ (stage 0a follow-up)

Found by `tools/llvm/swift_syntax_check.sh`. The check includes `tools/swift/stubs-inc/swift_libc_gaps.h`, which declares the lines below so the compile gets past them; delete a line there when `src/libc` declares it. Declarations only: a link needs the definitions too.

| Header | Needed | Used by |
|---|---|---|
| `time.h` | `typedef long clock_t;` `#define CLOCKS_PER_SEC 1000000L` `clock_t clock(void);` (and `std::clock` through `<ctime>`) | `Migrator/Diff.h`, `DriverTool/swift_parse_test_main.cpp` |
| `math.h` | `long double atan2l(long double, long double);` (libc++ `<complex>` `arg(long double)`; the other `...l` functions are probably missing too) | `SILOptimizer/Mandatory/AddressLowering.cpp` |
| `wchar.h` (missing) | `wint_t`, `size_t wcslen(const wchar_t*)`, `long wcstol(const wchar_t*, wchar_t**, int)` | `Migrator/Diff.h` (wchar_t traits) |
| `wctype.h` (missing) | `int iswalnum(wint_t)`, `iswdigit`, `iswspace` | `Migrator/Diff.h` |
| `uuid` | none: `tools/swift/stubs-inc/uuid/uuid.h` replaces libuuid with `arc4random_buf` | `Basic/UUID.cpp` |

Not libc, but the same cause: libc++ is built without localization and without wide characters, so `<fstream>`, `<istringstream>`, `std::ostream_iterator`, `std::cerr` and `std::regex` are unusable. Fixed in `tools/swift/swift-compiler.patch` (see `docs/plans/l4-swift-cxx.md`). `StaticMirror` (needs `std::ostream` formatting through `RemoteInspection/TypeRefBuilder.h`) is excluded.
