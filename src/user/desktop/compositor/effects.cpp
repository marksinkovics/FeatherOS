#include "user/desktop/compositor/effects.h"

#include "user/desktop/wm/geometry.h"
#include "user/graphics/canvas.h"
#include "user/graphics/region.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

constexpr int32_t BorderWidth = 2;
// 16% of 255, rounded.
constexpr uint32_t TintAlpha = 41;

} // namespace

void SnapPreview::Show(Scene& scene, NodeId node, const Graphics::Rectangle& zone,
                       const UI::Theme& theme, int32_t scale)
{
    const bool same = m_shown && m_accent == theme.accent && m_scale == scale &&
                      m_zone.width == zone.width && m_zone.height == zone.height;
    m_scale = scale;
    m_zone = zone;
    m_accent = theme.accent;
    m_shown = true;
    if (!same)
    {
        scene.SetPainter(node, this, zone.width, zone.height);
        // The node's own pixels depend on the accent, which the scene cannot see changing.
        scene.Damage(node, {0, 0, zone.width, zone.height});
    }
    scene.SetPosition(node, zone.x, zone.y);
    scene.SetVisible(node, true);
}

void SnapPreview::Hide(Scene& scene, NodeId node)
{
    scene.SetPainter(node, nullptr, 0, 0);
    m_shown = false;
}

bool SnapPreview::Shown() const
{
    return m_shown;
}

const Graphics::Rectangle& SnapPreview::Zone() const
{
    return m_zone;
}

void SnapPreview::Paint(Graphics::Canvas& canvas) const
{
    const int32_t border = Wm::Px(BorderWidth, m_scale);
    const int32_t radius = Wm::Px(UI::RadiusMedium, m_scale);
    const Graphics::Rectangle outer{0, 0, m_zone.width, m_zone.height};
    const Graphics::Rectangle inner{border, border, m_zone.width - 2 * border,
                                    m_zone.height - 2 * border};
    canvas.FillRoundedRectangle(inner, radius - border, Graphics::WithAlpha(m_accent, TintAlpha));
    canvas.StrokeRoundedRectangle(outer, radius, border, m_accent);
}

void ScrimPainter::SetColor(Graphics::Color color)
{
    m_color = color;
}

Graphics::Color ScrimPainter::Color() const
{
    return m_color;
}

// The canvas's clip is inside the node, so a rectangle larger than any node fills what is asked.
void RingPainter::Set(int32_t width, int32_t height, int32_t border, Graphics::Color color)
{
    m_width = width;
    m_height = height;
    m_border = border;
    m_color = color;
}

void RingPainter::Paint(Graphics::Canvas& canvas) const
{
    const int32_t side = std::min({m_border, m_width / 2, m_height / 2});
    if (side <= 0)
    {
        return;
    }
    canvas.FillRectangle({0, 0, m_width, side}, m_color);
    canvas.FillRectangle({0, m_height - side, m_width, side}, m_color);
    canvas.FillRectangle({0, side, side, m_height - 2 * side}, m_color);
    canvas.FillRectangle({m_width - side, side, side, m_height - 2 * side}, m_color);
}

void ScrimPainter::Paint(Graphics::Canvas& canvas) const
{
    canvas.FillRectangle({0, 0, Graphics::Region::Limit, Graphics::Region::Limit}, m_color);
}

Graphics::Region OutlineFlight::ShapeOf(int32_t width, int32_t height, int32_t scale)
{
    const int32_t radius = Wm::Px(UI::RadiusMedium, scale);
    const Graphics::Rectangle all{0, 0, width, height};
    if (width <= 2 * radius || height <= 2 * radius)
    {
        return Graphics::Region(all);
    }
    Graphics::Region shape(all);
    shape.Subtract(Graphics::Rectangle{radius, radius, width - 2 * radius, height - 2 * radius});
    return shape;
}

void OutlineFlight::Show(Scene& scene, NodeId node, const Graphics::Rectangle& rectangle,
                         const UI::Theme& theme, int32_t scale)
{
    if (rectangle.width <= 0 || rectangle.height <= 0)
    {
        Hide(scene, node);
        return;
    }
    const bool same = m_shown && m_accent == theme.accent && m_scale == scale &&
                      m_rectangle.width == rectangle.width &&
                      m_rectangle.height == rectangle.height;
    m_scale = scale;
    m_rectangle = rectangle;
    m_accent = theme.accent;
    m_shown = true;
    if (!same)
    {
        // Without a painter while it changes, so that only the old shape where it was and the new
        // one where it goes are damaged, not one of them at the other's place.
        scene.SetPainter(node, nullptr, 0, 0);
        const Graphics::Region shape = ShapeOf(rectangle.width, rectangle.height, scale);
        scene.SetShape(node, &shape);
        scene.SetPosition(node, rectangle.x, rectangle.y);
        scene.SetPainter(node, this, rectangle.width, rectangle.height);
        scene.SetOpaque(node, Graphics::Region());
    }
    scene.SetPosition(node, rectangle.x, rectangle.y);
    scene.SetVisible(node, true);
}

