#ifndef FEATHEROS_USER_DESKTOP_CLIENT_WINDOW_DISPLAY_H
#define FEATHEROS_USER_DESKTOP_CLIENT_WINDOW_DISPLAY_H

#include "user/desktop/client/connection.h"
#include "user/desktop/client/peer.h"
#include "user/desktop/client/window.h"
#include "user/graphics/display_backend.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <memory>

namespace FeatherOS::Desktop
{

// Graphics::Display in a full-screen window (M44 design 1.8, D40). The game draws into its own
// XRGB surface of the output's size; Present copies the rectangles into the window's buffer and
// commits them as damage.
//
// - Keys: the wire's code and modifiers are the kernel's (the compositor forwards the framebuffer
//   events it read), so they are passed through; the keyboard focus entering and leaving are
//   Shown and Hidden, which the games already treat as a console switched away and back.
// - The end: a close request, a quit request or a lost connection makes WaitEvent and Present fail,
//   which the games treat as the end.
// - Resize: a Configure with another size resizes the window's buffers, copies the whole surface
//   at the next Present and queues Shown, so that a game draws everything again.
class WindowDisplayBackend final : public Graphics::DisplayBackend, private Listener
{
public:
    static constexpr int FullscreenWaitMs = 1500;
    static constexpr int PresentWaitMs = 20;
    static constexpr int PresentTries = 100;
    static constexpr size_t MaxQueuedEvents = 256;

    // `name` is the app id and the window's title (up to Wire::AppIdLength - 1 bytes).
    WindowDisplayBackend(std::unique_ptr<Peer> peer, const char* name);
    ~WindowDisplayBackend() override;

    Graphics::Status Open(int32_t* width, int32_t* height, uint32_t* console) override;
    Graphics::Status Start(uint32_t acquire_flags) override;
    void Close() override;
    Graphics::Status Present(const Graphics::Surface& screen, const Graphics::Rectangle* areas,
                             size_t count) override;
    Graphics::Status WaitEvent(int32_t timeout_ms, Graphics::Event* event) override;
    Graphics::Status DroppedEvents(uint32_t* count) override;
    int Descriptor() const override;
    int Error() const override;

private:
    void OnConfigure(Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override;
    void OnCloseRequest(Window* window) override;
    void OnQuitRequested() override;
    void OnKeyEnter(Window* window, uint32_t modifiers) override;
    void OnKeyLeave(Window* window) override;
    void OnKey(Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
               uint32_t time_ms) override;
    void OnDisconnected(DisconnectReason reason, uint32_t code, const char* text) override;

    bool Ended() const;
    void Queue(Graphics::EventKind kind, uint32_t code, uint32_t modifiers, uint32_t time_ms);
    bool DrawBlank();

    std::unique_ptr<Peer> m_peer;
    Connection m_connection;
    Window m_window;
    char m_name[Wire::AppIdLength];
    std::deque<Graphics::Event> m_events;
    uint32_t m_dropped = 0;
    int m_error = 0;
    bool m_opening = false;
    bool m_fullscreen = false;
    bool m_blank_due = false;
    bool m_ended = false;
};

} // namespace FeatherOS::Desktop

#endif
