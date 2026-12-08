#include "user/desktop/shell/dock_view.h"

#include "user/desktop/wire/glyphs.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/art.h"
#include "user/ui/event.h"

#include <algorithm>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyF10 = 68;
constexpr uint16_t KeyMenu = 127;
constexpr int32_t DotLong = 12;
constexpr int32_t DotShort = 4;
constexpr int32_t DockRadius = 10;

UI::GlyphId GlyphOf(uint32_t wire)
{
    // The wire numbers are the toolkit's order plus one.
    return Wire::ValidGlyph(wire) ? static_cast<UI::GlyphId>(wire - 1) : UI::GlyphId::Shapes;
}

} // namespace

class DockTile final : public UI::Widget
{
public:
    DockTile(DockView& view, size_t item) : m_view(view), m_item(item) {}

    size_t Item() const
    {
        return m_item;
    }

    bool StateAffectsPaint() const override
    {
        return true;
    }

    bool OnPointer(const UI::PointerEvent& event) override
    {
        if (event.button != UI::Button::Left)
        {
            return false;
        }
        switch (event.kind)
        {
        case UI::PointerKind::Press:
            return true;
        case UI::PointerKind::Release:
        {
            const UI::Rectangle bounds = Bounds();
            if (event.position.x >= 0 && event.position.y >= 0 && event.position.x < bounds.width &&
                event.position.y < bounds.height && m_view.m_callbacks.click)
            {
                m_view.m_callbacks.click(m_item);
            }
            return true;
        }
        default:
            return false;
        }
    }

    void OnContextMenu(UI::Point point, bool) override
    {
        const UI::Rectangle bounds = Bounds();
        if (m_view.m_callbacks.menu)
        {
            m_view.m_callbacks.menu(m_item, {bounds.x + point.x, bounds.y + point.y});
        }
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const DockItem& item = m_view.m_model.Items()[m_item];
        UI::AppTile tile;
        tile.glyph = GlyphOf(item.glyph);
        tile.color = 0xFF000000U | item.color;
        tile.high_contrast = context.theme.family == UI::Family::HighContrast;
        tile.surface = context.theme.surface;
        tile.text = context.theme.text;
        const int32_t size = Px(m_view.m_model.Size());
        const int32_t top = Hovered() ? Px(DockLift) - Px(DockHoverLift) : Px(DockLift);
        UI::DrawAppTile(canvas, {0, top, size, size}, tile, UI::TileStyle::Full, Scale());
    }

private:
    DockView& m_view;
    size_t m_item;
};

DockView::DockView(const DockModel& model, Callbacks callbacks)
    : m_model(model), m_callbacks(std::move(callbacks))
{
}

DockView::~DockView() = default;

UI::Rectangle DockView::BoxOf(const DockLayout& layout, int32_t scale)
{
    const int32_t inset = UI::ScalePx(DockInsetSide, scale);
    return {inset, inset, layout.width, layout.height};
}

UI::Size DockView::BufferSize(const DockLayout& layout, int32_t scale)
{
    const int32_t side = UI::ScalePx(DockInsetSide, scale);
    return {layout.width + 2 * side, layout.height + side + UI::ScalePx(DockInsetBottom, scale)};
}

Wire::SetLayer DockView::Placement(int32_t size, int32_t scale)
{
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerDock;
    placement.edges = Wire::EdgeBottom;
    placement.margin[3] = UI::ScalePx(DockMargin, scale);
    placement.inset[0] = UI::ScalePx(DockInsetSide, scale);
    placement.inset[1] = UI::ScalePx(DockInsetSide, scale);
    placement.inset[2] = UI::ScalePx(DockInsetSide, scale);
    placement.inset[3] = UI::ScalePx(DockInsetBottom, scale);
    placement.exclusive =
        static_cast<uint32_t>(UI::ScalePx(size, scale) + UI::ScalePx(DockShadowAllowance, scale));
    placement.keyboard = Wire::KeyboardOnDemand;
    return placement;
}

void DockView::Rebuild()
{
    while (ChildCount() > 0)
    {
        Remove(*ChildAt(ChildCount() - 1));
    }
    m_tiles.clear();
    const DockLayout& layout = m_model.Layout();
    for (const DockSlot& slot : layout.slots)
    {
        if (m_model.Items()[slot.item].kind == DockKind::Separator)
        {
            continue;
        }
        auto tile = std::make_unique<DockTile>(*this, slot.item);
        tile->SetTip(m_model.Items()[slot.item].name);
        tile->SetLabel(m_model.Items()[slot.item].name);
        tile->SetRole(UI::Role::Button);
        m_tiles.push_back(tile.get());
        Add(std::move(tile));
    }
    InvalidateLayout();
    Invalidate();
}