void OutlineFlight::Hide(Scene& scene, NodeId node)
{
    scene.SetPainter(node, nullptr, 0, 0);
    m_shown = false;
}

bool OutlineFlight::Shown() const
{
    return m_shown;
}

void OutlineFlight::Paint(Graphics::Canvas& canvas) const
{
    canvas.StrokeRoundedRectangle({0, 0, m_rectangle.width, m_rectangle.height},
                                  Wm::Px(UI::RadiusMedium, m_scale), Wm::Px(BorderWidth, m_scale),
                                  m_accent);
}

bool SnapshotFade::Capture(Scene& scene, const std::vector<NodeId>& nodes,
                           const Graphics::Rectangle& box, int32_t output_width,
                           int32_t output_height)
{
    if (m_surface != nullptr)
    {
        return false;
    }
    const int64_t left = std::max<int64_t>(box.x, 0);
    const int64_t top = std::max<int64_t>(box.y, 0);
    const int64_t right = std::min<int64_t>(static_cast<int64_t>(box.x) + box.width, output_width);
    const int64_t bottom =
        std::min<int64_t>(static_cast<int64_t>(box.y) + box.height, output_height);
    if (right <= left || bottom <= top)
    {
        return false;
    }
    const Graphics::Rectangle cut{static_cast<int32_t>(left), static_cast<int32_t>(top),
                                  static_cast<int32_t>(right - left),
                                  static_cast<int32_t>(bottom - top)};
    const uint64_t pixels = static_cast<uint64_t>(cut.width) * static_cast<uint64_t>(cut.height);
    if (m_storage != nullptr &&
        static_cast<uint64_t>(m_storage->Width()) * m_storage->Height() < pixels)
    {
        // The old one goes first: two output-sized surfaces must never be alive together.
        m_storage.reset();
    }
    if (m_storage == nullptr)
    {
        m_storage = std::make_unique<Graphics::Surface>(cut.width, cut.height,
                                                        Graphics::PixelFormat::PremultipliedArgb);
    }
    Graphics::Surface* storage = m_storage.get();
    if (!storage->Valid())
    {
        m_storage.reset();
        return false;
    }
    auto surface = std::make_unique<Graphics::Surface>(Graphics::Surface::View(
        storage->Pixels(), cut.width, cut.height, Graphics::PixelFormat::PremultipliedArgb));
    if (!surface->Valid() ||
        !scene.Snapshot(nodes.data(), nodes.size(), cut.x, cut.y, surface.get()))
    {
        return false;
    }
    m_surface = std::move(surface);
    m_box = cut;
    return true;
}

bool SnapshotFade::Held() const
{
    return m_surface != nullptr;
}

const Graphics::Rectangle& SnapshotFade::Box() const
{
    return m_box;
}

uint64_t SnapshotFade::Pixels() const
{
    return m_surface == nullptr ? 0 : static_cast<uint64_t>(m_box.width) * m_box.height;
}

uint64_t SnapshotFade::KeptPixels() const
{
    return m_storage == nullptr ? 0
                                : static_cast<uint64_t>(m_storage->Width()) * m_storage->Height();
}

void SnapshotFade::Show(Scene& scene, NodeId node, int32_t x, int32_t y, uint8_t opacity)
{
    if (m_surface == nullptr)
    {
        return;
    }
    scene.SetSource(node, m_surface.get());
    // Corners and shadows are transparent, so nothing of the node may claim to be opaque.
    scene.SetOpaque(node, Graphics::Region());
    scene.SetPosition(node, x, y);
    scene.SetOpacity(node, opacity);
    scene.SetVisible(node, true);
}

void SnapshotFade::Release(Scene& scene, NodeId node)
{
    // The node stops pointing at the memory before the memory goes.
    scene.SetSource(node, nullptr);
    scene.SetVisible(node, false);
    m_surface.reset();
    m_box = {0, 0, 0, 0};
}

void SnapshotFade::Trim()
{
    if (m_surface == nullptr)
    {
        m_storage.reset();
    }
}

} // namespace FeatherOS::Desktop
