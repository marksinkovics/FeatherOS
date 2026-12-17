#include "user/desktop/compositor/overview_view.h"

#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/switcher_view.h"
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

constexpr uint32_t BackgroundPercent = 78;
constexpr int32_t PlusSize = 20;
constexpr int32_t MiniWindowRadius = 2;
constexpr int32_t MiniBarHeight = 3;
constexpr int32_t HintInset = 12;
constexpr int32_t GhostTile = 28;
// The minimized thumbnail's own opacity (switcher_view.cpp).
constexpr uint32_t MinimizedOpacity = 128;

bool Same(const Rectangle& a, const Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

int32_t RoundedScale(int64_t value, int64_t numerator, int64_t denominator)
{
    const int64_t scaled = value * numerator;
    const int64_t twice = 2 * scaled + denominator;
    const int64_t divisor = 2 * denominator;
    int64_t quotient = twice / divisor;
    if (twice % divisor < 0)
    {
        --quotient;
    }
    return static_cast<int32_t>(std::clamp<int64_t>(quotient, INT32_MIN, INT32_MAX));
}

bool HasShadow(const OverviewLook& look)
{
    return (look.theme.shadow >> 24) != 0;
}

void DrawCentredText(Canvas& canvas, const Rectangle& rectangle, const std::string& text,
                     Color color, int32_t scale)
{
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body, scale);
    const int32_t y = rectangle.y + (rectangle.height - body.LineHeight()) / 2;
    const int32_t width = body.MeasureText(text.c_str());
    if (width >= rectangle.width)
    {
        canvas.DrawTextEllipsis(body, {rectangle.x, y, rectangle.width, body.LineHeight()},
                                text.c_str(), color);
        return;
    }
    canvas.DrawText(body, rectangle.x + (rectangle.width - width) / 2, y, text.c_str(), color);
}

void PaintClose(Canvas& canvas, const OverviewLook& look, const Rectangle& frame, bool hover)
{
    const UI::Theme& theme = look.theme;
    const Rectangle place = Wm::OverviewClosePlace(frame, look.scale);
    const int32_t line = Wm::Px(1, look.scale);
    canvas.FillRoundedRectangle(place, place.width / 2, theme.line);
    canvas.FillRoundedRectangle(
        {place.x + line, place.y + line, place.width - 2 * line, place.height - 2 * line},
        place.width / 2 - line, hover ? theme.accent_soft : theme.raised);
    const int32_t glyph = Wm::Px(12, look.scale);
    UI::DrawGlyph(
        canvas, UI::GlyphId::Close,
        {place.x + (place.width - glyph) / 2, place.y + (place.height - glyph) / 2, glyph, glyph},
        theme.text);
}

void PaintMini(Canvas& canvas, const OverviewLook& look, const OverviewMiniLook& mini)
{
    const UI::Theme& theme = look.theme;
    const Rectangle& box = mini.column.mini;
    const int32_t scale = look.scale;
    const int32_t border = Wm::Px(Wm::OverviewMiniBorder, scale);
    const int32_t radius = Wm::Px(UI::RadiusMedium, scale);
    const int32_t plus = Wm::Px(PlusSize, scale);
    const int32_t line = Wm::Px(1, scale);
    canvas.FillRoundedRectangle(box, radius, theme.desk);
    if (mini.drop)
    {
        canvas.FillRoundedRectangle(box, radius, theme.accent_soft);
    }
    if (mini.column.workspace == 0)
    {
        UI::DrawGlyph(canvas, UI::GlyphId::Plus,
                      {box.x + (box.width - plus) / 2, box.y + (box.height - plus) / 2, plus, plus},
                      theme.muted);
    }
    else
    {
        canvas.Save();
        canvas.ClipTo(
            {box.x + border, box.y + border, box.width - 2 * border, box.height - 2 * border});
        canvas.Translate(box.x + border, box.y + border);
        for (const OverviewMiniWindow& window : mini.windows)
        {
            const Rectangle& place = window.rectangle;
            const int32_t mini_radius = Wm::Px(MiniWindowRadius, scale);
            canvas.FillRoundedRectangle(place, mini_radius, theme.line);
            canvas.FillRoundedRectangle(
                {place.x + line, place.y + line, place.width - 2 * line, place.height - 2 * line},
                std::max(mini_radius - line, 0), theme.surface);
            canvas.FillRectangle({place.x + line, place.y + line, place.width - 2 * line,
                                  std::min(Wm::Px(MiniBarHeight, scale), place.height - 2 * line)},
                                 window.color);
        }
        canvas.Restore();
    }
    const bool accent = mini.current || mini.drop || mini.focused;
    canvas.StrokeRoundedRectangle(box, radius, border,
                                  accent ? theme.accent : (mini.hover ? theme.muted : theme.line));
    DrawCentredText(canvas, mini.column.label, mini.name, mini.current ? theme.text : theme.muted,
                    scale);
    if (mini.remove)
    {
        PaintClose(canvas, look, box, mini.remove_hover);
    }
}

