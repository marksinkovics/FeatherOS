#include "user/desktop/shell/dock_view.h"

#include "user/desktop/shell/customize.h"
#include "user/desktop/wire/glyphs.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/art.h"
#include "user/ui/event.h"

#include <algorithm>
#include <cstdlib>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyF10 = 68;
constexpr uint16_t KeyDelete = 111;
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
        if (m_view.m_editing)
        {
            return EditPointer(event);
        }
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
        if (m_view.m_editing)
        {
            return;
        }
        const UI::Rectangle bounds = Bounds();
        if (m_view.m_callbacks.menu)
        {
            m_view.m_callbacks.menu(m_item, {bounds.x + point.x, bounds.y + point.y});
        }
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point) override
    {
        const uint32_t action = m_view.m_editing ? 0
                                                 : DockDropAction(m_view.m_model.Items()[m_item],
                                                                  info.kind, info.count) &
                                                       info.actions;
        SetTarget(action != 0);
        return action;
    }

    void OnDragLeave() override
    {
        SetTarget(false);
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        if (!m_view.m_callbacks.files)
        {
            return false;
        }
        // The callback may rebuild the dock and destroy this tile.
        m_view.m_callbacks.files(m_item, data);
        return true;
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
        const int32_t rest = Px(DockLift);
        const bool editable = m_view.m_editing && item.pinned;
        const int32_t at = Hovered() && !m_view.m_editing ? rest - Px(DockHoverLift) : rest;
        // The room for the lift is on the side away from the screen's edge.
        switch (m_view.m_model.Position())
        {
        case DockPosition::Bottom:
            UI::DrawAppTile(canvas, {0, at, size, size}, tile, UI::TileStyle::Full, Scale());
            break;
        case DockPosition::Left:
            UI::DrawAppTile(canvas,
                            {Hovered() && !m_view.m_editing ? Px(DockHoverLift) : 0, 0, size, size},
                            tile, UI::TileStyle::Full, Scale());
            break;
        case DockPosition::Right:
            UI::DrawAppTile(canvas, {at, 0, size, size}, tile, UI::TileStyle::Full, Scale());
            break;
        }
        if (m_target)
        {
            DrawEditOutline(canvas, IconRect(), Px(2), context.theme.accent);
        }
        if (editable)
        {
            const UI::Rectangle icon = IconRect();
            DrawEditOutline(canvas, icon, Px(1), context.theme.accent);
            DrawEditCross(canvas, CrossRect(), context.theme.accent, context.theme.on_accent);
        }
    }

private:
    void SetTarget(bool target)
    {
        if (target != m_target)
        {
            m_target = target;
            Invalidate();
        }
    }

    // The icon inside the tile, at rest.
    UI::Rectangle IconRect() const
    {
        const int32_t size = Px(m_view.m_model.Size());
        const int32_t rest = Px(DockLift);
        switch (m_view.m_model.Position())
        {
        case DockPosition::Bottom:
            return {0, rest, size, size};
        case DockPosition::Left:
            return {0, 0, size, size};
        case DockPosition::Right:
            return {rest, 0, size, size};
        }
        return {0, 0, size, size};
    }

    UI::Rectangle CrossRect() const
    {
        const UI::Rectangle icon = IconRect();
        const int32_t size = Px(EditDockCross);
        return {icon.x + icon.width - size, icon.y, size, size};
    }

    bool EditPointer(const UI::PointerEvent& event)
    {
        if (!m_view.m_model.Items()[m_item].pinned)
        {
            return event.kind == UI::PointerKind::Press;
        }
        switch (event.kind)
        {
        case UI::PointerKind::Press:
            if (event.button != UI::Button::Left)
            {
                return false;
            }
            m_down = true;
            m_moved = false;
            m_press = event.position;
            return true;
        case UI::PointerKind::Move:
            if (m_down && !m_moved &&
                (std::abs(event.position.x - m_press.x) > Px(EditDragSlop) ||
                 std::abs(event.position.y - m_press.y) > Px(EditDragSlop)))
            {
                m_moved = true;
            }
            return m_down;
        case UI::PointerKind::Release:
        {
            if (!m_down || event.button != UI::Button::Left)
            {
                return false;
            }
            const bool moved = m_moved;
            m_down = false;
            m_moved = false;
            const UI::Rectangle cross = CrossRect();
            if (moved)
            {
                const UI::Rectangle box = DockView::BoxOf(
                    m_view.m_model.Layout(), m_view.m_model.Scale(), m_view.m_model.Position());
                if (m_view.m_callbacks.drop)
                {
                    m_view.m_callbacks.drop(m_item, {Bounds().x + event.position.x - box.x,
                                                     Bounds().y + event.position.y - box.y});
                }
            }
            else if (event.position.x >= cross.x && event.position.x < cross.x + cross.width &&
                     event.position.y >= cross.y && event.position.y < cross.y + cross.height &&
                     m_view.m_callbacks.remove)
            {
                m_view.m_callbacks.remove(m_item);
            }
            return true;
        }
        case UI::PointerKind::Cancel:
            m_down = false;
            m_moved = false;
            return false;
        default:
            return false;
        }
    }

    DockView& m_view;
    size_t m_item;
    bool m_target = false;
    bool m_down = false;
    bool m_moved = false;
    UI::Point m_press{0, 0};
};

