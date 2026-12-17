# Plan: image viewer, USB drives in Files

Written 2026-12-11, draft for the owner. Two lanes, independent. Nothing is built. Item 3 of the owner's request was empty.

## What exists

- Volumes: `desktop` mounts removable volumes under `/media/<name>` (`src/user/desktop/session/removable.cpp`, M19 Part 2, security 5.10). The `eject` program unmounts and stops a disk.
- Files lists every mount point of `/proc/mounts` as a place (`src/user/apps/files/places.cpp`, `PlaceKind::Volume`). So a plugged-in stick should already show. Unchecked: when the list refreshes after a plug.
- Files has New Folder, Rename, Move to Trash, Put Back (`operations.h`). No Copy, no Paste, no Eject. The clipboard is text only (M44 D4). Each Files window is its own process.
- No image code in the tree except the PNG writer of M49 (`docs/ideas.md`: "Image viewer", owner, 2026-12-09: an idea, not part of M49).

## Lane U: USB drives in Files (`feat/files-usb`)

- [ ] U1. Check and fix the sidebar. Plug and unplug in QEMU (`usb-storage`): the row appears and goes without a restart (refresh on the mounts file changing, or on the focus). Row shows label, type, a read-only mark, free space. Pure part: `places` tests.
- [ ] U2. Eject. A button on a volume row, "Eject" in the context menu. Runs the `eject` logic through the administrator's path (needs C2a/C2b for the rights; until then through the `Mount` right if the session has it, else disabled with the reason). Busy volume: "In use by <name>". Smoke: eject, then `/proc/mounts` has no row.
- [ ] U3. Copy engine, pure and host-tested: `Operations::Copy(items, destination_folder)`: files and folders (depth and count limits), chunked (64 KiB), name clash gives "name copy", never overwrites, refuses a read-only destination, a destination inside the source, symlinks copied as links, never followed out. Errors: disk full, drive removed mid-copy (remove the partial file), read error. Cancel between chunks. Risky (writes to real drives): design, mutations (overwrite, loop into itself, partial file left).
- [ ] U4. Copy and Paste in the UI: `Ctrl+C`, `Ctrl+V`, Edit menu, a context menu. Progress row with a bar and Cancel, work in steps per frame so the window stays alive. Drag onto a place row is the later drag-and-drop item (M45 item 1), not here.
- [ ] U5. Smoke on both architectures: a FAT image on `usb-storage`, copy a file from home to the stick and back, compare on the host with mtools; eject; plug a second time. Full matrix at the end.

Open question 1: how do two Files windows share a copied list? Recommend a file-list type on the system clipboard (paths as `text/uri-list`, text stays the fallback), since M45 item 1 needs the clipboard anyway. Alternative: Copy and Paste inside one window only, cheaper but breaks the common "two windows" use.

## Lane V: image viewer (`feat/viewer`)

- [ ] V1. Decoder library, pure, no I/O: `src/user/lib/image/` with BMP (1, 4, 8, 24, 32 bit, uncompressed, bottom-up and top-down) and PNG (own inflate, all colour types and bit depths, filters; Adam7 after the rest). Files come from anywhere, so this is untrusted-input code: caps on width, height and output bytes (decode into at most 16 MiB, otherwise a downscaled decode or "Too large"), a limit on inflate output against the declared size (no zip bombs), CRC checked, every length checked before use. Tests: a corpus of valid files, the M49 writer round trip, files made by the host's `python3` zlib, a hostile set (truncated, bad CRC, bad filter, huge dimensions, wrong chunk lengths, repeated IDAT). Mutations: a length not checked; inflate unbounded. Design first (Opus pass).
- [ ] V2. `viewer` program and window: fit to window, actual size, zoom with keys and wheel, pan by drag, next and previous image in the folder, a title with name and size. Registry entry `viewer.app`, a role with no network and read access to the shown file only (like Notes, via the document launch of M44 1.1), opens `.png` and `.bmp` from Files' Open and Open With.
- [ ] V3. Screenshot notice: "Show" opens the viewer instead of the folder. Host UI pictures, smoke on both architectures (open a PNG from `/home`, see pixels).
- [ ] V4. JPEG, baseline only, as a separate step after V1 to V3: photos on a stick are mostly JPEG, so a viewer without it is half useful. Same limits and hostile set. Progressive JPEG stays deferred.

Open question 2: a decode that would exceed the 16 MiB cap: downscale while decoding (more code, works for 12 MP photos) or show "Too large"? Recommend downscale for JPEG only, "Too large" for PNG and BMP in V1.

## Order and effort

U1 to U3 are one worker each; U4 and V2 are the largest UI parts. Run U and V in parallel after C2a is merged (U2 wants its rights). Matrix case numbers to choose when started. Follow `CLAUDE.md`, lint before test, tests on both architectures.