void PaintItem(Canvas& canvas, const OverviewLook& look, const OverviewItemLook& item)
{
    const UI::Theme& theme = look.theme;
    const Rectangle& area = item.place.thumbnail;
    if (item.active)
    {
        canvas.StrokeRoundedRectangle(item.place.ring, Wm::Px(UI::RadiusMedium, look.scale),
                                      Wm::Px(Wm::OverviewItemBorder, look.scale), theme.accent);
    }
    if (item.dragged)
    {
        return;
    }
    if (HasShadow(look))
    {
        const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Thumbnail, look.scale);
        canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Thumbnail, look.scale),
                             Graphics::ShadowBounds(area, spec.offset_y, spec.blur), theme.shadow,
                             true);
    }
    PaintThumbnail(canvas, look.thumbnails, item.window, item.minimized, area, item.tile, theme,
                   look.scale);
    PaintAppLabel(canvas, item.place.label, item.tile, item.name, theme.text, look.scale);
}

// The thumbnail of the dragged window at 60 percent, drawn whole into a surface of its own so that
// it blends at one opacity.
void PaintGhost(Canvas& canvas, const OverviewLook& look)
{
    const OverviewGhost& ghost = look.ghost;
    if (ghost.place.width <= 0 || ghost.place.height <= 0)
    {
        return;
    }
    Graphics::Surface layer(ghost.place.width, ghost.place.height,
                            Graphics::PixelFormat::PremultipliedArgb);
    layer.Fill(0);
    Canvas on(layer);
    const bool admitted = look.thumbnails != nullptr && look.thumbnails->Admitted(ghost.window);
    const Graphics::Surface* picture = admitted ? look.thumbnails->Finished(ghost.window) : nullptr;
    const Rectangle whole{0, 0, ghost.place.width, ghost.place.height};
    if (picture != nullptr)
    {
        on.DrawSurfaceScaled(*picture, whole);
    }
    else
    {
        on.FillRectangle(whole, look.theme.desk);
        if (!admitted)
        {
            const int32_t size =
                std::min({Wm::Px(GhostTile, look.scale), whole.width, whole.height});
            UI::DrawAppTile(on, {(whole.width - size) / 2, (whole.height - size) / 2, size, size},
                            ghost.tile, UI::TileStyle::Small, look.scale);
        }
    }
    const uint32_t opacity = ghost.minimized ? Wm::OverviewDragOpacity * MinimizedOpacity / 255
                                             : Wm::OverviewDragOpacity;
    canvas.DrawSurfaceFaded(layer, ghost.place.x, ghost.place.y, static_cast<uint8_t>(opacity));
}

} // namespace

