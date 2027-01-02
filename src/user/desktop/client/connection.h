#ifndef FEATHEROS_USER_DESKTOP_CLIENT_CONNECTION_H
#define FEATHEROS_USER_DESKTOP_CLIENT_CONNECTION_H

#include "user/desktop/client/peer.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <vector>

namespace FeatherOS::Desktop
{

class Window;
class ShellListener;
class TasksListener;

enum class DisconnectReason : uint8_t
{
    None,
    Closed,      // the program's own Close
    PeerClosed,  // end of file
    IoError,     // a read, write, wait or descriptor failed
    BadMessage,  // the server sent what the protocol does not allow
    ServerError, // an Error event: code and text say which
    OutputFull,  // the server stopped reading and the queue reached its limit
    Timeout,     // Open got no Welcome in time
};

// Events, called from Dispatch (and Open) only, on the program's thread. A callback may destroy
// a window, create one or close the connection; nothing in the library holds a Window across a
// callback. Every method has an empty default.
class Listener
{
public:
    Listener() = default;
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;
    virtual ~Listener() = default;

    virtual void OnOutput(uint32_t width, uint32_t height, uint32_t scale);
    virtual void OnTheme(uint32_t theme, uint32_t accent, uint32_t flags);
    // The sizes are the server's and unchecked: 0 means the client's choice. Window::Resize checks
    // what it is given.
    virtual void OnConfigure(Window* window, uint32_t serial, uint32_t width, uint32_t height,
                             uint32_t state);
    virtual void OnCloseRequest(Window* window);
    // The server ended a popup or tooltip. The window is marked ended first: until the program
    // destroys the Popup, nothing is sent for it and BeginDraw gives null. The callback may
    // destroy it.
    virtual void OnPopupDone(Window* popup);
    virtual void OnFrame(Window* window, uint32_t time_ms);
    // The server released a buffer of the window (read from Dispatch): a BeginDraw that found none
    // free may succeed now. One for the buffer the server still shows, or for one already free,
    // is reported too; the window's state is already updated.
    virtual void OnRelease(Window* window);
    virtual void OnPointerEnter(Window* window, int32_t x, int32_t y);
    virtual void OnPointerLeave(Window* window);
    virtual void OnPointerMotion(Window* window, int32_t x, int32_t y, uint32_t time_ms);
    virtual void OnPointerButton(Window* window, uint32_t button, bool pressed, uint32_t time_ms,
                                 uint32_t modifiers);
    virtual void OnPointerScroll(Window* window, int32_t horizontal, int32_t vertical,
                                 uint32_t time_ms);
    virtual void OnKeyEnter(Window* window, uint32_t modifiers);
    virtual void OnKeyLeave(Window* window);
    virtual void OnKey(Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
                       uint32_t time_ms);
    // The shell asks the app to quit, or to open a window (M42 1.5). The app decides.
    virtual void OnQuitRequested();
    virtual void OnOpenWindow();
    virtual void OnOpenDocument(const Wire::OpenDocument& document);
    // The shell chose an item of the list with this serial (M42 1.6).
    virtual void OnMenuChosen(uint32_t serial, uint32_t id);
    // The user clicked the app's notification of this id (M42 1.9).
    virtual void OnNotifyActivated(uint32_t id);
    // A chunk of the text asked for with ClipboardGet; already checked by
    // Wire::ValidClipboardChunk.
    virtual void OnClipboardData(const Wire::ClipboardSet& chunk);
    virtual void OnDragEnter(Window* window, const Wire::DragEnter& body);
    virtual void OnDragMotion(Window* window, const Wire::DragMotion& body);
    virtual void OnDragLeave(Window* window);
    virtual void OnDragDrop(Window* window, const Wire::DragDrop& body);
    // A chunk of a drop's content; `serial` is the drag's number.
    virtual void OnDragData(const Wire::ClipboardSet& chunk);
    virtual void OnDragEnd(const Wire::DragEnd& body);
    // The shell's value of a setting (M44 1.6), only to a process with the Settings role: `serial`
    // is the one the process gave its SettingSet, 0 for a change it did not ask for. The text is
    // `key=value`, `key=` for a refusal, and has passed Wire::ValidSettingValue.
    virtual void OnSettingChanged(const Wire::SettingValue& value);
    // The display's modes and the end of a trial of one (docs/plans/a4-resolution-menu.md), only
    // to a process with the Settings role; both have passed their Valid function.
    virtual void OnModes(const Wire::Modes& modes);
    virtual void OnModeResult(const Wire::ModeResult& result);
    // A reader attached or left: Wire::AccessQueriesMayCome, Wire::AccessSendFocusEvents, 0 for
    // none.
    virtual void OnAccessState(uint32_t flags);
    // A query or an action of the reader for a surface of the program (`surface` is its number);
    // true when the program answered it. A program that does not gets the answer Refused.
    virtual bool OnAccessQuery(uint32_t surface, const Wire::AccessQuery& query);
    virtual bool OnAccessAction(uint32_t surface, const Wire::AccessAction& action);
    // The answer to an Advance of the Tester (docs/design/compositor-time.md 3).
    virtual void OnAdvanced(const Wire::Advanced& advanced);
    // The answer to a Capture (docs/design/screenshot.md 3.1); checked by ValidCaptured.
    virtual void OnCaptured(const Wire::Captured& captured);
    // The answer to an injection of the Tester (docs/design/screenshot.md 7.1).
    virtual void OnInjected(const Wire::Injected& injected);
    // Once, when the connection ends for any reason but the program's own Close. It is called from
    // Dispatch (or Open) only, never from inside a Window call, Flush or SendRaw that found the
    // failure: those return false and the next Dispatch reports it, before it returns -1, so a
    // handler may destroy or delete its windows. A Close before that cancels it. Every call on the
    // connection and its windows fails from the moment of the failure. code and text are the
    // server's for ServerError.
    // The compositor was restarted and the windows are on the new one; only after SetReconnect.
    // What the program told the old one beyond its windows (menus, flags) it says again here.
    virtual void OnReconnected() {}
    virtual void OnDisconnected(DisconnectReason reason, uint32_t code, const char* text);
};

// The limits the server's Welcome gave, each already cut down to this library's own.
struct ServerLimits
{
    uint32_t max_surfaces = 0;
    uint32_t max_buffers = 0;
    uint32_t max_buffer_side = 0;
    uint32_t max_buffer_pixels = 0;
    uint32_t max_mapped_bytes = 0;
    uint32_t max_damage = 0;
};

// The client's end of the wire (M39 design 4). Single-threaded, no exceptions, no floating point.
//
// - Requests are queued and written without blocking: each Window call ends with one write
//   attempt, Dispatch writes what the socket takes when it is writable, and Flush does so on
//   demand. A server that does not read therefore never blocks the program. The queue holds
//   MaxQueuedBytes; one request past that ends the connection (OutputFull), so the program
//   cannot deadlock on a full socket and cannot grow without bound.
// - Dispatch waits for input, or for room to write while output is queued, so a program that
//   only calls Dispatch also drains its output. It reads at most MaxReadPerDispatch bytes, so a
//   flooding server cannot keep it inside one call.
// - Ping is answered inside Dispatch. A server's garbage, an Error event or a lost socket ends the
//   connection: every call fails at once and OnDisconnected comes once, from the next Dispatch.
//   A write that finds the socket closed (EPIPE) drops the output and refuses requests, but
//   Dispatch still reads what the server sent before closing, so the Error it sent is the reason
//   reported; a peer with nothing left to say is reported as PeerClosed by the first Dispatch.
//   Descriptors are closed exactly once: the memory object of a CreateBuffer as soon as its message
//   was written, or when the connection ends.
class Connection
{
public:
    static constexpr size_t MaxQueuedBytes = size_t{64} * 1024;
    static constexpr size_t MaxReadPerDispatch = size_t{16} * 1024;
    static constexpr size_t ReadChunk = 2048; // what the kernel hands over per read
    static constexpr int DefaultOpenTimeoutMs = 5000;

