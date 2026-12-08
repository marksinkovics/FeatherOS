#include "user/desktop/compositor/switcher_view.h"

#include "user/desktop/compositor/decoration.h"
#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/fonts.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

using Graphics::Canvas;
using Graphics::Color;
using Graphics::Rectangle;
using Graphics::Region;

constexpr uint8_t MinimizedOpacity = 128;
// The larger tile of a window that has no thumbnail.
constexpr int32_t PlaceholderTile = 56;

bool Same(const Rectangle& a, const Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

Rectangle BoxOf(const SwitcherLook& look)
{
    return {0, 0, look.box.width, look.box.height};
}

bool HasShadow(const SwitcherLook& look)
{
    return (look.theme.shadow >> 24) != 0;
}

// How many pixels of row `row` (0 at the top) a corner of `radius` cuts off.
int32_t CornerInset(int32_t radius, int32_t row)
{
    const int64_t r2 = 2 * static_cast<int64_t>(radius);
    const int64_t dy = r2 - 2 * static_cast<int64_t>(row) - 1;
    int32_t inset = 0;
    while (inset < radius)
    {
        const int64_t dx = r2 - 2 * static_cast<int64_t>(inset) - 1;
        if (dx * dx + dy * dy <= r2 * r2)
        {
            break;
        }
        ++inset;
    }
    return inset;
}

// Calls `draw` with the canvas clipped to `rectangle` less its four corners, row by row at the
// corners and once for the rows between: a thumbnail's `border-radius`, without antialiasing.
template <typename Draw>
void ForRounded(Canvas& canvas, const Rectangle& rectangle, int32_t radius, Draw draw)
{
    if (rectangle.width <= 0 || rectangle.height <= 0)
    {
        return;
    }
    radius = std::min({radius, rectangle.width / 2, rectangle.height / 2});
    const auto band = [&](int32_t top, int32_t rows, int32_t inset)
    {
        canvas.Save();
        canvas.ClipTo({rectangle.x + inset, rectangle.y + top, rectangle.width - 2 * inset, rows});
        draw();
        canvas.Restore();
    };
    for (int32_t row = 0; row < radius; ++row)
    {
        const int32_t inset = CornerInset(radius, row);
        band(row, 1, inset);
        band(rectangle.height - 1 - row, 1, inset);
    }
    band(radius, rectangle.height - 2 * radius, 0);
}

} // namespace

void PaintThumbnail(Canvas& canvas, const Thumbnails* thumbnails, uint32_t window, bool minimized,
                    const Rectangle& area, const UI::AppTile& tile, const UI::Theme& theme,
                    int32_t scale)
{
    const bool admitted = thumbnails != nullptr && thumbnails->Admitted(window);
    const Graphics::Surface* picture = admitted ? thumbnails->Finished(window) : nullptr;
    const uint8_t opacity = minimized ? MinimizedOpacity : 255;
    if (picture != nullptr)
    {
        ForRounded(canvas, area, Wm::Px(UI::RadiusSmall, scale),
                   [&]
                   {
                       if (opacity == 255)
                       {
                           canvas.DrawSurface(*picture, area.x, area.y);
                       }
                       else
                       {
                           canvas.DrawSurfaceFaded(*picture, area.x, area.y, opacity);
                       }
                   });
        return;
    }
    const Color desk = (theme.desk & Graphics::ColorMask) | (static_cast<Color>(opacity) << 24);
    ForRounded(canvas, area, Wm::Px(UI::RadiusSmall, scale),
               [&] { canvas.FillRectangle(area, desk); });
    if (!admitted)
    {
        const int32_t size = std::min({Wm::Px(PlaceholderTile, scale), area.width, area.height});
        UI::DrawAppTile(
            canvas,
            {area.x + (area.width - size) / 2, area.y + (area.height - size) / 2, size, size}, tile,
            UI::TileStyle::Small, scale);
    }
}

void PaintAppLabel(Canvas& canvas, const Rectangle& label, const UI::AppTile& tile,
                   const std::string& name, Color text, int32_t scale)
{
    const int32_t tile_size = Wm::Px(Wm::SwitcherLabelHeight, scale);
    UI::DrawAppTile(canvas, {label.x, label.y, tile_size, tile_size}, tile, UI::TileStyle::Small,
                    scale);
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body, scale);
    const int32_t text_x = label.x + tile_size + Wm::Px(Wm::SwitcherLabelGap, scale);
    const int32_t text_width = label.x + label.width - text_x;
    if (!name.empty() && text_width > 0)
    {
        canvas.DrawTextEllipsis(body,
                                {text_x, label.y + (label.height - body.LineHeight()) / 2,
                                 text_width, body.LineHeight()},
                                name.c_str(), text);
    }
}