bool OverviewLook::SameAs(const OverviewLook& other) const
{
    if (scale != other.scale || !(panel == other.panel) || !Same(strip, other.strip) ||
        !Same(main, other.main) || !Same(hint, other.hint) || empty != other.empty ||
        theme.id != other.theme.id || thumbnails != other.thumbnails ||
        items.size() != other.items.size() || minis.size() != other.minis.size() ||
        theme.raised != other.theme.raised || theme.line != other.theme.line ||
        theme.text != other.theme.text || theme.muted != other.theme.muted ||
        theme.accent != other.theme.accent || theme.accent_soft != other.theme.accent_soft ||
        theme.desk != other.theme.desk || theme.shadow != other.theme.shadow ||
        theme.surface != other.theme.surface)
    {
        return false;
    }
    for (size_t index = 0; index < minis.size(); ++index)
    {
        const OverviewMiniLook& a = minis[index];
        const OverviewMiniLook& b = other.minis[index];
        if (a.column.workspace != b.column.workspace || a.current != b.current ||
            a.hover != b.hover || a.focused != b.focused || a.drop != b.drop ||
            a.remove != b.remove || a.remove_hover != b.remove_hover || a.name != b.name ||
            !Same(a.column.mini, b.column.mini) || !Same(a.column.label, b.column.label) ||
            a.windows.size() != b.windows.size())
        {
            return false;
        }
        for (size_t window = 0; window < a.windows.size(); ++window)
        {
            if (!Same(a.windows[window].rectangle, b.windows[window].rectangle) ||
                a.windows[window].color != b.windows[window].color)
            {
                return false;
            }
        }
    }
    for (size_t index = 0; index < items.size(); ++index)
    {
        const OverviewItemLook& a = items[index];
        const OverviewItemLook& b = other.items[index];
        if (a.window != b.window || a.minimized != b.minimized || a.name != b.name ||
            a.active != b.active || a.close_hover != b.close_hover || a.dragged != b.dragged ||
            a.tile.glyph != b.tile.glyph || a.tile.color != b.tile.color ||
            a.tile.high_contrast != b.tile.high_contrast || a.tile.surface != b.tile.surface ||
            a.tile.text != b.tile.text || !Same(a.place.item, b.place.item) ||
            !Same(a.place.ring, b.place.ring) || !Same(a.place.thumbnail, b.place.thumbnail) ||
            !Same(a.place.label, b.place.label))
        {
            return false;
        }
    }
    return has_ghost == other.has_ghost &&
           (!has_ghost ||
            (ghost.window == other.ghost.window && ghost.minimized == other.ghost.minimized &&
             Same(ghost.place, other.ghost.place)));
}

const char* OverviewHint()
{
    return "Click a window to go to it \xC2\xB7 drag it onto a workspace to move it \xC2\xB7 Esc "
           "to close";
}

int32_t OverviewAddLabelWidth(int32_t scale)
{
    return UI::FontOf(UI::TypeRole::Body, scale).MeasureText("Add");
}

std::vector<Wm::OverviewItemSize> OverviewSizes(const std::vector<OverviewEntry>& entries,
                                                const Thumbnails& thumbnails, Wm::Size box,
                                                int32_t scale)
{
    std::vector<Wm::OverviewItemSize> sizes;
    sizes.reserve(entries.size());
    for (const OverviewEntry& entry : entries)
    {
        Wm::OverviewItemSize size;
        size.thumbnail =
            thumbnails.Admitted(entry.window) ? thumbnails.SizeOf(entry.window) : Wm::Size{0, 0};
        if (size.thumbnail.width <= 0 || size.thumbnail.height <= 0)
        {
            size.thumbnail = box;
        }
        size.label_width = SwitcherLabelWidth(entry.name, scale);
        sizes.push_back(size);
    }
    return sizes;
}

