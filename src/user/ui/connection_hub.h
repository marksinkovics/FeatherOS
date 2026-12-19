#ifndef FEATHEROS_USER_UI_CONNECTION_HUB_H
#define FEATHEROS_USER_UI_CONNECTION_HUB_H

#include "clock.h"
#include "event.h"

#include "user/desktop/client/access_provider.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/shell.h"

#include <stdint.h>

#include <deque>
#include <limits>
#include <vector>

namespace FeatherOS::UI
{

class WindowHost;

// What a program hears of the desktop outside its windows (M42 1.5, 1.6, 1.9): the shell's
// events too, which only a process that attached is sent. Every method has an empty default and
// is called from inside Dispatch: a handler that opens a window must defer it.
class AppHandler : public Desktop::ShellListener
{
public:
    // After a compositor restart: what was said beyond the windows is said again.
    virtual void OnReconnected();
    virtual void OnQuitRequested();
    virtual void OnOpenWindow();
    virtual void OnOpenDocument(const Desktop::Wire::OpenDocument& document);
    virtual void OnMenuChosen(uint32_t serial, uint32_t id);
    virtual void OnNotifyActivated(uint32_t id);
    virtual void OnClipboardData(const Desktop::Wire::ClipboardSet& chunk);
    virtual void OnSettingChanged(const Desktop::Wire::SettingValue& value);
    virtual void OnModes(const Desktop::Wire::Modes& modes);
    virtual void OnModeResult(const Desktop::Wire::ModeResult& result);
};

// The listener of one Connection, shared by the WindowHosts on it (M42 1.10). Each surface's events
// are queued by the host that owns the surface; Wait hands them out one at a time, in the order
// they were read, whichever host they are for. A Configure of a surface is still the first of its
// events, as WindowHost documents. A theme change and the end of the connection are queued for
// every host.
//
// A host registers itself on creation and leaves on destruction; the hub must outlive them.
class ConnectionHub final : private Desktop::Listener
{
public:
    // A null `clock` is the connection's own.
    explicit ConnectionHub(Desktop::Connection& connection, Clock* clock = nullptr);
    ~ConnectionHub() override;
    ConnectionHub(const ConnectionHub&) = delete;
    ConnectionHub& operator=(const ConnectionHub&) = delete;

    // The next event of any host, or false once `deadline_ms` has passed without one, after
    // Wake, and once the connection has ended and every host has been told. `host` is the one
    // the event is for.
    bool Wait(uint64_t deadline_ms, WindowHost** host, HostEvent* event);
    // The handler stays registered with the connection until another is set; null clears it.
    void SetAppHandler(AppHandler* handler);
    // The program's own answers for a surface no window host answers for (design
    // ui-text-accessibility.md 2.4); it is given the server's AccessState. Null clears it.
    void SetAccessProvider(Desktop::AccessProvider* provider);
    // The server's last AccessState: Wire::AccessQueriesMayCome, Wire::AccessSendFocusEvents.
    uint32_t AccessFlags() const;
    // Makes the Wait in progress, or the next one, return false at once: for a handler that has
    // something to do outside Dispatch.
    void Wake();
    // The program's earliest own deadline, in NowMs time, until the next call; the maximum
    // value is none. With the compositor's clock it is what the next Wait tells the compositor
    // to wake the program at (docs/design/compositor-time.md 6).
    void SetWake(uint64_t deadline_ms);

    bool Ended() const;
    Desktop::Connection& GetConnection();
    uint64_t NowMs();
    // Null restores the automatic clock: the compositor's where it sent Time before Welcome in a
    // test build, else the connection's. The clock must outlive the hub or be replaced.
    void SetClock(Clock* clock);
    Clock& GetClock();

private:
    friend class WindowHost;

    void Register(WindowHost* host);
    void Unregister(WindowHost* host);
    // Wait for one host (`only`) or for any.
    bool WaitFor(uint64_t deadline_ms, WindowHost* only, WindowHost** host, HostEvent* event);
    bool TakeNext(WindowHost* only, WindowHost** host, HostEvent* event);
    uint64_t NextOrder();
    Clock& Active();
    bool CompositorTimed();
    void AnnounceWait(uint64_t wake);
    WindowHost* OwnerOf(const Desktop::Window* window) const;