    // The peer must outlive the connection and is closed by it.
    explicit Connection(Peer* peer);
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    void SetListener(Listener* listener);
    // Where the shell's lists go once ShellAttach was sent; a connection that is not the shell's
    // is never sent them.
    void SetShellListener(ShellListener* listener);
    // Where the Tasks role's list goes once TasksAttach was sent.
    void SetTasksListener(TasksListener* listener);

    // Sends Hello and waits for Welcome (Output and Theme follow it at once and are dispatched).
    bool Open(const char* app_id, int timeout_ms = DefaultOpenTimeoutMs);
    // True also while a lost compositor is being looked for.
    bool Connected() const;
    // Survive a compositor restart (docs/design/compositor-restart.md): the end of the stream
    // starts a bounded search for the new one, in Dispatch, instead of ending the connection.
    void SetReconnect(bool on);
    bool Reconnecting() const;
    static constexpr int64_t ReconnectForMs = 30000;
    static constexpr size_t MaxLosses = 3;
    static constexpr int64_t LossWindowMs = 60000;
    DisconnectReason Reason() const;
    uint32_t ErrorCode() const;
    const char* ErrorText() const;

    // The socket for the program's own poll (POLLIN, and POLLOUT while HasOutput), negative once
    // the connection has ended.
    int Descriptor() const;
    // The peer polls `descriptor` with the socket (Peer::Watch); Dispatch records what it found,
    // for TakeWatchReady, and a caller that waits through Dispatch returns to look.
    void Watch(int descriptor, uint32_t interest);
    void WatchReaders(const int* descriptors, size_t count);
    bool WatchReady() const;
    // The Peer::Watch* bits seen since the last call.
    uint32_t TakeWatchReady();
    bool HasOutput() const;
    size_t QueuedBytes() const;

