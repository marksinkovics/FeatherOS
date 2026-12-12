#include "offscreen_host.h"

#include "../graphics/canvas.h"
#include "user/desktop/placement.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

Graphics::Surface MakeSurface(Size size, Graphics::PixelFormat format)
{
    Graphics::Surface surface(std::clamp(size.width, 1, Graphics::MaximumDimension),
                              std::clamp(size.height, 1, Graphics::MaximumDimension), format);
    surface.Fill(OffscreenHost::Unpainted);
    return surface;
}

} // namespace

class OffscreenHost::Popup final : public SurfaceHost, public OffscreenHost::PopupView
{
public:
    Popup(OffscreenHost& owner, const PopupPlacement& placement, Size size, PopupKind kind)
        : m_owner(&owner), m_placement(placement), m_kind(kind),
          m_surface(std::clamp(size.width, 1, Graphics::MaximumDimension),
                    std::clamp(size.height, 1, Graphics::MaximumDimension),
                    Graphics::PixelFormat::PremultipliedArgb),
          m_fails(false), m_begun(0), m_requests(0)
    {
        m_surface.Fill(0);
        Place();
    }

    ~Popup() override
    {
        if (m_owner != nullptr)
        {
            std::erase(m_owner->m_popups, this);
        }
    }

    Size GetSize() const override
    {
        return {m_surface.Width(), m_surface.Height()};
    }

    Graphics::Surface* BeginFrame() override
    {
        ++m_begun;
        return m_fails ? nullptr : &m_surface;
    }

    void EndFrame(const Graphics::Region& damage) override
    {
        m_frames.push_back(damage);
    }

    void RequestFrame() override
    {
        ++m_requests;
    }

    Point Position() const override
    {
        return m_position;
    }

    PopupKind Kind() const override
    {
        return m_kind;
    }

    const PopupPlacement& Placement() const override
    {
        return m_placement;
    }

    const Graphics::Surface& Pixels() const override
    {
        return m_surface;
    }

    const std::vector<Graphics::Region>& Frames() const override
    {
        return m_frames;
    }

    const SurfaceHost& Handle() const override
    {
        return *this;
    }

    void Detach()
    {
        m_owner = nullptr;
    }

private:
    void Place()
    {
        const Size output = m_owner->OutputSize();
        const Desktop::PopupPosition at =
            Desktop::PlacePopup(Anchor(), m_surface.Width(), m_surface.Height(),
                                {m_placement.margin.left, m_placement.margin.top,
                                 m_placement.margin.right, m_placement.margin.bottom},
                                {0, 0, output.width, output.height}, m_placement.side);
        m_position = {at.x, at.y};
    }

    // PlacePopup works on the output, so a child's anchor moves by its parent's place.
    Rectangle Anchor() const
    {
        Rectangle anchor = m_placement.anchor;
        for (const Popup* popup : m_owner->m_popups)
        {
            if (popup != this && &popup->Handle() == m_placement.parent)
            {
                anchor.x += popup->m_position.x;
                anchor.y += popup->m_position.y;
            }
        }
        return anchor;
    }

    OffscreenHost* m_owner;
    PopupPlacement m_placement;
    PopupKind m_kind;
    Graphics::Surface m_surface;
    Point m_position{0, 0};
    bool m_fails;
    size_t m_begun;
    size_t m_requests;
    std::vector<Graphics::Region> m_frames;
};

OffscreenHost::OffscreenHost(Size size) : OffscreenHost(size, size)
{
    m_output_set = false;
}

OffscreenHost::OffscreenHost(Size size, Graphics::PixelFormat format)
    : OffscreenHost(size, size, format)
{
    m_output_set = false;
}

OffscreenHost::OffscreenHost(Size size, Size output, Graphics::PixelFormat format)
    : m_surface(MakeSurface(size, format)), m_composed(1, 1), m_output(output), m_output_set(true),
      m_popups_refused(false), m_popups_opened(0), m_fails(false), m_owed(false), m_ready(false),
      m_requests(0), m_begun(0), m_now(0), m_shape(PointerId::Arrow), m_shape_calls(0),
      m_text_input_set(false), m_text_input_calls(0)
{
}

OffscreenHost::~OffscreenHost()
{
    for (Popup* popup : m_popups)
    {
        popup->Detach();
    }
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

std::unique_ptr<SurfaceHost> OffscreenHost::OpenPopup(const PopupPlacement& placement, Size size,
                                                      PopupKind kind)
{
    if (m_popups_refused)
    {
        return nullptr;
    }
    auto popup = std::make_unique<Popup>(*this, placement, size, kind);
    m_popups.push_back(popup.get());
    ++m_popups_opened;
    return popup;
}

Size OffscreenHost::OutputSize() const
{
    return m_output_set ? m_output : GetSize();
}

void OffscreenHost::SetOutputSize(Size output)
{
    m_output = output;
    m_output_set = true;
}

std::vector<const OffscreenHost::PopupView*> OffscreenHost::Popups() const
{
    return std::vector<const PopupView*>(m_popups.begin(), m_popups.end());
}

size_t OffscreenHost::PopupsOpened() const
{
    return m_popups_opened;
}

void OffscreenHost::SetPopupsRefused(bool refused)
{
    m_popups_refused = refused;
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
    m_surface = MakeSurface(size, m_surface.Format());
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

const Graphics::Surface& OffscreenHost::WindowPixels() const
{
    return m_surface;
}

const Graphics::Surface& OffscreenHost::Compose() const
{
    if (m_popups.empty())
    {
        return m_surface;
    }
    m_composed = m_surface;
    Graphics::Canvas canvas(m_composed);
    for (const Popup* popup : m_popups)
    {
        canvas.DrawSurface(popup->Pixels(), popup->Position().x, popup->Position().y);
    }
    return m_composed;
}

void OffscreenHost::SetScale(int32_t scale)
{
    m_scale = scale;
}

int32_t OffscreenHost::Scale() const
{
    return m_scale;
}

} // namespace FeatherOS::UI
