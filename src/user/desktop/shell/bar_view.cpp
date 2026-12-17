#include "user/desktop/shell/bar_view.h"

#include "user/desktop/shell/customize.h"
#include "user/text/layout.h"
#include "user/ui/art.h"
#include "user/ui/event.h"
#include "user/ui/fonts.h"
#include "user/ui/glyph_ids.h"

#include <cstdlib>
#include <memory>
#include <string>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyDelete = 111;

bool IsStatus(BarItemKind kind)
{
    return kind >= BarItemKind::Quill;
}

Text::Style BarStyle(bool tabular, int32_t scale)
{
    Text::Style style = UI::StyleOf(UI::TypeRole::Body, scale);
    style.tabular = tabular;
    return style;
}

void Lay(Text::Layout& layout, const Text::Foreign& text, bool tabular, int32_t scale)
{
    const Text::Style style = BarStyle(tabular, scale);
    layout.Set(text, UI::FontSetOf(style), style, {});
}

const char* NameOf(BarItemKind kind)
{
    switch (kind)
    {
    case BarItemKind::Feather:
        return "Feather menu";
    case BarItemKind::Overflow:
        return "More menus";
    case BarItemKind::Quill:
        return "Quill command center";
    case BarItemKind::Workspaces:
        return "Workspaces";
    case BarItemKind::Cpu:
        return "CPU usage";
    case BarItemKind::Battery:
        return "Battery";
    case BarItemKind::Network:
        return "Network";
    case BarItemKind::Volume:
        return "Sound";
    case BarItemKind::Notifications:
        return "Notifications";
    case BarItemKind::Clock:
        return "Clock";
    default:
        return "";
    }
}

} // namespace

