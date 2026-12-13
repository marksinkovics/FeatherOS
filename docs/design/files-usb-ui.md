# U2 and U4: Eject, and Copy and Paste in Files (design)

Written 2026-12-11 for `docs/plans/viewer-usb.md`, Lane U, tasks U2 and U4. Branch `feat/files-usb-ui`, cut from `main` 88a60570. The engine (U3, `docs/design/files-copy.md`) and the codec (`src/user/ui/file_list.{h,cpp}`) exist and are used as they are. Owner decisions D1 to D18: all recommendations accepted, 2026-12-12; D11 = `Super+C`/`Super+V` plus `Ctrl+C`/`Ctrl+V` while the grid or places list has focus; D2 = session op, no password (S7-4), administrator dialog only for mounts outside `/media`.

Not here: Cut or move (M45 A1), drag and drop (M45 1.3), `ClipboardChanged` (D10), multiple selection (D14), the second plug and full matrix (U5).

## What exists (checked in the tree)

- `eject(disk)` (syscall 74, `featheros/disk.h`) needs `RightMount` (`kernel/security/rights.cpp:108`). Takes a disk name such as `sda`; unmounts every volume of the disk. `EBUSY` when a file is open on a mount or a working directory is inside one; `ENOTSUP` for a non-removable disk; `ENOENT` for a gone disk (`docs/posix.md:477`).
- An app in a person's session gets `own & asked & UnconfinedAppRights`, which leaves out `Mount` (`session/launch_plan.h:23`, `session/roles.cpp:148`): Files in a logged-in session cannot eject. In a session that is not a person's (smoke cases), the app holds `Mount`. `feather_credentials` (`featheros/security.h`) reads the program's own rights.
- `desktop` neither mounts nor ejects. `session/removable.{h,cpp}` holds only the pure plan and judge; the session op is S7-4 (`docs/deferred.md:98`).
- The administrator's dialog, runner (`sudo -S`) and `sysconf` live on `feat/admin-actions` only (`apps/settings/admin*`). Not on this base.
- The kernel cannot name the program that keeps a disk busy.
- `places.{h,cpp}`: `Volumes(mounts)` keeps point, type and read-only, not the source. `/proc/partitions` lists each disk as `name KiB sector bus [removable rw|ro] [ejected]` followed by its volume lines (`kernel/storage/disk.cpp:545`).
- `view.{h,cpp}`: actions guarded by `DialogOpen()` and `Typing()`; shortcuts use `Super`; menus rebuilt by `BuildMenus` through `SetOnMenusChanged`; `FileGrid` selects a cell before its context menu; `ContentBox::OnContextMenu` gets every other right click; `ListView` has `RowAt(y)` but no row buttons; the listing runs on a 1 ms repeating timer (`StepDelayMs`); the selection holds one item.
- Wire: `ClipboardSet` (30) request and `ClipboardData` (141) event, same 492-byte body (serial, flags, length, 480 bytes). Valid flags today: `ClipboardFirst`, `ClipboardLast`. `ClipboardGet` (32) is 4 bytes. Only the keyboard's owner sets or gets, nobody while the screen is closed (`server.cpp:3292`). `ClipboardAssembly`: UTF-8 without NUL, at most 64 KiB, within 2 s. `ClipboardStore` keeps one text. Wire `Version` is 10, exact match required.
- M45 (not built) decided: bits 8 to 15 of `flags` carry the kind (0 and 1 text, 2 files); bit 4 means a drag; `ClipboardChanged` is event 157. The codec format is `VOLUME:NODE PATH\n`, at most 64 lines and 16 KiB, and does not require UTF-8.

## Decisions

### Eject (E)

