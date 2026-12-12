# Screenshots and input injection (M49 P0)

Written 2026-12-09 for `docs/plans/m49.md`, task P0. The plan's "Rules" bind this design. Amended 2026-12-09 to the owner's answers (`docs/plans/m49.md`). References are to the tree at `6fe39466`.

## 0. Decided

Owner, 2026-12-09. The Q numbers are the P0 questions, and later sections cite them.

- **Q1.** Super+Shift+3 captures the screen and Super+Shift+4 a selection. Control+digit switches the workspace; pressed during a title-bar drag, the dragged window goes along (5.2). Super+digit and Super+Shift+digit are removed. Print Screen (`KEY_SYSRQ`, 99) is an alias for Super+Shift+3, and Shift+Print for Super+Shift+4 (owner, 2026-12-09). A registered shortcut needs Super, so the compositor maps Print to the shell's registration of the matching Super chord; the wire does not change. Super+Shift+5 is deferred.
- **Q2.** `~/Screenshots`, with a Settings entry to change the folder (5.3).
- **Q3.** `RoleCapture`, held by the `screenshot` program for a launch the user made. The owner may override this later.
- **Q4.** `screenshot` run from a Terminal is refused. A consent prompt comes later.
- **Q5.** Fixed-Huffman deflate.
- **Q6.** As macOS: shadow by default, Alt for none, no pointer, no menus. `uitest` defaults to no shadow.
- **Q7.** Injection is allowed while the screen is closed, in test builds. Capture stays refused.
- **Q8.** `Version` goes from 6 to 7 once, in P1, with P4's numbers reserved.
- **Q9.** The notice has a "Show" action that opens Files at the folder (5.4).
- **Q10.** A screen beyond the buffer limits is not captured, and the program says so.

An image viewer is in `docs/ideas.md`, not in M49.

## 1. Goals and non-goals

**Goals**
1. One capture request in the compositor, `Capture`, used three ways:
   - the user's screenshot (P2), through the `screenshot` program that `desktop` launches;
   - `uitest screenshot` (P3), through the Tester;
   - the host harness `Scene`, which goes through the same `Round` code.
2. Pixels go into a buffer of the asking client. The compositor allocates nothing in proportion to the pixels, and writes no file.
3. A PNG writer in `src/user/graphics/`, host-tested, written by us, that encodes row by row.
4. Input injection in test builds only (P4): keys, pointer moves, buttons and wheels. It enters the seat through `Seat::KeyEvent` and `Seat::MouseRecord`, the entry points of the real devices, so shortcuts, focus, grabs and double clicks behave as they do for a device.

**Non-goals in M49**
- A screenshot folder typed or picked freely (5.3), and a screenshot during a drag, the switcher or the overview (5.2).
- The pointer in a capture, a clipboard picture (the clipboard is text only, `docs/limits.md`), the Super+Shift+5 toolbar, timers, a thumbnail after the shot, video, and `pHYs` density chunks. All of these are deferred.
- Injection in production builds, and injection of text (only key codes).
- Zoom (Y4 is not built). A capture is always of the unzoomed scene.

## 2. Facts checked in the code

| Question | Fact | Where |
|---|---|---|
| Can the compositor write a user's file? | It runs as uid 0 with `seat service signal`; S4 plans the view `/system:r /dev/fb0:rw /dev/mouse:r`. A root write into the user's home is open to a link the user planted, and gives a root-owned file. **No.** | `docs/design/security.md` 5.10 |
| As which user do the shell and apps run? | The user. The shell has `signal ipc power service`; apps have no `Service`. | `session/roles.cpp:132-164` |
| Does the protocol send descriptors to clients? | No. `SocketPeer::Read` closes any descriptor that arrives. Descriptors go only from the client to the server, with `CreateBuffer`. | `client/peer.h:36`, `socket_peer.cpp:145` |
| Can the compositor draw chosen nodes into a buffer? | `Scene::Snapshot(nodes, count, x, y, argb)` draws them bottom to top, as `Paint` would, into a valid premultiplied ARGB surface no larger than the output, at most 4096 nodes. `Desk::NodesOf` gives a window's shadow, frame and content, and `BoxOf` its box with the shadow. `SnapshotFade::Capture` already uses both. | `scene/scene.h:156-162`, `desk.cpp:543-568`, `effects.cpp:165` |
| Pointer | The pointer is drawn into the back buffer after `Paint` (`Stage::Compose`). `Snapshot` never includes it. | `stage.cpp`, `cursor.h` |
| Limits on a client's buffers | 16 buffers, 64 MiB mapped, a side of at most 4096, at most 16 M pixels. | `wire/messages.h:41-46` |
| Memory objects | At most 65536 pages each, and half the frames in all. A process has at most 16384 pages (64 MiB). An object is sized once and never shrinks. | `docs/limits.md`, security.md "Memory objects" |
| Deflate or zlib in `src/` | None. `UITest::WritePng` writes stored blocks; it has its own CRC-32 and Adler-32 (`render_support.h:297-399`). `fs/core/common/crc` is CRC-32C, not PNG's CRC. | |
| File calls | `open` with `O_CREAT O_EXCL O_NOFOLLOW O_CLOEXEC` decided by the kernel; `rename` atomic on ext2/3/4 and tmpfs, not on FAT16 (but it never loses the source). No `fsync` and no `fchmod`. `localtime` is `gmtime`. | `docs/posix.md:140, 205, 220, 254-256` |
| Roles | `RoleTester` = 32 exists in test builds only. `RoleNeeded(opcode)` is checked at every request. A registry entry's `role=` grants only `settings` today. A launch carries `GrantByUser`. | `session/control.h:14-37`, `server.cpp:57-82, 1403`, `launch_plan.cpp:128`, `supervisor.cpp:1342` |
| A window's identity | `ShellWindow` (object: the `SurfaceId`) gives the shell each window's id and box. Access window 0 lists windows with `sub = surf->id`, and `uitest` keeps it as `WindowInfo::handle`. | `shell_messages.h:398`, `server_access.cpp:198`, `guest_backend.cpp:116` |
| Device input | Keys: `Seat::KeyEvent(code, kind, modifiers, time)`, with the modifiers after the event as the kernel's `Keyboard::Modifiers` computes them. Modifier keys arrive as key events of their own. Pointer: `MouseRecord` takes `EV_ABS` 0..32767 (`MapAbsolute`), `EV_REL`, `EV_KEY` `BTN_*` and `EV_SYN`, and applies a report at `SYN_REPORT`. | `seat.h:135-137`, `seat.cpp:29-38, 251-371`, `kernel/input/keyboard.cpp:163-186`, `kernel/framebuffer/graphics_mode.cpp:193` |
| Do table keys reach the desk during a drag? | Yes. `Seat::KeyEvent` calls `TakeKey` whatever the pointer grab is; `Desk::TakeKey` then takes and ignores every table key while `m_grab.active`. A key the shell registered is ignored too (`TakeRegistered`). | `seat.cpp:384-420`, `desk.cpp:2923, 3035` |
| Control and Alt as Super (`--ctrl-alt-super`) | With the real Super bit absent, `ModifiersBesideSuper` strips Control and Alt together. A lone Control is not Super. | `seat.cpp:74`, `shortcuts.cpp:58` |
| Settings controls | `Choice` and `Switch` only. No text field or folder picker. The shell owns `~/.config/desktop.conf` and answers a key only if it is in `KnownKeys`. | `settings/panes.h`, `shell/settings.cpp:290` |
| Notice actions | The shell's own notices have one button (`NoticeAction`). An app's `Notify` has none: `flags` allows only `NoticeReplaces`. Its queued notice is delivered even after the sender has left. | `shell/notices.h:32`, `shell_messages.cpp:183`, `server.cpp:3331` |
| Files at a folder | `files` starts in the folder its launch note names; the shell's `OpenTrash` uses this. | `files_app.cpp:36-48`, `shell_app.cpp:1566` |
| Free opcodes | Requests 39 to 42 and 45 to 47 (33 to 36 are M44's). Events 146 and 147 (139, 140, 142 and 143 are M44's). | `wire/messages.h:13-18, 56-166` |

