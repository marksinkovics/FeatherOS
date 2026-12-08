#include "popup_surface.h"

#include "../graphics/nine_slice.h"
#include "art.h"

#include "../graphics/canvas.h"
#include "../graphics/region.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

// Fills the popup's buffer: the shadow around its one child, which sits `margin` in from the
// edges.
class PopupFrame final : public Widget
{
public:
    PopupFrame(const Insets& margin, std::optional<ShadowRole> shadow)
        : m_margin(margin), m_shadow(shadow)
    {
    }

    void Arrange(const Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        for (size_t index = 0; index < ChildCount(); ++index)
        {
            ChildAt(index)->Arrange(ChildBox(bounds));
        }
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        if (!m_shadow)
        {
            return;
        }
        const ShadowSpec spec = ShadowSpecAt(*m_shadow, Scale());
        const Rectangle box = ChildBox(Bounds());
        canvas.DrawNineSlice(
            ShadowFor(*m_shadow, Scale()),
            Graphics::ShadowBounds({box.x - Bounds().x, box.y - Bounds().y, box.width, box.height},
                                   spec.offset_y, spec.blur),
            context.theme.shadow, false);
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

private:
    Rectangle ChildBox(const Rectangle& bounds) const
    {
        return {m_margin.left, m_margin.top,
                std::max(0, bounds.width - m_margin.left - m_margin.right),
                std::max(0, bounds.height - m_margin.top - m_margin.bottom)};
    }

    Insets m_margin;
    std::optional<ShadowRole> m_shadow;
};

} // namespace

Insets PopupSurface::ShadowMargin(ShadowRole role, Size box, int32_t scale)
{
    const ShadowSpec spec = ShadowSpecAt(role, scale);
    const Rectangle reach =
        Graphics::ShadowBounds({0, 0, box.width, box.height}, spec.offset_y, spec.blur);
    return {std::max(0, -reach.x), std::max(0, -reach.y),
            std::max(0, Saturate(int64_t{reach.x} + reach.width - box.width)),
            std::max(0, Saturate(int64_t{reach.y} + reach.height - box.height))};
}

PopupSurface::PopupSurface(std::unique_ptr<SurfaceHost> host, Size size, const Insets& margin,
                           std::optional<ShadowRole> shadow, std::unique_ptr<Widget> content,
                           const Theme& theme, bool reduce_motion, int32_t scale)
    : m_host(std::move(host)), m_root(size), m_failed(false), m_started(false), m_animating(false),
      m_progress(0)
{
    m_root.SetTransparent(true);
    m_root.SetScale(scale);
    m_root.SetTheme(theme);
    m_root.SetReduceMotion(reduce_motion);
    auto frame = std::make_unique<PopupFrame>(margin, shadow);
    frame->Add(std::move(content));
    m_root.SetContent(std::move(frame));
}

PopupSurface::~PopupSurface() = default;

const SurfaceHost& PopupSurface::Handle() const
{
    return *m_host;
}

Root& PopupSurface::GetRoot()
{
    return m_root;
}

Widget& PopupSurface::Content()
{
    return *m_root.Content()->ChildAt(0);
}

void PopupSurface::SetPendingListener(std::function<void()> listener)
{
    m_root.SetPendingListener(std::move(listener));
}

bool PopupSurface::Pending() const
{
    return m_root.HasDamage() || m_root.NeedsLayout() || m_animating;
}

bool PopupSurface::Animating() const
{
    return m_animating;
}

bool PopupSurface::Compose(uint64_t now_ms, int32_t progress)
{
    Graphics::Surface* surface = m_host->BeginFrame();
    if (surface == nullptr)
    {
        m_failed = true;
        return false;
    }
    if (m_scratch == nullptr)
    {
        m_scratch = std::make_unique<Graphics::Surface>(surface->Width(), surface->Height(),
                                                        Graphics::PixelFormat::PremultipliedArgb);
        m_scratch->Fill(0);
        m_root.InvalidateAll();
    }
    m_root.Paint(*m_scratch, now_ms);
    surface->Fill(0);
    Graphics::Canvas canvas(*surface);
    canvas.DrawSurfaceFaded(*m_scratch, 0, RisePixels - (RisePixels * progress + 500) / 1000,
                            static_cast<uint8_t>((progress * 255 + 500) / 1000));
    m_host->EndFrame(Graphics::Region({0, 0, surface->Width(), surface->Height()}));
    m_progress = progress;
    return true;
}

bool PopupSurface::Draw(uint64_t now_ms)
{
    m_failed = false;
    if (!m_started)
    {
        m_started = true;
        m_animating = !m_root.ReduceMotion();
        m_animation = Animation(0, 1000, PopoverMs, now_ms);
        m_progress = -1;
    }
    m_root.Layout();
    if (m_animating && (m_root.ReduceMotion() || !m_animation.Running(now_ms)))
    {
        // The motion is over: the ordinary picture replaces the composed one.
        m_animating = false;
        m_scratch.reset();
        m_root.InvalidateAll();
    }
    if (m_animating)
    {
        const int32_t progress = m_animation.Value(now_ms);
        if (progress == m_progress && !m_root.HasDamage())
        {
            return false;
        }
        return Compose(now_ms, progress);
    }
    if (!m_root.HasDamage())
    {
        return false;
    }
    Graphics::Surface* surface = m_host->BeginFrame();
    if (surface == nullptr)
    {
        m_failed = true;
        return false;
    }
    m_host->EndFrame(m_root.Paint(*surface, now_ms));
    return true;
}

bool PopupSurface::BeginFrameFailed() const
{
    return m_failed;
}

} // namespace FeatherOS::UI