class BarTile final : public UI::Widget
{
public:
    BarTile(BarView& view, size_t item) : m_view(view), m_item(item) {}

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
        const bool has_menu = m_view.m_model.MenuOf(m_item) != nullptr;
        if (event.kind == UI::PointerKind::Enter)
        {
            if (has_menu && m_view.m_callbacks.hover)
            {
                m_view.m_callbacks.hover(m_item);
            }
            return false;
        }
        if (event.kind == UI::PointerKind::Press && event.button == UI::Button::Right &&
            m_view.m_callbacks.secondary)
        {
            m_view.m_callbacks.secondary(m_item);
            return true;
        }
        if (event.kind != UI::PointerKind::Press || event.button != UI::Button::Left)
        {
            return false;
        }
        if (m_view.m_callbacks.open)
        {
            m_view.m_callbacks.open(m_item);
        }
        if (m_view.m_callbacks.press)
        {
            m_view.m_callbacks.press();
        }
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const BarModel& model = m_view.m_model;
        const BarItem& item = model.Items()[m_item];
        const int32_t width = Bounds().width;
        const bool tracked = m_view.m_tracked == m_item;
        const bool open = tracked && m_view.m_mode == BarMode::Open;
        const bool keyed = tracked && m_view.m_mode == BarMode::Focused;
        const bool lit = Hovered() || keyed;
        const int32_t item_height = Px(BarItemHeight);
        const int32_t radius = Px(BarItemRadius);
        if (open)
        {
            canvas.FillRoundedRectangle({0, 0, width, item_height}, radius, theme.accent);
        }
        else if (lit)
        {
            canvas.FillRoundedRectangle({0, 0, width, item_height}, radius, theme.raised);
        }
        if (keyed)
        {
            canvas.StrokeRoundedRectangle({0, 0, width, item_height}, radius, Px(1), theme.accent);
        }
        const int32_t glyph = Px(BarStatusGlyph);
        const int32_t glyph_top = (item_height - glyph) / 2;
        const bool editable = m_view.m_editing && IsStatus(item.kind);
        if (editable && m_moved)
        {
            canvas.FillRoundedRectangle({0, 0, width, item_height}, radius, theme.raised);
        }
        switch (item.kind)
        {
        case BarItemKind::Feather:
        {
            const int32_t size = Px(BarFeatherSize);
            const int32_t top = (item_height - size) / 2;
            UI::DrawFeather(canvas, {Px(BarFeatherPadding), top, size, size},
                            open ? theme.on_accent : theme.accent,
                            open ? theme.accent : (lit ? theme.raised : theme.bar));
            break;
        }
        case BarItemKind::AppName:
            DrawText(canvas, model.AppMenu().title, false, open ? theme.on_accent : theme.accent);
            break;
        case BarItemKind::Title:
            DrawText(canvas, model.Menus()[item.menu].title, false,
                     open ? theme.on_accent : (lit ? theme.text : theme.muted));
            break;
        case BarItemKind::Overflow:
            DrawText(canvas, model.OverflowMenu().title, false,
                     open ? theme.on_accent : (lit ? theme.text : theme.muted));
            break;
        case BarItemKind::Clock:
            DrawText(canvas, model.ClockLabel(), true, theme.text);
            break;
        case BarItemKind::Cpu:
            UI::DrawGlyph(canvas, UI::GlyphId::Pulse, {Px(BarItemPadding), glyph_top, glyph, glyph},
                          theme.text);
            DrawText(canvas, model.CpuLabel(), true, theme.text,
                     Px(BarItemPadding) + glyph + Px(BarItemSpacing));
            break;
        case BarItemKind::Battery:
        {
            const BatteryState& battery = model.Battery();
            const Graphics::Color color = BatteryLow(battery)              ? theme.warn
                                          : battery.charging || battery.ac ? theme.accent
                                                                           : theme.text;
            UI::DrawGlyph(canvas, UI::GlyphId::Batt, {Px(BarItemPadding), glyph_top, glyph, glyph},
                          color);
            const int32_t cue_left = Px(BarItemPadding) + glyph + Px(BarItemSpacing);
            const BatteryCue cue = BatteryCueOf(battery);
            if (cue != BatteryCue::None)
            {
                UI::DrawGlyph(canvas,
                              cue == BatteryCue::Charging ? UI::GlyphId::Bolt : UI::GlyphId::Plug,
                              {cue_left, glyph_top, glyph, glyph}, color);
            }
            if (model.BatteryPercent())
            {
                DrawText(canvas, model.BatteryLabel(), true, color,
                         cue == BatteryCue::None ? cue_left
                                                 : cue_left + glyph + Px(BarItemSpacing));
            }
            break;
        }
        case BarItemKind::Network:
            UI::DrawGlyph(canvas, UI::GlyphId::Net, {Px(BarItemPadding), glyph_top, glyph, glyph},
                          model.NetworkUp() ? theme.text : theme.muted);
            break;
        case BarItemKind::Volume:
            UI::DrawGlyph(canvas, UI::GlyphId::Sound, {Px(BarItemPadding), glyph_top, glyph, glyph},
                          model.Sound().present && !model.Sound().muted ? theme.text : theme.muted);
            break;
        case BarItemKind::Quill:
            UI::DrawGlyph(canvas, UI::GlyphId::Search,
                          {Px(BarItemPadding), glyph_top, glyph, glyph}, theme.text);
            break;
        case BarItemKind::Notifications:
            UI::DrawGlyph(canvas, UI::GlyphId::Bell, {Px(BarItemPadding), glyph_top, glyph, glyph},
                          theme.text);
            break;
        case BarItemKind::Workspaces:
            DrawPills(canvas, theme);
            break;
        }
        if (editable)
        {
            DrawEditOutline(canvas, {0, 0, width, item_height}, Px(1), theme.accent);
            DrawEditCross(canvas, CrossRect(), theme.accent, theme.on_accent);
        }
    }

