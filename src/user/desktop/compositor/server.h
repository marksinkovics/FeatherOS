#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_SERVER_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_SERVER_H

#include "user/desktop/compositor/injector.h"
#include "user/desktop/compositor/access_relay.h"
#include "user/desktop/compositor/clipboard.h"
#include "user/desktop/compositor/drag.h"
#include "user/desktop/compositor/effects.h"
#include "user/desktop/compositor/pacer.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/mode_switch.h"
#include "user/desktop/compositor/settings_relay.h"
#include "user/desktop/placement.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/session/roles.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/descriptor_slot.h"
#include "user/desktop/wire/messages.h"
#include "user/desktop/wm/geometry.h"
#include "user/graphics/dirty_region.h"
#include "user/graphics/surface.h"
#include "user/ui/file_list.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <map>
#include <memory>
#include <vector>

namespace FeatherOS::Desktop
{

class Curtain;

// 0 is none. The transport hands them out, one per connection, and never reuses an id while the
// server could still hold it (until Disconnect, or the ClientGone that ended it): ClientGone and
// Receive name a client by it, so a reused id would end or feed the wrong one.
using ClientId = uint32_t;

// Time is the loop's milliseconds on one monotonic clock. The loop calls Tick(now) first in each
// iteration; Accept, Receive and Tick all take `now` and never move the server's clock back, so
// no call acts on a stale time (a stale answer time would send a ping early).
//
// 3.1: a ping goes out every PingInterval while a client has a window and its last answer is in;
// a client that has not answered for UnresponsiveAfter is unresponsive.
constexpr int64_t PingInterval = 2000;
// Compositor time (docs/design/compositor-time.md 4): a client that does not acknowledge within
// this much real time ends an Advance, and an Advance takes at most this many steps.
constexpr int64_t AdvanceStallMs = 5000;
constexpr uint32_t MaxAdvanceSteps = 4096;
constexpr int64_t UnresponsiveAfter = 5000;
// A client that holds the Shell or the Assistive role and has not answered two pings by then is
// reported to `desktop` (TakeStuckRoleHolders), unless the compositor's own loop was late
// meanwhile: it is asked to wake every LoopWatchStep while such a ping is out, and a wake more than
// LoopLateAfter after that restarts the clocks of those pings, so a paused guest ends nobody.
constexpr int64_t StuckAfter = 10000;
constexpr int64_t LoopWatchStep = 1000;
constexpr int64_t LoopLateAfter = 1000;
// A process granted the Shell or Assistive role that has no greeted connection by then is reported
// to `desktop` (TakeUngreetedRoleHolders).
constexpr int64_t RoleGreetingMs = 10000;
// The zones the layers of a shell reserved stay this long after its connection ended, or until a
// new shell maps its first layer (M42 1.3, I9): windows do not move while it is restarted.
constexpr int64_t LayerGraceMs = 5000;
// A refusal to quit counts this long after the QuitRequested; `desktop` ends apps at the same time.
constexpr int64_t QuitRefuseMs = 5000;
// A guarded window takes no input this long after it maps or stops being overlapped, so that a
// click aimed at what was there before cannot land on it.
constexpr int64_t GuardedInputDelayMs = 1000;
constexpr int64_t GuardWaiting = INT64_MAX;
constexpr uint32_t MaxQuitAsks = 4;
// A window whose thumbnail is shown but which nothing else shows is sent Frame at most this often
// (design M40 1.8, the same 100 ms as ThumbnailInterval).
constexpr int64_t ThumbnailFrameInterval = 100;

// Everything the server needs from the system. The server runs in the compositor's one loop and
// every call returns at once. A descriptor passed to Map or CloseDescriptor is closed by the
// server (CloseDescriptor) exactly once whatever Map says; Map itself never closes it.
class Transport
{
public:
    enum class MapError : uint8_t
    {
        None,
        NoMemory, // the compositor's own limits (ENOMEM)
        Invalid,  // not a memory object, or smaller than bytes (ENODEV, EINVAL)
    };

    Transport() = default;
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;
    virtual ~Transport() = default;

    // Writes what the client's socket takes now and returns how many bytes that was, or a negative
    // number when the socket failed. Never blocks.
    virtual int64_t Send(ClientId client, const uint8_t* bytes, size_t length) = 0;
    // Maps bytes bytes of the object from offset 0, read-only unless `writable`, which only a
    // buffer a Capture may name asks for. bytes is width * height * 4, checked in 64 bits against
    // the limits of 1.5 before this call.
    virtual MapError Map(int descriptor, uint64_t bytes, bool writable, uint32_t** pixels) = 0;
    virtual void Unmap(uint32_t* pixels, uint64_t bytes) = 0;
    virtual void CloseDescriptor(int descriptor) = 0;
    // Closes the connection. The transport may report it again with ClientGone; the server ignores
    // that.
    virtual void Disconnect(ClientId client) = 0;
    // Ends the process that made the connection, as the kernel named it when the connection was
    // accepted (SO_PEERCRED), never one a message named. Called before Disconnect; a failure is the
    // transport's to log. False when the process was not signalled because its credentials now
    // are not those of a program Force Quit may end (they were read again at this moment: the
    // credentials of the connection are a copy from `Connect`, and the process may have executed a
    // set-id program since); true otherwise, also when there was no process to end.
    virtual bool Kill(ClientId client) = 0;
    // A Force Quit the Server refused for the credentials it was given at accept.
    virtual void ForceQuitRefused(ClientId client) = 0;
};

// Which mapped layers EndLayers ends with LayerDone (M42 1.3).
enum class LayerEnd : uint8_t
{
    // Every dismissable layer: a view opened, the console went, the output changed.
    Dismissable,
    // The dismissable modal layers: a press outside the topmost one's box.
    Modals,
    // The modal layers and popovers, dismissable or not, of the clients that do not answer.
    Unresponsive,
};

// A node of the reader's window 0 (server_access.cpp).
struct AccessZeroEntry;

// A window as the reader's window 0 lists it: in the output's coordinates, the buttons empty when
// the frame has none (M42 1.15).
struct AccessWindow
{
    SurfaceId surface = 0;
    bool focused = false;
    // Minimized, or on another workspace.
    bool hidden = false;
    Graphics::Rectangle frame = {0, 0, 0, 0};
    Graphics::Rectangle close = {0, 0, 0, 0};
    Graphics::Rectangle minimize = {0, 0, 0, 0};
    Graphics::Rectangle maximize = {0, 0, 0, 0};
};

// What the window policy hears about windows (design M40 1.9). Called while the server changes
// state, inside a request: the observer may not call the server or the seat, but WindowUnmapping,
// where it may draw a snapshot through the scene.
class WindowObserver
{
public:
    WindowObserver() = default;
    WindowObserver(const WindowObserver&) = delete;
    WindowObserver& operator=(const WindowObserver&) = delete;
    virtual ~WindowObserver() = default;

    // The desk has something in hand or a view open: no drag may start.
    virtual bool DragBlocked() const
    {
        return false;
    }
    // A drag's pointer stayed over the surface (Drag::DragRaise).
    virtual void DragRaise(SurfaceId surface)
    {
        (void)surface;
    }
    // The window whose frame or content is topmost at the point, 0 for none.
    virtual SurfaceId WindowAt(int32_t x, int32_t y)
    {
        (void)x;
        (void)y;
        return 0;
    }
    // A buffer could not be mapped for lack of memory; the observer gives back what it keeps spare
    // (the mapping is tried once more). Not called from inside the observer's own calls.
    virtual void MemoryTight() {}

    // A client with the focus asked to raise and focus its own mapped window (RaiseWindow).
    virtual void WindowRaiseRequested(SurfaceId surface)
    {
        (void)surface;
    }