OverviewLook MakeOverviewLook(const Wm::Overview& overview,
                              const std::vector<OverviewEntry>& entries,
                              const std::vector<std::vector<OverviewSpaceWindow>>& spaces,
                              const UI::Theme& theme, const Thumbnails* thumbnails)
{
    OverviewLook look;
    look.theme = theme;
    look.thumbnails = thumbnails;
    look.scale = overview.Config().scale;
    const Wm::OverviewPlan& plan = overview.Plan();
    look.panel = {plan.panel.width, plan.panel.height};
    look.strip = plan.strip;
    look.main = plan.main;
    look.hint = plan.hint;
    const uint32_t current = overview.Config().current;
    const int32_t width = std::max(plan.panel.width, 1);
    const int32_t mini_width = Wm::Px(Wm::OverviewMiniWidth, look.scale);
    for (const Wm::OverviewColumn& column : plan.columns)
    {
        OverviewMiniLook mini;
        mini.column = column;
        mini.current = column.workspace == current;
        const Wm::OverviewKind kind =
            column.workspace == 0 ? Wm::OverviewKind::Add : Wm::OverviewKind::Space;
        const Wm::OverviewTarget self{kind, column.workspace};
        const Wm::OverviewTarget remove{Wm::OverviewKind::Remove, column.workspace};
        mini.remove_hover = overview.Hover() == remove;
        mini.hover = overview.Hover() == self || mini.remove_hover;
        mini.focused = overview.Focus() == self;
        mini.remove = column.workspace != 0 && overview.Config().workspaces > 1 &&
                      (mini.hover || mini.focused);
        mini.drop = column.workspace != 0 && overview.DropWorkspace() == column.workspace;
        mini.name = column.workspace == 0 ? "Add" : "Workspace " + std::to_string(column.workspace);
        if (column.workspace != 0 && column.workspace <= spaces.size())
        {
            for (const OverviewSpaceWindow& window : spaces[column.workspace - 1])
            {
                const Wm::Rectangle& frame = window.frame;
                const int32_t left = RoundedScale(frame.x, mini_width, width);
                const int32_t top = RoundedScale(frame.y, mini_width, width);
                const int32_t right =
                    RoundedScale(static_cast<int64_t>(frame.x) + frame.width, mini_width, width);
                const int32_t bottom =
                    RoundedScale(static_cast<int64_t>(frame.y) + frame.height, mini_width, width);
                OverviewMiniWindow shown;
                shown.rectangle = {left, top, std::max(right - left, 1), std::max(bottom - top, 1)};
                shown.color = TileForApp(window.app.c_str(), theme).color;
                mini.windows.push_back(shown);
            }
        }
        look.minis.push_back(std::move(mini));
    }
    for (size_t index = 0; index < entries.size(); ++index)
    {
        OverviewItemLook item;
        item.window = entries[index].window;
        item.minimized = entries[index].minimized;
        item.name = entries[index].name;
        item.tile = TileForApp(entries[index].app.c_str(), theme);
        item.place = overview.ItemPlace(index);
        const Wm::OverviewTarget hover = overview.Hover();
        const bool pointer = hover.id == item.window && (hover.kind == Wm::OverviewKind::Window ||
                                                         hover.kind == Wm::OverviewKind::Close);
        item.close_hover = pointer && hover.kind == Wm::OverviewKind::Close;
        item.active = pointer ||
                      overview.Focus() == Wm::OverviewTarget{Wm::OverviewKind::Window, item.window};
        item.dragged = overview.Dragging() && overview.DragWindow() == item.window;
        if (item.dragged)
        {
            const Wm::Rectangle thumb = item.place.thumbnail;
            const auto scaled = [](int32_t size)
            {
                return std::max<int32_t>(
                    1, static_cast<int32_t>((int64_t{size} * Wm::OverviewDragPercent + 50) / 100));
            };
            look.has_ghost = true;
            look.ghost.window = item.window;
            look.ghost.minimized = item.minimized;
            look.ghost.tile = item.tile;
            look.ghost.place = {overview.DragX() - scaled(thumb.width) / 2,
                                overview.DragY() - scaled(thumb.height) / 2, scaled(thumb.width),
                                scaled(thumb.height)};
        }
        look.items.push_back(std::move(item));
    }
    if (entries.empty())
    {
        look.empty = "Workspace " + std::to_string(current) + " has no windows";
    }
    return look;
}