UI::Rectangle DockView::ItemRect(size_t item) const
{
    const UI::Rectangle box = BoxOf(m_model.Layout(), m_model.Scale());
    for (const DockSlot& slot : m_model.Layout().slots)
    {
        if (slot.item == item)
        {
            return {box.x + slot.rect.x, box.y + slot.rect.y, slot.rect.width, slot.rect.height};
        }
    }
    return {0, 0, 0, 0};
}

void DockView::Arrange(const UI::Rectangle& bounds)
{
    Widget::Arrange(bounds);
    for (DockTile* tile : m_tiles)
    {
        const UI::Rectangle slot = ItemRect(tile->Item());
        tile->Arrange({slot.x, slot.y - Px(DockLift), slot.width, slot.height + Px(DockLift)});
    }
}

void DockView::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const UI::Theme& theme = context.theme;
    const DockLayout& layout = m_model.Layout();
    const UI::Rectangle box = BoxOf(layout, m_model.Scale());
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Dock, Scale());
    canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Dock, Scale()),
                         Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                         false);
    canvas.FillRoundedRectangle(box, Px(DockRadius), theme.bar);
    canvas.StrokeRoundedRectangle(box, Px(DockRadius), Px(DockBorder), theme.line);
    for (const DockSlot& slot : layout.slots)
    {
        const DockItem& item = m_model.Items()[slot.item];
        const UI::Rectangle rect = ItemRect(slot.item);
        if (item.kind == DockKind::Separator)
        {
            canvas.FillRectangle(rect, theme.line);
            continue;
        }
        if (m_model.KeyboardFocused() && m_model.KeyboardItem() == slot.item)
        {
            const int32_t ring = Px(2);
            canvas.StrokeRoundedRectangle(
                {rect.x - ring, rect.y - ring, rect.width + 2 * ring, rect.height + 2 * ring},
                Px(UI::RadiusMedium), ring, theme.accent);
        }
        const int32_t below = rect.y + rect.height + Px(1);
        const int32_t dot_short = Px(DotShort);
        const int32_t dot_long = Px(DotLong);
        switch (item.dot)
        {
        case DockDot::None:
            break;
        case DockDot::Running:
            canvas.FillRoundedRectangle(
                {rect.x + (rect.width - dot_short) / 2, below, dot_short, dot_short}, dot_short / 2,
                theme.muted);
            break;
        case DockDot::Focused:
            canvas.FillRoundedRectangle(
                {rect.x + (rect.width - dot_long) / 2, below, dot_long, dot_short}, dot_short / 2,
                theme.accent);
            break;
        case DockDot::Minimized:
            canvas.StrokeRoundedRectangle(
                {rect.x + (rect.width - dot_short) / 2, below, dot_short, dot_short}, dot_short / 2,
                Px(1), theme.muted);
            break;
        }
    }
}

bool DockView::Focusable() const
{
    return true;
}

bool DockView::ShowsFocusRing() const
{
    return false;
}

bool DockView::OnKey(const UI::KeyEvent& event)
{
    if (!m_model.KeyboardFocused() || event.action == UI::KeyAction::Release)
    {
        return false;
    }
    const bool shift = (event.modifiers & UI::Mask(UI::Modifier::Shift)) != 0;
    switch (event.code)
    {
    case KeyLeft:
        if (m_callbacks.move)
        {
            m_callbacks.move(-1);
        }
        return true;
    case KeyRight:
        if (m_callbacks.move)
        {
            m_callbacks.move(1);
        }
        return true;
    case UI::KeyEnter:
        if (event.action == UI::KeyAction::Press && m_callbacks.enter)
        {
            m_callbacks.enter();
        }
        return true;
    case UI::KeyEscape:
        if (m_callbacks.leave)
        {
            m_callbacks.leave();
        }
        return true;
    case KeyF10:
        if (shift && m_callbacks.keyboard_menu)
        {
            m_callbacks.keyboard_menu();
        }
        return shift;
    case KeyMenu:
        if (m_callbacks.keyboard_menu)
        {
            m_callbacks.keyboard_menu();
        }
        return true;
    default:
        return false;
    }
}

void DockView::OnFocus(bool focused)
{
    if (!focused && m_model.KeyboardFocused() && m_callbacks.leave)
    {
        m_callbacks.leave();
    }
}

UI::MenuModel MakeDockMenu(const std::vector<DockMenuItem>& rows,
                           const std::function<void(size_t row)>& choose)
{
    UI::MenuModel menu;
    for (size_t row = 0; row < rows.size(); ++row)
    {
        const DockMenuItem& item = rows[row];
        if (item.kind == DockMenuKind::Separator)
        {
            menu.AddSeparator();
            continue;
        }
        UI::MenuItem& added = menu.AddItem(item.label, [choose, row] { choose(row); });
        added.enabled = item.enabled;
    }
    return menu;
}

} // namespace FeatherOS::Desktop::Shell