    // -1 for ever, 0 to poll. Returns the number of events handled, 0 for a timeout or a signal,
    // -1 once the connection has ended (after OnDisconnected, if it was not yet called). While a
    // closed socket is being read dry it never waits.
    int Dispatch(int timeout_ms);
    // Writes what the socket takes; with a timeout, waits that long for the queue to empty. True
    // when the queue is empty and the connection alive. Never reads.
    bool Flush(int timeout_ms = 0);
    // Ends the connection, silently. Windows stay valid objects whose calls fail.
    void Close();

    // The peer's clock, so that a host built on the library needs no second one.
    int64_t NowMilliseconds() const;

    // Compositor time (docs/design/compositor-time.md 3). CompositorNow is the largest Time heard,
    // 0 before one; CompositorTimed is true when the first one came before Welcome, which only a
    // test build's compositor does. Received counts every event decoded, Time included, mod 2^32.
    int64_t CompositorNow() const;
    bool CompositorTimed() const;
    uint32_t Received() const;
    // Requests queued so far, Wait and Advance included, mod 2^32.
    uint32_t RequestsQueued() const;
    // "About to block": Received and the earliest deadline in compositor milliseconds, NoWake for
    // none. Only a test build's compositor accepts it.
    static constexpr uint64_t NoWake = UINT64_MAX;
    bool SendWait(uint64_t wake);
    // The Tester's request; the answer comes as Listener::OnAdvanced.
    bool Advance(uint32_t serial, uint32_t milliseconds);
    // The Tester's too, against a test compositor only; false for what the wire refuses. The
    // answer comes as Listener::OnInjected.
    bool Inject(const Wire::InjectKey& key);
    bool Inject(const Wire::InjectPointer& pointer);

    // A premultiplied ARGB buffer on no surface, for Capture. The mapping stays, also after a
    // disconnect, until DestroyCaptureBuffer, which must come before the connection's end.
    struct CaptureBuffer
    {
        uint32_t number = 0;
        uint32_t* pixels = nullptr;
        uint64_t bytes = 0;
    };
    bool CreateCaptureBuffer(uint32_t width, uint32_t height, CaptureBuffer* buffer);
    void DestroyCaptureBuffer(CaptureBuffer* buffer);
    // Needs the Capture or the Tester role. `serial` and `buffer` replace those of `what`; false
    // for what ValidCapture refuses. The answer comes as Listener::OnCaptured.
    bool Capture(uint32_t serial, uint32_t buffer, const Wire::Capture& what);

