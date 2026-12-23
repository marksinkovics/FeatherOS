# L4 stage 4: C++ interop and a window app on the device

Branch `feat/l4-gui-interop`. Matrix 754/755 (`SWIFT_INTEROP_TEST`, console), 756/757 (`SWIFT_GUI_DEVICE_TEST`, window).

## What runs

- `tests/ondevice/swiftinterop/`: `main.swift` imports `Cxx`, `CxxStdlib` and a header-only C++ module (`interop_demo.h`: struct, enum, operators, template, `std::vector`/`std::string`); `swift-frontend` compiles it, `ld.lld` links it, it prints `swift-interop-ok`.
- `tests/ondevice/swiftgui/`: a Swift `main` on a header-only C++ shim (`swift_gui.h`, `GuiShim::Run`) that wraps the toolkit (Application, Window, Box, Label, PushButton) like `tools/sdk/templates/gui`. The Swift side holds the app logic (click counter) as a callback. `uitest` clicks the button under `compositor --dev` in the same text-session shell as `sdk_gui`: window `swift_gui`, labels `Clicked 0 times`, `Clicked 1 times`.
- The toolkit classes are not imported directly: `std::function`, lambdas and `unique_ptr` do not cross into Swift, hence the shim.

## Flags (as the host `featheros_add_full_swift_program(... CXX)`)

`-cxx-interoperability-mode=default -Xcc -std=gnu++23 -Xcc -fno-exceptions -Xcc -fno-rtti -Xcc -nostdinc++ -Xcc -isystem /opt/include/c++`, `-Xcc -fmodule-map-file=/opt/lib/swift/embedded/libcxxshim.modulemap`, `-I /opt/swift-cxx` (our libcxx module map, paths rewritten to `/opt/include/c++`), `-Xfrontend -disable-autolink-library swiftCxx` and `swiftCxxStdlib`; link adds `libfeatheros_swift_full_cxx.a` and `libfeatheros_swift_full_cxx_stdlib.a` (and `libfeatheros_user.a` for the window).

## Disk

`tools/create_toolchain_disk.py --swift-cxx --user-sdk`; clang's `__float_*.h` added to the resource headers (the `std` module needs them). Autosizing needed no change.

## Floors (`withpages`, pages of 4 KiB)

| Case | Compile floor | Compile peak | Link floor | Link peak | Compile / link time |
|---|---|---|---|---|---|
| 754 x86-64 interop | 64,000 (63,000 fails) | 63,028 | 41,000 (39,500 fails) | 39,569 | 175-313 s / 52-104 s |
| 755 AArch64 interop | 61,000 (60,500 fails) | 60,306 | 40,000 (39,500 fails) | 39,775 | 187-244 s / 45-49 s |
| 756 x86-64 window | 69,000 (68,500 fails) | 68,060 | 74,000 (73,000 fails) | 73,179 | 233-279 s / 93-194 s |
| 757 AArch64 window | 66,000 (65,000 fails) | 65,642 | 76,000 (75,000 fails) | 75,623 | 187-194 s / 80-82 s |

Case limits: floor +5% (`swiftinterop.py`). Failure at the floor is `LLVM ERROR: out of memory` (compile) or `failed to open /opt/work/hello: Out of memory` (link). Times vary by load.

## Gaps

- A sweep ends in FAIL by design (the case rejects `error:` text) while still giving data; the `rm` of the shell removes no directories, so each sweep attempt uses its own module cache `mcN`.
- Toolkit classes reach Swift only through a C++ shim; no direct `Window`/`Label` use.
- Not run: the final clean re-run of every case with the final limits.
