#ifndef FEATHEROS_USER_UI_WINDOW_HOST_H
#define FEATHEROS_USER_UI_WINDOW_HOST_H

#include "connection_hub.h"
#include "host.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/popup.h"
#include "user/desktop/client/window.h"

#include <stdint.h>

#include <deque>
#include <functional>
#include <memory>
#include <vector>

namespace FeatherOS::UI
{

class Window;
class WindowAccess;

// The toolkit's host over the compositor's client library (design M41 1.2): one window of a
// Connection. The library's events are turned into HostEvents that Wait hands out one by one;
// nothing else reads the connection. They arrive through a ConnectionHub (M42 1.10), which the
// host makes for itself when it is built from a Connection and shares when it is built from one,
// so a program can have several windows on one connection.
//
// - A Configure is read when Wait next runs, not before: only the newest counts, it is answered
//   with Window::Resize and Window::Acknowledge before anything else is handed out, and a size
//   that changes comes as one Resized ahead of every other event. A Configure of 0x0, of the size
//   the window has, or of one Resize refuses is acknowledged and hands out nothing.
// - The compositor's Frame becomes FrameReady. A window that has committed nothing gets no Frame
//   from the compositor, so the first RequestFrame is answered at once.
// - BeginFrame returns null while the compositor holds every buffer; FrameReady follows the next
//   Release, or BufferRetryMs later when none comes (a buffer that cannot be made gives no
//   Release). A popup's surface does the same through the window's FrameReady.
// - A popup (OpenPopup) is a Desktop::Popup; the library's pointer events and PopupDone for it
//   come as HostEvents naming its surface. Its own Frame events are not used: the window draws it
//   in its frames. The library gives it no keys, which stay with the window.
class WindowHost : public Host
{
public:
    static constexpr uint64_t BufferRetryMs = 100;
    // How long Open waits for the compositor's first Configure.
    static constexpr int ConfigureTimeoutMs = 2000;

    explicit WindowHost(Desktop::Connection& connection);
    explicit WindowHost(ConnectionHub& hub);
    ~WindowHost() override;
    WindowHost(const WindowHost&) = delete;
    WindowHost& operator=(const WindowHost&) = delete;

    // Creates the window, `size` unless the compositor's first Configure names another, and
    // reads that Configure. False when the window cannot be made or the connection ends first.
    bool Open(Size size, bool guarded = false);

    Size GetSize() const override;
    Graphics::Surface* BeginFrame() override;
    void EndFrame(const Graphics::Region& damage) override;
    void RequestFrame() override;
    // Only this host's events: those of the hub's other hosts stay queued.
    bool Wait(uint64_t deadline_ms, HostEvent* event) override;
    uint64_t NowMs() override;
    void SetPointerShape(PointerId shape) override;
    bool StartDrag(const DragData& data) override;
    void AcceptDrag(uint32_t drag, uint32_t action) override;
    void SetDropTypes(const std::string& extensions) override;
    void SetTitle(const char* title) override;
    // Asks the compositor to raise and focus `other`, a window of the same connection.
    bool RaiseWindow(const WindowHost& other);
    std::unique_ptr<SurfaceHost> OpenPopup(const PopupPlacement& placement, Size size,
                                           PopupKind kind) override;
    // The compositor's output, 0x0 until it has said.
    Size OutputSize() const override;
    int32_t Scale() const override;

    // Called after each committed frame with the time from BeginFrame to EndFrame in microseconds
    // and the damage's area in pixels; for measurements.
    void SetFrameObserver(std::function<void(int64_t, int64_t)> observer);

    Desktop::Window& GetWindow();
    // The toolkit window whose semantic tree the host gives a reader (design
    // ui-text-accessibility.md 2.3): queries for the surface are answered from it and its events
    // sent. It must outlive the host's calls; Application sets it.
    void SetAccessWindow(Window& window);
    WindowAccess* Access() const;
    bool OwnsSurface(uint32_t number) const;
    // The compositor's theme, accent and reduce-motion flag, as the connection last heard them.
    bool CurrentTheme(ThemeId* theme, AccentId* accent, bool* reduce_motion) const;

protected:
    // The surface this host drives, which a subclass that makes its own sets before the first
    // event (a layer's); null until then.
    void SetSurface(Desktop::Window* surface);
    // The wait for the first Configure, and the first acknowledgement.
    bool AwaitConfigure();
    Desktop::Connection& GetConnection();
    // Closes the popups and the surface; a subclass whose surface it owns calls it first in its
    // own destructor.
    void Release();

private:
    friend class ConnectionHub;
    class PopupHost;