DockView::DockView(const DockModel& model, Callbacks callbacks)
    : m_model(model), m_callbacks(std::move(callbacks))
{
}

DockView::~DockView() = default;

UI::Rectangle DockView::BoxOf(const DockLayout& layout, int32_t scale, DockPosition position)
{
    const int32_t inset = UI::ScalePx(DockInsetSide, scale);
    const int32_t edge =
        position == DockPosition::Left ? UI::ScalePx(DockInsetBottom, scale) : inset;
    return {edge, inset, layout.width, layout.height};
}

UI::Size DockView::BufferSize(const DockLayout& layout, int32_t scale, DockPosition position)
{
    const int32_t side = UI::ScalePx(DockInsetSide, scale);
    const int32_t edge = UI::ScalePx(DockInsetBottom, scale);
    if (IsVertical(position))
    {
        return {layout.width + side + edge, layout.height + 2 * side};
    }
    return {layout.width + 2 * side, layout.height + side + edge};
}

Wire::SetLayer DockView::Placement(int32_t size, int32_t scale, DockPosition position)
{
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerDock;
    for (int32_t& inset : placement.inset)
    {
        inset = UI::ScalePx(DockInsetSide, scale);
    }
    // Wire order: left, top, right, bottom.
    const size_t edge =
        position == DockPosition::Left ? 0 : (position == DockPosition::Right ? 2 : 3);
    placement.edges = position == DockPosition::Left
                          ? Wire::EdgeLeft
                          : (position == DockPosition::Right ? Wire::EdgeRight : Wire::EdgeBottom);
    placement.margin[edge] = UI::ScalePx(DockMargin, scale);
    placement.inset[edge] = UI::ScalePx(DockInsetBottom, scale);
    placement.exclusive =
        static_cast<uint32_t>(UI::ScalePx(size, scale) + UI::ScalePx(DockShadowAllowance, scale));
    placement.keyboard = Wire::KeyboardOnDemand;
    return placement;
}

Wire::SetLayer DockView::AutoHidePlacement(Wire::SetLayer placement, UI::Size buffer, bool hidden,
                                           int32_t scale)
{
    // Wire order: left, top, right, bottom.
    const size_t edge = placement.edges == Wire::EdgeLeft    ? 0
                        : placement.edges == Wire::EdgeRight ? 2
                                                             : 3;
    placement.exclusive = 0;
    placement.margin[edge] = 0;
    placement.inset[edge] = 0;
    if (hidden)
    {
        const size_t opposite = (edge + 2) % 4;
        const int32_t length = edge == 3 ? buffer.height : buffer.width;
        placement.inset[opposite] = length - UI::ScalePx(DockRevealStrip, scale);
    }
    return placement;
}

void DockView::SlideTo(bool hidden, bool animate)
{
    m_hidden = hidden;
    m_slide_pending = animate;
    if (!animate)
    {
        m_slide.Jump(hidden ? 1000 : 0);
        SetSlide(hidden ? 1000 : 0);
        return;
    }
    Animate();
}

bool DockView::SlidOut() const
{
    return m_hidden;
}