    const ServerLimits& Limits() const;
    uint32_t OutputWidth() const;
    uint32_t OutputHeight() const;
    uint32_t OutputScale() const;
    uint32_t Theme() const;
    uint32_t Accent() const;
    uint32_t ThemeFlags() const;

    // The requests of M42 1.5. The first three need the Shell role (the compositor ends the
    // connection of a program that has none); ShellAttach is once, and everything is sent after it.
    bool ShellAttach();
    // Needs the Tasks role (M44 D35); once. The apps follow.
    bool TasksAttach();
    bool ShellAct(uint32_t action, uint32_t window, uint32_t app, uint32_t value);
    bool SetIconRect(uint32_t app, int32_t x, int32_t y, int32_t width, int32_t height);
    // What an app tells of itself: Wire::AppOpensWindows, Wire::AppQuitsWithLastWindow.
    bool SetAppFlags(uint32_t flags);
    // The answer to a QuitRequested by an application that will not quit now.
    bool QuitRefuse();
    // No window was opened for an OpenDocument: the focus it was good for is given up.
    bool DocumentDropped();
    // An app's menu list (M42 1.6), as MenuBegin, MenuItem for each item and MenuEnd; the server
    // takes only a complete list. Each is queued without the others, so that a mode of wintest can
    // send a list that is not one. AppMenuChoose is the shell's.
    bool MenuBegin(uint32_t serial, uint32_t count);
    bool MenuItem(const Wire::MenuItem& item);
    bool MenuEnd(uint32_t serial);
    bool MenuState(uint32_t serial, uint32_t id, uint32_t flags);
    bool AppMenuChoose(uint32_t app, uint32_t serial, uint32_t id);
    bool ClipboardSet(const Wire::ClipboardSet& chunk);
    // DragStart and the content after it, for the press of `button` that is held now.
    bool DragStart(uint32_t id, uint32_t kind, uint32_t actions, uint32_t button,
                   std::string_view bytes);
    bool DragAccept(const Window& window, uint32_t drag, uint32_t action);
    bool DragTypes(const Window& window, const std::string& extensions);
    bool ClipboardGet(uint32_t serial);
    // The Settings role's ask (M44 1.6): `key=value` sets, `key` asks. Sent as it is; the answer is
    // OnSettingChanged. SettingValue is the shell's answer or its own change, `serial` as the
    // AppSetting brought it (0 for a change of its own).
    bool SettingSet(uint32_t serial, const char* text);
    bool SettingValue(uint32_t serial, const char* text);
    // The Settings role's resolution requests; the answers are OnModes and OnModeResult.
    bool ModesGet();
    bool ModeSet(uint32_t width, uint32_t height);
    bool ModeAnswer(bool keep);
    // Asks for the raise and focus of the window with surface number `window` of this connection.
    bool RaiseWindow(uint32_t window);
    // A notification (M42 1.9, any client): `text` is the title, a newline and the body. Sent as it
    // is; the toolkit's Notify cleans what a program passes. More than a burst of 8 and then 4 a
    // second are dropped by the compositor, silently.
    bool Notify(const Wire::Notify& notify);
    // The shell's: a key it takes, a click on a toast, and the look (M42 1.4, 1.9, 1.12).
    bool RegisterShortcut(uint32_t id, uint32_t code, uint32_t modifiers, uint32_t flags);
    bool SetLook(const Wire::SetLook& look);
    // A reply, event or announcement of the access protocol (AccessProvider's), for `object`.
    template <typename Body> bool SendAccess(uint32_t object, const Body& body)
    {
        return SendNow(object, body);
    }

    // Queues bytes as they are, in order with everything else: for the robustness modes of
    // wintest, which send what the library never would.
    bool SendRaw(const uint8_t* bytes, size_t length);

private:
    friend class Window;

    struct Outgoing
    {
        std::vector<uint8_t> bytes;
        size_t sent = 0;
        int descriptor = -1;
        bool with_descriptor = false;
    };

