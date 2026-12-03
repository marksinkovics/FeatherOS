#include "user/desktop/wm/resize.h"

#include "user/desktop/wire/messages.h"

#include <algorithm>

namespace FeatherOS::Desktop::Wm
{

Size NaturalFrame(Size content, const FrameStyle& style)
{
    const Size frame = FrameSize(content, style);
    const Size minimum = MinimumFrame(style);
    return {std::max(frame.width, minimum.width), std::max(frame.height, minimum.height)};
}

Size CapRequest(Size content)
{
    constexpr int64_t Side = Wire::MaxBufferSide;
    constexpr int64_t Pixels = Wire::MaxMappedBytesPerClient / 4 / 2;
    const int64_t width = std::clamp<int64_t>(content.width, 0, Side);
    int64_t height = std::clamp<int64_t>(content.height, 0, Side);
    if (width > 0 && width * height > Pixels)
    {
        height = Pixels / width;
    }
    return {static_cast<int32_t>(width), static_cast<int32_t>(height)};
}

void ResizeTracker::Start(Size frame, bool request, Size content, int64_t now)
{
    *this = ResizeTracker();
    m_wanted = frame;
    m_shown = frame;
    m_requested = frame;
    if (request)
    {
        m_want_content = content;
        Begin(content, true, now);
    }
}

void ResizeTracker::Begin(Size content, bool on_screen, int64_t now)
{
    m_pending = true;
    m_unsent = true;
    m_forced = !on_screen;
    m_content = content;
    m_requested = m_wanted;
    m_sent_at = now;
    m_asked_at = m_queued ? m_queued_at : now;
    m_queued = false;
    m_serial = 0;
}

bool ResizeTracker::Want(Size frame, bool request, Size content, ResizeAnchor anchor,
                         bool on_screen, int64_t now)
{
    if (frame == m_wanted)
    {
        return false;
    }
    // What is drawn now, before the policy's size moves on.
    const Size drawn = m_pending && !m_forced ? m_shown : m_wanted;
    m_wanted = frame;
    m_want_content = content;
    m_anchor = anchor;
    if (m_pending)
    {
        if (!m_queued)
        {
            m_queued = true;
            m_queued_at = now;
        }
        return false;
    }
    if (!request)
    {
        m_shown = frame;
        return false;
    }
    m_shown = drawn;
    Begin(content, on_screen, now);
    return true;
}

void ResizeTracker::Sent(uint32_t serial)
{
    if (m_unsent)
    {
        m_unsent = false;
        m_serial = serial;
    }
}

bool ResizeTracker::Unsent() const
{
    return m_unsent;
}

ResizeTracker::Outcome ResizeTracker::Commit(uint32_t serial, Size natural, bool on_screen,
                                             int64_t now)
{
    Outcome outcome;
    if (!m_pending)
    {
        return outcome;
    }
    // A serial the request has not reached shows its size and resolves nothing (rule 4). A request
    // not sent yet has no serial to reach.
    m_shown = natural;
    if (m_unsent || serial < m_serial)
    {
        return outcome;
    }
    outcome.resolved = true;
    outcome.asked_at = m_asked_at;
    m_pending = false;
    m_forced = false;
    if (m_wanted != m_requested && m_wanted != natural)
    {
        outcome.resend = true;
        Begin(m_want_content, on_screen, now);
    }
    else
    {
        m_queued = false;
    }
    return outcome;
}

bool ResizeTracker::Tick(int64_t now)
{
    if (m_pending && !m_forced && now - m_sent_at >= ResizePatience)
    {
        m_forced = true;
        return true;
    }
    return false;
}

void ResizeTracker::Force()
{
    if (m_pending)
    {
        m_forced = true;
    }
}

int64_t ResizeTracker::Deadline() const
{
    return m_pending && !m_forced ? m_sent_at + ResizePatience : -1;
}

void ResizeTracker::Adopt(Size frame)
{
    m_wanted = frame;
    m_shown = frame;
    if (!m_pending)
    {
        m_requested = frame;
    }
}

bool ResizeTracker::Pending() const
{
    return m_pending;
}

bool ResizeTracker::Forced() const
{
    return m_forced;
}

bool ResizeTracker::Waiting() const
{
    return m_pending && !m_forced;
}

Size ResizeTracker::Wanted() const
{
    return m_wanted;
}

Size ResizeTracker::Shown() const
{
    return m_shown;
}

uint32_t ResizeTracker::Serial() const
{
    return m_serial;
}

Size ResizeTracker::Content() const
{
    return m_content;
}

ResizeAnchor ResizeTracker::Anchor() const
{
    return m_anchor;
}

Rectangle ResizeTracker::Draw(const Rectangle& wanted) const
{
    return Waiting() ? Anchored(wanted) : wanted;
}

Rectangle ResizeTracker::Anchored(const Rectangle& wanted) const
{
    const int64_t spare_x = int64_t{wanted.width} - m_shown.width;
    const int64_t spare_y = int64_t{wanted.height} - m_shown.height;
    return {UI::Saturate(int64_t{wanted.x} + spare_x * m_anchor.x / 1000),
            UI::Saturate(int64_t{wanted.y} + spare_y * m_anchor.y / 1000), m_shown.width,
            m_shown.height};
}

} // namespace FeatherOS::Desktop::Wm