bool SwitcherLook::SameAs(const SwitcherLook& other) const
{
    if (selected != other.selected || scale != other.scale || !(box == other.box) ||
        theme.id != other.theme.id || thumbnails != other.thumbnails ||
        items.size() != other.items.size() || theme.raised != other.theme.raised ||
        theme.line != other.theme.line || theme.text != other.theme.text ||
        theme.accent != other.theme.accent || theme.accent_soft != other.theme.accent_soft ||
        theme.desk != other.theme.desk || theme.shadow != other.theme.shadow ||
        theme.surface != other.theme.surface)
    {
        return false;
    }
    for (size_t index = 0; index < items.size(); ++index)
    {
        const SwitcherItemLook& a = items[index];
        const SwitcherItemLook& b = other.items[index];
        const Wm::SwitcherItemPlace& pa = a.place;
        const Wm::SwitcherItemPlace& pb = b.place;
        if (a.window != b.window || a.minimized != b.minimized || a.name != b.name ||
            a.tile.glyph != b.tile.glyph || a.tile.color != b.tile.color ||
            a.tile.high_contrast != b.tile.high_contrast || a.tile.surface != b.tile.surface ||
            a.tile.text != b.tile.text || !Same(pa.item, pb.item) ||
            !Same(pa.thumbnail, pb.thumbnail) || !Same(pa.label, pb.label))
        {
            return false;
        }
    }
    return true;
}

int32_t SwitcherLabelWidth(const std::string& name, int32_t scale)
{
    int32_t width = Wm::Px(Wm::SwitcherLabelHeight, scale);
    if (!name.empty())
    {
        width += Wm::Px(Wm::SwitcherLabelGap, scale) +
                 UI::FontOf(UI::TypeRole::Body, scale).MeasureText(name.c_str());
    }
    return std::min(width, Wm::Px(Wm::SwitcherLabelMaximum, scale));
}

std::vector<Wm::SwitcherItemSize> SwitcherSizes(const std::vector<SwitcherEntry>& entries,
                                                const Thumbnails& thumbnails, int32_t scale)
{
    std::vector<Wm::SwitcherItemSize> sizes;
    sizes.reserve(entries.size());
    for (const SwitcherEntry& entry : entries)
    {
        Wm::SwitcherItemSize size;
        size.thumbnail =
            thumbnails.Admitted(entry.window) ? thumbnails.SizeOf(entry.window) : Wm::Size{0, 0};
        if (size.thumbnail.width <= 0 || size.thumbnail.height <= 0)
        {
            size.thumbnail = {Wm::Px(Wm::SwitcherThumbWidth, scale),
                              Wm::Px(Wm::SwitcherThumbHeight, scale)};
        }
        size.label_width = SwitcherLabelWidth(entry.name, scale);
        sizes.push_back(size);
    }
    return sizes;
}

SwitcherLook MakeSwitcherLook(const Wm::Switcher& switcher,
                              const std::vector<SwitcherEntry>& entries, const UI::Theme& theme,
                              const Thumbnails* thumbnails)
{
    SwitcherLook look;
    look.theme = theme;
    look.thumbnails = thumbnails;
    look.scale = switcher.Scale();
    look.selected = switcher.Selected();
    const Rectangle box = switcher.Box();
    look.box = {box.width, box.height};
    for (size_t index = 0; index < entries.size(); ++index)
    {
        SwitcherItemLook item;
        item.window = entries[index].window;
        item.minimized = entries[index].minimized;
        item.name = entries[index].name;
        item.tile = TileForApp(entries[index].app.c_str(), theme);
        item.place = switcher.ItemPlace(index);
        look.items.push_back(std::move(item));
    }
    return look;
}

Rectangle SwitcherNodeRectangle(const SwitcherLook& look)
{
    if (!HasShadow(look))
    {
        return BoxOf(look);
    }
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, look.scale);
    return Graphics::ShadowBounds(BoxOf(look), spec.offset_y, spec.blur);
}

