#include "user/desktop/client/window_display.h"

#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <errno.h>
#include <string.h>

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace G = Graphics;

namespace
{

static_assert(static_cast<uint32_t>(G::EventKind::Release) == Wire::KeyRelease &&
                  static_cast<uint32_t>(G::EventKind::Press) == Wire::KeyPress &&
                  static_cast<uint32_t>(G::EventKind::Repeat) == Wire::KeyRepeat,
              "the wire's key kinds are the framebuffer's");

G::Rectangle Clip(const G::Rectangle& area, int32_t width, int32_t height)
{
    const int32_t left = std::max(area.x, 0);
    const int32_t top = std::max(area.y, 0);
    const int32_t right = std::min(area.x + area.width, width);
    const int32_t bottom = std::min(area.y + area.height, height);
    if (right <= left || bottom <= top)
    {
        return G::Rectangle{0, 0, 0, 0};
    }
    return G::Rectangle{left, top, right - left, bottom - top};
}

} // namespace

WindowDisplayBackend::WindowDisplayBackend(std::unique_ptr<Peer> peer, const char* name)
    : m_peer(std::move(peer)), m_connection(m_peer.get()), m_name{}
{
    Wire::CopyString(m_name, sizeof(m_name), name != nullptr ? name : "");
    m_connection.SetListener(this);
}

WindowDisplayBackend::~WindowDisplayBackend()
{
    Close();
}

bool WindowDisplayBackend::Ended() const
{
    return m_ended || !m_connection.Connected();
}

G::Status WindowDisplayBackend::Open(int32_t* width, int32_t* height, uint32_t* console)
{
    if (!m_connection.Open(m_name))
    {
        m_error = ECONNREFUSED;
        return G::Status::OpenFailed;
    }
    const uint32_t output_width = m_connection.OutputWidth();
    const uint32_t output_height = m_connection.OutputHeight();
    if (!m_window.Create(&m_connection, output_width, output_height))
    {
        m_error = EINVAL;
        return G::Status::OpenFailed;
    }
    m_window.SetTitle(m_name);
    m_opening = true;
    // The compositor honours the request only for a window that has the keyboard focus, which it
    // gets with its first buffer; OnKeyEnter asks again.
    DrawBlank();
    m_window.SetFullscreen(true);
    const int64_t deadline = m_connection.NowMilliseconds() + FullscreenWaitMs;
    while (!m_fullscreen && !Ended())
    {
        const int64_t left = deadline - m_connection.NowMilliseconds();
        if (left <= 0)
        {
            break;
        }
        m_connection.Dispatch(static_cast<int>(left));
        if (m_blank_due)
        {
            DrawBlank();
        }
    }
    m_opening = false;
    m_events.clear();
    if (Ended())
    {
        m_error = EPIPE;
        return G::Status::OpenFailed;
    }
    *width = static_cast<int32_t>(m_window.Width());
    *height = static_cast<int32_t>(m_window.Height());
    *console = 0;
    return G::Status::Ok;
}

G::Status WindowDisplayBackend::Start(uint32_t)
{
    return G::Status::Ok;
}

void WindowDisplayBackend::Close()
{
    m_window.Destroy();
    m_connection.Close();
    m_ended = true;
}

bool WindowDisplayBackend::DrawBlank()
{
    m_blank_due = false;
    G::Region stale;
    G::Surface* surface = m_window.BeginDraw(&stale);
    if (surface == nullptr)
    {
        return false;
    }
    surface->Fill(0);
    return m_window.EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
}

G::Status WindowDisplayBackend::Present(const G::Surface& screen, const G::Rectangle* areas,
                                        size_t count)
{
    if (Ended())
    {
        m_error = EPIPE;
        return G::Status::PresentFailed;
    }
    if (count == 0)
    {
        return G::Status::Ok;
    }
    G::Region stale;
    G::Surface* target = nullptr;
    for (int attempt = 0; attempt < PresentTries && target == nullptr; ++attempt)
    {
        target = m_window.BeginDraw(&stale);
        if (target == nullptr && (!m_window.Valid() || m_connection.Dispatch(PresentWaitMs) < 0))
        {
            break;
        }
    }
    if (target == nullptr)
    {
        m_error = Ended() ? EPIPE : EAGAIN;
        return G::Status::PresentFailed;
    }
    G::Region damage;
    for (size_t index = 0; index < count; ++index)
    {
        damage.Add(areas[index]);
    }
    for (size_t index = 0; index < stale.RectangleCount(); ++index)
    {
        damage.Add(stale.RectangleAt(index));
    }
    const int32_t width = std::min(screen.Width(), target->Width());
    const int32_t height = std::min(screen.Height(), target->Height());
    G::Region copied;
    for (size_t index = 0; index < damage.RectangleCount(); ++index)
    {
        const G::Rectangle area = Clip(damage.RectangleAt(index), width, height);
        if (area.width == 0)
        {
            continue;
        }
        for (int32_t row = area.y; row < area.y + area.height; ++row)
        {
            memcpy(
                target->Pixels() + static_cast<size_t>(row) * static_cast<size_t>(target->Width()) +
                    static_cast<size_t>(area.x),
                screen.Pixels() + static_cast<size_t>(row) * static_cast<size_t>(screen.Width()) +
                    static_cast<size_t>(area.x),
                static_cast<size_t>(area.width) * sizeof(uint32_t));
        }
        copied.Add(area);
    }
    if (!m_window.EndDraw(copied))
    {
        m_error = EPIPE;
        return G::Status::PresentFailed;
    }
    return G::Status::Ok;
}