    // A window's first buffer was committed; its size is the buffer's.
    virtual void WindowMapped(SurfaceId surface, uint32_t width, uint32_t height) = 0;
    // A commit of a mapped window that stays mapped, with the serial the client named and the
    // size of the buffer it now shows.
    virtual void WindowCommitted(SurfaceId surface, uint32_t serial, uint32_t width,
                                 uint32_t height) = 0;
    // The title or the size limits changed.
    virtual void WindowChanged(SurfaceId surface) = 0;
    // A mapped window is about to go: its node still shows its buffer and the buffer is still
    // mapped. The one event during which Scene::Snapshot may be called.
    virtual void WindowUnmapping(SurfaceId surface) = 0;
    // A mapped window went: unmapped by its client, or its surface or client ended.
    virtual void WindowUnmapped(SurfaceId surface) = 0;
    // A popup or tooltip opened, or a buffer of another size placed it anew: the buffer's place,
    // its margins included (M41 1.8.1).
    virtual void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                             uint32_t height) = 0;
    // The shell asked for a window action (M42 1.5) that the policy carries out: Activate to
    // WindowMenu and HideApp. Checked and bounded by the server; the observer queues it like any
    // other event and acts at its next Settle.
    virtual void ShellActed(const Wire::ShellAction& action)
    {
        (void)action;
    }
    // The shell sent a SetLook that differs from the last (M42 1.12): checked, and already sent
    // to the clients as Theme. The observer applies what it keeps.
    virtual void ShellLooked(const Wire::SetLook& look)
    {
        (void)look;
    }
    // The windows the policy holds, bottom first, for the reader's window 0. False: it holds none
    // to tell, and the server lists its mapped windows by number (also without an observer).
    virtual bool AccessWindows(std::vector<AccessWindow>* windows) const
    {
        windows->clear();
        return false;
    }
};

// The compositor's server side (M39 section 3): clients, surfaces, buffers, the limits of 1.5 and
// the state rules of 1.4, over a Scene and a Transport, with no system header. One thread.
//
// - What a client sends is checked before it is used as a size, an index or a count. A protocol
//   error sends Error, disconnects that client and unmaps what it had; nobody else is touched.
// - I2: a node's source is cleared before the mapping it points at goes, on every path.
// - The server has no window policy: placement, stacking and the focus are the observer's and the
//   seat host's (Desk). What the server wants of the seat is queued as actions and applied by
//   ApplySeatActions, which the policy calls after each seat call and each request.
// - A client whose output queue would pass MaxQueuedOutput is marked and disconnected at the next
//   Flush; nothing iterates over clients while one is removed.
//
// Surface and buffer numbers are the client's own; SurfaceId is global and never reused.
class Server : private DragHost
{
public:
    Server(Transport* transport, Scene* scene);
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    ~Server();

    // A new connection of `process`, which the kernel named (SO_PEERCRED), 0 when it did not, and
    // `service`: its peer credentials hold the Service right and are not a setuid program's or a
    // socket pair's. The Shell and Assistive roles need both the grant and `service`. False
    // when it was refused: past MaxClients (some kept for processes that hold a role), past
    // MaxClientsPerProcess of one process, or after Shutdown (it has been sent an Error and
    // disconnected), or an id that is already a client or 0 (nothing is sent or disconnected: the
    // id belongs to the live client). A connection that sends no good Hello within
    // UnresponsiveAfter gets Error and is disconnected by Tick. `service` is whether the peer's
    // credentials, which the kernel attested, hold the Service right: the shell's and the reader's
    // role needs it beside the grant (security S1b-2); a program `desktop` starts as an app has
    // none. False when the kernel gave none. `user` and `real_user` are its effective and real
    // uid, and 0 when the kernel gave none: Force Quit refuses uid 0, `_greeter`, Service and a
    // `set_id` start (CredentialSetId). `credentials` is true only when the kernel gave the
    // whole set: the lock's surface is refused to a peer without it (security I21).
    bool Accept(ClientId client, int64_t process, int64_t now, bool service, uint32_t user = 0,
                uint32_t real_user = 0, bool set_id = false, bool credentials = false,
                bool confined = false);
    // `desktop`'s word on who holds a role (M42 1.2, I1). A role is asked of the table at each
    // request, by the connection's process, and never kept in the client; Revoke takes it from the
    // process's open connections too.
    // The two limits of Accept, which a test of the 32-client cap needs without 32 processes.
    void SetClientLimits(uint32_t kept_for_roles, uint32_t per_process);
    // The parent of a process, 0 when unknown: a program that the focused app started may take the
    // focus with its first window. Without it no process has a known parent.
    using ParentLookup = uint64_t (*)(uint64_t process);
    void SetParentLookup(ParentLookup lookup);
    // The curtain this server shows while the phase is not Active (M43 1.2, D3); borrowed. Without
    // one the phase still holds and the lock layers are shown by it alone.
    void SetCurtain(Curtain* curtain);
    // A compositor with a session channel is born closed (D2): the phase Greeting with the
    // wallpaper's curtain. Without one it is Active, as the compositor of M39 to M42.
    void SetSessionChannel(bool present);
    // The channel's SetSession (1.2). False for a body that is not valid, and nothing changes. A
    // session that differs from the last disconnects every client granted under another one (I18).
    bool SetSession(const Session::SetSession& session);
    Session::SessionPhase Phase() const;
    // What the boot veil waits for (M43 1.8): the phase is known and, closed, a lock layer has the
    // keyboard or, open, a layer of the Bar is mapped.
    bool ScreenWhole() const;
    bool Closed() const;
    uint32_t SessionNumber() const;
    // The lock key and ShellAction Lock (D5): the phase becomes Locked at once, the curtain
    // included, and `desktop` is to be asked (TakeLockAsked). False, and nothing, unless the phase
    // is Active and there is a channel to ask.
    bool CloseForLock();
    // True once per CloseForLock; the compositor sends LockAsked then.
    bool TakeLockAsked();
    // A file dropped on a confined app's surface, for `desktop` (drag-and-drop.md 9); oldest first.
    bool TakeDropGrant(Session::DropGrant* drop);
    // The processes that refused to quit while the session was ending, for `desktop`.
    void TakeQuitRefusals(std::vector<uint64_t>* processes);
    // `desktop` cancelled the end: the apps are no longer asked, and the window of `process`
    // comes forward with its question.
    void EndCancelled(uint64_t process);
    // now is when the grant was written, -1 for the Server's own clock, which is the last round's.
    bool GrantRole(const Session::Grant& grant, int64_t now = -1);
    void RevokeRole(uint64_t process);
    // A document or note for a running app (docs/design/open-running.md): sent once a connection
    // of the process says it takes them.
    void Deliver(const Session::Deliver& deliver, int64_t now = -1);
    // The processes granted the Shell or the Assistive role that have no connection that said
    // Hello RoleGreetingMs after their grant (stopped before connecting, or waiting for room
    // in the listener's backlog), each once: `desktop` ends them as it ends one that stops
    // answering. Taken after Tick.
    void TakeUngreetedRoleHolders(std::vector<uint64_t>* processes);
    // The processes with the Shell or the Assistive role that did not answer two pings in
    // StuckAfter, or that the user's key named (ReportShellStuck), each once per press or per
    // silence. Taken after Tick and after the input.
    void TakeStuckRoleHolders(std::vector<uint64_t>* processes);
    // `Super+Shift+Alt+Esc` (M42 1.3): the shell process that has a connection is reported stuck;
    // while the phase is not Active, the lock's process instead (M43 1.2).
    void ReportShellStuck();
    uint32_t RolesOf(ClientId client) const;
    uint32_t RolesOfProcess(uint64_t process) const;
    // QuitRequested to every client that has greeted, windows or not, and to each that greets
    // later: one that was at its gate or had not said Hello is asked as well.
    void EndClients();