private:
    UI::Rectangle CrossRect() const
    {
        const int32_t size = Px(EditBarCross);
        return {Bounds().width - size, 0, size, size};
    }

    bool EditPointer(const UI::PointerEvent& event)
    {
        const BarItem& item = m_view.m_model.Items()[m_item];
        if (!IsStatus(item.kind))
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
            if (m_down && std::abs(event.position.x - m_press.x) > Px(EditDragSlop) && !m_moved)
            {
                m_moved = true;
                Invalidate();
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
            Invalidate();
            const UI::Rectangle cross = CrossRect();
            if (moved)
            {
                if (m_view.m_callbacks.drop)
                {
                    m_view.m_callbacks.drop(m_item, Bounds().x + event.position.x);
                }
            }
            else if (event.position.x >= cross.x && event.position.y < cross.y + cross.height &&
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

    // `left`: where the text starts, the item's padding by default.
    void DrawText(Graphics::Canvas& canvas, const Text::Foreign& text, bool tabular,
                  Graphics::Color color, int32_t left = -1)
    {
        Lay(m_layout, text, tabular, Scale());
        const auto extent = m_layout.Extent();
        canvas.DrawLayout(m_layout,
                          {left < 0 ? Px(BarItemPadding) : left,
                           (Px(BarItemHeight) - extent.height) / 2, extent.width, extent.height},
                          color);
    }

    void DrawPills(Graphics::Canvas& canvas, const UI::Theme& theme)
    {
        const BarModel& model = m_view.m_model;
        const int32_t width = Px(BarPillWidth);
        const int32_t height = Px(BarPillHeight);
        const int32_t radius = Px(BarPillRadius);
        const int32_t top = (Px(BarItemHeight) - height) / 2;
        for (uint32_t number = 1; number <= model.WorkspaceCount(); ++number)
        {
            const UI::Rectangle pill{Px(BarItemPadding) + static_cast<int32_t>(number - 1) *
                                                              (width + Px(BarPillGap)),
                                     top, width, height};
            const bool current = number == model.Workspace();
            if (current || model.Occupied(number))
            {
                canvas.FillRoundedRectangle(pill, radius, current ? theme.accent : theme.muted);
            }
            canvas.StrokeRoundedRectangle(pill, radius, Px(1),
                                          current ? theme.accent : theme.muted);
        }
    }

    BarView& m_view;
    size_t m_item;
    Text::Layout m_layout;
    bool m_down = false;
    bool m_moved = false;
    UI::Point m_press{0, 0};
};

BarView::BarView(const BarModel& model, Callbacks callbacks)
    : m_model(model), m_callbacks(std::move(callbacks))
{
    SetRole(UI::Role::MenuBar);
    SetLabel("Menu bar");
}

BarView::~BarView() = default;

Wire::SetLayer BarView::Placement(int32_t scale)
{
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerBar;
    placement.edges = Wire::EdgeLeft | Wire::EdgeTop | Wire::EdgeRight;
    placement.exclusive = static_cast<uint32_t>(UI::ScalePx(BarHeight, scale));
    // A menu is a popup of this layer, which needs the keyboard (M42 1.3).
    placement.keyboard = Wire::KeyboardOnDemand;
    return placement;
}

int32_t BarView::Measure(const Text::Foreign& text, bool tabular)
{
    return MeasureAt(1000)(text, tabular);
}

BarMeasure BarView::MeasureAt(int32_t scale)
{
    return [scale](const Text::Foreign& text, bool tabular)
    {
        Text::Layout layout;
        Lay(layout, text, tabular, scale);
        return layout.Extent().width;
    };
}

bool BarView::Rebuild()
{
    const std::vector<BarItem>& items = m_model.Items();
    std::vector<std::string> names(items.size());
    std::string built;
    for (size_t index = 0; index < items.size(); ++index)
    {
        const BarItem& item = items[index];
        if (!item.shown)
        {
            continue;
        }
        std::string& name = names[index];
        name = NameOf(item.kind);
        if (item.kind == BarItemKind::AppName)
        {
            name = m_model.AppMenu().title.Bytes();
        }
        else if (item.kind == BarItemKind::Title)
        {
            name = m_model.Menus()[item.menu].title.Bytes();
        }
        else if (item.kind == BarItemKind::Clock)
        {
            name = m_model.ClockLabel().Bytes();
        }
        else if (item.kind == BarItemKind::Cpu)
        {
            name = "CPU " + std::string(m_model.CpuLabel().Bytes());
        }
        else if (item.kind == BarItemKind::Battery)
        {
            name = BatteryName(m_model.Battery());
        }
        else if (item.kind == BarItemKind::Network)
        {
            name = m_model.NetworkUp() ? "Network, connected" : "Network, not connected";
        }
        else if (item.kind == BarItemKind::Volume)
        {
            const SoundState& sound = m_model.Sound();
            name = !sound.present ? "Sound, " + sound.reason
                   : sound.muted  ? "Sound, muted"
                                  : "Sound, " + std::to_string(sound.volume) + "%";
        }
        built += std::to_string(index) + ' ' + std::to_string(item.rect.x) + ',' +
                 std::to_string(item.rect.y) + ' ' + std::to_string(item.rect.width) + 'x' +
                 std::to_string(item.rect.height) + ' ' + name + '\n';
    }
    std::string drawn = built + std::to_string(m_model.Workspace());
    for (uint32_t number = 1; number <= m_model.WorkspaceCount(); ++number)
    {
        drawn += m_model.Occupied(number) ? '+' : '-';
    }
    if (drawn == m_drawn)
    {
        return false;
    }
    m_drawn = std::move(drawn);
    if (built == m_built)
    {
        Invalidate();
        return true;
    }
    m_built = std::move(built);

    while (ChildCount() > 0)
    {
        Remove(*ChildAt(ChildCount() - 1));
    }
    m_tiles.clear();
    for (size_t index = 0; index < items.size(); ++index)
    {
        const BarItem& item = items[index];
        if (!item.shown)
        {
            continue;
        }
        auto tile = std::make_unique<BarTile>(*this, index);
        tile->SetLabel(std::move(names[index]));
        tile->SetRole(item.kind == BarItemKind::Workspaces || item.kind == BarItemKind::Clock ||
                              item.kind == BarItemKind::Cpu || item.kind == BarItemKind::Battery ||
                              item.kind == BarItemKind::Network || item.kind == BarItemKind::Volume
                          ? UI::Role::Button
                          : UI::Role::MenuItem);
        m_tiles.push_back(tile.get());
        Add(std::move(tile));
    }
    InvalidateLayout();
    Invalidate();
    return true;
}

void BarView::Arrange(const UI::Rectangle& bounds)
{
    Widget::Arrange(bounds);
    for (BarTile* tile : m_tiles)
    {
        const BarRect& rect = m_model.Items()[tile->Item()].rect;
        tile->Arrange({rect.x, rect.y, rect.width, rect.height});
    }
}

void BarView::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const UI::Rectangle bounds = Bounds();
    canvas.FillRectangle({0, 0, bounds.width, bounds.height}, context.theme.bar);
    canvas.FillRectangle({0, bounds.height - Px(1), bounds.width, Px(1)}, context.theme.line);
}

bool BarView::OnPointer(const UI::PointerEvent& event)
{
    if (event.kind == UI::PointerKind::Press && m_callbacks.press)
    {
        m_callbacks.press();
        return true;
    }
    return false;
}

void BarView::SetTracking(BarMode mode, size_t item)
{
    if (mode == m_mode && item == m_tracked)
    {
        return;
    }
    m_mode = mode;
    m_tracked = item;
    for (BarTile* tile : m_tiles)
    {
        tile->Invalidate();
    }
}

UI::Widget* BarView::TileOf(size_t item) const
{
    for (BarTile* tile : m_tiles)
    {
        if (tile->Item() == item)
        {
            return tile;
        }
    }
    return nullptr;
}

void BarView::SetEditing(bool editing)
{
    if (m_editing == editing)
    {
        return;
    }
    m_editing = editing;
    for (BarTile* tile : m_tiles)
    {
        tile->Invalidate();
    }
}

bool BarView::Editing() const
{
    return m_editing;
}

bool BarView::Focusable() const
{
    return true;
}

bool BarView::ShowsFocusRing() const
{
    return false;
}

bool BarView::OnKey(const UI::KeyEvent& event)
{
    if (m_mode != BarMode::Focused || event.action == UI::KeyAction::Release)
    {
        return false;
    }
    switch (event.code)
    {
    case KeyDelete:
        if (m_editing && m_tracked != NoBarItem && IsStatus(m_model.Items()[m_tracked].kind) &&
            m_callbacks.remove)
        {
            m_callbacks.remove(m_tracked);
        }
        return m_editing;
    case KeyLeft:
    case KeyRight:
        if (m_callbacks.move)
        {
            m_callbacks.move(event.code == KeyRight ? 1 : -1);
        }
        return true;
    case KeyDown:
    case UI::KeyEnter:
    case UI::KeySpace:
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
    default:
        return false;
    }
}

void BarView::OnFocus(bool focused)
{
    if (!focused && m_mode == BarMode::Focused && m_callbacks.leave)
    {
        m_callbacks.leave();
    }
}

} // namespace FeatherOS::Desktop::Shell