bool DockView::OnAnimate(uint64_t now_ms)
{
    if (m_slide_pending)
    {
        m_slide_pending = false;
        m_slide.Retarget(m_hidden ? 1000 : 0, 180, now_ms, ReduceMotion());
    }
    SetSlide(m_slide.Value(now_ms));
    if (m_slide.Running(now_ms))
    {
        return true;
    }
    if (m_callbacks.slid)
    {
        m_callbacks.slid(m_hidden);
    }
    return false;
}

void DockView::SetSlide(int32_t progress)
{
    if (progress == m_progress)
    {
        return;
    }
    m_progress = progress;
    InvalidateLayout();
    Invalidate();
}

UI::Rectangle DockView::Box() const
{
    const DockPosition position = m_model.Position();
    UI::Rectangle box = BoxOf(m_model.Layout(), m_model.Scale(), position);
    const int32_t thickness = IsVertical(position) ? box.width : box.height;
    const int32_t shift =
        (thickness + UI::ScalePx(DockMargin + 2, m_model.Scale())) * m_progress / 1000;
    switch (position)
    {
    case DockPosition::Bottom:
        box.y += shift;
        break;
    case DockPosition::Left:
        box.x -= shift;
        break;
    case DockPosition::Right:
        box.x += shift;
        break;
    }
    return box;
}

void DockView::SetEditing(bool editing)
{
    if (m_editing == editing)
    {
        return;
    }
    m_editing = editing;
    for (DockTile* tile : m_tiles)
    {
        tile->Invalidate();
    }
}

bool DockView::Editing() const
{
    return m_editing;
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
    const UI::Rectangle box = Box();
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
        const int32_t lift = Px(DockLift);
        switch (m_model.Position())
        {
        case DockPosition::Bottom:
            tile->Arrange({slot.x, slot.y - lift, slot.width, slot.height + lift});
            break;
        case DockPosition::Left:
            tile->Arrange({slot.x, slot.y, slot.width + lift, slot.height});
            break;
        case DockPosition::Right:
            tile->Arrange({slot.x - lift, slot.y, slot.width + lift, slot.height});
            break;
        }
    }
}

void DockView::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const UI::Theme& theme = context.theme;
    const DockLayout& layout = m_model.Layout();
    if (m_progress >= 1000)
    {
        return;
    }
    const UI::Rectangle box = Box();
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
        const int32_t dot_short = Px(DotShort);
        const int32_t dot_long = Px(DotLong);
        // The indicator sits on the screen's edge side of the item, along its middle.
        const DockPosition position = m_model.Position();
        UI::Rectangle dot;
        const auto place = [&](int32_t along)
        {
            if (position == DockPosition::Bottom)
            {
                dot = {rect.x + (rect.width - along) / 2, rect.y + rect.height + Px(1), along,
                       dot_short};
            }
            else
            {
                const int32_t x = position == DockPosition::Left ? rect.x - Px(1) - dot_short
                                                                 : rect.x + rect.width + Px(1);
                dot = {x, rect.y + (rect.height - along) / 2, dot_short, along};
            }
        };
        switch (item.dot)
        {
        case DockDot::None:
            break;
        case DockDot::Running:
            place(dot_short);
            canvas.FillRoundedRectangle(dot, dot_short / 2, theme.muted);
            break;
        case DockDot::Focused:
            place(dot_long);
            canvas.FillRoundedRectangle(dot, dot_short / 2, theme.accent);
            break;
        case DockDot::Minimized:
            place(dot_short);
            canvas.StrokeRoundedRectangle(dot, dot_short / 2, Px(1), theme.muted);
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
    const bool vertical = IsVertical(m_model.Position());
    switch (event.code)
    {
    case KeyDelete:
        if (m_editing && m_model.KeyboardItem() < m_model.Items().size() &&
            m_model.Items()[m_model.KeyboardItem()].pinned && m_callbacks.remove)
        {
            m_callbacks.remove(m_model.KeyboardItem());
        }
        return m_editing;
    case KeyUp:
    case KeyLeft:
        if ((event.code == KeyUp) != vertical)
        {
            return false;
        }
        if (m_callbacks.move)
        {
            m_callbacks.move(-1);
        }
        return true;
    case KeyDown:
    case KeyRight:
        if ((event.code == KeyDown) != vertical)
        {
            return false;
        }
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