Rectangle OverviewNodeRectangle(const OverviewLook& look)
{
    return {0, 0, look.panel.width, look.panel.height};
}

OverviewPainter::OverviewPainter(const OverviewLook& look) : m_look(look) {}

void OverviewPainter::Paint(Canvas& canvas) const
{
    const OverviewLook& look = m_look;
    const UI::Theme& theme = look.theme;
    if (look.panel.width <= 0 || look.panel.height <= 0)
    {
        return;
    }
    canvas.ClipTo(OverviewNodeRectangle(look));
    canvas.FillRectangle(OverviewNodeRectangle(look),
                         Mix(theme.desk, 0xFF000000U, BackgroundPercent));

    canvas.Save();
    canvas.ClipTo(look.strip);
    for (const OverviewMiniLook& mini : look.minis)
    {
        PaintMini(canvas, look, mini);
    }
    canvas.Restore();

    canvas.Save();
    canvas.ClipTo(look.main);
    for (const OverviewItemLook& item : look.items)
    {
        const Rectangle& place = item.place.item;
        // The thumbnail's shadow reaches 24 px beyond it.
        const int32_t reach = Wm::Px(24, look.scale);
        if (place.y + place.height + reach <= look.main.y ||
            place.y - reach >= look.main.y + look.main.height)
        {
            continue;
        }
        PaintItem(canvas, look, item);
        if (item.active && !item.dragged)
        {
            PaintClose(canvas, look, item.place.ring, item.close_hover);
        }
    }
    if (!look.empty.empty())
    {
        const int32_t line = Wm::Px(16, look.scale);
        DrawCentredText(
            canvas,
            {look.main.x, look.main.y + (look.main.height - line) / 2, look.main.width, line},
            look.empty, theme.muted, look.scale);
    }
    canvas.Restore();

    canvas.Save();
    canvas.ClipTo(look.hint);
    const int32_t inset = Wm::Px(HintInset, look.scale);
    DrawCentredText(canvas,
                    {look.hint.x + inset, look.hint.y, look.hint.width - 2 * inset,
                     Wm::Px(Wm::OverviewMiniLabelHeight, look.scale)},
                    OverviewHint(), theme.muted, look.scale);
    canvas.Restore();

    if (look.has_ghost)
    {
        PaintGhost(canvas, look);
    }
}

OverviewView::OverviewView() : m_painter(m_look) {}

const OverviewLook& OverviewView::Look() const
{
    return m_look;
}

bool OverviewView::Apply(Scene& scene, NodeId node, int32_t x, int32_t y, const OverviewLook& look)
{
    const bool changed = !m_applied || !m_look.SameAs(look);
    m_look = look;
    m_applied = true;
    const Rectangle bounds = OverviewNodeRectangle(m_look);
    scene.SetPainter(node, &m_painter, bounds.width, bounds.height);
    scene.SetShape(node, nullptr);
    scene.SetOpaque(node, Region(bounds));
    scene.SetPosition(node, x, y);
    scene.SetVisible(node, true);
    if (changed)
    {
        scene.Damage(node, {0, 0, bounds.width, bounds.height});
    }
    return changed;
}

void OverviewView::Invalidate(Scene& scene, NodeId node)
{
    const Rectangle bounds = OverviewNodeRectangle(m_look);
    scene.Damage(node, {0, 0, bounds.width, bounds.height});
}

void OverviewView::Hide(Scene& scene, NodeId node)
{
    scene.SetPainter(node, nullptr, 0, 0);
    m_applied = false;
}

} // namespace FeatherOS::Desktop
