# H1: installable apps (design note, not built)

Status 2026-12-22: design only. H2 (`./build.sh sdk`) and H3 (`tools/feather`) are built; this step touches the compositor, the shell, the portal and two apps, so it is a milestone-sized change and was left out of the H lane.

## Goal

An app built with the SDK can be installed without rebuilding the system image: a folder beside `/system/apps` that the desktop reads, with the same `.app` files, confined by default.

## What exists

- `.app` files are read from one folder, `--apps DIR` (default `/system/apps`), by the desktop (`desktop_main.cpp`), the shell (`shell_main.cpp`, `desktop/shell/shell_app.h`), the portal (`desktop/portal/portal_main.cpp`), Settings (Privacy pane) and Task Manager (`D::Session::DirectorySource`). Each takes a single folder.
- `confined=yes` is the default in the shipped `.app` files; the portal grants confined apps folders and Full Disk Access (`docs/design/folder-grants.md`).
- The wire protocol has `Wire::Version` (16, `user/desktop/wire/messages.h`); the client checks the welcome (`connection.cpp`) and the compositor answers `BadVersion`. So the version check the plan asks for exists on both sides; what is missing is an app's declared minimum.
- The SDK and the dev stick carry the C++ toolkit (`include/user/ui`, `lib/libfeatheros_user.a`), so a window app builds on the device with `c++ -DARCH_x86_64 -fno-exceptions -fno-rtti main.cpp /opt/lib/libfeatheros_user.a`: `tools/usb_projects/hello-ui-cpp`. The Swift one, `hello-ui-swift`, calls `swift-frontend` and `ld.lld` through response files because `swiftc` has no C++ interoperability option. Both only run under the desktop; the stick's compositor has no `uitest` role (test builds only), so QEMU drives them in matrix 622, 756 and 772. Missing for a comfortable C++ UI app: a CMake package (`find_package(FeatherOS)`) that sets the flags and the library, and `swiftc` flags for interoperability.

## Proposal

1. A second folder, `/opt/apps` (the writable FEATHERTOOLS volume) or `/home/<user>/Applications`, chosen by the owner. `--apps` becomes a `:`-separated list in every consumer, through one helper in `user/desktop/session/` (`DirectorySource` already walks a folder; make it walk a list, system folder first so an installed app cannot shadow a system id).
2. Installed `.app` files ignore `confined=no`, `role=` and `rights=` beyond the confined set: the loader clamps them, because the folder is writable by a user. Only the system folder can name a role.
3. A `wire=N` key in `.app` (the `Wire::Version` the app was built with, written by `feather` from the SDK's `include/user/desktop/wire/messages.h`); the shell greys out an app whose N differs and says why, instead of the app failing at connect.
4. `feather install` copies `name.app` and the executable (`command=` must point into the same folder) to that folder.

## Tests

Unit: the list walker, the clamp, the `wire=` mismatch. QEMU: an app in the second folder appears in the shell's list (`tools/smoke/cases/apps.py` style) on both architectures; a `confined=no` file there launches confined.

## Open decisions

- Folder: `/opt/apps` or a per-user one. Per-user needs the account's home and per-user listing in the dock.
- Whether a mismatched `wire=` hides or greys the app.