    void OnTheme(uint32_t theme, uint32_t accent, uint32_t flags) override;
    void OnConfigure(Desktop::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override;
    void OnCloseRequest(Desktop::Window* window) override;
    void OnPopupDone(Desktop::Window* popup) override;
    void OnFrame(Desktop::Window* window, uint32_t time_ms) override;
    void OnRelease(Desktop::Window* window) override;
    void OnPointerEnter(Desktop::Window* window, int32_t x, int32_t y) override;
    void OnPointerLeave(Desktop::Window* window) override;
    void OnPointerMotion(Desktop::Window* window, int32_t x, int32_t y, uint32_t time_ms) override;
    void OnPointerButton(Desktop::Window* window, uint32_t button, bool pressed, uint32_t time_ms,
                         uint32_t modifiers) override;
    void OnPointerScroll(Desktop::Window* window, int32_t horizontal, int32_t vertical,
                         uint32_t time_ms) override;
    void OnKeyEnter(Desktop::Window* window, uint32_t modifiers) override;
    void OnKeyLeave(Desktop::Window* window) override;
    void OnKey(Desktop::Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
               uint32_t time_ms) override;
    void OnReconnected() override;
    void OnQuitRequested() override;
    void OnOpenWindow() override;
    void OnOpenDocument(const Desktop::Wire::OpenDocument& document) override;
    void OnMenuChosen(uint32_t serial, uint32_t id) override;
    void OnNotifyActivated(uint32_t id) override;
    void OnClipboardData(const Desktop::Wire::ClipboardSet& chunk) override;
    void OnDragEnter(Desktop::Window* window, const Desktop::Wire::DragEnter& body) override;
    void OnDragMotion(Desktop::Window* window, const Desktop::Wire::DragMotion& body) override;
    void OnDragLeave(Desktop::Window* window) override;
    void OnDragDrop(Desktop::Window* window, const Desktop::Wire::DragDrop& body) override;
    void OnDragData(const Desktop::Wire::ClipboardSet& chunk) override;
    void OnDragEnd(const Desktop::Wire::DragEnd& body) override;
    void OnSettingChanged(const Desktop::Wire::SettingValue& value) override;
    void OnModes(const Desktop::Wire::Modes& modes) override;
    void OnModeResult(const Desktop::Wire::ModeResult& result) override;
    void OnAccessState(uint32_t flags) override;
    bool OnAccessQuery(uint32_t surface, const Desktop::Wire::AccessQuery& query) override;
    bool OnAccessAction(uint32_t surface, const Desktop::Wire::AccessAction& action) override;
    void OnDisconnected(Desktop::DisconnectReason reason, uint32_t code, const char* text) override;

    // An action runs outside Dispatch, at the next Wait, since a widget's handler may open a
    // window or wait for the connection.
    struct QueuedAction
    {
        uint32_t surface;
        Desktop::Wire::AccessAction action;
        // Answered by the connection's provider, not a window host.
        bool provider;
    };
    static constexpr size_t MaxQueuedActions = 32;
    WindowHost* HostOfSurface(uint32_t surface) const;
    bool StartDrag(WindowHost& host, const DragData& data);
    void RunQueuedActions();

    Desktop::Connection& m_connection;
    PeerClock m_peer_clock;
    CompositorClock m_compositor_clock;
    Clock* m_clock;
    std::vector<WindowHost*> m_hosts;
    AppHandler* m_handler = nullptr;
    uint64_t m_order = 0;
    bool m_ended = false;
    // The drag this program started, the one over it, and the drop whose content is arriving.
    WindowHost* m_drag_source = nullptr;
    uint32_t m_drag_id = 0;
    DragInfo m_drag_over;
    WindowHost* m_drop_host = nullptr;
    Desktop::Wire::DragDrop m_drop = {};
    Desktop::Wire::ClipboardAssembly m_drop_content;
    bool m_wake = false;
    uint64_t m_wake_at = std::numeric_limits<uint64_t>::max();
    bool m_wait_sent = false;
    uint32_t m_wait_received = 0;
    uint32_t m_wait_queued = 0;
    uint64_t m_wait_wake = 0;
    uint32_t m_access_flags = 0;
    Desktop::AccessProvider* m_provider = nullptr;
    std::deque<QueuedAction> m_actions;
    bool m_running_actions = false;
};

} // namespace FeatherOS::UI

#endif