- **E1. Which disk.** `Volume` and `Place` gain `source` (first word of the `/proc/mounts` line). `Place` also gains `disk`: the name from the `/proc/partitions` disk line that lists this source, only when that line says `removable` and not `ejected`; otherwise empty. The disk name comes only from the kernel's two files, never from a label, path or disk content. `BuildPlaces` takes the partitions text as a third argument. The 1 s poll reads both files.
- **E2. When offered.** The item shows for a volume row whose `disk` is non-empty. File > Eject and `Super+E` act on the volume of the current folder (`VolumeOf`). A volume row's context menu (a `PlaceList` subclass of `ListView` using `RowAt`, keeping the row without selecting it) holds Open and Eject.
- **E3. Today** (D1). Files calls `eject(disk)` directly only when `feather_credentials` shows `RightMount`. Without it the syscall is never made; the item stays enabled and the alert reads "Ejecting needs the administrator" / "In Terminal: sudo eject sda" (only the kernel's disk name in the text).
- **E4. Hook for later** (D2). Everything sits behind `Services::Eject(disk)`. Later: S7-4's session op over `feather-session` for mounts under `/media`, falling back to the direct call; the administrator dialog (`AdminAction::Eject`, `/system/eject`, `ValidDiskName`) for other mounts, after it moves from `apps/settings/` to `ui/`. U2 builds only the direct call and the alert.
- **E5. Release what Files holds.** Before the call, stop a listing in progress on that disk's volumes (`StopTimer`, close the model). Refuse when this window's copy job reads or writes the disk: "In use by Files: a copy is running".
- **E6. Result** (D3, D6). Synchronous on the app's thread; status "Ejecting..." is painted first (the call runs on a 0 ms timer).
  - `0`: status "<label> can be unplugged"; read places again; a window whose folder was on the disk goes Home.
  - `EBUSY`: "The disk was not ejected" / "It is in use by another program".
  - `ENOENT`: read places again, no alert.
  - `EIO`: "The disk was not ejected" / "Its last changes could not be written. Do not unplug it yet."
  - `EPERM`: the E3 alert.
  - Anything else: "The disk was not ejected" / "The disk did not answer".
- **E7. Vanished volume** (D15). When the poll finds the current folder's volume gone (ejected here, elsewhere, `umount`, or pulled), the window goes Home, status "The disk was removed".

### Copy and Paste (P)

- **P1. Wire kind** (D7). Bits 8 to 15 of `ClipboardSet.flags` and `ClipboardData.flags` hold `ClipboardKindText` (0) or `ClipboardKindFiles` (2). Any other value, and any other set bit (bit 4 included), is `BadMessage` from `ValidClipboardChunk`. The first chunk fixes the kind for the set; a later chunk with another kind drops the set. `Version` 10 to 11. Body sizes and `ClipboardGet` unchanged.
- **P2. Checks per kind.** Text: UTF-8 without NUL, as today. Files: no NUL, at most `UI::MaxFileListBytes`, and `UI::DecodeFileList` accepts the whole text; a failing Files set is dropped whole and the stored contents stay. Both the compositor (`ClipboardStore::Set`) and the receiver (`UI::Clipboard::Deliver`) check. The Files check stays out of `desktop/wire` (the wire library does not depend on `ui/`).
- **P3. Server rules unchanged** (D9). Keyboard owner only; never while the screen is closed; `Abandon` on focus loss. Every `ClipboardData` chunk carries the stored kind. `ClipboardStore` keeps kind and bytes; `Generation()` also changes when only the kind changes.
- **P4. Text fallback** (D8). `Clipboard::Ask` (text) turns a Files kind into its paths, one per line, dropping any non-UTF-8 path; no such path gives "". Text fields, Notes and Terminal paste paths, never the `VOLUME:NODE` prefix. Only Files reads the kind, through `AskContent`.
- **P5. Copy.** The selected item (D14) becomes one `FileListEntry`: `folder + "/" + name` checked by `NormalAbsolutePath`, `volume` and `node` from the listing's `shown`. When `EncodeFileList` gives "" (control character, too long) the alert reads `Describe(BadName)` and the clipboard keeps what it held. Copy is disabled in the Trash (D17).
- **P6. Paste.** `AskContent` fetches the clipboard (answer later through `Deliver`). A Text kind or "" gives status "The clipboard holds no files" and no job. Otherwise each entry becomes a `Subject` whose `shown` comes from `Lstat`; a missing path or an `Lstat` volume or node that differs from the entry's is left out and reported `Changed` (M45 I5). If no entry is left, no job. Destination: the current folder, via `Operations::Copy` with `ask` set to answer `Later`. A refusal from `Copy` is an alert with `Describe(failure)`.
- **P7. One job per window.** `View` owns one `CopyJob`. Paste, or an Eject of a volume the job touches, is refused while a job runs or a paste answer is pending.
- **P8. Slices.** A repeating timer (`StepDelayMs`) runs `job.Step()` until `Services::NowMs()` moved `SliceMs` = 8 ms from the tick start, 256 steps ran, `Step()` returned false, or the job is `Asking`. Each engine step is bounded (`files-copy.md` I6).
- **P9. Progress row.** Above the status line, only while a job exists: a `Label`, a `ProgressBar`, a Cancel button (`ButtonKind::Secondary`). Planning: "Preparing to copy..." with an indeterminate bar. Then "Copying <entries_done> of <entries_total> items, <bytes_done> of <bytes_total>" (`FormatSize`); bar `bytes_done * 1000 / bytes_total`, or by entries when the total is 0. Text is set only when it changes. Cancel calls `job.Cancel()`; the label reads "Stopping..." until a final state.
- **P10. Question** (D12). After a slice, a job in `Asking` with no dialog open gets one modal dialog titled "An item cannot be read": the item's name and relative path, then `Describe(question.failure)`; buttons Continue (primary) and Stop call `Answer`. No tick calls `Step` while it is open. Cancel in the row closes the dialog and calls `Cancel()`.
- **P11. Report** (D18). On a final state the row hides. `Done` with all items `whole` and no problems: status "Copied <n> items". Otherwise one alert: title "The copy stopped" (`Stopped`, with `Describe(Stop())` first), "The copy was cancelled", or "Some items were not copied"; at most 8 lines "<name>: <sentence>" from `Results()` and `Problems()`, then "and <k> more" from `ProblemsTotal()`. A `left` file: "<path> was left partly written"; `OtherDisk`: "another volume". When the destination is the current folder, list it again and select the item made.
- **P12. Drive gone mid-copy.** The engine handles it (pulled source: `DriveGone`, no question; pulled destination: file in progress named in `left`). The view reports (P11); the poll then removes the row (E7).
- **P13. Closing during a copy** (D13). `Super+W`, File > Close and the close button go through `View::Close`; while a job runs it asks "Stop copying?" with Stop Copying (destructive) and Keep Copying. Stop calls `Cancel()`, runs `Step()` until false, then finishes. `~View` does the same, so a session end leaves no open handle and no partial file.
- **P14. Menus and keys** (D11). An Edit menu between File and View with Copy (`Super+C`) and Paste (`Super+V`). An item's context menu gets Copy; the grid background menu gets Paste. `Ctrl+C`/`Ctrl+V` do the same while the grid or places list has focus; both use `Typing()`'s guard so the path field keeps its text copy and paste.
- **P15. Enabled rules.** `MenuState` is a pure function of selection, in-Trash, job running, paste pending, dialog open, read-only volume, ejectable volume. Copy: item selected, not the Trash, no dialog. Paste: not the Trash, not a read-only volume, no job, no pending paste, no dialog (whether the clipboard holds files is unknown in advance, D10). Eject: the folder's volume is ejectable and the job does not touch it. `BuildMenus` reruns only when `MenuState` changes. Actions re-check the same rules (the global menu stays usable behind a dialog).

## Files, types, signatures

```cpp
// desktop/wire/clipboard_messages.h
constexpr uint32_t ClipboardKindShift = 8;
constexpr uint32_t ClipboardKindMask = 0xFFU << ClipboardKindShift;
enum class ClipboardKind : uint8_t { Text = 0, Files = 2 };
ClipboardKind KindOf(const ClipboardSet& chunk);        // after ValidClipboardChunk
ClipboardKind ClipboardAssembly::Kind() const;          // fixed by the first chunk
// messages.h: Version = 11

// desktop/compositor/clipboard.h
Wire::ClipboardKind ClipboardStore::Kind() const;
const std::string& ClipboardStore::Bytes() const;       // replaces Text()

// ui/clipboard.h
struct ClipboardContent { Desktop::Wire::ClipboardKind kind; std::string bytes; };
// ClipboardRemote::Send(kind, bytes)
static bool Clipboard::SetFiles(const std::vector<FileListEntry>& entries);   // false: not encodable
static std::optional<ClipboardContent> Clipboard::AskContent(const void* owner,
        std::function<void(const ClipboardContent&)> done);
static void Clipboard::Deliver(Desktop::Wire::ClipboardKind kind, const std::string& bytes);
std::string FileListText(std::string_view encoded);    // paths, '\n'; UTF-8 only; pure

// apps/files/places.h
struct Volume { ...; std::string source; };
struct Place  { ...; std::string source; std::string disk; };  // disk empty: not ejectable
std::vector<Place> BuildPlaces(std::string_view home, std::string_view mounts, std::string_view partitions);
std::string RemovableDiskOf(std::string_view partitions, std::string_view source);

// apps/files/transfer_ui.{h,cpp} (new, pure)
enum class EjectVerdict : uint8_t { Allowed, NotRemovable, NeedsRight, CopyRunning };
EjectVerdict JudgeEject(const Place& place, bool has_mount_right, bool job_touches);
bool EntryOf(const Subject& subject, UI::FileListEntry* entry);
struct MenuState { bool copy, paste, eject; bool operator==(const MenuState&) const; };
MenuState MenusFor(const MenuInputs& in);
std::string ProgressText(const CopyProgress& progress);
int32_t ProgressMilli(const CopyProgress& progress);
std::vector<std::string> ReportLines(const CopyJob& job, size_t limit = 8);
std::string QuestionBody(const CopyQuestion& question, const std::vector<std::string>& names);

// apps/files/view.h: Services additions
virtual std::string Partitions() = 0;              // /proc/partitions, "" if unreadable
virtual bool MayEject() = 0;                       // RightMount held (feather_credentials)
virtual int Eject(const std::string& disk) = 0;    // 0 or errno
virtual uint64_t NowMs() = 0;                      // monotonic
```

Other files touched: `wire/clipboard_messages.cpp`, `compositor/clipboard.cpp`, `compositor/server.cpp` (`PumpClipboard` sets the kind bits), `ui/application.cpp` (`Events::Send`, `OnClipboardData`, `TakeAnswer`), `ui/clipboard.cpp`, `files_app.cpp` (`SystemServices`), `apps/files/view.cpp`, `places.cpp`, the two `CMakeLists.txt`, `wintest_hostile.cpp` (a bad Files set). Tests: `wire_tests.cpp`, desktop `clipboard_tests.cpp`, `server_tests.cpp`, `client_tests.cpp`, `tests/unit/user/ui/clipboard_tests.cpp`, `files_model_tests.cpp` (places), `files_transfer_ui_tests.cpp` (new), `files_view_tests.cpp`, `files_fake.h`. Smoke: `tools/smoke/cases/apps.py`, `tools/matrix.py`.

## Invariants

- **I1.** `eject` is called only with a disk name that `/proc/partitions` lists as removable and not ejected, as the disk of the volume's `/proc/mounts` source. No label, path or byte from the disk is ever part of that name.
- **I2.** Without `RightMount`, Files never makes the `Eject` syscall; it explains (E3).
- **I3.** Before `eject`, the window holds nothing open on the disk; while its own copy job touches the disk, Eject is refused and the syscall is not made.
- **I4.** After a successful eject, or a vanished volume, no window stays in a folder of the gone volume; it goes Home within one places poll.
- **I5.** A Files-kind set is stored by the compositor and delivered by the toolkit only when the whole text passes `DecodeFileList`; otherwise dropped whole and the contents before it stay. One set has one kind.
- **I6.** A text consumer never receives the bytes of a Files kind; `Ask` gives paths only, UTF-8 only.
- **I7.** Only the keyboard's owner sets or gets the clipboard of either kind, and nobody while the screen is closed (unchanged).
- **I8.** Paste copies only entries whose `Lstat` at paste time gives the entry's volume and node. A text clipboard is never read as paths.
- **I9.** At most one copy job per window; Paste is refused while a job runs or a paste answer is pending.
- **I10.** One timer tick runs steps for at most `SliceMs` plus one engine step, then returns to the event loop.
- **I11.** While the job is `Asking`, exactly one question dialog is open and no `Step` reaches the files. An answer maps to `Answer(Continue)` or `Answer(Stop)`. Cancel, or closing the window, ends the job as `Cancelled` or `Stopped`.
- **I12.** The window never finishes, and `~View` never returns, while the job holds a handle or a file in progress; the job reaches a final state first.
- **I13.** Each menu item's `enabled` equals `MenusFor`, and each action checks its own rule again.
- **I14.** Copy never puts part of a selection on the clipboard; when an entry cannot be encoded the clipboard is unchanged.

## Failure cases

| Case | What happens |
|---|---|
| No `RightMount` (a person's session) | Alert "Ejecting needs the administrator" / "In Terminal: sudo eject sda" |
| `EBUSY` | "The disk was not ejected" / "It is in use by another program"; nothing unmounted |
| Own copy job on the disk | Refused before the call: "In use by Files: a copy is running" |
| `EIO` at the final flush | Mounts gone, drive not stopped: "Its last changes could not be written. Do not unplug it yet." |
| Stick pulled without ejecting | Row goes at next poll; window goes Home; a running job stops with `DriveGone` |
| Two volumes of one disk mounted | Both go (D5); a volume mounted inside the other gives `EBUSY` (kernel rule) |
| A volume of `vda` (`/fat`) | Not removable: no Eject item |
| Hostile client sets a bad Files list | Dropped whole by the compositor; Files decodes again (I5) |
| Hostile client sets a valid list of the user's files | The user's Paste copies them with the user's rights; nothing gained; the progress row names what is copied |
| Non-UTF-8 path in a Files list | Copied by Files; left out of the text fallback (I6) |
| Paste with a text clipboard | Status "The clipboard holds no files" |
| Entry moved or replaced since Copy | Left out, reported `Changed` (I8) |
| Destination read-only, full, the Trash, or inside the source | Refused by `Operations::Copy` or stopped by the engine; alert with `Describe` |
| Session ends during a copy | `~View` cancels and drains (I12) |
| `eject` blocks on a slow flush | The window stops responding for that long (D6); measured in the smoke case |
| Old client (version 10) | Refused at `Hello` by the version check |

## Tests

Host unit tests, tags `[files]` plus `[eject]`, `[paste]` or `[clipboard]`:

- **T1** (I1). `RemovableDiskOf` and `BuildPlaces`: `sda1` under `sda removable rw` gives `sda`; under a `vda` line ""; under `sda ... ejected` ""; a source missing from the file ""; a mount labelled `../etc` at `/media/sda1` still gives `sda`; a volume line before any disk line "".
- **T2** (I2, I3). `JudgeEject` over every combination of disk, right and job.
- **T3** (I2, I3, I4). View over a fake `Services` with a call log: no right means `Eject` never in the log and the alert text checked; a listing in progress on `/tmp/usb` closes the model before `Eject` in the log; success with the folder at `/tmp/usb/x` ends at Home; `EBUSY` checks the alert and the folder is unchanged; a volume vanishing from `Mounts()` leads Home at the next poll.
- **T4** (I5). Wire: `ValidClipboardChunk` accepts kinds 0 and 2, refuses 1, 3, 255, bit 4 and bit 16; the assembly drops a set whose kind changes mid-set; Text with invalid UTF-8 is dropped; Files with non-UTF-8 bytes passes the assembly; NUL is dropped for both; `AllOpcodes` unchanged; a `Version` mismatch is refused.
- **T5** (I5, I7). `ClipboardStore` and server: a Files set that `DecodeFileList` refuses leaves the old text and kind; a good Files set changes `Generation()`; `ClipboardData` carries kind 2 in every chunk of a 3-chunk answer; set and get without the keyboard or while closed are ignored; the random-request simulation includes kind bits.
- **T6** (I5, I6, I14). `UI::Clipboard` over a fake remote: `SetFiles` sends kind 2 and `AskContent` gives the same entries; `Ask` of a Files kind gives paths with a non-UTF-8 path left out; `Deliver` of a bad Files list gives the callback an empty Text content; `SetFiles` of an entry with `\n` returns false and the clipboard is unchanged.
- **T7** (I5, I7). Two clients through `fake_peer` or the server: A copies a Files list with focus; B with focus gets it; B without focus gets nothing.
- **T8** (I14). `EntryOf`: the path is joined and normal; a selection in `/` is handled; a control character fails and the view leaves the clipboard unchanged.
- **T9** (I8, I9). View paste over `FakeFiles`: a changed node is not copied and is reported `Changed`; a text clipboard shows the status sentence and starts no job; a second `Super+V` while a job runs creates no second job; paste in the Trash and on a read-only volume is refused.
- **T10** (I10). A fake clock moves 1 ms per fake call: no tick passes `SliceMs` plus one step's calls; a 1 MiB copy takes many ticks and the fake host paints between them.
- **T11** (I11, I12). Progress row: visible only while the job exists; the bar value never decreases; Cancel leads to `Cancelled`, the row hides and the report title is checked; the `Planning` text and the label after `Done` are checked.
- **T12** (I11). `Denied` on one source file: exactly one dialog opens and no fake call happens while it is open; Continue counts `skipped` 1; Stop gives `Stopped` and no partial file; Cancel while the dialog is open closes it and the job is `Cancelled`.
- **T13.** A source pulled (the fake's `pull_volume_at`) gives a `DriveGone` report and no dialog; a destination pulled gives a report line naming `left`.
- **T14** (I12). `Super+W` during a copy asks "Stop copying?": Keep Copying lets the job go on; Stop Copying runs the finish callback only after a final state with no open handles in the fake; destroying the `View` mid-file leaves no open handles and no partial file.
- **T15** (I13). A `MenusFor` table over every input; the view rebuilds menus only when `MenuState` changes (a counter on the menus callback).
- **T16.** `Super+C`, `Super+V`, `Ctrl+C` and `Ctrl+V` act on the grid; with the path field focused, `Ctrl+C` copies text and puts no Files kind on the clipboard.

Smoke on both architectures (new case `apps_files_usb`, `APPS_PART=files-usb`, case number chosen when started; matrix cases for the GUI queue are above 400, this lane uses the next free number in the existing range). It reuses `FilesStick` (FAT `sda1` at `/tmp/usb`); the session is not a person's, so Files holds `Mount`. A `uitest` script with the Tester role drives the window:

- **S1** (U4). Select `hello.txt` in Home, `Super+C`, open the `usb` place, `Super+V`; wait until the progress row has gone. Select the stick's small file, `Super+C`, open Home, `Super+V`.
- **S2** (U2). Right-click the `usb` row, choose Eject. Pass when the serial log has `Storage: sda: ejected, safe to unplug`; Files' `--log` shows a `places` line without `/tmp/usb`; and a new log line `mounts` with the raw `/proc/mounts` text read after the eject has no `/tmp/usb` row.
- Host checks after the run: `mtype` of `hello.txt` from `files-usb.img` equals the root image's `hello.txt`; `debugfs cat` of the copied file in `/home/feather` equals `SMALL_CONTENTS` (`create_usb_disks.py`); `e2fsck` clean, and `fsck.fat -n` when present.

Mutations (at most two per risky step): **M1** (U4a) `ClipboardStore` skips `DecodeFileList` for Files: caught by T5. **M2** (U4a) the assembly ignores a kind change: caught by T4. **M3** (U4c) `StepCopy` runs `Step` until the job ends, no budget: caught by T10. **M4** (U4c) Close finishes without draining: caught by T14.

## Steps

Each step is one worker, about 100 calls at most, committed green (`quality.sh check` with both architectures built, the unit tests it touches; smoke as listed). The full matrix runs once at the end of the lane (owner, 2026-12-12), not per step.

1. **U2a. Pure eject parts.** `places.{h,cpp}` (`source`, `disk`, `RemovableDiskOf`, the `BuildPlaces` argument), `transfer_ui.{h,cpp}` (`JudgeEject` only), `view.h` (the `Services` additions), `files_app.cpp` (`SystemServices`: `/proc/partitions`, `feather_credentials`, `eject`, `clock_gettime`), `files_fake.h` and the view tests' fake `Services`. Tests T1, T2.
2. **U2b. Eject in the view.** `view.{h,cpp}` (`PlaceList`, File menu and `Super+E`, E5 to E7, the `mounts` log line in `files_app.cpp`). Test T3. Smoke S2 alone first (`APPS_PART=files-usb`, the eject half), x86-64 then aarch64.
3. **U2c (optional, D4). A row button.** `ListView` trailing glyph (`SetTrailing(index, glyph, label)`, `SetOnTrailing`), paint, pointer, semantic child; Files uses it on volume rows; a scene golden.
4. **U4a. The kind on the wire.** Risky (untrusted input, protocol). `clipboard_messages.{h,cpp}`, `messages.h` (`Version` 11), `compositor/clipboard.{h,cpp}`, `server.cpp`, `ui/application.cpp`, `ui/clipboard.{h,cpp}`, `wintest_hostile.cpp`. Tests T4 to T7; mutations M1, M2. Smoke `COMPOSITOR` and `APPS` (text copy and paste unchanged) on both architectures.
5. **U4b. Copy and Paste wiring.** `transfer_ui` (`EntryOf`, `MenusFor`), `view.{h,cpp}` (Edit menu, context items, the chords, P5 to P8, P15, the `DirectorySource&` argument), `files_app.cpp`. The report at this step is a plain alert. Tests T8, T9, T10, T15, T16.
6. **U4c. Progress, question, report, close.** `transfer_ui` (`ProgressText`, `ProgressMilli`, `ReportLines`, `QuestionBody`), `view.{h,cpp}` (P9 to P13). Tests T11 to T14; mutations M3, M4. Smoke S1 and S2 on both architectures.

Order: U2a, U2b, (U2c), U4a, U4b, U4c. U4a shares no file with U2a or U2b and may run in parallel; its merge goes first if both are in flight, because of `Version`.

## Owner decisions (answered 2026-12-12)

D1 to D18: accept all recommendations (direct eject only with `Mount`, else an alert naming `sudo eject <disk>`; session op later; "in use by another program"; context menu, File > Eject and `Super+E` first, row button optional; no question for a two-volume disk; synchronous eject; kind in flag bits 8 to 15 with `Version` 11; toolkit text fallback; the keyboard's owner reads a Files kind; no `ClipboardChanged` now; `Super` keys plus `Ctrl` in the grid; modal question dialog; ask "Stop copying?" on close; one item at a time; go Home when a volume vanishes; no Cut or move; Copy disabled in the Trash; one alert of at most 8 lines).

## As built (2026-12-12)

Steps U2a, U2b, U4a, U4b and U4c are done on `feat/files-usb-ui`. U2c (the row button) is done on `feat/eject-buttons`: `ListView::SetTrailing`, a new `eject` glyph (also in the wire's glyph list and the prototype), and a tree golden `files_eject_button`. The wire `Version` is 11. Unit tests: 6009 pass. Smoke `APPS_TEST=ON APPS_PART=files-usb` (case `apps_files_usb`: S1 copy and paste both ways, S2 eject) passes on x86-64 and aarch64. Mutations M1 to M4 were all caught. Not run: the full matrix (one combined run later) and real hardware.

Departures from the design:

- The volume-row `ListView` subclass (the design's `PlaceList`) is named `PlaceRows`, in `view.cpp`.
- The `CopyTouches` stub of U4b became `JobTouches` in U4c (a volume check against the job's subjects and destination).
- Escape on the question dialog is Cancel (it ends the job as `Cancelled`), not Continue.
- `ReportLines` has a `changed` parameter: the count of entries left out because their node changed since Copy (I8).
- A Files clipboard `Get()` gives paths (`FileListText`), so a text paste of a Files kind inserts one path per line (P4).

Limits that stay: apps started by `desktop` never hold `Mount`, so Eject works only in a session that holds it (the smoke runs `desktop --user root` and starts Files with `--start-assistive`, since the compositor's children have been confined to its view since the views change); elsewhere Files shows the E3 alert.