    bool Alive() const;
    Peer* PeerOf() const;
    bool Welcomed() const;
    uint32_t NextSurface();
    uint32_t NextBuffer();
    void Register(Window* window);
    void Unregister(const Window* window);
    Window* FindWindow(uint32_t surface) const;
    size_t WindowCount() const;
    bool ReserveBuffer(uint64_t bytes, bool third);
    void ReturnBuffer(uint64_t bytes);

    bool Queue(const uint8_t* message, size_t size, int descriptor, bool with_descriptor);
    template <typename Body> bool Send(uint32_t object, const Body& body)
    {
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::Encode(object, body, message, sizeof(message));
        return size != 0 && Queue(message, size, -1, false);
    }
    template <typename Body> bool SendNow(uint32_t object, const Body& body)
    {
        const bool queued = Alive() && Send(object, body);
        Kick();
        return queued && Alive();
    }
    bool SendBare(Wire::Opcode opcode, uint32_t object);
    void RefuseQuery(uint32_t surface, const Wire::AccessQuery& query);
    // Takes the descriptor whatever happens.
    bool SendBuffer(uint32_t number, const Wire::CreateBuffer& body, int descriptor);
    // One write attempt of what is queued.
    void Kick();
    void WriteQueued();
    void Fail(DisconnectReason reason, uint32_t code, const char* text);
    void BeginDrain();
    void DropOutput();
    void Deliver();
    int DispatchOnce(int timeout_ms);
    int Drain();
    int ReadAvailable();
    bool Handle(const Wire::Message& message);
    bool HandleWindowEvent(const Wire::Message& message);
    bool HandlePopupDone(uint32_t surface);
    bool OnWelcome(const Wire::Welcome& welcome);

    Peer* m_peer;
    uint32_t m_watch_ready = 0;
    Listener* m_listener = nullptr;
    ShellListener* m_shell_listener = nullptr;
    TasksListener* m_tasks_listener = nullptr;
    Wire::Decoder m_decoder;
    std::deque<Outgoing> m_out;
    size_t m_out_bytes = 0;
    std::vector<Window*> m_windows;
    ServerLimits m_limits;
    enum class State : uint8_t
    {
        Open,
        Draining, // a write found the socket closed; reading on for the server's last words
        Lost,     // the compositor went away; Dispatch looks for the next one
        Dead,
    };

    bool Lose(DisconnectReason reason);
    void Die(DisconnectReason reason, uint32_t code, const char* text);
    void Search(int timeout_ms);
    void AnnounceLoss();
    void Restore();
    bool SendHello();

    State m_state = State::Open;
    bool m_reconnect = false;
    // Attached as the shell or as a Tasks reader: not restorable.
    bool m_attached = false;
    bool m_restoring = false;
    bool m_loss_pending = false;
    char m_app_id[Wire::AppIdLength] = {};
    int64_t m_retry_at = 0;
    int64_t m_retry_delay = 0;
    int64_t m_give_up_at = 0;
    int64_t m_losses[MaxLosses] = {};
    size_t m_loss_count = 0;
    uint32_t m_pointer_surface = 0;
    uint32_t m_key_surface = 0;
    bool m_notify = false;
    bool m_read_idle = false;
    bool m_hello_sent = false;
    bool m_welcomed = false;
    int64_t m_compositor_now = 0;
    bool m_compositor_timed = false;
    uint32_t m_received = 0;
    uint32_t m_queued = 0;
    DisconnectReason m_reason = DisconnectReason::None;
    uint32_t m_error_code = 0;
    char m_error_text[Wire::ErrorTextLength] = {};
    uint32_t m_last_surface = 0;
    uint32_t m_last_buffer = 0;
    uint32_t m_buffers_live = 0;
    uint64_t m_mapped_bytes = 0;
    uint32_t m_output_width = 0;
    uint32_t m_output_height = 0;
    uint32_t m_output_scale = 0;
    uint32_t m_theme = 0;
    uint32_t m_accent = 0;
    uint32_t m_theme_flags = 0;
};

} // namespace FeatherOS::Desktop

#endif