    // The hub's calls: what the library said of this host's surfaces.
    void OnConfigure(Desktop::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state);
    void OnCloseRequest(Desktop::Window* window);
    void OnTheme(uint32_t theme, uint32_t accent, uint32_t flags);
    void OnPopupDone(Desktop::Window* popup);
    void OnFrame(Desktop::Window* window, uint32_t time_ms);
    void OnRelease(Desktop::Window* window);
    void OnPointerEnter(Desktop::Window* window, int32_t x, int32_t y);
    void OnPointerLeave(Desktop::Window* window);
    void OnPointerMotion(Desktop::Window* window, int32_t x, int32_t y, uint32_t time_ms);
    void OnPointerButton(Desktop::Window* window, uint32_t button, bool pressed, uint32_t time_ms,
                         uint32_t modifiers);
    void OnPointerScroll(Desktop::Window* window, int32_t horizontal, int32_t vertical,
                         uint32_t time_ms);
    // The window's drag events; a popup is told nothing.
    void OnDragOver(Desktop::Window* window, const DragInfo& info, Point position);
    void OnDragLeave(Desktop::Window* window);
    void QueueDrop(const DragInfo& info, Point position, uint32_t action,
                   std::shared_ptr<const DropData> drop);
    void QueueDragEnd(uint32_t action);
    void OnKeyEnter(Desktop::Window* window, uint32_t modifiers);
    void OnKeyLeave(Desktop::Window* window);
    void OnKey(Desktop::Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
               uint32_t time_ms);
    // Queues the end of the connection once.
    void NoteEnded();
    // The surface or one of its popups.
    bool Owns(const Desktop::Window* window) const;
    // The order of the event Take would hand out, in the hub's count; false with none pending.
    bool PendingOrder(uint64_t* order) const;
    // A frame wanted for want of a buffer: when it is due, and the call that makes it ready.
    bool RetryAt(uint64_t* at) const;
    void RetryNow();

    void Queue(const HostEvent& event);
    bool Mine(const Desktop::Window* window) const;
    // The popup whose window this is, null for the window and for a stranger.
    PopupHost* PopupOf(const Desktop::Window* window) const;
    // The position the wire's last enter or motion gave for the window or the popup; null for a
    // stranger's.
    Point* PointerOf(const Desktop::Window* window);
    // The surface a pointer event names: null for the window.
    const SurfaceHost* SurfaceOf(const Desktop::Window* window) const;
    HostEvent PointerHostEvent(HostEventKind kind, const Desktop::Window* window) const;
    // Acts on the newest Configure; true when the window's size changed.
    bool ApplyConfigure();
    bool Take(HostEvent* event);

    struct Stamped
    {
        uint64_t order;
        HostEvent event;
    };

    std::unique_ptr<ConnectionHub> m_own_hub;
    ConnectionHub* m_hub;
    Desktop::Connection& m_connection;
    Desktop::Window m_window;
    Desktop::Window* m_surface;
    std::deque<Stamped> m_events;
    uint64_t m_configure_order = 0;
    uint64_t m_frame_order = 0;
    bool m_configure_pending;
    uint32_t m_serial;
    uint32_t m_width;
    uint32_t m_height;
    bool m_frame_ready;
    // A frame has been committed, so the compositor answers frame requests.
    bool m_committed;
    bool m_buffer_wanted;
    uint64_t m_retry_at;
    bool m_ended;
    std::function<void(int64_t, int64_t)> m_frame_observer;
    int64_t m_frame_start_us = 0;
    uint8_t m_modifiers;
    // The wire's button and scroll events carry no position: the last enter or motion's.
    Point m_pointer;
    std::vector<PopupHost*> m_popups;
    std::unique_ptr<WindowAccess> m_access;
};

} // namespace FeatherOS::UI

#endif