### 2.1 Why the pixels go to a buffer, not a file

The other choice was a file that the compositor writes: the requester passes an open descriptor, and the compositor encodes and writes into it.
- It would make the compositor encode (seconds at `-O0` under TCG) and write to a disk, inside its loop.
- Server-to-client descriptors would not be needed, but client-to-server ones would for a new kind of object.
- It protects nothing: the requester opened the file and can read it back.

A buffer costs the compositor one `Snapshot` per capture and moves encoding and disk writes into a process of the user, at the user's own rights.

## 3. The capture primitive (P1)

### 3.1 Wire

New header `wire/capture_messages.{h,cpp}`, included from `messages.h:497-500`. The numbers:

```cpp
// Requests
Capture       = 39, // object 0; RoleCapture (by the user) or RoleTester
InjectKey     = 40, // object 0; RoleTester, test builds only (P4)
InjectPointer = 41, // object 0; RoleTester, test builds only (P4)
// Events
Captured = 146,     // object 0, to the asker
Injected = 147,     // object 0, to the Tester (P4)

constexpr uint32_t CaptureScreen = 1, CaptureWindow = 2, CaptureRectangle = 3;
constexpr uint32_t CaptureNoShadow = 1;                // Capture::flags, CaptureWindow only
constexpr uint32_t CaptureDone = 1, CaptureClosed = 2, CaptureNoWindow = 3, CaptureTooSmall = 4,
                   CaptureBusy = 5, CaptureEmpty = 6, CaptureGone = 7, CaptureRate = 8;
constexpr uint32_t CapturedOpaque = 1;                 // Captured::flags: every alpha is 255
constexpr uint32_t CapturesPerSecond = 4;              // a RoleCapture holder's; none for the Tester

struct Capture {
    static constexpr Opcode Op = Opcode::Capture;
    uint32_t serial;
    uint32_t buffer;  // a buffer of the client's: live, PremultipliedArgb, on no surface
    uint32_t kind;    // CaptureScreen .. CaptureRectangle
    uint32_t window;  // a SurfaceId for CaptureWindow, else 0
    int32_t x, y, width, height; // CaptureRectangle, output pixels; else all 0
    uint32_t flags;   // CaptureNoShadow; other bits 0
};  // size 36; offsets 0, 4, 8, 12, 16, 20, 24, 28, 32; no string

struct Captured {
    static constexpr Opcode Op = Opcode::Captured;
    uint32_t serial;
    uint32_t status;  // CaptureDone .. CaptureRate (ValidCaptureStatus)
    int32_t x, y;     // where the picture lies in the output; 0 unless Done
    uint32_t width, height; // Done: the pixels written; TooSmall: the pixels needed
    uint32_t flags;   // CapturedOpaque
};  // size 28; offsets 0, 4, 8, 12, 16, 20, 24; no string
```

**Pixel layout in the buffer.**
- `width * height` premultiplied ARGB pixels from byte 0, row after row.
- The row stride is the captured `width`, not the buffer's width, because `Surface::View` has no stride.
- Bytes past `width * height * 4` are not written.

**Pure checks** in `capture_messages.cpp`, used by both ends:
- `ValidCapture`: a known kind; `window` is 0 unless the kind is `CaptureWindow`; the rectangle is all 0 unless the kind is `CaptureRectangle`, and then width and height are 1 to `MaxBufferSide` and x and y within ±`Graphics::Region::Limit`; flags are 0 or `CaptureNoShadow`, and `CaptureNoShadow` only on `CaptureWindow`.
- `ValidCaptured`.

**Following the skill** (`.claude/skills/add-protocol-request/SKILL.md`):
- `Layouts` rows: 39, 40 and 41 as requests, 146 and 147 as events.
- `Body` members.
- `AllOpcodes` and `RequestCount` in `wire_tests.cpp`.
- `fake_peer.h` answers `Capture` with a scripted `Captured`.
- `Version` 7 (Q8), and the comment at `messages.h:13-17` updated.

### 3.2 Server

- **Role.** `RoleCapture = 64` in `session/control.h`, in `GrantableRoles` in both builds, and not in `RolesNeedingService`.
  - `RoleNeeded(Capture)` is `RoleCapture | RoleTester`.
  - A RoleCapture holder must also be `ByUser` (Q3 A). The pure predicate is `CapturePermitted(uint32_t roles, bool by_user)` in new `compositor/capture_policy.{h,cpp}`, next to `time_policy`.
  - Without the role, the answer is `Error NotPermitted` and the connection ends (as M42 I13).
- **Registry.** `role=capture` is parsed (`registry.cpp:350`), and `LaunchPlan` passes `RoleCapture` (`launch_plan.cpp:128`).
- **Client state.** In `Server::Client` (`server.h:734`):
  - `bool capture_pending`;
  - `Wire::Capture capture`;
  - `int64_t capture_times[CapturesPerSecond]`, a ring of real times.
- **`OnCapture(client, body)`** in new `compositor/server_capture.cpp`. In this order:
  1. A body that is not `ValidCapture` is `BadMessage`.
  2. An unknown buffer is `BadObject`.
  3. A buffer that is not `PremultipliedArgb`, or that is `current_on` or `pending_on` a surface, is `BadObject` ("capture into a buffer in use").
  4. A second capture while one is pending is answered `CaptureBusy`.
  5. A RoleCapture holder past `CapturesPerSecond` in the last 1000 ms of real time is answered `CaptureRate`.
  6. Otherwise the request is kept. Nothing is drawn here.
- **`Server::NextCapture(ClientId*, Wire::Capture*)`** returns the oldest pending capture, by arrival. `AnswerCapture(client, Captured)` sends the answer and clears the pending capture.
- **A client that goes** drops its pending capture. `DestroyBuffer`, and `Attach` of the buffer, do not cancel it; the run (3.3) answers `CaptureGone` instead.

### 3.3 Round: where the capture runs, and what it costs

`Round::Finish` (`round.cpp:85`) runs at most one capture per wake, `Round::RunCapture(ui)`. It sits after `if (FrameDue(ui)) Frame(ui);` and before the first `m_server->Flush()`, so the answer leaves in the same wake.

`RunCapture`:
1. If the server is `Closed()` (any phase but Active, `server.cpp:371`), or the output is not shown (`RoundHost::MayPresent()` is false), the answer is `CaptureClosed`. This is checked here, when the pixels would be read, not when the request arrived (I2).
2. Look the buffer up again. If it is gone, not live, or on a surface now, the answer is `CaptureGone`.
3. Choose what to draw:
   - **Screen:** `Scene::VisibleNodes()` (every visible node, in all layers), at the origin, with the output's size.
   - **Rectangle:** the same nodes, with the rectangle cut to the output. An empty cut is answered `CaptureEmpty`.
   - **Window:** the new `Desk::CaptureNodes(SurfaceId, bool shadow, std::vector<NodeId>*, Graphics::Rectangle*)`, from `NodesOf` and `BoxOf`, or `entry.rectangle` without the shadow, cut to the output. It is false for a surface that is not a window entry, or that is not applied, visible and on the current workspace; the answer is then `CaptureNoWindow`. Layers, popups, tooltips and lock surfaces are not window entries.
4. If the buffer holds fewer pixels than `width * height`, the answer is `CaptureTooSmall` with the size needed.
5. Draw into a `view` over the buffer's pixels. A screen or rectangle capture uses `Scene::SnapshotXrgb(nodes, count, x, y, &view)` with an XRGB view and then sets every alpha to 255. A window capture uses `Scene::Snapshot` with a `PremultipliedArgb` view. If the draw fails, the answer is `CaptureGone`.
6. Answer `CaptureDone` with `CapturedOpaque` for screen and rectangle captures, and for a window capture without a shadow whose frame claims its whole box opaque. Otherwise the flag is 0.

