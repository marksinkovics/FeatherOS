#include "offscreen_host.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

Graphics::Surface MakeSurface(Size size)
{
    Graphics::Surface surface(std::clamp(size.width, 1, Graphics::MaximumDimension),
                              std::clamp(size.height, 1, Graphics::MaximumDimension));
    surface.Fill(OffscreenHost::Unpainted);
    return surface;
}

} // namespace

OffscreenHost::OffscreenHost(Size size)
    : m_surface(MakeSurface(size)), m_fails(false), m_owed(false), m_ready(false), m_requests(0),
      m_begun(0), m_now(0), m_shape(PointerId::Arrow), m_shape_calls(0), m_text_input_set(false),
      m_text_input_calls(0)
{
}

Size OffscreenHost::GetSize() const
{
    return {m_surface.Width(), m_surface.Height()};
}

Graphics::Surface* OffscreenHost::BeginFrame()
{
    ++m_begun;
    if (m_fails)
    {
        m_owed = true;
        return nullptr;
    }
    return &m_surface;
}

void OffscreenHost::EndFrame(const Graphics::Region& damage)
{
    m_frames.push_back(damage);
}

void OffscreenHost::RequestFrame()
{
    ++m_requests;
    if (m_fails)
    {
        m_owed = true;
    }
    else
    {
        m_ready = true;
    }
}

bool OffscreenHost::Wait(uint64_t deadline_ms, HostEvent* event)
{
    if (!m_events.empty())
    {
        *event = m_events.front();
        m_events.pop_front();
        return true;
    }
    if (TakeFrameReady())
    {
        *event = HostEvent{};
        event->kind = HostEventKind::FrameReady;
        return true;
    }
    m_now = std::max(m_now, deadline_ms);
    return false;
}

uint64_t OffscreenHost::NowMs()
{
    return m_now;
}

void OffscreenHost::SetPointerShape(PointerId shape)
{
    m_shape = shape;
    ++m_shape_calls;
}

void OffscreenHost::SetTitle(const char* title)
{
    m_title = title;
}

void OffscreenHost::SetTextInput(const TextInputInfo* info)
{
    ++m_text_input_calls;
    m_text_input_set = info != nullptr;
    if (info != nullptr)
    {
        m_text_input = *info;
    }
}

const TextInputInfo* OffscreenHost::TextInputState() const
{
    return m_text_input_set ? &m_text_input : nullptr;
}

size_t OffscreenHost::TextInputCalls() const
{
    return m_text_input_calls;
}

void OffscreenHost::Post(const HostEvent& event)
{
    m_events.push_back(event);
}

size_t OffscreenHost::PendingEvents() const
{
    return m_events.size();
}

void OffscreenHost::SetNow(uint64_t now_ms)
{
    m_now = now_ms;
}

PointerId OffscreenHost::Shape() const
{
    return m_shape;
}

size_t OffscreenHost::ShapeCalls() const
{
    return m_shape_calls;
}

const std::string& OffscreenHost::Title() const
{
    return m_title;
}

void OffscreenHost::Resize(Size size)
{
    m_surface = MakeSurface(size);
}

void OffscreenHost::SetBeginFrameFails(bool fails)
{
    m_fails = fails;
    if (!fails && m_owed)
    {
        m_owed = false;
        m_ready = true;
    }
}

bool OffscreenHost::TakeFrameReady()
{
    const bool ready = m_ready;
    m_ready = false;
    return ready;
}

size_t OffscreenHost::RequestCount() const
{
    return m_requests;
}

size_t OffscreenHost::BeginFrameCount() const
{
    return m_begun;
}

const std::vector<Graphics::Region>& OffscreenHost::Frames() const
{
    return m_frames;
}

const Graphics::Surface& OffscreenHost::Compose() const
{
    return m_surface;
}

} // namespace FeatherOS::UI