Region SwitcherOpaque(const SwitcherLook& look)
{
    Region opaque(BoxOf(look));
    const int32_t radius =
        std::min({Wm::Px(UI::RadiusLarge, look.scale), look.box.width / 2, look.box.height / 2});
    if (radius > 0)
    {
        Region corners;
        corners.Add(Rectangle{0, 0, radius, radius});
        corners.Add(Rectangle{look.box.width - radius, 0, radius, radius});
        corners.Add(Rectangle{0, look.box.height - radius, radius, radius});
        corners.Add(Rectangle{look.box.width - radius, look.box.height - radius, radius, radius});
        opaque.Subtract(corners);
    }
    return opaque;
}

SwitcherPainter::SwitcherPainter(const SwitcherLook& look) : m_look(look) {}

void SwitcherPainter::Paint(Canvas& canvas) const
{
    const SwitcherLook& look = m_look;
    const UI::Theme& theme = look.theme;
    if (look.box.width <= 0 || look.box.height <= 0)
    {
        return;
    }
    const Rectangle node = SwitcherNodeRectangle(look);
    const Rectangle box{-node.x, -node.y, look.box.width, look.box.height};
    canvas.ClipTo({0, 0, node.width, node.height});
    if (HasShadow(look))
    {
        const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, look.scale);
        canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Overlay, look.scale),
                             Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                             true);
    }
    const int32_t border = Wm::Px(Wm::SwitcherBorder, look.scale);
    const int32_t radius_large = Wm::Px(UI::RadiusLarge, look.scale);
    canvas.FillRoundedRectangle(box, radius_large, theme.line);
    const Rectangle inner{box.x + border, box.y + border, box.width - 2 * border,
                          box.height - 2 * border};
    canvas.FillRoundedRectangle(inner, radius_large - border, theme.raised);

    // Items are cut at the padding box, as `overflow-x: auto` cuts them.
    canvas.Save();
    canvas.ClipTo(inner);
    canvas.Translate(box.x, box.y);
    for (size_t index = 0; index < look.items.size(); ++index)
    {
        const SwitcherItemLook& item = look.items[index];
        const Rectangle& place = item.place.item;
        if (place.x + place.width <= border || place.x >= box.width - border)
        {
            continue;
        }
        if (static_cast<int>(index) == look.selected)
        {
            const int32_t radius = Wm::Px(UI::RadiusMedium, look.scale);
            canvas.FillRoundedRectangle(place, radius, theme.accent_soft);
            canvas.StrokeRoundedRectangle(place, radius, Wm::Px(Wm::SwitcherItemBorder, look.scale),
                                          theme.accent);
        }
        PaintThumbnail(canvas, look.thumbnails, item.window, item.minimized, item.place.thumbnail,
                       item.tile, theme, look.scale);
        PaintAppLabel(canvas, item.place.label, item.tile, item.name, theme.text, look.scale);
    }
    canvas.Restore();
}

SwitcherView::SwitcherView() : m_painter(m_look) {}

const SwitcherLook& SwitcherView::Look() const
{
    return m_look;
}

bool SwitcherView::Apply(Scene& scene, NodeId node, int32_t x, int32_t y, const SwitcherLook& look)
{
    const bool changed = !m_applied || !m_look.SameAs(look);
    m_look = look;
    m_applied = true;
    const Rectangle bounds = SwitcherNodeRectangle(m_look);
    scene.SetPainter(node, &m_painter, bounds.width, bounds.height);
    scene.SetShape(node, nullptr);
    scene.SetOpaque(node,
                    [&]
                    {
                        Region opaque = SwitcherOpaque(m_look);
                        opaque.Translate(-bounds.x, -bounds.y);
                        return opaque;
                    }());
    scene.SetPosition(node, x + bounds.x, y + bounds.y);
    scene.SetVisible(node, true);
    if (changed)
    {
        scene.Damage(node, {0, 0, bounds.width, bounds.height});
    }
    return changed;
}

void SwitcherView::Invalidate(Scene& scene, NodeId node)
{
    const Rectangle bounds = SwitcherNodeRectangle(m_look);
    scene.Damage(node, {0, 0, bounds.width, bounds.height});
}

void SwitcherView::Hide(Scene& scene, NodeId node)
{
    scene.SetPainter(node, nullptr, 0, 0);
    m_applied = false;
}

} // namespace FeatherOS::Desktop