**Cost.** One capture costs one `Snapshot` of what it covers. For the screen that is about one full-damage `Paint`. It runs at most once per wake, after the frame of that wake, so it can delay the next frame by its own time and no more. A RoleCapture holder can cause at most 4 a second. `--stats` (`FrameStats`) gains a line `capture <us>` so P1 can measure it at 1920x1080 in Debug and Release. **Target:** at most one full-damage frame's time. If that is missed, the finding is recorded; it is not hidden.

**Why `Snapshot` and not the back buffer.**
- The back buffer has the pointer drawn in.
- It may be one frame behind the scene.
- It is compositor memory, so reading it would need a copy whose size depends on the request.

`Snapshot` is a pure function of the scene (I3). Its premise, that "drawn as `Paint` would" holds for the whole output, is tested by T3. If T3 cannot pass, the fallback is to copy from the back buffer after `Compose`, with `Cursor`'s saved pixels put back over the pointer's rectangle in the copy. That costs a step in `Cursor` and changes nothing else in this design.

**Under held compositor time.** `Finish` runs at every wake whatever the hold, so a capture is answered at once. To get a settled picture, the Tester sends `Advance(0)` until the answer has no `Worked`, `FrameOwed` or `Transition` flag (C3's `WaitIdle` rule), and captures after that (section 6).

**As built (P1b-2).**
- `Desk::CaptureNodes` has a fifth argument, `opaque` (frame without rounded corners and XRGB content, no shadow). Without a shadow the shadow node is left out of the list.
- A window a transition has veiled is `CaptureNoWindow`: its nodes are hidden, so the picture would be empty.
- A picture with a side above `MaxBufferSide` is `CaptureTooSmall`, whatever the buffer's pixel count.
- The stats line is `compositor: stats capture n N median M p95 P max X`, printed only for a stretch with captures.
- T2 to T8 are in `tests/unit/scene/capture_tests.cpp`, under the real `Round`.
- `Transport::Map` takes `writable`: ARGB buffers are mapped for writing, XRGB ones stay read-only. The host fakes give writable memory either way, so the tests check the flag.
- `Scene::SnapshotXrgb` was added (owner's decision). T3 did not pass with an ARGB view: `BlendColor` rounds twice for an ARGB target (`Premultiply`, `OverArgb`) and once for XRGB (`MixPixel`), so shadows and anti-aliased edges differed from `Paint` by 1 or 2 per channel. Window captures stay ARGB and may differ from the screen by that rounding. The back-buffer fallback was not needed.

### 3.4 Client library

In `client/connection.{h,cpp}`:
- `bool Capture(uint32_t serial, uint32_t buffer, const Wire::Capture& what)`;
- `Listener::OnCaptured(const Wire::Captured&)`, with an empty default.

The caller makes the buffer with the existing `CreateBuffer` path, with `FormatPremultipliedArgb`, of the output's size. The output's size is known from `Output`.

**As built (P1b-1).**
- 40, 41 and 147 are `Opcode` values with no `Layouts` rows, so the decoder refuses them until P4 adds rows and bodies.
- No public path made a buffer outside a window, so `Connection` gained `CreateCaptureBuffer` and `DestroyCaptureBuffer`.
- The rate ring is per connection, as 3.2 says: a process with several connections has one rate for each.

## 4. The PNG writer (P1)

New in `src/user/graphics/`, in `featheros_user_support` and the unit tests. No allocation grows with the image beyond one row and the fixed tables below.

```cpp
namespace FeatherOS::Graphics {
class ByteSink { public: virtual ~ByteSink() = default; virtual bool Write(const uint8_t* bytes, size_t count) = 0; };

uint32_t Crc32(const uint8_t* bytes, size_t count, uint32_t crc = 0);     // PNG's (IEEE, reflected)
uint32_t Adler32(const uint8_t* bytes, size_t count, uint32_t adler = 1);

// A zlib stream (RFC 1950) of fixed-Huffman deflate (RFC 1951, BTYPE 01), greedy LZ77.
class Deflater {
public:
    explicit Deflater(ByteSink* sink);
    bool Feed(const uint8_t* bytes, size_t count);  // false: the sink failed; nothing more is written
    bool Finish();                                  // the last block, its end code and the Adler-32
    static constexpr size_t Window = 32768, HashBits = 15, ChainLimit = 32, MinMatch = 3, MaxMatch = 258;
};

enum class PngResult : uint8_t { Ok, More, BadImage, WriteFailed };
struct PngImage { const uint32_t* pixels; int32_t width, height, stride; PixelFormat format; };
class PngWriter {
public:
    PngResult Begin(const PngImage& image, ByteSink* sink);  // checks, chooses RGB or RGBA, writes signature and IHDR
    PngResult Step(int32_t rows);                            // More until the last row, then Ok (IDAT tail, IEND)
};
PngResult WritePng(const PngImage& image, ByteSink* sink);   // Begin, then Step until done
}
```

**Byte layout.**
1. The signature `89 50 4E 47 0D 0A 1A 0A`.
2. `IHDR` (13 bytes): width and height big-endian, bit depth 8, colour type 2 (RGB) or 6 (RGBA), compression 0, filter 0, interlace 0.
3. One or more `IDAT`, each with at most 65536 data bytes, flushed whenever the chunk buffer fills.
4. `IEND`.
5. Each chunk is: length (big-endian), type, data, then CRC-32 of the type and data.

**The zlib stream.**
- The header is `78 5E`.
- Deflate output is fixed-Huffman blocks: a new block per `Feed`, the last one with `BFINAL`.
- It ends with Adler-32, big-endian.

**Colour.**
- `Xrgb`, or premultiplied ARGB in which every alpha is 255, gives RGB. `Begin` scans the image once to decide.
- Otherwise RGBA, with each channel un-premultiplied as `(c * 255 + a / 2) / a`, and 0 where alpha is 0.

**Filters.** Each row picks None, Sub or Up by the smallest sum of absolute values of the filtered bytes (taken as signed). The choice is deterministic.

**Bounds.**
- `BadImage` for: null pixels, a width or height outside 1 to `MaximumDimension` (16384), a stride below the width, or a format that is not one of the two.
- Fixed memory: about 64 KiB of window (two copies), 128 KiB of hash heads and 128 KiB of chains, a 64 KiB chunk buffer, and two rows of at most 16384 * 4 + 1 bytes.
- The match search looks at no more than `ChainLimit` candidates per byte, so the work is linear in the input.

**The harness.** `UITest::WritePng` (`render_support.h:322`) becomes a file sink over `Graphics::WritePng`, so the harness's pictures are compressed too. Goldens are checksums of surfaces, not PNG bytes, so none move.

**Steps.** The `screenshot` program calls `Step(64)` in a loop between flushes of its own connection, so the compositor's pings are answered during a long encode. `uitest` calls `WritePng` directly.

**As built (P1a).**
- `Begin` returns `Ok`; a failed allocation of the fixed memory gives `WriteFailed`.
- `Feed` cannot know it is the last, so `Finish` writes an empty block with `BFINAL`.
- `Deflater` also has `Valid` and `LongestChain` (T11).
- The harness passes its surfaces as `Xrgb`, so its pictures stay RGB.

## 5. The user tool (P2)

The flow:

1. **Key.** The shell registers Super+Shift+3 and Super+Shift+4 with `RegisterShortcut` (`shell_messages.h:237`), with the flag `ShortcutInDialog`. This needs 5.2's table change, which frees the digits in `IsTableKey`. The compositor sends `Shortcut{id}`. Print and Shift+Print (no other modifier) are taken by the compositor and send the id registered for Super+Shift+3 and Super+Shift+4, under the same conditions; with no shell registration they reach the client.
2. **Whole screen (3).** The shell asks `desktop` to launch the registry entry `screenshot` (flags `hidden`, `role=capture`) with the launch note `screen to=PLACE`, where PLACE is the `screenshot.folder` setting (5.3). A shell launch carries `GrantByUser`.
3. **Selection (4).**
   - The shell maps a full-screen layer `LayerModal` with `KeyboardWhileMapped`, with no scrim. It draws a crosshair and the dragged rectangle with its size.
   - Space switches to picking a window: the window under the pointer is tinted, from the shell's `ShellWindow` boxes.
   - Esc cancels.
   - A release ends a drag, and the note is `rect X Y W H`. A click in window mode gives `window ID`, or `window ID noshadow` with Alt (Q6). Each note ends in `to=PLACE`.
   - The shell unmaps the layer and commits before it launches. The capture runs in a later wake, and the scene no longer has the layer by then.
4. **The `screenshot` program** (`src/user/screenshot.cpp`, with `src/user/screenshot/{note,saver}.{h,cpp}` in `featheros_user_support`):
   - It reads the note: `screen`, `rect X Y W H`, or `window ID [noshadow]`, then an optional `to=PLACE` (5.3). A missing or unknown PLACE is `screenshots`.
   - It connects. It makes one output-sized ARGB buffer, sends `Capture`, and waits up to 2000 ms for `Captured`. On `CaptureTooSmall`, a window capture retries once with the size the answer gives.
   - It encodes and saves (5.1).
   - It posts exactly one notice through `Notify`, with `NoticeShowFolder` when the file was saved (5.4), and exits with 0 when the file was saved, 1 otherwise.
   - Run with no role (`Error NotPermitted`), it prints `screenshot: not permitted; press Super+Shift+3, or use uitest in a test build` and exits with 2 (Q4).

**The notice.** Saved: "Screenshot saved", with the file name as the body. Not saved: "Screenshot not saved", with one of these reasons:
- "the screen is locked" (`CaptureClosed`);
- "the window is gone" (`CaptureNoWindow` or `CaptureGone`);
- "the disk is full" (`ENOSPC`);
- "the folder cannot be written" (`EROFS`, `EACCES`, `ENOTDIR`);
- "screen too large to capture" (`CreateBuffer` refused);
- "took too long" (no answer within 2 s).

### 5.1 The saved file: name and write order

**Name.** `Screenshot YYYY-MM-DD at HH.MM.SS.png`, from `strftime`. `localtime` is UTC until time zones exist. The name is 37 ASCII characters, so FAT16's 63-character limit holds. On `EEXIST` the program tries `… (2).png` up to `… (99).png`, then fails with "a file of that name exists".

**Write order**, in the folder `D` (5.3):
1. `mkdir(D, 0755)`. `EEXIST` is fine. Anything other than a directory there is `ENOTDIR`.
2. **Sweep.** Delete every `D/.screenshot-<pid>.part` whose `<pid>` is not alive (`kill(pid, 0)` gives `ESRCH`). Process IDs are never reused (security.md 5.10), so a live writer's part is never removed.
3. **Write the part.** `open(D/.screenshot-<own pid>.part, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0644)`, then all of the PNG through `PngWriter`, then `close`. On any failure: `unlink` the part, and the notice says why.
4. **Reserve the name.** `open(D/<name>, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0644)`, then `close`. The kernel decides "no such name" under the volume's lock, so two screenshots in one second never take one name, and no existing file is overwritten.
5. **Rename.** `rename(part, D/<name>)` replaces the empty reservation in one call.

There is no `fsync` in libc. ext3 and ext4 commit in ordered mode, so a rename that survives a crash has its data with it. ext2 syncs every 5 s. FAT16 writes at once.

**What a crash leaves:**

| Crash during | Left behind | Next run |
|---|---|---|
| 1 or 2 | Nothing new | Normal |
| 3 | A partial `.screenshot-<pid>.part` | Swept in step 2 |
| Between 3 and 4 | A complete part | Swept: the shot is lost |
| Between 4 and 5 | A complete part and an empty `<name>` | The part is swept; the empty `<name>` stays, visible, and the user deletes it. The window is two system calls wide. |
| 5 on ext2/3/4 or tmpfs | Either the part and the empty name, or the complete file | As above, or nothing to do |
| 5 on FAT16 | The complete file, maybe with leaked clusters (`fsck.fat`); or part and name on one cluster chain (accepted limit: FAT16's rename writes the target entry before it deletes the source) | In the second state the sweep frees the chain under the name |

The final name therefore never holds a partial PNG, and no file of the user's is ever replaced (I10).

**As built (P2a).**
- The flow of step 4 is `screenshot/run.{h,cpp}`, so that host tests run it against a fake compositor (T19). The program only connects and reads the note.
- An empty note is `screen`, so that a run from a terminal asks and is refused (Q4). Any other note that does not parse exits 1 and captures nothing.
- The sweep also removes the part under the saver's own process ID: IDs restart with the system.
- Reasons the list above did not give: `CaptureEmpty` is "the area is off the screen", other statuses "the capture failed", other errors `strerror`.
- `initramfs/apps/screenshot.app` has `rights=ipc`.

### 5.2 Workspace keys (Q1)

**Table** (`wm/shortcuts.{h,cpp}`):
- `SwitchWorkspace` is a digit 1 to 9 whose modifiers, less Caps Lock, are exactly Control. `LookupShortcut` tests this before its `!super_held` return.
- Super+digit and Super+Shift+digit leave the table, with and without `--ctrl-alt-super`. `Shortcut::MoveToWorkspace` goes, also from `ActsOnWindow` and `TakeKey`. The window menu's and the shell's move actions stay.
- `IsTableKey` is then false for every digit, so the shell can register Super+Shift+3 and 4. The other Super digits reach the client.
- Under `--ctrl-alt-super`, Control+Alt+digit is nothing and reaches the client; Control+Alt+Shift+3 is Super+Shift+3.
- The "Super+Shift+N" labels go from the window menu (`wm/menu.cpp:81`) and the bar's Window menu (`shell/bar_model.cpp:96`).

**Where the key acts.** As the old digit keys: it ends dismissable shell layers, works in the overview, and is taken and ignored under a non-dismissable dialog. A digit beyond the count is taken and does nothing. On a closed screen `TakeClosedKey` does not take it, so it reaches the lock.

**During a title-bar drag** (`m_grab.active` and `m_grab.part == Wm::Part::Title`):
1. For another workspace within the count: `MoveToWorkspace(window, n)`, `SetWorkspace(n)`, then `m_manager.Focus(window)`. All three run in one `TakeKey`, so `CheckGrab` never sees the window hidden.
2. The grab goes on: the window stays under the pointer, and the release places or snaps it on workspace n.
3. `double_click` and `m_click` are cleared, so a release without motion does not maximize.
4. `StartSwitch` leaves the grabbed window out of its slide, or the window would leave the pointer for the length of the transition.

Every other table key in a grab, and Control+digit in a resize or button grab, is taken and ignored as today. A Super+drag does not carry: with Super held the chord is not Control+digit. The overview's thumbnail drag is unchanged.

**Costs of the decision.**
- No client receives Control+1 to Control+9, the terminal included. No program in `src/user/` binds them today.
- On a Mac host, macOS may keep Control+digit (Mission Control) and keeps Command+Shift+3 and 4, so in QEMU the screenshot keys are Control+Alt+Shift+3 and 4. Not verified.
- Screenshot keys do nothing during a drag, the switcher or the overview (`TakeRegistered`).

**Affected tests.**
- `wm_shortcuts_tests.cpp` (the digit rows and `ActsOnWindow`).
- `desk_tests.cpp`: the T16 and T17 workspace cases and their `Goto` and `SuperShiftTap` helpers, "a grab ignores them" (now carries), and the `Key2` taps near line 11090.
- `server_tests.cpp:12236` (Super+3 is no longer refused).
- `wm_menu_tests.cpp:69`, `bar_tests.cpp:414` (labels).
- `tools/smoke/cases/wm.py` (the workspaces parts), and any golden or smoke picture that shows either Window menu.

**Affected docs:** `design/GUI.md:375-376`, `design/gui/HANDOFF.md:39`, `design/M40.md` (1.4 and lines 407, 466), `development/shell.md:64-65`, `development/gui.md` (`WM_TEST`).

### 5.3 The folder setting (Q2)

- Key `screenshot.folder` in `desktop.conf`, added to the shell's `Settings`, `KnownKeys`, parser and writer.
- A `Choice` row in Settings, pane Desktop: "Screenshots", "Where screenshots are saved". The values are `screenshots` (default, `~/Screenshots`), `pictures` (`~/Pictures`), `documents` (`~/Documents`) and `home` (`~`).
- The shell passes the value in the launch note, so the program reads no settings file and cannot see a stale one (the shell saves after 1 s).
- **Limit:** any other folder cannot be chosen. Settings has no text field or folder picker, and building one is not in M49. An unknown value in the file is the default and one settings problem.

### 5.4 The notice's "Show" action (Q9)

An app's notice has no action today, and `screenshot` has exited when the user presses one. So the shell does the action itself, and no path crosses the wire.
- **Wire:** a `Notify` flag `NoticeShowFolder = 2`, accepted by `ValidNotify`. It is added in P1b-1 with Version 7.
- **Server:** `OnNotify` clears the flag unless the sender holds `RoleCapture`, or `RoleTester` in a test build.
- **Shell:** `NoticeAction::ShowScreenshots`, button text "Show". `NoticeModel::Post` takes the action and its target. The target is the folder of the shell's last screenshot launch, or the setting's folder if it has made none.
- **Press:** `LaunchWithNote("files", folder)`, as `OpenTrash`. The notice goes. The button works on the toast and in the notification list, also under Do Not Disturb.
- **Viewer V3 (wire Version 10):** a second flag `NoticeShowFile = 4`, valid with `NoticeShowFolder`, says the text after the first line is the saved file's base name. `OnNotify` clears it exactly as `NoticeShowFolder`. The shell keeps the name only if `Screenshot::IsScreenshotName` accepts it (the saver's own pattern, so no `/`), joins it with the folder, and the notice gets `NoticeAction::ShowScreenshot` with the file's path as target. See `docs/design/viewer-V1.md` section 10.
- A press on the toast's body sends `NotifyActivated` to a client that has left. T24 checks that this only dismisses; it is not verified today.

**As built (P2d).**
- A click without a drag, or on no window, leaves the selection open. Super+Shift+3 over the selection ends it and takes the screen.
- `desktop`'s Revoke for an exited `screenshot` can be read before its `Notify`, so the server keeps `NoticeShowFolder` for a client whose `Capture` was permitted.
- The x86 PS/2 driver did not map Print (E0 37); it does now.
- The dock lists a `hidden` app only while it has a window, so a screenshot adds no icon.
- The `SCREENSHOT` smoke does not use `uitest` or a guest `hexdump` (T20): it waits for the shell's log and reads the files from the disk.

## 6. `uitest screenshot` (P3)

`uitest screenshot [--window APP] [--shadow] FILE`, under `RoleTester`:
1. Settle: `Advance(0)` until the answer has no `Worked`, `FrameOwed` or `Transition` flag, at most 50 times.
2. A buffer of the output's size, then `Capture`: the screen, or the window `WindowsOf(APP)` names, which must be exactly one (`WindowInfo::handle`), with `CaptureNoShadow` unless `--shadow` is given.
3. `WritePng` straight to `FILE` (`O_TRUNC`; a test's own file needs no atomic save).
4. It prints `uitest: screenshot WxH checksum 0x<Surface::Checksum of the pixels>`.

It exits with 0 on success, 1 when no window or no picture came, and 2 when refused (`CaptureClosed`, `NotPermitted`).

The smoke case pins the checksum line. A host `[harness]` test captures the same window of the same program through `Scene` and pins the same checksum. That is the plan's "one picture compared with the host's", with no file copied out of the guest.

## 7. Input injection (P4, test builds only)

### 7.1 Wire

```cpp
constexpr uint32_t InjectDone = 1, InjectHidden = 2, InjectBusy = 3;
constexpr uint32_t MaxInjectQueue = 64;   // per Tester connection
constexpr int32_t MaxInjectNotches = 32;

struct InjectKey {        // one key event, as /dev/fb0 reports one
    static constexpr Opcode Op = Opcode::InjectKey;
    uint32_t serial;
    uint32_t code;        // 1 .. Wire::MaxKeyCode (0x2FF)
    uint32_t pressed;     // 0 release, 1 press; repeats are never injected
};  // size 12; offsets 0, 4, 8

struct InjectPointer {    // one report of a tablet: the state after it
    static constexpr Opcode Op = Opcode::InjectPointer;
    uint32_t serial;
    int32_t x, y;         // output pixels, each within ±Graphics::Region::Limit
    uint32_t buttons;     // held after the report: bit n is BTN_LEFT + n, n < 8
    int32_t wheel_vertical, wheel_horizontal;   // notches, |n| <= MaxInjectNotches
};  // size 24; offsets 0, 4, 8, 12, 16, 20

struct Injected {
    static constexpr Opcode Op = Opcode::Injected;
    uint32_t serial;
    uint32_t status;      // InjectDone, InjectHidden, InjectBusy
};  // size 8
```

**Who.** `InjectPermitted(opcode, roles)` in `time_policy.{h,cpp}`, renamed to `test_policy` if the worker prefers. It is true only `#if FEATHEROS_TEST_BUILD` and only with `RoleTester`. A production server answers `NotPermitted` and ends the connection, as it does for `Wait`. The handlers are compiled only in test builds.

### 7.2 Into the seat

New pure class `compositor/injector.{h,cpp}`, host-tested, owned by `Server` in test builds:
- `Queue(const InjectKey&)` and `Queue(const InjectPointer&)`. At most `MaxInjectQueue` may be queued; one more is answered `InjectBusy`.
- `Apply(Seat&, uint32_t time, int32_t width, int32_t height)` turns one queued message into the calls a device would make:
  - **A key:** `Seat::KeyEvent(code, pressed ? Press : Release, modifiers, time)`.
    - `modifiers` is computed from the keys the Injector holds, by `Keyboard::Modifiers`'s rule: left or right Shift, Control, Alt and Meta. Caps Lock is never set.
    - P4 pins whether the bit is set on the modifier's own press as the kernel does it (`keyboard.cpp:163`, `graphics_mode.cpp:193`), with a test.
    - A release of a key the Injector does not hold is dropped and answered `InjectDone`, as the kernel drops one (`graphics_mode.cpp:216`).
  - **A pointer report:**
    - `MouseRecord(EV_ABS, ABS_X, PixelToAbsolute(x, width))` and the same for Y;
    - one `EV_KEY BTN_*` record for each button bit that changed, lowest bit first;
    - `EV_REL REL_WHEEL` and `REL_HWHEEL` when they are not 0;
    - then `EV_SYN SYN_REPORT`.
- `PixelToAbsolute(p, side)` is `(clamp(p, 0, side - 1) * 32767 + (side - 1) / 2) / (side - 1)`, and 0 when the side is at most 1. Because `side - 1 <= 16383 < 32767`, `MapAbsolute(PixelToAbsolute(p))` is `p` (T13).
- `Release(Seat&, time)` happens when the Tester's connection ends. Every injected key it holds gets a release, and the button bits a report with all of them up (I13).

**Where in the round.** `Round::ApplyInput` first drains `RoundHost::ApplyNextInput` (the real devices), then calls `Injector::Apply` at most 16 times per wake, each followed by `Settle()`, as for the device input. A real report that is half read stays half read, because injection runs only between whole reports. Each applied message is answered `Injected{InjectDone}` in that wake. While the output is hidden, the seat drops input (`seat.cpp:311`), so the answer is `InjectHidden`.

**Time.** An injected event's `time` is the low 32 bits of `ui` when it is applied, compositor time. Under a hold, two clicks inside one `Advance` are therefore 0 ms apart, and `Wm::DoubleClick` (`desk.cpp:2377`) counts them as a double click. Clicks with `Advance(600)` between them are two single clicks. Real input keeps the kernel's times. Mixing the two in one test is not supported; tests touch no real device.

**Closed screen** (Q7 A): injected keys reach the lock's surface as real keys would. No exception is made, so the seat's lock rules apply unchanged.

**As built (P4a).**
- The bodies are in `wire/inject_messages.{h,cpp}`, the server's side in `compositor/server_inject.cpp`.
- The server has one Injector, for one connection at a time: another Tester connection gets `InjectBusy` while the first has anything queued or held.
- Revoking the role drops the queue and releases, as the connection's end does.
- An Advance does not step or end while an injection queued before it waits; later ones do not hold it.
- A press of a key the Injector holds is dropped and answered `InjectDone`.
- T16, the wake half of T18 and the hidden output are in `injector_tests`, which has a Round.

### 7.3 `uitest` verbs and the host twin

- **`uitest key CHORD...`**, for example `Super+Shift+3` or `Ctrl+C`. A chord is pressed modifiers first, then the key, then released in reverse order: six `InjectKey` for `Super+Shift+3`. The chord parser moves from `Scene::ParseChord` (`scene.cpp:859`) to `src/user/uitest/chord.{h,cpp}`, so the host and the guest share it.
- **`uitest click [--right] [--double] (ROLE "NAME" | X Y)`**: a move, a press and a release (twice for `--double`, inside one settle).
- **`uitest drag FROM TO`**: the press at FROM, eight moves, and the release at TO, as `Scene::Drag` does (`scene.cpp:744`).
- After each verb, `uitest` settles as in section 6, step 1. An element's centre comes from `Backend::ScreenRect`.
- **Host twin:** `Scene::Inject(const std::string& chord)` and `Scene::InjectClick/InjectDrag` send the same messages over the harness's Tester connection (`scene.cpp`, `Driver`). The existing `Scene::Key` and `Scene::Click` stay as they are, so no golden moves.

**As built (P4b).**
- `uitest dump --desktop` was added: it prints the compositor's own tree, which T22 needs to read a window's frame and minimized state.
- A click or drag target may also be a path. The messages of a chord, click and drag are built in `uitest/chord` for both sides.
- Every event of a verb is sent after one is answered `InjectHidden` or `InjectBusy`, so a pressed key is released; the exit is 2.

## 8. Invariants

Each one names the test that fails when it is broken.

- **I1. Who receives pixels.** Pixels leave the compositor only in `Captured`-answered captures. Only a client whose process holds `RoleCapture` with `ByUser`, or `RoleTester` in a test build, may ask. No other message carries pixels. T1, T2.
- **I2. Not while closed.** No capture is drawn while `Closed()` or while the output is hidden. This is checked when the capture runs, not when it is asked for. A curtain, lock or greeter surface is never in a capture. T4.
- **I3. A capture is what the screen shows.** A screen capture equals `Stage::Compose` of the same scene into a fresh surface, without the pointer (`guirender desktop`'s path), pixel for pixel. A rectangle capture is the same picture cut. **Riskiest of the capture part.** T3.
- **I4. A window is only itself.** A window capture holds that window's shadow, frame and content, and nothing of another window, a popup, a layer or the pointer. T5.
- **I5. Bounded.** Each client has at most one pending capture. At most one capture runs per wake. A RoleCapture holder gets at most 4 per second. The compositor allocates nothing that grows with the pixels: it draws into the client's buffer. T6.
- **I6. Buffer safety.** The compositor writes only the first `width * height * 4` bytes of the named buffer, and only when the buffer is live, ARGB and on no surface when the capture runs. No size or index it uses is read from client memory. T7. *(Mutation, P1: skip the "on a surface" check at run time.)*
- **I7. Protected content as drawn.** A field with `Protected` appears as its bullets. The capture has no other source than the scene, so there is no path to the value. T8.
- **I8. Valid PNG.** For every image and format, decoding the output gives the input exactly (RGB or un-premultiplied RGBA), and an outside decoder accepts it. T9, T10. *(Mutation, P1: an off-by-one in the length-code table.)*
- **I9. Bounded encoder.** The encoder's memory does not grow with the height. Its work per input byte is bounded by `ChainLimit`. A 16384-pixel row encodes. T11.
- **I10. The saved file.** After any crash, the final name holds nothing, 0 bytes (only between steps 4 and 5), or a complete PNG. An existing file is never replaced. A live writer's part is never swept. T12.
- **I11. Injection is test-only and Tester-only.** A production build refuses `InjectKey` and `InjectPointer` with `NotPermitted`. A test build refuses them without `RoleTester`. T14.
- **I12. Injection is a device.** Injected input reaches clients and the desk only through `Seat::KeyEvent` and `Seat::MouseRecord`, as whole reports. An injected sequence and the same sequence through `Scene::Report` give the same seat calls. T13, T15. *(Mutation, P4: call `SeatHost::Key` directly instead.)*
- **I13. Every press gets its release.** When the Tester's connection ends, every injected key it holds is released and every injected button goes up. T16.
- **I14. Injected time and modifiers.** `time` is the low 32 bits of `ui` when applied. `modifiers` follow from the injected modifier keys held, never from the message. T15, T17.
- **I15. No stalled frame.** At most 16 injections and one capture run per wake. A flood is answered `Busy` and never ends the wake late. T6, T18.
- **I16. Every user capture is told.** Each run of `screenshot` that sends `Capture` posts exactly one notice, saved or not saved. T19.
- **I17. Workspace keys.** Only Control+digit switches by key. During a title-bar drag it takes the dragged window, which stays under the pointer, grabbed and focused. No other grab changes workspace by key. T23.
- **I18. Show is the shell's.** Only a capture or Tester client can give a notice the button, and the folder it opens comes from the shell, never from the message. T24.
- **I19. A fixed folder set.** The saved file lies in one of the four folders of 5.3, whatever the settings file or the note says. T25.

## 9. Edge cases

| Case | Result |
|---|---|
| `Capture` from a client without a role, or with `RoleCapture` from a launch a program asked for | `Error NotPermitted`; the connection ends |
| Unknown kind, flags, or a non-zero `window` or rectangle where none belongs; width or height 0 or above 4096 | `Error BadMessage` |
| Unknown buffer number | `Error BadObject` |
| An XRGB buffer, or one shown or pending on a surface | `Error BadObject` |
| A second capture while one is pending | `Captured{CaptureBusy}` |
| A fifth capture inside 1000 ms by a RoleCapture holder | `Captured{CaptureRate}` |
| The session locks, or the console switches away, between the request and the run | `CaptureClosed` |
| A buffer destroyed or attached between the request and the run | `CaptureGone` |
| A window that is gone, minimized, hidden, on another workspace, a layer, a popup or a lock surface | `CaptureNoWindow` |
| A window partly off the screen | Cut to the output; `x` and `y` say where |
| A window covered by others | The window alone, uncovered (as on macOS) |
| A rectangle fully outside the output | `CaptureEmpty` |
| A buffer smaller than the picture | `CaptureTooSmall` with the size needed |
| A client that ends with a capture pending | Dropped, with no answer |
| Control+digit for the current workspace or beyond the count, also during a drag | Taken; nothing changes |
| Control+digit during a title drag before the motion threshold | The window goes along; a release leaves it there, and a double click is forgotten |
| Control+digit during a title drag of a zoned window that has not moved | The window keeps its zone on the new workspace |
| Control+digit in a resize, button or Super drag | Nothing moves |
| Super+Shift+4 or Shift+Print during a drag, the switcher or the overview | Taken; no screenshot |
| `screenshot.folder` unknown in the file, or `to=` unknown in the note | `~/Screenshots` |
| The folder setting changes while a notice waits | "Show" opens the folder of the shell's last screenshot launch |
| `NoticeShowFolder` from a client without the role | The flag is cleared; the notice shows without a button |
| A screen above the buffer limits | `CreateBuffer` fails in `screenshot`: notice "screen too large to capture" (Q10) |
| The folder is a file, read-only, or on the stick's full RAM root | The notice gives the reason; the part is unlinked |
| 99 names of that second already exist | The notice gives "a file of that name exists" |
| `screenshot` with no `Captured` within 2 s | The notice gives "took too long"; exit 1 |
| An encoder sink that fails mid-way | `WriteFailed`; nothing more is written |
| An image 1x1, 16384x1 or 1x16384; all transparent; alpha 0 with colour bits | Valid PNG; alpha 0 gives RGB 0 |
| `InjectKey` with code 0 or above 0x2FF, or `pressed` > 1 | `Error BadMessage` |
| `InjectPointer` with a button bit at 8 or above, coordinates beyond ±Limit, or more than 32 notches | `Error BadMessage` |
| A 65th injection queued | `Injected{InjectBusy}` |
| A release of a key never pressed | Dropped, `InjectDone` |
| Injection while the output is hidden | `InjectHidden`; the seat dropped it |
| The Tester ends with keys and buttons held | Released (I13) |
| Real input during an injected drag | Not supported; the reports interleave whole |

## 10. Tests

Files: `tests/unit/user/graphics/png_tests.cpp` and `deflate_tests.cpp` (new), `tests/unit/user/desktop/{server_tests,wire_tests,injector_tests (new),capture_production_tests (new, built without FEATHEROS_TEST_BUILD like time_production_tests)}.cpp`, `tests/unit/user/screenshot/saver_tests.cpp` (new), `tests/unit/scene/{scene_tests,picture_tests}.cpp`, `tools/png_check.py` (new, stdlib only), and the smoke cases `SCREENSHOT` (new, P2) and `ACCESS_TEST` (extended, P3 and P4).

- **T1** (I1): `server_tests`. `Capture` from a plain client, from `RoleCapture` not by the user, from `RoleShell`, from `RoleCapture` by the user, and from `RoleTester`. The first three end with `NotPermitted`; the last two get `Done`.
- **T2** (I1): `server_tests` with the fake transport. Three clients each hold a canaried ARGB buffer. One of them captures the screen with `Done`. Only that client's buffer changed; the other two still hold the canary, and no event sent to any client is larger than before the capture except `Captured` (28 bytes).
- **T3** (I3): `picture_tests`, `[harness]`, with the gallery, a menu open and a dialog, in two themes at 100% and 200%. Capture the screen through the harness's Tester. Draw the same scene with `Stage::Compose` into a fresh surface with the pointer hidden. Compare pixel for pixel with alpha forced to 255. **Outside oracle:** `Paint`'s path versus `Snapshot`'s.
- **T4** (I2): `server_tests` and `scene_tests`. Lock (`SetScreenClosed(true)`) between `Capture` and the round, which gives `CaptureClosed`. Hide the output, which gives `CaptureClosed`. Capture once the screen is open again, which gives `Done`, and the picture has no curtain pixels: it equals T3's.
- **T5** (I4): `scene_tests`. Two overlapping windows, a popup of the lower one, and the bar layer. The lower window's capture equals the `Snapshot` of its own three nodes and differs from the screen crop. No pixel outside its `BoxOf` is drawn.
- **T6** (I5, I15): `server_tests`. Two clients capture in one wake: one runs, the other the next wake. A second request gives `Busy`. Five in 1000 ms from a RoleCapture holder: the fifth gives `Rate`. The Tester has no rate. A counting allocator over `RunCapture` sees no allocation above `MaximumSnapshotNodes * sizeof(NodeId)`.
- **T7** (I6): `server_tests` with the fake transport. A buffer larger than the picture is filled with a canary: the bytes past `width * height * 4` keep it. `DestroyBuffer` or `Attach` after `Capture` gives `CaptureGone` and no write. An XRGB buffer gives `BadObject`.
- **T8** (I7): `scene_tests`. A gallery password field holding "secret". The capture's crop of the field equals the field's off-screen render (bullets). The capture's bytes do not contain the field's text drawn in clear (a crop compared with a render of "secret").
- **T9** (I8): `png_tests`. A test-only reference inflater (`tests/unit/user/graphics/inflate.h`, from RFC 1951, fixed and stored blocks) round-trips random images: XRGB, ARGB at 0, 255 and random alphas, sizes 1x1, 1x16384, 16384x1, 333x77, and a gradient. The CRC of every chunk and the Adler-32 are checked. Fixed vectors: the deflate of "" and of "a" times 1000, checked against bytes from a known encoder recorded in the test.
- **T10** (I8): CTest `graphics.png_oracle`, an **outside oracle**. A host tool writes six PNGs and a raw dump of each. `python3 -I tools/png_check.py` decodes each with `zlib.decompress` and its own unfiltering, checks every CRC with `zlib.crc32`, and compares with the dump.
- **T11** (I9): `png_tests`. A 16384x4 image encodes. A counting sink and allocator show the same peak memory for 64 and 4096 rows. The chain counter of the deflater never exceeds `ChainLimit` per byte.
- **T12** (I10): `saver_tests`, over a fake filesystem (`screenshot/saver.h` declares the eight calls it uses). Crash after every call of 5.1 in turn, run the saver again, and compare the folder with the table's row. Also: an existing name is never replaced, two savers in one second get two names, a live pid's part is kept, and `ENOSPC` at step 3 leaves no part.
- **T13** (I12): `injector_tests`. `PixelToAbsolute` then `MapAbsolute` returns `p` for every `p`, for sides 1, 2, 3, 640, 1366, 1920, 2560, 3840, 16384 and 200 random sides below 16384.
- **T14** (I11): `capture_production_tests`: `InjectKey` and `InjectPointer` get `NotPermitted`. `server_tests`: a test build without `RoleTester` gets `NotPermitted` too.
- **T15** (I12, I14): `injector_tests` with a recording `SeatHost`. A chord, a click, a drag and a scroll, once through the Injector and once through `Scene::Report`'s records, give the same list of `SeatHost` calls, apart from `time`. With a hold, injected times equal `ui`.
- **T16** (I13): `server_tests`. The Tester holds Shift and the left button and disconnects. The focused client gets the Shift release, and the grab ends with `GrabEnd(false)` and the button's release.
- **T17** (I14): `injector_tests`. `Super+Shift+3` expanded and injected gives the key 3 with `ModSuper|ModShift`. A message cannot set modifiers (there is no field). The modifier's own press has the same bits as the kernel gives it (pinned).
- **T18** (I15): `server_tests`. 64 injections then a 65th gives `Busy`. One wake applies 16 and the next wake the next 16.
- **T19** (I16): `saver_tests` and `screenshot` note tests: each outcome of the table in section 9 for the program gives exactly one `Notify` with the expected title, with `NoticeShowFolder` only on success.
- **T20** (P2 smoke `SCREENSHOT`, both architectures): log in, press Super+Shift+3 on the harness's keyboard (`uitest key` comes with P4). The `~/Screenshots` listing shows one `Screenshot … .png`. `uitest wait` finds the toast "Screenshot saved". The file's IHDR read by a guest `hexdump -n 32` shows the output's size.
- **T21** (P3 smoke `ACCESS_TEST`, both architectures): `uitest screenshot --window elements /tmp/e.png` prints the checksum that the host `[harness]` test pins for the same window.
- **T22** (P4 smoke `ACCESS_TEST`, both architectures): `uitest key Super+M` minimizes the focused window (window 0 shows it minimized). `uitest drag` of a title bar moves the window by the drag's vector. `uitest click --double` on a title bar maximizes it. `uitest key Ctrl+C` and `Ctrl+V` in a gallery field copy and paste.
- **T23b**: `desk_tests`: Print and Shift+Print give the ids of Super+Shift+3 and 4; with another modifier or no registration the key reaches the client. `SCREENSHOT` smoke: one shot by Print.
- **T23** (I17): `wm_shortcuts_tests`: Control+digit with and without Caps Lock and `--ctrl-alt-super`; Super+digit, Super+Shift+digit and Control+Alt+digit are not in the table. `desk_tests`: the carry before and after the motion threshold, a snap on release on the new workspace, the same and an out-of-count digit, resize, button and Super grabs, and the switch held at 60 ms with the dragged window not sliding. `wm.py`: Control+2 during a real title drag, on both architectures.
- **T24** (I18): `server_tests` (the flag kept for the two roles, cleared for others), the notice model's tests (button, target, removal, Do Not Disturb, body press). `SCREENSHOT` smoke: pressing "Show" logs a Files launch for the folder.
- **T25** (I19): `settings_tests` (the four values, an unknown one, round trip) and note tests (`to=` missing, unknown, a path). `SCREENSHOT` smoke: set `screenshot.folder=pictures`, and the next shot is in `~/Pictures`.

**Mutations** (at most two per risky task):
- P1: I6's run-time attach check, which T7 catches; I8's length table, which T9 and T10 catch.
- P4: I12's direct `SeatHost::Key`, which T15 catches; I13's release on disconnect, which T16 catches.

## 11. Amendment to `docs/design/ui-text-accessibility.md` 2.3 (proposed text)

Applied 2026-12-10 (owner).

In "Untrusted both ways", replace the second bullet with:

> - A reader is trusted to act as the user, no further: an action is refused unless the node exists, is enabled and lists it; values pass the widget's own clamps and `TextBuffer`'s limits; no access message reads keys, pixels or a protected value. Pixels leave the compositor only through `Capture` (`docs/design/screenshot.md`), into a buffer of the asking client, for a process granted `Capture` for a launch the user made, or for `Tester` in a test build; never while the screen is closed, never of a curtain or a lock surface, and protected content only as drawn. Input enters the seat from a program only through `InjectKey` and `InjectPointer`, compiled only into test builds and only for `Tester`; no message reads keys.

Add rule 11 after rule 10:

> 11. Capture and injection are not access messages and pass no reader's check; their own rules are in `docs/design/screenshot.md` section 3 and 7. A reader holds neither role by being a reader.

Also correct the closing sentence of `docs/design/compositor-time.md` section 7, "What it learns": "Nothing reads pixels … so design rule 2.3 needs no amendment" stays true for time. It gains a pointer: "Capture and injection amend 2.3 (screenshot.md 11)."

## 12. Tasks refined, and the suggested split

P1, P2 and P4 each touch more than ten files. The split below keeps every part to about ten files or fewer.

- **P1a. PNG writer (M, Sonnet).**
  - Files: `graphics/png.{h,cpp}`, `graphics/deflate.{h,cpp}`, `src/user/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `png_tests.cpp`, `deflate_tests.cpp`, `tests/unit/user/graphics/inflate.h`, `tools/png_check.py` with its CTest, and `render_support.h` (`WritePng` over the new writer).
  - Tests: T9 to T11. Mutation on the length table.
  - No smoke (host only).
- **P1b. Capture primitive (L, risky: wire, memory, untrusted input).** The wire part also reserves `NoticeShowFolder` (5.4).
  - Files: `wire/capture_messages.{h,cpp}`, `wire/messages.{h,cpp}` (opcodes, rows, Body, Version 7), `session/control.h` (`RoleCapture`), `compositor/capture_policy.{h,cpp}`, `compositor/server.h`, `server.cpp` (dispatch, `RoleNeeded`), `compositor/server_capture.cpp`, `round.{h,cpp}` (`RunCapture`), `desk.{h,cpp}` (`CaptureNodes`), `client/connection.{h,cpp}`, `fake_peer.h`, `frame_stats` (the capture line), and the tests.
  - About 18 files; splitting further is advisable:
    - **P1b-1:** wire, policy, server and client, with T1, T2, T6 and T7;
    - **P1b-2:** Round, Desk and the harness, with T3 to T5 and T8.
  - Smoke: `COMPOSITOR`, `WM` and `ELEMENTS` on both architectures, because every client is rebuilt for Version 7. The matrix runs at the end of P1 (shared code).
- **P2a. `screenshot` program and its grant (M).**
  - Files: `src/user/screenshot.cpp`, `screenshot/{note,saver}.{h,cpp}`, `src/user/CMakeLists.txt` (program and support), `initramfs/apps/screenshot.app`, `session/registry.cpp` (`role=capture`), `session/launch_plan.cpp`, `saver_tests.cpp`, and the smoke case through a launch by the shell.
  - Uses the `add-program` skill. T12 and T19.
- **P2b. Workspace keys (M).** 5.2, before P2d, which needs the digits free.
  - Files: `wm/shortcuts.{h,cpp}`, `desk.cpp` (`TakeKey`, `StartSwitch`), `wm/menu.cpp`, `shell/bar_model.cpp`, the tests and docs listed in 5.2.
  - T23. Smoke `WM` on both architectures.
- **P2c. Folder setting and "Show" (M).**
  - Files: `shell/settings.{h,cpp}`, `settings/panes.cpp`, `wire/shell_messages.{h,cpp}`, `server.cpp` (`OnNotify`), `shell/notices.{h,cpp}`, `shell_app.{h,cpp}`, and their tests.
  - T24 and T25 (host parts).
- **P2d. Screenshot keys and the selection (M).**
  - Files: the shell's shortcut registration and launch with `to=PLACE` (`shell_app.cpp`, `commands.cpp`), a new `shell/capture_overlay.{h,cpp}` (crosshair, rectangle, window pick), host tests of the overlay's model, and `SCREENSHOT` smoke (T20, T24, T25).
- **P3. `uitest screenshot` (S).**
  - Files: `uitest/commands.{h,cpp}`, `uitest/run.cpp`, `uitest/guest_backend.{h,cpp}`, the `[harness]` checksum test, and `ACCESS_TEST` (T21).
- **P4a. Injection, server side (M, risky: security).**
  - Files: wire rows (numbers already reserved in P1b-1), `compositor/injector.{h,cpp}`, `server.h`/`server.cpp` (dispatch, the release when the Tester ends), `time_policy` (`InjectPermitted`), `round.cpp` (`ApplyInput`), `injector_tests.cpp`, and `server_tests` and `capture_production_tests` cases.
  - Tests: T13 to T18. Mutations on I12 and I13.
- **P4b. Injection, verbs and twin (M).**
  - Files: `uitest/chord.{h,cpp}` (moved from `Scene::ParseChord`), `uitest/commands`, `run`, `guest_backend`, `tests/unit/scene/scene.{h,cpp}` (`Inject*`), `scene_tests`, and `ACCESS_TEST` (T22).
- **W.** As the plan says. `docs/limits.md` gains:
  - screenshot folder: four fixed choices;
  - captures: one pending, one per wake, 4 per second for the user tool, output-size buffers, a side of at most 4096;
  - injections: a queue of 64 and 16 per wake;
  - PNG: fixed Huffman only, UTC names, 99 names a second.