G::Status WindowDisplayBackend::WaitEvent(int32_t timeout_ms, G::Event* event)
{
    const int64_t deadline =
        timeout_ms < 0 ? 0 : m_connection.NowMilliseconds() + static_cast<int64_t>(timeout_ms);
    for (;;)
    {
        if (!m_events.empty())
        {
            if (event != nullptr)
            {
                *event = m_events.front();
            }
            m_events.pop_front();
            return G::Status::Ok;
        }
        if (Ended())
        {
            m_error = EPIPE;
            return G::Status::ReadFailed;
        }
        const int64_t left = timeout_ms < 0 ? -1 : deadline - m_connection.NowMilliseconds();
        const int handled = m_connection.Dispatch(
            timeout_ms < 0 ? -1 : static_cast<int>(std::max<int64_t>(left, 0)));
        if (handled == 0 && m_events.empty())
        {
            // Dispatch returns 0 for a timeout or a signal; time left means a signal.
            if (timeout_ms < 0 || m_connection.NowMilliseconds() < deadline)
            {
                return G::Status::Interrupted;
            }
            return G::Status::Timeout;
        }
    }
}

G::Status WindowDisplayBackend::DroppedEvents(uint32_t* count)
{
    *count = m_dropped;
    return G::Status::Ok;
}

int WindowDisplayBackend::Descriptor() const
{
    return m_connection.Descriptor();
}

int WindowDisplayBackend::Error() const
{
    return m_error;
}

void WindowDisplayBackend::Queue(G::EventKind kind, uint32_t code, uint32_t modifiers,
                                 uint32_t time_ms)
{
    if (m_opening)
    {
        return;
    }
    if (m_events.size() >= MaxQueuedEvents)
    {
        ++m_dropped;
        return;
    }
    m_events.push_back(
        G::Event{kind, static_cast<uint8_t>(modifiers), static_cast<uint16_t>(code), time_ms});
}

void WindowDisplayBackend::OnConfigure(Window* window, uint32_t serial, uint32_t width,
                                       uint32_t height, uint32_t state)
{
    if (window != &m_window)
    {
        return;
    }
    const bool sized = width != 0 && height != 0;
    if (sized && (width != m_window.Width() || height != m_window.Height()) &&
        m_window.Resize(width, height))
    {
        m_blank_due = m_opening;
        Queue(G::EventKind::Shown, 0, 0, 0);
    }
    m_window.Acknowledge(serial);
    m_fullscreen = (state & Wire::StateFullscreen) != 0;
}

void WindowDisplayBackend::OnCloseRequest(Window*)
{
    m_ended = true;
}

void WindowDisplayBackend::OnQuitRequested()
{
    m_ended = true;
}

void WindowDisplayBackend::OnKeyEnter(Window*, uint32_t modifiers)
{
    if (!m_fullscreen)
    {
        m_window.SetFullscreen(true);
    }
    Queue(G::EventKind::Shown, 0, modifiers, 0);
}

void WindowDisplayBackend::OnKeyLeave(Window*)
{
    Queue(G::EventKind::Hidden, 0, 0, 0);
}

void WindowDisplayBackend::OnKey(Window*, uint32_t code, uint32_t kind, uint32_t modifiers,
                                 uint32_t time_ms)
{
    if (kind > Wire::KeyRepeat)
    {
        return;
    }
    Queue(static_cast<G::EventKind>(kind), code, modifiers, time_ms);
}

void WindowDisplayBackend::OnDisconnected(DisconnectReason, uint32_t, const char*)
{
    m_ended = true;
}

} // namespace FeatherOS::Desktop