    // The socket ended or failed. Everything of the client goes; nothing is sent.
    void ClientGone(ClientId client);
    // What one read gave: its bytes and the descriptors that came with them (taken over: every
    // one is closed or mapped and closed here), whether the kernel cut some off (MSG_CTRUNC). The
    // caller reads at most MaxReadPerWake bytes per client and wake.
    void Receive(ClientId client, const uint8_t* bytes, size_t length, const int* descriptors,
                 size_t descriptor_count, bool truncated, int64_t now);
    // Moves queued output to the sockets and removes the clients that failed or overflowed.
    void Flush();
    // Pings, unresponsive clients and connections that never said Hello.
    void Tick(int64_t now);
    // Absolute time of the next ping, unresponsive check or Hello deadline, -1 (NoDeadline) for
    // none.
    int64_t NextDeadline() const;
    // A request for a frame can be answered by presenting: its surface is mapped and not covered.
    bool NeedsFrame() const;
    // A frame was painted and presented: every surface that asked for one and is not covered gets
    // Frame, once. Not called while the console is hidden.
    void Presented(uint32_t time_ms);
    // The windows whose thumbnails are on the screen (design M40 1.8): such a window counts as
    // drawn though it is covered, so a request for a frame is answered at most every
    // ThumbnailFrameInterval; one that is visible by itself gets Frame as before. Replaces the
    // last list.
    void SetThumbnailed(const std::vector<SurfaceId>& surfaces);
    // The absolute time (the loop's) at which a thumbnailed, covered window that asked for a frame
    // is next owed one, -1 for none and for one owed already (NeedsFrame says that).
    int64_t FrameWake() const;
    // Clients get Close for their windows, then everything is torn down.
    void Shutdown();

    // Compositor time (docs/design/compositor-time.md 2 to 4), for Round::Pace. Test builds only;
    // elsewhere nothing here is ever set and no Time is sent.
    // The pacer owns the mode (follow or held); the Round reads `ui` from it and tells the server.
    Pacer& TimePacer()
    {
        return m_pacer;
    }
    const Pacer& TimePacer() const
    {
        return m_pacer;
    }
    // Never moves back. Time is queued to a client before its next event when it has not heard it.
    void SetUiNow(int64_t ui);
    int64_t UiNow() const
    {
        return m_ui;
    }
    // The earliest wake after what the client has heard, among timed clients that are not
    // excluded; -1 (NoDeadline) for none.
    int64_t NextWake() const;
    // Queues Time{ui} to every timed client whose wake is at or before `ui` and that has not heard
    // it. Returns whether any was queued.
    bool TimeReached(int64_t ui);
    // Every greeted, timed, live, not excluded client is quiet (design 4).
    bool AllQuiet() const;
    // The first such client that is not quiet, 0 for none; its app id is copied by ExcludeBusy.
    ClientId FirstBusy() const;
    // Marks the first busy client excluded until its next Wait and copies its app id, which is
    // empty when it has none. False when nobody was busy.
    bool ExcludeBusy(char (&app_id)[Wire::AppIdLength]);
    // The client whose wake is the earliest after what it has heard: the one an Advance that ran
    // out of steps names. False for none.
    bool WakeOwner(int64_t wake, char (&app_id)[Wire::AppIdLength]) const;
    // Counters that only grow: requests read from a timed client other than Wait and Pong (the
    // advance "worked"), and requests read from a timed client that was not quiet when it sent one
    // (the stall limit starts over).
    uint64_t TimedRequests() const
    {
        return m_timed_requests;
    }
    uint64_t BusyRequests() const
    {
        return m_busy_requests;
    }
    // Messages queued and not yet flushed, to any client.
    bool OutputPending() const;
    // Copies the app id of the first client with output pending; false for none.
    bool PendingOwner(char (&app_id)[Wire::AppIdLength]) const;

    // The Tester's active Advance. The server records it on Advance; Round::Pace steps it and
    // ends it with AnswerAdvance.
    struct ActiveAdvance
    {
        bool active = false;
        ClientId tester = 0;
        uint32_t serial = 0;
        int64_t target = 0;
        uint32_t steps = 0;
        int64_t stall_since = 0;
        // TimedRequests() when the advance began, for the Worked flag.
        uint64_t timed_base = 0;
        // Injector::Queued() when the advance began: what it waits for.
        uint64_t injections = 0;
    };
    const ActiveAdvance& CurrentAdvance() const
    {
        return m_advance;
    }
    void CountAdvanceStep()
    {
        ++m_advance.steps;
    }
    void RestartStall(int64_t real)
    {
        m_advance.stall_since = real;
    }
    // Sends Advanced to the Tester, ends the advance. `app_id` may be null. Does nothing when no
    // advance is active.
    void AnswerAdvance(uint32_t status, uint32_t flags, const char* app_id);
    // The oldest capture waiting, by arrival; false for none. It waits until AnswerCapture, which
    // is false for a client that is gone or has none. Whoever draws it checks the buffer again.
    // Injected input (docs/design/screenshot.md 7.2), in test builds only: whether a message
    // waits, and the oldest one given to the seat and answered.
    bool InjectionPending() const;
    void ApplyInjection(Seat* seat);
    // The portal's Full Disk Access dialog (docs/design/folder-grants.md D8): a guarded window
    // takes no injected input and no accessibility action, and no input at all while something
    // else is drawn over it or for GuardedInputDelayMs after it mapped or was last overlapped.
    bool IsGuarded(SurfaceId surface) const;
    bool GuardTakesInput(SurfaceId surface);
    // Whether an injection queued before the current Advance still waits. Later ones do not hold
    // it, or a queue kept full would never let it end.
    bool AdvanceAwaitsInjection() const;
    bool NextCapture(ClientId* client, Wire::Capture* capture) const;
    bool AnswerCapture(ClientId client, const Wire::Captured& answer);
    // The memory a capture may write: the client's buffer `number` if it is live, premultiplied
    // ARGB and on no surface now. `room` is in pixels.
    bool CaptureTarget(ClientId client, uint32_t number, uint32_t** pixels, uint64_t* room);
    Graphics::Rectangle OutputBounds() const;

    void SetObserver(WindowObserver* observer);
    // The display's modes for the Settings role's resolution menu; null, or one that cannot
    // change, refuses every change. Must outlive the server.
    void SetModeControl(ModeControl* control);

    // The output and theme as sent in Welcome, and to every client when they change (D14).
    void SetOutput(int32_t width, int32_t height);
    // The scale in thousandths that Output reports; it only reports, nothing on the wire scales
    // (D35).
    void SetScale(uint32_t scale);
    void SetTheme(uint32_t theme, uint32_t accent, uint32_t flags);

    // Applies what requests decided to the seat, in order: hit tests to refresh, surfaces that
    // went. It never moves the focus.
    void ApplySeatActions(Seat* seat);
    // Drag and drop (docs/design/drag-and-drop.md section 2). The seat given to ApplySeatActions
    // is the one a drag grabs; the policy tells the rest. `under` is the surface under the
    // pointer at (x, y) of the output, 0 for none.
    const Drag& CurrentDrag() const;
    // The seat holds the grab of a drag, which may have ended meanwhile.
    bool DragGrabbing() const;
    void DragOver(SurfaceId under, int32_t x, int32_t y, uint32_t modifiers);
    void DragGrabEnded(bool cancelled, SurfaceId under, int32_t x, int32_t y, uint32_t modifiers);
    // A button the seat sent to a surface went up: it ends a drag still being collected.
    void DragButtonReleased(uint32_t button);
    void CancelDrag(DragReason reason);
    bool SeatActionsPending() const;

    // Popups and tooltips (M41 1.8.1): PopupDone for every one of the window's, or of all windows
    // when the window is 0, that has not ended yet. For what ends them that the server does not
    // see itself: the console went away, the policy moved, resized, hid or unfocused the window.
    void EndPopups(SurfaceId window);

    // A press on a surface (0 over a decoration, a view or the desktop): the first press of a
    // capture ends every tooltip, and every popup the press is not on a surface of the same
    // client as. True when one was dismissed: the press goes nowhere (M41 1.8.1 rule 4).
    bool DismissPopups(SurfaceId under);
    // Every tooltip, for what ends them that the server does not see itself: a key the policy took.
    void EndTooltips();
    // Every popup and tooltip that is not of a lock layer: what the screen closing takes from view.
    void EndPopupsOutsideLock();

