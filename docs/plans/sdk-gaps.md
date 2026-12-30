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
- No `feather.build` backend in Code.
- The UI sample Makefiles hard-code `-DARCH_x86_64`.
- Menu shortcut text is only a label.
- Unverified in the book: `mount LABEL=` (documented in `docs/posix.md` and `mount.cpp`, no hardware run); the page peaks (copied from `limits.md`); how the Swift code samples behave on the device (only the C++ ones were compiled on the host, the Swift ones type-checked against Darwin).
- Swift: `posix_spawn_file_actions_t()` and `posix_spawnattr_t()` zero-initialisers are assumed (plain structs on the device); `WIFEXITED` and the other status macros, `errno`, `open`, `fcntl`, `ioctl` and `printf` are not usable from Swift (variadic or macro), so samples use `(status >> 8) & 0xFF` and `fopen`.
- No Swift bindings for file dialogs, alerts, the clipboard or drag and drop (the C++ toolkit uses `std::function` and virtual methods); `featheros/security.h` is not a `FeatherLibC` module of its own, so `feather_restrict` and `feather_credentials` were not tried from Swift.
- No HTTP or TLS library for apps: `fetch` is a program and the client is internal (`http_download.h`).
- No key-decoder library for raw-mode programs (arrow keys and escape sequences are decoded by each program).
- Colours (SGR 30-37, 40-47, 90-107) are drawn only in the Terminal window; the text console does reverse video only; 38/48 (256 and true colour), bold and underline are not drawn.
