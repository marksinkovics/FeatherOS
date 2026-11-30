#ifndef FEATHEROS_USER_UI_WINDOW_HOST_H
#define FEATHEROS_USER_UI_WINDOW_HOST_H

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

// The toolkit's host over the compositor's client library (design M41 1.2): one window of a
// Connection, whose listener it becomes until it is destroyed. The library's events are turned
// into HostEvents that Wait hands out one by one; nothing else reads the connection.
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
class WindowHost final : public Host, private Desktop::Listener
{
public:
    static constexpr uint64_t BufferRetryMs = 100;
    // How long Open waits for the compositor's first Configure.
    static constexpr int ConfigureTimeoutMs = 2000;

    explicit WindowHost(Desktop::Connection& connection);
    ~WindowHost() override;
    WindowHost(const WindowHost&) = delete;
    WindowHost& operator=(const WindowHost&) = delete;

    // Creates the window, `size` unless the compositor's first Configure names another, and
    // reads that Configure. False when the window cannot be made or the connection ends first.
    bool Open(Size size);

    Size GetSize() const override;
    Graphics::Surface* BeginFrame() override;
    void EndFrame(const Graphics::Region& damage) override;
    void RequestFrame() override;
    bool Wait(uint64_t deadline_ms, HostEvent* event) override;
    uint64_t NowMs() override;
    void SetPointerShape(PointerId shape) override;
    void SetTitle(const char* title) override;
    std::unique_ptr<SurfaceHost> OpenPopup(const PopupPlacement& placement, Size size,
                                           PopupKind kind) override;
    // The compositor's output, 0x0 until it has said.
    Size OutputSize() const override;

    // Called after each committed frame with the time from BeginFrame to EndFrame in microseconds
    // and the damage's area in pixels; for measurements.
    void SetFrameObserver(std::function<void(int64_t, int64_t)> observer);

    Desktop::Window& GetWindow();
    // The compositor's theme, accent and reduce-motion flag, as the connection last heard them.
    bool CurrentTheme(ThemeId* theme, AccentId* accent, bool* reduce_motion) const;

private:
    class PopupHost;

    void OnConfigure(Desktop::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override;
    void OnCloseRequest(Desktop::Window* window) override;
    void OnTheme(uint32_t theme, uint32_t accent, uint32_t flags) override;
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
    void OnDisconnected(Desktop::DisconnectReason reason, uint32_t code, const char* text) override;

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
    void NoteEnded();

    Desktop::Connection& m_connection;
    Desktop::Window m_window;
    std::deque<HostEvent> m_events;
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
};

} // namespace FeatherOS::UI

#endif