    // Layers that end with LayerDone: the surface is unmapped and answers to nothing but
    // DestroySurface (PopupEnded says so), and a layer that held the keyboard gives it back.
    void EndLayers(LayerEnd which);
    // The layers that can hold the keyboard (M42 1.4), as Desk::KeyboardOwner asks: the topmost
    // mapped layer of the kind with keyboard 2, 0 for none. A layer of a client that does not
    // answer is none.
    SurfaceId ModalLayer() const;
    SurfaceId PopoverWithKeyboard() const;
    // The layer parent of the newest open popup of a layer with keyboard 1 or 2, 0 for none.
    SurfaceId PopupLayerParent() const;
    // While the phase is not Active, the only keyboard there is: the lock layer that is the
    // parent of the newest open popup, else the topmost lock layer with keyboard 2.
    SurfaceId LockKeyboardOwner() const;
    // A lock layer, or a popup or tooltip of one: all the pointer reaches while the phase is not
    // Active.
    bool IsLockSurface(SurfaceId surface) const;
    // The layer ShellFocus gave the keyboard to, 0 for none.
    SurfaceId ShellFocusLayer() const;
    // A press elsewhere, a view or Hidden: the keyboard goes back.
    void ReturnShellFocus();
    // SetLayer::flags of a layer whose SetLayer has been applied, 0 for any other surface.
    uint32_t LayerFlagsOf(SurfaceId surface) const;
    // A grab or a view is on: no popup of a layer opens (M42 1.3). The policy tells it at each
    // Settle.
    void SetLayerPopupsBlocked(bool blocked);

    // The topmost surface that takes input at the point, 0 for none; the surface's top-left.
    SurfaceId SurfaceAt(int32_t x, int32_t y) const;
    bool SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) const;
    // A window's content origin, mapped or not: the only way a content node moves. Pointer
    // coordinates and popup places follow from it. A move of a mapped window ends its popups.
    void PlaceSurface(SurfaceId surface, int32_t x, int32_t y);
    // Asks the client to close the window; the client decides. At most one Close per surface waits
    // unsent: it goes out at the next Flush that finds the client's queue empty, and never to a
    // client that is unresponsive, so a second request while one waits adds nothing.
    void RequestClose(SurfaceId surface);
    // The surface's client has not answered a Ping for UnresponsiveAfter; false for an unknown one.
    bool SurfaceUnresponsive(SurfaceId surface) const;
    // ForceQuit for the surface's client; false for an unknown surface. Another name than the
    // client's, since both numbers are plain integers.
    bool ForceQuitWindow(SurfaceId surface);
    // Whether Force Quit ended this process, forgotten by asking since its pid may be used again;
    // the last MaxForceQuitsKept are remembered.
    bool TakeForceQuit(uint64_t process);
    // Asks that the window be sent a Configure with this size (0x0: the client's choice) and
    // state, and returns the serial it will carry. At most one waits per surface and a newer one
    // replaces it, with the same serial; it is appended by the Flush that finds the client's queue
    // empty, so a surface has at most one Configure in the queue and the queue is never rewritten
    // (M40 1.5 rule 10). 0 for an unknown surface, a popup, or a client that ended.
    uint32_t Configure(SurfaceId surface, uint32_t width, uint32_t height, uint32_t state);
    // A Configure waits and the next Flush would append it: its client lives and its queue is
    // empty. False while the queue is not (POLLOUT wakes the loop then), so the loop never spins
    // on it.
    bool ConfigureWaiting() const;
    // The app_id the surface's client greeted with; empty for an unknown surface.
    const char* AppIdOf(SurfaceId surface) const;
    // The surface's buffer has an alpha channel; false for none.
    bool ArgbOf(SurfaceId surface) const;

    // Delivery to the client of a surface; unknown surfaces and unresponsive clients' motion are
    // dropped silently. Motion is held until another event for the surface or Flush, and a newer
    // one replaces it.
    void SendPointerEnter(SurfaceId surface, int32_t x, int32_t y);
    void SendPointerLeave(SurfaceId surface);
    void SendPointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms);
    void SendPointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                           uint32_t modifiers);
    void SendPointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                           uint32_t time_ms);
    void SendKeyEnter(SurfaceId surface, uint32_t modifiers);
    void SendKeyLeave(SurfaceId surface);
    void SendKey(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
                 uint32_t time_ms);

    // State, for the loop, the policy and the tests.
    size_t ClientCount() const;
    // Connections that are over: clients that ended for any reason and connections turned away,
    // never reset. The loop's resource report is due whenever it changes, also when the count of
    // clients came back to what it was.
    uint64_t ClientsGone() const;
    bool HasClient(ClientId client) const;
    bool Greeted(ClientId client) const;
    bool Unresponsive(ClientId client) const;
    size_t SurfaceCount(ClientId client) const;
    size_t BufferCount(ClientId client) const;
    uint64_t MappedBytes(ClientId client) const;
    size_t QueuedBytes(ClientId client) const;
    size_t TotalBuffers() const;
    SurfaceId FindSurface(ClientId client, uint32_t number) const;
    bool SurfaceExists(SurfaceId surface) const;
    NodeId NodeOf(SurfaceId surface) const;
    bool IsMapped(SurfaceId surface) const;
    // Buffer numbers, 0 for none. The pending one is what an Attach asked for and Commit has not
    // applied.
    uint32_t CurrentBuffer(SurfaceId surface) const;
    uint32_t PendingBuffer(SurfaceId surface) const;
    bool HasPendingAttach(SurfaceId surface) const;
    bool FramePending(SurfaceId surface) const;
    const char* TitleOf(SurfaceId surface) const;
    // minimum width, minimum height, maximum width, maximum height, each cut to MaxBufferSide.
    void SizeLimitsOf(SurfaceId surface, uint32_t limits[4]) const;
    // A Wire::PointerShape number.
    uint32_t PointerShapeOf(SurfaceId surface) const;
    // The last SetFullscreen of a window the policy has not taken yet: true and `*on` when there
    // is one (the policy decides by the focus and answers with Configure), false when none.
    bool TakeFullscreen(SurfaceId surface, bool* on);
    uint32_t ConfigureSerial(SurfaceId surface) const;
    // Wire::RoleWindow, RolePopup, RoleTooltip or RoleLayer; 0 for an unknown surface.
    uint32_t RoleOf(SurfaceId surface) const;
    // A popup that has ended is mapped no more and answers to nothing but DestroySurface.
    bool PopupEnded(SurfaceId surface) const;
    // 0 until PlacePopup.
    SurfaceId ParentOf(SurfaceId surface) const;
    // The window or layer a popup or tooltip hangs from, through its popups; 0 for any other
    // surface and for a chain that is broken.
    SurfaceId PopupOwnerOf(SurfaceId surface) const;
    // The surface that has the keyboard as the seat last told the server, 0 for none.
    SurfaceId FocusedSurface() const;

    // The shell link (M42 1.5). The connection of the process that holds the Shell role and sent
    // ShellAttach, 0 for none; the newest attach wins and the older connection is superseded.
    ClientId ShellClient() const;
    // The connection of the Tasks role that attached (M44 D35), 0 for none.
    ClientId TasksClient() const;
    // The client of a surface, 0 for an unknown one.
    ClientId ClientOf(SurfaceId surface) const;
    // What the shell is told about an app (ShellApp): a connection that is greeted, holds neither
    // the Shell nor the Assistive role, and has a window, app flags or a grant from `desktop`.
    struct AppInfo
    {
        ClientId client;
        uint64_t process;
        uint32_t flags; // Wire::ShellApp* bits
        uint32_t windows;
        char app_id[Wire::AppIdLength];
    };
    // In client order.
    void AppsOf(std::vector<AppInfo>* apps) const;
    // The newest complete menu list of a client (M42 1.6). `generation` is never the same for two
    // lists, whatever serial the client gave them; `states` counts MenuState changes of the list.
    struct MenuInfo
    {
        uint64_t generation;
        uint32_t serial;
        uint32_t count;
        uint64_t states;
    };
    // False for a client with no complete list.
    bool MenuOf(ClientId client, MenuInfo* info) const;
    // An item of that list, valid until the server next handles a request; null when out of range.
    const Wire::MenuItem* MenuItemOf(ClientId client, uint32_t index) const;
    // Bytes the client's lists hold, the one that is complete and the one that is being sent.
    size_t MenuBytesOf(ClientId client) const;
    // The mapped windows of a client, in surface order.
    void WindowsOf(ClientId client, std::vector<SurfaceId>* windows) const;
    // A grant of `desktop` names the process (a launched app, the shell, the reader).
    bool Granted(uint64_t process) const;
    // Queues one encoded event for a client; false for an unknown one or one that would pass its
    // queue's limit (which dooms it: callers check QueuedBytes first).
    bool SendEvent(ClientId client, Wire::Opcode opcode, uint32_t object, const uint8_t* message,
                   size_t size);
    // M42 1.4, who gets the focus when a window maps. Called once for each window the policy
    // takes, with the window that has the focus now (0 for none); false means the window opens
    // below the focused one and its app is marked Attention. With no shell attached it is true.
    bool FocusOnMap(SurfaceId window, SurfaceId focused);
    // Force Quit (M42 1.5, I5), by the app's number as the shell names it. True only when all
    // three checks hold when this is called: the client lives and has greeted, no role of its
    // process is granted, and it is unresponsive now (the shell's ShellApp was maybe stale, so the
    // flag is looked at again here). Then the process the kernel recorded for its connection is
    // ended, and the connection.
    bool ForceQuit(ClientId client);
    // The dock's item for an app, in the output's pixels: the flights' target. False without one.
    bool IconRectOf(ClientId client, Graphics::Rectangle* rectangle) const;

    // Notifications (M42 1.9, I10): what clients sent that the shell has not been sent yet, the
    // oldest first, at most Wire::MaxPendingNotices. A client's burst and rate are checked when it
    // sends; what passes them goes here, and a shell that is slow or away loses the oldest.
    struct Notice
    {
        ClientId app;
        Wire::Notify body;
    };
    // Null when none waits; valid until the next call that changes the ring.
    const Notice* NoticeFront() const;
    void PopNotice();
    size_t NoticeCount() const;
    // Notifications dropped for a client's rate or for the ring, since the start.
    uint64_t NoticesDropped() const;

    // Settings (M44 1.6, D23, I16): the asks of Settings-role clients the shell is to be sent, and
    // what is pending until it answers. An ask over a client's bounds is dropped, never an error.
    const SettingsRelay::Ask* SettingUnsent() const;

    // The accessibility reader (design 1.15): at most one, the client that holds the Assistive
    // role and attached. Its queries wait for the apps in AccessRelay's tables.
    bool ReaderAttached() const
    {
        return m_reader != 0;
    }
    size_t AccessPending() const
    {
        return m_access.Count();
    }
    // Where the reader's ring is drawn, in the output; empty when it is not.
    const Graphics::Rectangle& AccessRing() const
    {
        return m_ring_shown;
    }
    void MarkSettingSent();
    size_t SettingsUnsent() const;
    size_t SettingsPending() const;
    uint64_t SettingsDropped() const;

    // The shell's shortcuts (M42 1.4): the key's modifiers are ModifiersBesideSuper of the event.
    // False when the shell registered no such key.
    bool MatchShortcut(uint16_t code, uint32_t modifiers, uint32_t* id, uint32_t* flags) const;
    // Shortcut {id, time} to the shell; false when it was not sent (no shell, or one that does not
    // read: a key press never dooms it).
    bool SendShortcut(uint32_t id, uint32_t time_ms);
    // A press that hit no window and no surface (1.13); false when the shell is not there or its
    // queue is half full.
    bool SendBackgroundPress(int32_t x, int32_t y, uint32_t button, uint32_t modifiers);
    size_t ShortcutCount() const;
    // Registrations ignored: a key of the window table, a key held under another number, past 32.
    uint64_t ShortcutsRefused() const;

    // Layer surfaces (M42 1.3). One that is mapped: its place, what it asks for.
    struct LayerInfo
    {
        SurfaceId surface;
        uint32_t layer;
        // The buffer's top-left and size, and the box (the buffer less the shadow), in the output.
        Graphics::Rectangle buffer;
        Graphics::Rectangle box;
        uint32_t keyboard;
        uint32_t exclusive;
        uint32_t flags;
        uint32_t scrim;
    };
    // The mapped layers, in surface order.
    void LayersOf(std::vector<LayerInfo>* layers) const;
    // The topmost mapped layer surface that takes input at the point, 0 for none: a window above
    // it hides it, and so does a popup, which SurfaceAt would answer.
    SurfaceId LayerAt(int32_t x, int32_t y) const;
    // SetLayer::layer of a layer whose SetLayer has been applied, 0 for any other surface.
    uint32_t LayerKindOf(SurfaceId surface) const;
    // What the mapped layers reserve, summed on each side, and the zones of a shell that ended
    // within LayerGraceMs. Not cut to the output (Wm::ClampReserved is the policy's).
    Wm::Reserved LayerReserved() const;

