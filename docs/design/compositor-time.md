# Compositor time (C0)

Written 2026-12-09 for `docs/plans/ui-testing.md`, section "Next, planned 2026-12-09", steps C1 to C3. The owner reviews this before C1. Rules and Security from that plan apply. References are to the tree at `5d29369c`.

## 1. Goals and non-goals

**Goals**
1. In a test build the compositor is the only clock for UI programs. A guest `uitest` (C5) can then make caret blink, tooltip delay (500 ms, `tooltip.h:18`), toast lifetime (4500 ms, `toast.h:119`), dialog, popover, toggle and window transitions deterministic. It can also make them fast: `Advance(5000)` takes milliseconds of real time, not 5 s.
2. The host harness (`Scene`) speaks the same messages to its programs, so a protocol bug shows up on the host first.
3. The UI stays retained-mode. A program commits only on change. A tick is sent only on request (a frame through `RequestFrame`, a wake through `Wait`), so an idle desktop stays idle.
4. Production frame pacing can later reuse `Wait` and `Time` without a wire change.

**Non-goals in this milestone**
- No production use: everything is compiled only into test builds (section 7).
- No pacing of compositor presents to compositor time in real mode. `FrameClock` keeps working as it does today.
- Input timestamps (`PointerMotion.time`, `Key.time`) are not virtualised. They stay the kernel's, and the toolkit does not read them (`Window::Dispatch` takes `now_ms` from the hub, `application.cpp:743`).

**What stays real time**
- Kernel waits in the client library: `Connection::Open` (`connection.cpp:532-536`), `Flush` (`:432-435`) and `Peer::Wait` timeouts.
- Compositor robustness clocks: pings and `UnresponsiveAfter` (`server.h:42-53`), the Hello deadline, role greeting and stuck-holder checks, `ShellLink` resends, `SocketTransport::ResumeAt`, the log retry, read budgets, and stats (`NowMicroseconds`).
- Measurement: `WindowHost` frame observer `MicrosecondsNow` (`window_host.cpp:232-237`), the `elements` bench (`elements.cpp:106-111`), `FrameStats`.
- Programs that are not toolkit programs: `wintest*`, `desktop`, session processes and shell utilities.

## 2. The model

**Compositor time (UI time)** is a monotonic millisecond counter, `int64_t`, owned by a new pure class `Pacer` (`compositor/pacer.{h,cpp}`, host-built, owned by `Server`). It has two modes:
- **Follow** (the default in test builds): `ui = max(last, real + offset)`, with `offset = 0` until a hold has ended. Behaviour equals today's.
- **Held**: from the first `Advance` of the Tester until that connection ends. `ui` changes only inside an `Advance`, in steps (section 4). On release: `offset = ui - real`, so time stays continuous and monotonic.

In a test build the compositor sends `Time{now}` (section 3) before any other event in a flush whenever the client has not yet heard that `now`, including before `Welcome`. A toolkit client's clock is therefore "the compositor's `now` at the latest event batch". It does not move while the client handles that batch.

