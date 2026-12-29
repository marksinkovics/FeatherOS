# SDK gaps found while writing the SDK book

Found 2026-12-29 by the SDK book lane (docs/books/sdk). One line each; none is scheduled.

- No native Swift toolkit wrapper: window apps in Swift go through the C++ toolkit with a hand-written factory header (`toolkit.h`, `Toolkit.apinotes`).
- `swiftc` has no C++ interop; window Swift needs `.rsp` files (`compile.rsp`, `link.rsp`) with the x86-64 target hard-coded.
- Swift window handlers are C function pointers with a context pointer only.
- No `.app` entry for user programs (H1, installable apps, not built).
- Code's Run gives the program stdin `/dev/null`.
- No test runner in Code.
- The toolkit does not name key codes.
- The on-device toolchain is x86-64 only.
- `docs/posix.md` contradicts itself on `popen`.
- No `feather.build` backend in Code.
- The UI sample Makefiles hard-code `-DARCH_x86_64`.
- Menu shortcut text is only a label.
- Unverified in the book: `mount LABEL=`; the `swiftc` page limit (131072 in `dev-ux.md`, 98304 in `limits.md`); the page peaks (copied from `limits.md`); how the Swift code sample behaves on the device.