private:
    struct Client;
    struct Surf;

    struct Buffer
    {
        uint32_t number = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t format = 0;
        uint32_t* pixels = nullptr;
        uint64_t bytes = 0;
        Graphics::Surface view{0, 0};
        // A buffer the client destroyed while a surface still shows it or waits to: it keeps its
        // mapping until that ends, answers to no number and is never released.
        bool live = true;
        Surf* current_on = nullptr;
        Surf* pending_on = nullptr;
    };

    struct Surf
    {
        Client* client = nullptr;
        uint32_t number = 0;
        SurfaceId id = 0;
        NodeId node = 0;
        bool mapped = false;
        int32_t x = 0;
        int32_t y = 0;
        Buffer* current = nullptr;

        bool attach_pending = false;
        Buffer* pending = nullptr;
        std::vector<Graphics::Rectangle> damage;
        uint32_t damage_requests = 0;
        bool opaque_pending = false;
        Graphics::Rectangle opaque_next = {0, 0, 0, 0};
        Graphics::Rectangle opaque = {0, 0, 0, 0};
        bool frame_pending = false;
        bool frame_wanted = false;
        // When Frame was last sent, for the thumbnailed windows' interval.
        int64_t frame_sent_at = INT64_MIN / 4;
        // RequestClose asked and the Close is not in the queue yet.
        bool close_wanted = false;

        // The serial of the newest Configure appended to the queue; a commit may name at most this.
        uint32_t configure_serial = 0;
        // A Configure waits outside the queue until the queue is empty.
        bool configure_wanted = false;
        uint32_t configure_width = 0;
        uint32_t configure_height = 0;
        uint32_t configure_state = 0;
        // Popups and tooltips. A popup that ended keeps its number until the client destroys it.
        uint32_t role = Wire::RoleWindow;
        bool placed = false;
        bool ended = false;
        SurfaceId parent = 0;
        Graphics::Rectangle anchor = {0, 0, 0, 0};
        PopupSide side = PopupSide::Below;
        PopupMargin margin = {0, 0, 0, 0};
        char title[Wire::TitleLength] = {};
        bool guarded = false;
        // Input waits until then; GuardWaiting while overlapped.
        int64_t guard_until = 0;
        uint32_t limits[4] = {};
        uint32_t shape = static_cast<uint32_t>(Wire::PointerShape::Arrow);
        // SetFullscreen not taken by the policy yet: 0 none, 1 on, 2 off.
        uint8_t fullscreen_request = 0;

        // Layers. A SetLayer waits for the commit as an Attach does; the box is where the layer's
        // shadowless part is in the output.
        bool layer_next_set = false;
        Wire::SetLayer layer_next = {};
        bool layer_set = false;
        Wire::SetLayer layer = {};
        // Which of two layers is the newer, for "the topmost" (a layer maps once and stays).
        uint64_t layer_order = 0;
        Graphics::Rectangle box = {0, 0, 0, 0};
        // The tint under a modal layer: a node of the layer's scene layer below the layer's own.
        std::unique_ptr<ScrimPainter> scrim;
        NodeId scrim_node = 0;

        bool motion_pending = false;
        int32_t motion_x = 0;
        int32_t motion_y = 0;
        uint32_t motion_time = 0;

        bool drag_motion_pending = false;
        Wire::DragMotion drag_motion = {};
        // DragTypes: what a confined client's surface takes.
        std::vector<std::string> drop_types;
        // drop_types as the drag under way found them: changing them then would tell the app
        // which type is being dragged.
        std::vector<std::string> drag_types;
    };

    struct Client
    {
        Client(ClientId client_id, Transport* transport);

        ClientId id;
        // The kernel's word on the connection's process, 0 for none; a role is looked up by it.
        uint64_t process = 0;
        bool service = false;
        uint32_t user = 0;
        uint32_t real_user = 0;
        bool set_id = false;
        bool credentials = false;
        Wire::Decoder decoder;
        Wire::DescriptorSlot slot;
        bool greeted = false;
        bool doomed = false;
        char app_id[Wire::AppIdLength] = {};
        std::vector<std::unique_ptr<Surf>> surfaces;
        std::vector<std::unique_ptr<Buffer>> buffers;
        uint64_t mapped_bytes = 0;
        bool tearing = false;
        // Another connection of its process took the shell's layers (M42 4): this one's end, and
        // its requests that need the Shell role are NotPermitted.
        bool superseded = false;
        // Set when a press dismissed one of its popups; no popup of the client opens again until
        // a press or a key press has been delivered to one of its surfaces, so a client cannot
        // swallow every click by reopening a popup each time.
        bool popups_blocked = false;
        // ShellAttach was accepted (M42 1.5).
        bool shell_attached = false;
        // TasksAttach was accepted (M44 D35).
        bool tasks_attached = false;
        // SetAppFlags, M42 1.5: Wire::AppOpensWindows, AppQuitsWithLastWindow.
        uint32_t app_flags = 0;
        // A window of it did not take the focus when it mapped (M42 1.4); cleared when one has it.
        bool attention = false;
        // The windows the policy has taken, so that "its first window" is told.
        uint32_t windows_taken = 0;
        // The shell opened a window for it or activated one of its windows, -1 for never.
        int64_t asked_at = -1;
        // QuitRequested events not yet answered by QuitRefuse, and when the last one went.
        uint32_t quit_asks = 0;
        int64_t quit_asked_at = 0;
        bool has_icon = false;
        Graphics::Rectangle icon = {0, 0, 0, 0};
        // The client's menus (M42 1.6): the complete list, and the one MenuBegin started.
        struct MenuList
        {
            std::vector<Wire::MenuItem> items;
            uint32_t serial = 0;
            uint64_t generation = 0;
            uint64_t states = 0;
        };
        struct MenuBuild
        {
            std::vector<Wire::MenuItem> items;
            bool active = false;
            uint32_t serial = 0;
            uint32_t count = 0;
            uint32_t titles = 0;
            uint32_t max_menu = 0;
        };
        MenuList menu;
        MenuBuild menu_build;
        // What the shell registered (M42 1.4), by its own numbers.
        struct ShortcutEntry
        {
            uint32_t id;
            uint32_t code;
            uint32_t modifiers;
            uint32_t flags;
        };
        std::vector<ShortcutEntry> shortcuts;
        // The rate of Notify: thousandths of a notification, refilled at NoticesPerSecond.
        int64_t notice_tokens = int64_t{Wire::NoticeBurst} * 1000;
        int64_t notice_at = -1;

        std::vector<uint8_t> out;
        // Where the newest message in out starts, -1 when none or when part of it has been sent.
        int64_t tail_start = -1;
        Wire::Opcode tail_opcode = Wire::Opcode::Hello;
        uint32_t tail_object = 0;

        // A ClipboardGet being answered, in chunks as the queue has room (D4).
        struct ClipboardSend
        {
            bool active = false;
            uint32_t serial = 0;
            size_t offset = 0;
            uint64_t generation = 0;
        };
        ClipboardSend clipboard_send;
        // A DragDrop's content, in the same chunks.
        struct DragSend
        {
            bool active = false;
            uint32_t drag = 0;
            uint32_t kind = 0;
            size_t offset = 0;
            std::string bytes;
        };
        DragSend drag_send;
        bool confined = false;

        int64_t connected_at = 0;
        int64_t last_answer = 0;
        int64_t ping_sent = 0;
        bool ping_outstanding = false;
        uint32_t ping_serial = 0;
        bool unresponsive = false;
        // Pings sent since the last answer: a role holder that stays silent is sent a second one
        // when it becomes unresponsive, and an answer to either clears both.
        uint32_t pings_unanswered = 0;
        bool stuck_reported = false;

        // Compositor time (design 3): set by the first Wait; `sent` counts every message queued
        // to it, `acked` is the `received` of its last Wait, `heard` the last Time queued.
        bool timed = false;
        uint32_t sent = 0;
        uint32_t acked = 0;
        bool quiet = false;
        int64_t wake = -1;
        int64_t heard = -1;
        bool excluded = false;

        // Capture (docs/design/screenshot.md 3.2): at most one waiting, and the real times of
        // the last ones taken, -1 for none.
        bool capture_pending = false;
        Wire::Capture capture = {};
        uint64_t capture_arrival = 0;
        int64_t capture_times[Wire::CapturesPerSecond] = {-1, -1, -1, -1};
        uint32_t capture_slot = 0;
        // A permitted Capture was taken. `screenshot` exits right after its Notify, so its Revoke
        // can be read before that Notify.
        bool captured = false;
    };

    struct Fault
    {
        bool failed = false;
        Wire::ErrorCode code = Wire::ErrorCode::BadMessage;
        const char* text = "";
    };

    struct SeatAction
    {
        enum class Kind : uint8_t
        {
            Refresh,
            Removed,
        };
        Kind kind;
        SurfaceId surface;
    };

    class DescriptorGuard;

    static void CloseThunk(void* context, int descriptor);
    static Fault Failure(Wire::ErrorCode code, const char* text);

    static bool IsPopup(const Surf* surf);
    const Surf* RootOf(const Surf* popup) const;
    bool IsAncestor(const Surf* ancestor, const Surf* popup) const;
    static bool TakesKeys(const Surf* surf);
    Client* FindClient(ClientId id) const;
    Surf* FindSurf(Client& client, uint32_t number) const;
    Surf* FindById(SurfaceId id) const;
    Buffer* FindBuffer(Client& client, uint32_t number) const;

    // Sends Error when asked and the queue allows, then disconnects and removes the client.
    void Terminate(Client* client, bool send_error, Wire::ErrorCode code, const char* text);
    bool AnyFrameOwed() const;
    bool FrameOwedTo(const Surf* surf, const std::vector<NodeId>& visible) const;
    void Teardown(Client* client);
    void ReapDoomed();
    void AdvanceTo(int64_t now);
    bool TryFlush(Client* client);
    // False when nothing was queued, so Flush does not wait for room that will not come.
    bool PumpClipboard(Client* client);
    bool PumpDrag(Client* client);
    // Queues ClipboardData chunks of `text` from *offset while there is room.
    bool PumpChunks(Client* client, uint32_t serial, uint32_t flags, const std::string& text,
                    size_t* offset, bool* active);

    bool Append(Client* client, Wire::Opcode opcode, uint32_t object, const uint8_t* data,
                size_t size);
    template <typename Body> void Queue(Client* client, uint32_t object, const Body& body);
    void QueueBare(Client* client, Wire::Opcode opcode, uint32_t object);
    void FlushMotion(Surf* surf);
    void FlushClose(Client* client);
    void FlushConfigure(Client* client);
    void SendGreeting(Client* client);

    Fault Handle(Client* client, const Wire::Message& message);
    Fault OnHello(Client* client, const Wire::Hello& hello);
    Fault OnCreateSurface(Client* client, uint32_t number, const Wire::CreateSurface& request);
    Fault OnCreateBuffer(Client* client, uint32_t number, const Wire::CreateBuffer& request);
    Fault OnDestroyBuffer(Client* client, uint32_t number);
    Fault OnAttach(Surf* surf, uint32_t buffer_number);
    Fault OnSetOpaque(Surf* surf, const Wire::SetOpaque& request);
    Fault OnCommit(Surf* surf, uint32_t serial);
    Fault OnPong(Client* client, uint32_t serial);
    Fault OnWait(Client* client, const Wire::Wait& wait);
    Fault OnAdvance(Client* client, const Wire::Advance& advance);
    Fault OnCapture(Client* client, const Wire::Capture& request);
    Fault OnInjectKey(Client* client, const Wire::InjectKey& request);
    Fault OnInjectPointer(Client* client, const Wire::InjectPointer& request);
    template <typename Body> void QueueInjection(Client* client, const Body& request);
    void SendInjected(Client* client, uint32_t serial, uint32_t status);
    void EndInjection();
    void SendCaptured(Client* client, const Wire::Captured& body);
    void SendTime(Client* client);
    void SendAdvanced(Client* client, const Wire::Advanced& body);
    bool InQuietSet(const Client* client) const;
    bool TimedQuiet(const Client* client) const;
    void ReleaseHold(const Client* client);
    Fault OnPlacePopup(Client* client, Surf* surf, const Wire::PlacePopup& request);
    Fault OnSetLayer(Surf* surf, const Wire::SetLayer& request);
    Fault OnShellFocus(Surf* surf, const Wire::ShellFocus& request);
    Fault OnShellAttach(Client* client, const Wire::ShellAttach& request);
    Fault OnTasksAttach(Client* client);
    Fault OnShellAction(Client* client, const Wire::ShellAction& action);
    Fault OnQuitRefuse(Client* client);
    Fault OnDocumentDropped(Client* client);
    void AskToQuit(Client* client);
    void ShowRefuser(Client* client);
    Fault OnSetIconRect(Client* client, const Wire::SetIconRect& request);
    Fault OnMenuBegin(Client* client, const Wire::MenuBegin& begin);
    Fault OnMenuItem(Client* client, const Wire::MenuItem& item);
    Fault OnMenuEnd(Client* client, const Wire::MenuEnd& end);
    Fault OnMenuState(Client* client, const Wire::MenuState& state);
    Fault OnAppMenuChoose(Client* client, const Wire::AppMenuChoose& choose);
    Fault OnClipboardSet(Client* client, const Wire::ClipboardSet& chunk);
    Fault OnClipboardGet(Client* client, const Wire::ClipboardGet& get);
    Fault OnDragStart(Client* client, const Wire::DragStart& start);
    Fault OnDragAccept(Surf* surf, const Wire::DragAccept& accept);
    Fault OnDragTypes(Surf* surf, const Wire::DragTypes& types);
    Fault OnSetGuarded(Surf* surf);
    // The guarded window a surface is or belongs to, null for none.
    Surf* GuardOf(SurfaceId surface) const;
    bool GuardOverlapped(const Surf* guard) const;
    bool GuardBlocks(Surf* surf, bool injected);
    bool GuardedAt(int32_t x, int32_t y) const;
    bool InjectionReachesGuard(const Seat& seat) const;
    bool InjectedKey(uint32_t code) const;
    void UpdateGuards();
    // A confined client of the session's user: the only restricted one a file may be dropped on.
    bool Grantable(const Client* client) const;
    // The one file of the files drag going on, when it has exactly one that fits a DropGrant.
    const UI::FileListEntry* SingleDragFile() const;
    bool TakesDrop(const Surf* surf) const;
    // Not a trusted program of the session's user (docs/design/drag-and-drop.md section 4).
    bool Restricted(const Client* client) const;
    // The surface a drag may tell of itself, null for none.
    const Surf* DragTarget(SurfaceId under) const;
    void FlushDragMotion(Surf* surf);
    bool DragGrab(SurfaceId surface, uint32_t button) override;
    void DragEnter(SurfaceId surface, const DragOffer& offer, int32_t x, int32_t y) override;
    void DragMotion(SurfaceId surface, uint32_t drag, int32_t x, int32_t y,
                    uint32_t modifiers) override;
    void DragLeave(SurfaceId surface, uint32_t drag) override;
    void DragDrop(SurfaceId surface, const DragOffer& offer, uint32_t action, int32_t x, int32_t y,
                  uint32_t modifiers, bool source_restricted, const std::string& content) override;
    void DragRaise(SurfaceId surface) override;
    void DragEnd(uint32_t client, uint32_t id, uint32_t action, DragReason reason) override;
    bool OwnsKeyboard(const Client* client) const;
    Fault OnNotify(Client* client, const Wire::Notify& notify);
    Fault OnSettingSet(Client* client, const Wire::SettingSet& set);
    Fault OnModesGet(Client* client);
    Fault OnRaiseWindow(Client* client, const Wire::RaiseWindow& request);
    Fault OnModeSet(Client* client, const Wire::ModeSet& set);
    Fault OnModeAnswer(Client* client, const Wire::ModeAnswer& answer);
    void SendModeResult(const ModeSwitch::Outcome& outcome);
    Fault OnSettingValue(const Wire::SettingValue& value);
    Fault OnRegisterShortcut(Client* client, const Wire::RegisterShortcut& request);
    Fault OnSetLook(Client* client, const Wire::SetLook& look);
    Fault OnAccessAttach(Client* client, const Wire::AccessAttach& attach);
    Fault OnAccessQuery(Client* client, const Wire::AccessQuery& query);
    Fault OnAccessAction(Client* client, const Wire::AccessAction& action);
    Fault OnAccessHighlight(Client* client, const Wire::AccessHighlight& highlight);
    Fault OnAccessEvent(Client* client, uint32_t object, const Wire::AccessEvent& event);
    Fault OnAccessAnnounce(Client* client, const Wire::AccessAnnounce& announce);
    Fault OnAccessNode(Client* client, uint32_t object, Wire::AccessNode node);
    Fault OnAccessChildren(Client* client, uint32_t object, const Wire::AccessChildren& children);
    Fault OnAccessString(Client* client, uint32_t object, const Wire::AccessString& string);
    Fault OnAccessRange(Client* client, uint32_t object, Wire::AccessRange range);
    Fault OnAccessDone(Client* client, uint32_t object, const Wire::AccessDone& done);
    Fault MatchAccessReply(Client* client, uint32_t object, uint32_t serial,
                           AccessRelay::Reply kind, Surf** surf, AccessRelay::Pending* pending,
                           bool* matched);
    void BuildZero(std::vector<AccessZeroEntry>* nodes) const;
    void AnswerZeroQuery(const Wire::AccessQuery& query);
    void AnswerZeroAction(const Wire::AccessAction& action);
    template <typename Body> void ToReader(const Body& body);
    void ReplyToReader(AccessRelay::Reply kind, uint32_t serial, uint32_t status);
    bool AccessReachable(const Surf* surf) const;
    void SendAccessState(Client* client);
    void TellAccessState(Client* client, const Wire::AccessState& state);
    void DropReader();
    void ExpireAccess();
    void UpdateRing();
    void HideRing();
    // The app as the shell names it: greeted, and holding neither the Shell nor the Assistive role.
    Client* FindApp(ClientId id) const;
    bool HasAppSurface(const Client* client) const;
    void DropIconRects();

    void SendConfigure(Surf* surf, uint32_t width, uint32_t height, uint32_t state);
    void DestroySurf(Surf* surf);
    void Detach(Surf* surf);
    void ClearPending(Surf* surf, bool release);
    void ApplyCommit(Surf* surf, uint32_t serial);
    bool ApplyPopupBuffer(Surf* surf);
    bool OpenPopup(Surf* surf);
    void ApplyLayerCommit(Surf* surf);
    void BuildLayerNodes(Surf* surf);
    void DropLayerNodes(Surf* surf);
    void UnmapLayer(Surf* surf);
    // Puts the node and its input rectangle where the output and the placement say; FollowScrim
    // sizes and tints the scrim.
    void FollowLayer(Surf* surf);
    void FollowScrim(Surf* surf);
    void WantLayerConfigure(Surf* surf);
    void FollowLayers();
    Wm::Reserved ZonesOf(const Client* client) const;
    void KeepZones(const Wm::Reserved& zones);
    void EndLayersOf(Client* client);
    void DropLayer(Surf* surf);
    // The one place that ends a layer with LayerDone, at most once.
    void EndLayer(Surf* surf);
    void EndPopupsOfOtherLayers(const Surf* keep);
    bool HoldsWatchedRole(const Client* client) const;
    uint32_t HeldRoles(const Client* client) const;
    bool HoldsRole(const Client* client, uint32_t role) const;
    bool WatchedPingOutstanding() const;
    SurfaceId TopLayerWithKeyboard(uint32_t kind) const;
    bool LayerParentAllowsPopup(const Surf* popup, const Surf* parent) const;
    void EndStaleLayers();
    void SupersedeOthers(const Client* client);
    bool IsShell(const Client* client) const;
    bool HoldsLayers(const Client* client) const;
    bool LayerPermitted(const Client* client, uint32_t kind) const;
    bool IsLockLayer(const Surf* surf) const;
    bool LayerShown(const Surf* surf) const;
    Layer PopupSceneLayer(const Surf* popup) const;
    void ApplyPhase();
    void DropClientsOfOtherSessions();
    static bool HasConfigure(const Surf* surf);
    void PositionPopup(Surf* surf, const Buffer& buffer);
    void UnmapPopup(Surf* surf);
    void DetachCurrent(Surf* surf);
    void EndPopup(Surf* surf);
    void EndChildrenOf(const Surf* parent);
    void EndPopupsOf(Client* client);
    void ApplyOpaque(Surf* surf);
    void ApplyDamage(Surf* surf);
    void MapWindow(Surf* surf);
    void UnmapWindow(Surf* surf);
    void FreeBuffer(Client* client, Buffer* buffer);
    void FreeIfUnused(Client* client, Buffer* buffer);

    void PushAction(SeatAction::Kind kind, SurfaceId surface);
    SurfaceId NextSurfaceId();

    Transport* m_transport;
    Scene* m_scene;
    WindowObserver* m_observer = nullptr;
    Session::RoleTable m_roles;
    static constexpr size_t MaxForceQuitsKept = 8;
    uint64_t m_force_quits[MaxForceQuitsKept] = {};
    size_t m_force_quit_next = 0;
    uint32_t m_kept_for_roles = Wire::ClientsKeptForRoles;
    Curtain* m_curtain = nullptr;
    Session::SessionPhase m_phase = Session::SessionPhase::Active;
    Session::SessionLook m_curtain_look = Session::SessionLook::Wallpaper;
    uint32_t m_session = 0;
    bool m_has_channel = false;
    bool m_session_told = false;
    bool m_lock_asked = false;
    std::deque<Session::DropGrant> m_drop_grants;
    // SingleDragFile's, decoded once a drag.
    mutable uint32_t m_single_drag = 0;
    mutable bool m_single_found = false;
    mutable UI::FileListEntry m_single_file;
    std::vector<uint64_t> m_refusals;
    uint32_t m_per_process = Wire::MaxClientsPerProcess;
    ParentLookup m_parent_lookup = nullptr;
    bool StartedBy(uint64_t process, uint64_t ancestor) const;
    std::map<ClientId, std::unique_ptr<Client>> m_clients;
    std::map<SurfaceId, Surf*> m_surfaces;
    std::map<NodeId, Surf*> m_nodes;
    std::deque<SeatAction> m_actions;
    size_t m_total_buffers = 0;
    uint64_t m_gone = 0;
    SurfaceId m_last_surface = 0;
    SurfaceId m_focused = 0;
    ClipboardStore m_clipboard;
    Drag m_drag{this};
    Seat* m_seat = nullptr;
    bool m_drag_grab = false;
    SurfaceId m_shell_focus = 0;
    uint64_t m_layer_orders = 0;
    uint64_t m_menu_generation = 0;
    std::deque<Notice> m_notices;
    SettingsRelay m_settings;
    ModeSwitch m_modes;
    AccessRelay m_access;
    ClientId m_reader = 0;
    uint32_t m_reader_flags = 0;
    bool m_ring_wanted = false;
    SurfaceId m_ring_window = 0;
    Graphics::Rectangle m_ring_request = {0, 0, 0, 0};
    Graphics::Rectangle m_ring_shown = {0, 0, 0, 0};
    Graphics::Color m_ring_color = 0;
    int32_t m_ring_border = 0;
    NodeId m_ring_node = 0;
    RingPainter m_ring;
    uint64_t m_notices_dropped = 0;
    uint64_t m_shortcuts_refused = 0;
    Wire::SetLook m_look = {};
    bool m_layer_popups_blocked = false;
    int64_t m_watch_due = -1;
    std::vector<uint64_t> m_stuck;
    std::vector<SurfaceId> m_thumbnailed;
    int64_t m_now = 0;
    Pacer m_pacer;
    // One keyboard and tablet. `m_injecting` is the connection whose messages wait or whose keys
    // are down; its end leaves a release owed, which ApplySeatActions pays.
    Injector m_injector;
    ClientId m_injecting = 0;
    bool m_injection_release = false;
    // An injected report or release is being given to the seat; whether it reached a guard.
    bool m_injecting_now = false;
    bool m_injection_guarded = false;
    std::vector<SurfaceId> m_guarded;
    int64_t m_ui = 0;
    ActiveAdvance m_advance;
    ClientId m_hold_owner = 0;
    uint64_t m_timed_requests = 0;
    uint64_t m_busy_requests = 0;
    uint64_t m_capture_arrivals = 0;
    bool m_shutdown = false;
    bool m_ending = false;
    Wm::Reserved m_grace;
    bool m_grace_active = false;
    int64_t m_grace_until = 0;
    struct RoleWatch
    {
        uint64_t process;
        int64_t due;
    };
    std::vector<RoleWatch> m_role_watch;
    std::vector<uint64_t> m_ungreeted;
    // When each granted process was granted, for "within 60 s of the grant" (M42 1.4).
    struct GrantTime
    {
        uint64_t process;
        int64_t at;
        // The asker, if it had the keyboard focus when the grant came.
        uint64_t focused_asker;
        // For the next window of a delivery, not the process's first; `by_user` only then.
        bool delivery = false;
        bool by_user = false;
    };
    std::vector<GrantTime> m_grant_times;
    struct PendingDocument
    {
        Session::Deliver deliver;
        uint64_t focused_asker;
        int64_t at;
    };
    static constexpr size_t MaxPendingDocuments = 8;
    std::vector<PendingDocument> m_pending_documents;
    void FlushDocuments();
    uint32_t m_scale = 1000;
    int32_t m_output_width = 0;
    int32_t m_output_height = 0;
    uint32_t m_theme = 0;
    uint32_t m_accent = 0;
    uint32_t m_theme_flags = 0;
};

template <typename Body> void Server::Queue(Client* client, uint32_t object, const Body& body)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(object, body, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Body::Op, object, message, size);
    }
}

} // namespace FeatherOS::Desktop

#endif