**The seam (C1).** One interface, `src/user/ui/clock.h`:
```cpp
class Clock { public: virtual ~Clock() = default; virtual uint64_t NowMs() = 0; };
```
- `ConnectionHub` gets `explicit ConnectionHub(Connection&, Clock* clock = nullptr)`. With null it owns a `PeerClock` (`connection.NowMilliseconds()`, today's behaviour). Add `void SetClock(Clock*)` and `Clock& GetClock()`.
- `ConnectionHub::NowMs()` (`connection_hub.cpp:53`) and `WindowHost::NowMs()` (`window_host.cpp:288`, which today reads the connection directly) both forward to the hub's clock.
- `Application` exposes `uint64_t NowMs()` (hub). Programs that read `Connection::NowMilliseconds()` for UI purposes switch to it (C3).
- C3 adds `CompositorClock : Clock`, which returns `connection.CompositorNow()`. The hub picks it only when `FEATHEROS_TEST_BUILD` is set and `connection.CompositorTimed()` is true (a `Time` arrived before `Welcome`). That is a property of the server, not a runtime flag. `FakePeer` never sends `Time`, so plain unit tests keep the peer clock, and `OffscreenHost` keeps its own `m_now` (`offscreen_host.cpp:204`).

**Call sites** (`grep NowMs|NowMilliseconds|clock_gettime` over `src/user/ui`, `src/user/desktop/client` and the toolkit programs):

| Site | What | After C3 (test build) |
|---|---|---|
| `ui/host.h:61` `Host::NowMs` | interface | Clock |
| `ui/connection_hub.cpp:53` `NowMs` | hub clock | virtual |
| `ui/connection_hub.cpp:145` `WaitFor` now | wait deadline | virtual; blocks with -1 (section 3) |
| `ui/window_host.cpp:288` `NowMs` | reads connection directly | hub clock, virtual |
| `ui/window_host.cpp:116, 251` `m_retry_at = NowMs()+BufferRetryMs` | buffer retry | virtual (reported in `Wait.wake`) |
| `ui/window_host.cpp:235` `MicrosecondsNow` | paint duration | real |
| `ui/application.cpp:77` clipboard assembly time | 2 s chunk limit | virtual (chunks arrive in one burst) |
| `ui/application.cpp:670, 672` `SetTick` (greeter, 25 ms) | tick | virtual |
| `ui/application.cpp:692, 699, 743` Iterate now, Dispatch now | timers, frames | virtual |
| `ui/window.cpp:245` `Window::Now` | AddTimer (346), AddRepeating (361), 805, menu draw 1289, tooltip draw 1556 | virtual |
| Timers: tooltip `window.cpp:1530`; toast lifetime `toast.cpp:495`; caret `text_field.cpp:383`, `text_area.cpp:423`; autoscroll `text_field.cpp:591`, `text_area.cpp:727`; type-ahead `list_view.cpp:550`; `file_dialog.cpp:230, 300`; `dialog.cpp:482` (0 ms) | | virtual |
| Animations through `Frame(now)`/`OnAnimate`: `dialog.cpp:325`, `popup_surface.cpp:159`, `toast.cpp:407-421`, `toggle.cpp:668`, `progress.cpp` | | virtual |
| `ui/offscreen_host.cpp:204` | test host's own clock | unchanged |
| `client/connection.cpp:185` `NowMilliseconds` (peer) | Open, Flush | real |
| `client/socket_peer.cpp:280` | `CLOCK_MONOTONIC` | real |
| `desktop/shell/shell_app.cpp`, 17 sites `m_connection.NowMilliseconds()` (notices, saver, dock, popover) | mixed with toolkit timers | virtual through `m_application.NowMs()` (C3) |
| `settings_app.cpp:122` `NowMs` (feeds `apps/settings/view.cpp:132, 294, 366, 388`) | | virtual |
| `desktop/greeter/app.cpp:165, 334, 395` `Hub().NowMs()` | | virtual already through the hub |

The shell sites must move to the same clock as the toolkit timers, or a notice's age (real) and its toast timer (virtual) disagree.

**The compositor's own clocks.** `Round` gets two times: `real` (`RoundHost::Time()`) and `ui` (`Pacer::Now(real)`).

| Uses `real` | Uses `ui` |
|---|---|
| `Server::Tick` (pings, Hello, roles) | `Desk::Tick` / `Advance` / `AnimationWake` / `NextDeadline` / `ThumbnailsWorking` / `ThumbnailWake` |
| `ShellLink::Flush` / `NextDeadline` | `Veil` |
| transport, log | `FrameClock` (all calls) |
| | `Server::Presented(time)` (`Frame.time = low 32 bits of ui`) |
| | `Desk::SetClock` (`compositor.cpp:896`, `scene.cpp` `NowOfScene`) |

## 3. Wire

`Version` goes from 5 to 6, raised once in C2 (`messages.h:17`). Each end requires an exact match (`connection.cpp:690`), and every program is rebuilt with the image. The bodies go in a new `wire/time_messages.h`, included from `messages.h:491-493` like the others. Numbers come from M42's free range (M43 lists requests 37 to 42 and events 144 to 147 as free; M44 reserves 33 to 36, 139, 140, 142 and 143).

```cpp
// Requests
Wait    = 37,   // object 0
Advance = 38,   // object 0, Tester role, test builds only
// Events
Time     = 144, // object 0
Advanced = 145, // object 0, to the Tester

constexpr uint32_t NoWake = 0xFFFFFFFF;          // wake_low and wake_high both
constexpr uint32_t MaxAdvanceMs = 60000;
constexpr uint32_t AdvanceDone = 1, AdvanceStalled = 2, AdvanceBusy = 3, AdvanceSteps = 4;
constexpr uint32_t AdvancedWorked = 1, AdvancedFrameOwed = 2, AdvancedTransition = 4;

struct Wait {        // "I am about to block": the program's ack and its next deadline
    static constexpr Opcode Op = Opcode::Wait;
    uint32_t received;   // events decoded on this connection so far, mod 2^32 (Time included)
    uint32_t wake_low;   // the earliest deadline in compositor ms; NoWake/NoWake for none
    uint32_t wake_high;
};  // size 12; offsets 0, 4, 8

struct Advance {
    static constexpr Opcode Op = Opcode::Advance;
    uint32_t serial;
    uint32_t milliseconds; // 0..MaxAdvanceMs; 0 = settle only (and take the hold)
};  // size 8; offsets 0, 4

struct Time {
    static constexpr Opcode Op = Opcode::Time;
    uint32_t now_low;
    uint32_t now_high;
};  // size 8; offsets 0, 4

struct Advanced {
    static constexpr Opcode Op = Opcode::Advanced;
    uint32_t serial;
    uint32_t status;     // AdvanceDone .. AdvanceSteps (ValidAdvanceStatus)
    uint32_t flags;      // AdvancedWorked | AdvancedFrameOwed | AdvancedTransition
    uint32_t now_low;    // ui now at the answer
    uint32_t now_high;
    char app_id[Wire::AppIdLength]; // the stalling client's, empty otherwise
};  // size 84; offsets 0, 4, 8, 12, 16, 20; Layouts row string_offset 20, length 64
```

**Reused messages**
- `RequestFrame` (11) is unchanged.
- `Frame{time}` (107): `time` becomes the low 32 bits of `ui`. The toolkit ignores it today (`WindowHost::OnFrame`, `window_host.cpp:532`), and `Time` always comes before it.

**Client library (C2)**
- `Connection` handles `Time`: `m_compositor_now = max(...)`, and `m_compositor_timed = true` if it arrives before `Welcome`.
- It counts every decoded event in `m_received`.
- New: `CompositorNow()`, `CompositorTimed()`, `Received()`, `SendWait(uint64_t wake)`, `Advance(serial, ms)`, and `Listener::OnAdvanced(const Wire::Advanced&)` with an empty default.

**Server**
- Per-client fields in `Server::Client` (`server.h:609`): `bool timed` (set by the first `Wait`), `uint32_t sent`, `uint32_t acked`, `bool quiet`, `int64_t wake`, `int64_t heard = -1`, `bool excluded`.
- `Server::Append` (`server.cpp:709`) is the single seam:
  - In a test build, when `heard < ui` and the opcode is not `Time`, it first appends `Time{ui}` and sets `heard = ui`.
  - Every successful append counts `sent++`.
  - The in-place rewrite of a tail `PointerMotion` (`server.cpp:770-774`) is not a new event and is not counted.
- `OnWait`: `acked = received`, `wake = ...`, `timed = true`, `quiet = (acked == sent)`.
- Any other request except `Pong` sets `quiet = false`.

**Who may send `Advance`**
- A new session role `RoleTester = 32` (`session/control.h:14-23`). It is in `GrantableRoles` and `RolesNeedingService` only `#if FEATHEROS_TEST_BUILD`.
- `Advance` without the role, or in a production build, gets `Error NotPermitted` and the connection ends (as I13 of M42).
- In a production build `Wait` is also `NotPermitted`, and `Time` is never sent. The toolkit sends `Wait` only after a `Time` was heard, and only in test builds.
- The `desktop --start-tester` flag that grants the role is C5's.

**Versioning and the skill.** Follow `.claude/skills/add-protocol-request/SKILL.md`:
- `Layouts` rows: 37 and 38 as requests, 144 and 145 as events.
- `AllOpcodes` and `RequestCount` in `wire_tests.cpp`.
- `fake_peer.h` answers `Wait` and `Advance`.
- Update the comment at `messages.h:13-16`.
- Lane C4 (access) may also change `AccessNode`. Raise `Version` once for both (question Q5).

## 4. Quiescence rule and the Round

**Quiet client.** A live, greeted, `timed`, not `excluded` client is quiet iff:
- the last request read from it was `Wait` (or `Pong`) with `received == sent`, and
- nothing but `Pong` came after it.

Untimed clients (never sent `Wait`: `wintest`, raw client-library programs) are not in the set.

**Compositor quiet at `ui`**:
- `!FrameClock::Due(ui)`,
- `!Server::ConfigureWaiting()`,
- no request queued and not yet flushed,
- `Desk` has no transition step due at or before `ui`.

**`Advance(ms)` from the Tester**
1. If an advance is active, answer `AdvanceBusy`. Otherwise take the hold (if Follow) and set `target = ui + ms`, `steps = 0`, `stall_since = real`.
2. `Round::Pace(real)` runs at the end of every `Round::Finish` (`round.cpp:73-105`, after the last `Feed`) and does one step per wake:
   - **a.** If a client is not quiet: wait. If `real - stall_since >= AdvanceStallMs` (5000, `server.h`), answer `AdvanceStalled` with the first such client's `app_id`. Mark it `excluded` until its next `Wait`, and end the advance. `stall_since` restarts whenever any request is read from a non-quiet client.
   - **b.** If a frame is due at `ui`: `Frame(ui)` (sends `Frame`, so clients become non-quiet) and return.
   - **c.** Otherwise `next = min(target, min wake > ui of quiet clients, FrameClock::DueAt(ui), Desk::AnimationWake(ui), Desk::NextDeadline(), Veil::Deadline(), Desk::ThumbnailWake(ui))`.
   - **d.** If `next == ui == target`: answer `AdvanceDone` with flags:
     - `Worked` if, during the advance, any request other than `Wait` or `Pong` was read from a timed client, a frame was presented, or a transition ran;
     - `FrameOwed` if `Server::NeedsFrame()` is true or damage is pending;
     - `Transition` if `Desk::Animating()`.
   - **e.** Otherwise `steps++`. If `steps > MaxAdvanceSteps` (4096), answer `AdvanceSteps` naming the client whose wake set the last step. Else:
     - `ui = next`, `Server::SetUiNow(ui)`, `Desk::Tick(ui)`;
     - `Server::TimeReached(ui)`: queue `Time` to every timed client with `wake <= ui && heard < ui`;
     - `Feed(ui)`, flush.
3. In held mode `Compositor::Timeout` (`compositor.cpp:1553`):
   - drops the `ui`-domain terms (FrameClock, desk, veil, thumbnails, frame wake);
   - returns 0 when `Pace` can step (all quiet, advance active);
   - else `stall_since + AdvanceStallMs - real`;
   - else -1 with no advance.
   - The real terms (server, shell link, transport, log, configure) stay.

   In Follow mode the existing terms stay. It adds `earlier(RealOf(Server::NextWake()))`, the earliest wake of a timed client, and `TimeReached(ui)` runs in `Round::Tick`. With `offset != 0`, `FrameClock::TimeoutMs` gets `now_us + offset*1000`.

**No livelock.** `Time` goes out only when `ui > heard`. A quiet client with `wake <= heard` does not set `next`, because the toolkit never blocks with a due timer, so such a wake is stale.

**Dead clients.** `ClientGone` removes the client from the set at once, and the next `Pace` re-evaluates. If the Tester itself goes: the advance is dropped, the hold is released (`offset = ui - real`), and Follow resumes.

**Connecting mid-advance.** A client is not in the set until its first `Wait`. When the toolkit sends that `Wait` right after `Welcome` and `Time`, the client joins and holds the advance until it is quiet. A client that is still before its `Hello` is not waited for: launching is the test's business (`uitest wait` for its window).

**Round changes**
- `Round::Tick(real)`: `m_server->Tick(real)`, `ui = pacer.Now(real)`, `m_server->SetUiNow(ui)`, `m_desk->Tick(ui)`, and in Follow mode `TimeReached(ui)`.
- `Finish`: `Feed`, `Due` and `Frame` take `ui` (`round.cpp:81-86, 104`). `Frame` passes `ui` to `Presented` (`round.cpp:211-223`).
- `ShellLink::Flush(real)`.
- `Round::Pace` is new.
- `RoundHost` is unchanged (it gives only real time).

## 5. Host harness

`Scene` (`tests/unit/scene/scene.cpp`) keeps `SceneNow` as the fake real clock: +20 per `Pump` (`:288-310`), used by `RoundHost::Time`, pings and `BridgePeer::NowMilliseconds`.

In C3, `Scene`:
- grants itself a Tester connection on the bridge (`GrantRole` with `RoleTester`, a raw `Desktop::Connection` plus `Listener::OnAdvanced`), and sends `Advance(0)` at construction to take the hold;
- changes `m_desk.SetClock` to a function that returns the pacer's `ui`.

Waits then run through the protocol:
- `Scene::Wait` loops `{ driver.Advance(StepMs); Pump and Step the programs until Advanced arrives (bounded rounds, failure prints trees); check the predicate }`. The limit is counted in `ui` ms from `Advanced.now`.
- `WaitIdle` (`:254`): two answers in a row without `Worked`, `FrameOwed` or `Transition`, plus today's `Pending()`. This mirrors the plan's idle rule.

`Scene`'s programs use `CompositorClock` automatically, because the unit-test server is a test build and sends `Time` before `Welcome`. `Application::Step` → `Iterate(false)` → `hub.Wait(now)` sends the `Wait` ack when it reaches the poll.

Unchanged: tests with `FakePeer` (`hub_tests.cpp`, `window_host_tests.cpp`, `client_tests.cpp`), with `OffscreenHost`, or that set `Window` times directly keep the peer clock or the fake clock (I12). Every `[harness]` test must pass unchanged, goldens and film strips included. Frames still land on the 20 ms `FrameGrid` of `ui`, so strips should not move. If one does, that is a finding to record, not to paper over.

## 6. Idle

- **Toolkit (C3).**
  - `Application::Iterate` (`application.cpp:662-751`) computes `deadline`: timers, `SetTick` and `WindowHost` retry.
  - It calls the new `ConnectionHub::SetWake(deadline)` before `Wait`.
  - In `WaitFor` (`connection_hub.cpp:126-185`), with the compositor clock, the poll timeout is 0 when due and otherwise -1. There is no real-time timeout, because the compositor sends `Time` at the wake.
  - Just before `m_connection.Dispatch`, the hub sends `Wait{received, wake}` if any of these changed since the last one: events received, requests written, or the wake.
  - A window with nothing to do and no timers sends one `Wait{NoWake}` and blocks.
- **Compositor.**
  - No timed client has a wake, no frame is owed, no transition runs → no `Time` and no wake from this feature. The poll timeout is today's.
  - Repeating timers (caret 500 ms) wake the compositor at the same rate the program woke itself before.
- **Requirements for later production reuse:**
  - (a) `Wait.wake` alone is meaningful without the quiescence fields (`received` is ignored in Follow mode).
  - (b) `Time` before events costs at most one 16-byte message per client per wake. Production may instead stamp `Frame` and send `Time` only at wakes.
  - (c) The wake is absolute compositor time, so no drift.
  - (d) Nothing here sends a tick unasked.
  - (e) Compositor-side timer coalescing (several clients due within one `FrameGrid` share one wake) is possible later without a wire change.

## 7. Security

- **Compile switch.** `FEATHEROS_TEST_BUILD`, a user-space compile definition. Proposal: set when `FEATHEROS_KERNEL_TESTS` is ON (`CMakeLists.txt:26-30`; `build.sh` sets it for test, smoke and test-all), and always in `tests/unit/CMakeLists.txt`.
  - Code under `#if`: `OnAdvance`, the `Time` sending in `Append`, `OnWait`, the Tester grant, the toolkit's `CompositorClock` choice and `Wait` sending.
  - A production image has no handler: `Advance` and `Wait` get `NotPermitted`, and `Time` is never sent.
  - There is no runtime flag. Holding time also needs the role.
- **Who:** only a connection whose process holds `RoleTester`, granted by `desktop` and needing the Service right like Assistive. One advance at a time. `MaxAdvanceMs` 60000 per request; more is `BadMessage`.
- **What a hostile timed client can do, only while a Tester holds time:**
  - Stall: never ack, or claim a wrong `received`. The advance ends within 5 s real with `AdvanceStalled` naming it, and it is excluded until it acks.
  - Flood `Wait`: bounded by `MaxReadPerWake` like any request.
  - Tiny wakes (`now+1`): each step costs a round trip; `MaxAdvanceSteps` 4096 ends the advance with `AdvanceSteps` naming it.
  - Far or bogus wakes: ignored past `target`.
  - It cannot move time, see other clients' wakes, or delay pings, which are real.
- **What it learns:** `Time` reveals compositor milliseconds, which `Frame.time` already does. Nothing reads pixels, keys or protected values, so design rule 2.3 needs no amendment. Capture and injection amend 2.3 (screenshot.md 11).
- **Under the session lock:** an advance is allowed. Time reveals nothing, and the lock's own clocks stay as they are.

## 8. Invariants and tests

**Invariants**
- **I1. Monotonic.** `ui` never decreases. A client's `CompositorNow` never decreases (an older `Time` is ignored).
- **I2. Time before events.** In a test build, every event a client decodes was preceded on its connection by `Time{ui at queue time}`. A toolkit handler's `NowMs()` therefore equals the compositor's `ui` when the event was queued. *(mutation check, C2)*
- **I3. Held time moves only by `Advance`,** in steps to the next client wake, compositor deadline or `target`, and never past `target`.
- **I4. Quiescent completion.** `AdvanceDone` is sent only when `ui == target`, every timed, live, non-excluded client is quiet, and no compositor frame or transition step is due at or before `ui`. *(mutation check, C2)*
- **I5. Every reached wake is delivered.** A timed client whose wake is at or before the new `ui` gets `Time` before the advance completes, and its due timers have fired (a toast ends inside `Advance(4500)`). *(mutation check, C3)*
- **I6. Idle stays idle.** With no wake, owed frame or transition, the time feature adds no compositor wake and sends no `Time`. A toolkit program with no timers blocks with -1.
- **I7. Only the Tester, only in test builds.** A connection without the role gets `NotPermitted` for `Advance`. A build without `FEATHEROS_TEST_BUILD` sends no `Time` and refuses `Wait` and `Advance`.
- **I8. Bounded.** A non-acking client ends an advance within `AdvanceStallMs` of real time; at most `MaxAdvanceSteps` steps; `ms <= MaxAdvanceMs`; a second concurrent `Advance` gets `AdvanceBusy`.
- **I9. Membership.** A client is waited for only after its first `Wait`. A dead client stops being waited for at once.
- **I10. Real stays real.** While held, pings, the Hello deadline and unresponsive marking follow real time.
- **I11. No livelock.** `Time` is sent only when `ui > heard`. A stale wake at or before `heard` never sets a step.
- **I12. C1 changes nothing.** The default `Clock` is the peer's. `OffscreenHost` and `FakePeer` tests are unchanged.
- **I13. Release.** When the Tester's connection ends, the hold ends and `ui` continues from its held value at real rate.

**Tests** (one fails per invariant). Files: `tests/unit/user/desktop/{pacer_tests.cpp (new), server_tests.cpp, wire_tests.cpp, client_tests.cpp}`, `tests/unit/user/ui/hub_tests.cpp`, `tests/unit/scene/scene_tests.cpp` (`[harness]`).
- **T1** (I1): `pacer_tests`: Follow → hold → advance → release, with real time going backwards. `ui` is never lower. `client_tests`: an older `Time` leaves `CompositorNow` unchanged.
- **T2** (I2): `server_tests`, with `ui` moved between two `Configure`s and a `PointerMotion`. The decoded stream is `Time, Configure, Time, PointerMotion`, and each `Time.now` equals `ui` at queue. A coalesced tail motion adds no `Time` and no count.
- **T3** (I3): `server_tests`, held, client wake at +300, `Advance(1000)`. The observed `ui` values are exactly {300, frame ticks, 1000}, and never above 1000.
- **T4** (I4): `server_tests` with a client that acks late. No `Advanced` arrives while `acked != sent` or after a non-`Wait` request. A frame due at `target` is presented before `Done`.
- **T5** (I5): `[harness]` on the gallery: show a toast, `Advance(4600)`, the toast is gone; a caret blinks exactly 9 times in `Advance(4500)` (with `SetReduceMotion(false)`); a tooltip shows after hover plus `Advance(500)` and not after `Advance(480)`.
- **T6** (I6): `server_tests`: with no wakes and nothing owed, `Server::NextWake() == NoDeadline` and nothing is queued over 10 `Tick`s. `hub_tests`: with a compositor clock and no timers, `Peer::Wait` is called with -1.
- **T7** (I7): `server_tests`: `Advance` from a client without the role → `NotPermitted` and the connection ends. A production-variant target (Q6) sends no `Time` and refuses `Wait`.
- **T8** (I8): `server_tests`, held, a client that never acks, real time +5000 → `AdvanceStalled` with its `app_id`; the next `Advance` completes without it. Wake `now+1` → `AdvanceSteps` after 4096 steps. A concurrent `Advance` → `Busy`. `ms` 60001 → `BadMessage`.
- **T9** (I9): `server_tests`: a client that never sent `Wait` does not hold an advance. A busy client that disconnects mid-advance → `Done`. A client that connects mid-advance and sends `Wait` with unread events holds the advance until it acks.
- **T10** (I10): `server_tests`, held with no advance, real time +6000 → the windowed client is pinged and marked unresponsive.
- **T11** (I11): `server_tests`: a quiet client with a wake at or before `heard`, `Advance(100)` → `Done` in at most 6 steps, and that client gets one `Time`.
- **T12** (I12): the existing `hub_tests` and `window_host_tests` pass unchanged after C1, plus one new `hub_tests` case showing `ConnectionHub::NowMs` equals `FakePeer`'s clock. All `[harness]` tests pass unchanged after C1.
- **T13** (I13): `pacer_tests` and `server_tests`: the Tester disconnects at `ui = 9000`, `real = 2000`; then `real` 2100 → `ui` 9100.

Mutation checks (at most two per task):
- C2: I2 (drop the `Time` insertion in `Append` → T2 fails) and I4 (complete without checking `acked == sent` → T4 fails).
- C3: I5 (hub blocks with the real timeout instead of reporting the wake → T5 fails).
- C1: none needed, since there is no behaviour change. T12 is the guard.

## 9. Steps refined

**C1. Clock seam (S, Sonnet).**
- Files: new `src/user/ui/clock.h` (+ `PeerClock` in `connection_hub.cpp`), `ui/connection_hub.{h,cpp}`, `ui/window_host.cpp:288`, `ui/application.{h,cpp}` (`NowMs()`), `tests/unit/scene/scene.cpp` (programs get a `SceneClock` over `SceneNow` through `SetClock`), `tests/unit/user/ui/hub_tests.cpp`.
- No wire change and no behaviour change.
- Tests: T12, the full unit suite, lint.
- Smoke: `ELEMENTS` on x86-64 and aarch64.

**C2. Wire, server, pacer, Round (L, Opus design then Sonnet; risky: wire and ABI).**
- Order:
  1. Wire: `time_messages.h`, `messages.{h,cpp}` rows, `Version` 6, `wire_tests`.
  2. `compositor/pacer.{h,cpp}` with `pacer_tests`.
  3. Server: per-client fields, `Append` seam, `OnWait`/`OnAdvance` (`server.h`, `server.cpp`, dispatch at `:1358`), `NextWake`, `TimeReached`, `SetUiNow`, `RoleTester` in `session/control.{h,cpp}`.
  4. Round: `Tick(real)`, `ui` in `Feed`/`Frame`, `Pace`.
  5. `compositor.cpp`: `Desk::SetClock` → `ui` (`:896`), `Timeout` held/Follow terms (`:1553`).
  6. Client library: handle `Time`, `Received`, `SendWait`, `Advance`, `OnAdvanced`; `fake_peer.h`; `client_tests`.
  7. `CMakeLists`: `FEATHEROS_TEST_BUILD`.
- Tests: T1 to T4, T6 to T11, T13; mutations on I2 and I4.
- Smoke: `COMPOSITOR`, `WM` and `ELEMENTS` on both arches. Programs now hear `Time` before `Welcome`, so all clients must decode it.
- About 18 files. Splitting it is advisable: C2a = wire, pacer, server and client library; C2b = Round, `compositor.cpp` and `Timeout`.

**C3. Toolkit on compositor time (M to L, Sonnet).**
- Files: `ui/clock.h` (`CompositorClock`), `ui/connection_hub.{h,cpp}` (`SetWake`, `Wait` sending, -1 blocking), `ui/application.cpp` (`SetWake` before `Wait`, `:681-722`), `ui/window_host.cpp` (retry into wake), `desktop/shell/shell_app.cpp` (17 sites → `m_application.NowMs()`), `settings_app.cpp:122`, `tests/unit/scene/scene.{h,cpp}` (Tester driver, `Wait`/`WaitIdle` through `Advance`, `ui` desk clock), `scene_tests.cpp` (T5).
- Tests: T5, T6 (`hub_tests` part), T12 re-run, every `[harness]` test unchanged; mutation on I5.
- Smoke: `ELEMENTS`, `COMPOSITOR`, and `SHELL_UI` (shell sites change) on both arches. A full matrix is advisable, because every toolkit program in every smoke build now takes its time from the compositor (in Follow mode).

## 10. Owner decisions

- **Q1.** Tie `FEATHEROS_TEST_BUILD` to `KERNEL_TESTS=ON`, so every smoke image runs compositor time? Or a separate `UI_TEST=ON` used only by `ACCESS_TEST` and the unit tests?
- **Q2.** A new role `RoleTester` (proposed), or reuse `Assistive` for `Advance`?
- **Q3.** Stall limit 5000 ms real, with the stalled client excluded until its next ack (proposed)? Or fail every advance while it stalls, or end its connection?
- **Q4.** Release the hold when the Tester disconnects (proposed), or hold until the compositor exits?
- **Q5.** Opcodes 37, 38, 144 and 145, or a fresh range (67, 68, 167, 168)? And one shared `Version` 6 with C4's `AccessNode` change?
- **Q6.** Test I7's production half with a second small Catch target built without `FEATHEROS_TEST_BUILD` (proposed, size S)? Or with review only?
- **Q7.** `MaxAdvanceSteps` 4096 and `MaxAdvanceMs` 60000: are these acceptable bounds?
- **Q8.** Known gap: a program with outside input (a `Peer::Watch` descriptor, such as a terminal's pty, or a thread) can start work after its ack. The compositor may then step time while it is busy. Accept this and document it, or require such programs to report the watch as busy?

### Decided 2026-12-09 (owner)

- **Q1:** `FEATHEROS_TEST_BUILD` follows `KERNEL_TESTS=ON`; every smoke image runs compositor time in Follow mode.
- **Q2:** a new `RoleTester`.
- **Q3, Q4, Q6, Q7** (defaults taken, not objected to): stall limit 5000 ms real with the stalled client excluded until its next ack; the hold ends when the Tester disconnects; a small production-variant Catch target checks the refusal half of I7; `MaxAdvanceSteps` 4096, `MaxAdvanceMs` 60000.
- **Q5:** opcodes 37, 38, 144, 145; one shared `Version` 6 with lane C4's access change (the lane that merges second fixes the overlap).
- **Q8:** accepted and documented: a program with outside input (a watched descriptor, a thread) may start work after its ack, and time may step meanwhile.

### As built, C2a (2026-12-09)

- Wire `wire/time_messages.{h,cpp}` as in section 3; `Version` stayed 6. Server: `compositor/server_time.cpp` (Time, Wait, Advance, quiet set), the `Append` seam in `server.cpp`, `compositor/time_policy.{h,cpp}` (`TimeEnabled`, `TimeRequestPermitted`: the whole compile switch for the protocol, so `tests/unit/user/desktop/time_production_tests.cpp` builds it without `FEATHEROS_TEST_BUILD` as its own Catch target, Q6).
- `Server` API for `Round::Pace`: `TimePacer()`, `SetUiNow`, `UiNow`, `NextWake` (earliest wake after what the client heard, -1 for none), `TimeReached(ui)` (calls `SetUiNow` itself), `AllQuiet`, `FirstBusy`, `ExcludeBusy(app_id)`, `WakeOwner(wake, app_id)`, `TimedRequests`/`BusyRequests` counters (worked flag, stall restart), `OutputPending`, `CurrentAdvance`, `CountAdvanceStep`, `RestartStall`, `AnswerAdvance`. The hold is owned by the connection that took it; an `Advance` from another Tester connection while held is answered `AdvanceBusy`.
- `FEATHEROS_TEST_BUILD=1` is set in `src/user/CMakeLists.txt` when `FEATHEROS_KERNEL_TESTS` is ON and always for `featheros_unit_tests`. The test `Rig` drops `Time` from `Decode` unless `show_time` is set.

### As built, C2b (2026-12-09)

- `Round::Timeout` owns the poll arithmetic: server, shell link and the thumbnail frame throttle (`Server::FrameWake`) are real-domain deadlines; frame clock, desk and veil are ui-domain, converted by the pacer offset. While held, the thumbnail throttle is off (`FrameOwedTo` counts a thumbnailed hidden surface as owed at the next grid tick), so an Advance never ends with its Frame owed. `Pace` answers `AdvanceStalled` also for output a full client queue holds back, and sends a due wake's `Time` (`TimeReached`) before it steps or completes.
