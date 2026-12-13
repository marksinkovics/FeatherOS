#include "user/desktop/shell/icons_view.h"

#include "user/desktop/wire/glyphs.h"
#include "user/text/layout.h"
#include "user/ui/art.h"
#include "user/ui/event.h"
#include "user/ui/fonts.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr int32_t LabelGap = 4;
constexpr int32_t LabelPadding = 4;
constexpr int32_t LabelRadius = 6;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDown = 108;

UI::GlyphId GlyphOf(uint32_t wire)
{
    // The wire numbers are the toolkit's order plus one.
    return Wire::ValidGlyph(wire) ? static_cast<UI::GlyphId>(wire - 1) : UI::GlyphId::Shapes;
}

} // namespace

const char* DeskIconName(DeskIcon icon)
{
    switch (icon)
    {
    case DeskIcon::Home:
        return "Home";
    case DeskIcon::System:
        return "System";
    case DeskIcon::Trash:
        return "Trash";
    }
    return "";
}

bool DeskIconsFit(int32_t output_width, int32_t scale)
{
    return scale > 0 && static_cast<int64_t>(output_width) * 1000 >=
                            static_cast<int64_t>(DeskIconsMinWidth) * scale;
}

std::vector<RootRow> RootMenuRows(const Session::Registry& registry)
{
    const auto app = [&](RootAction action, const char* label, const char* id)
    {
        RootRow row;
        row.action = action;
        row.label = label;
        row.enabled = registry.Find(id) != nullptr;
        return row;
    };
    const auto plain = [](RootAction action, const char* label)
    {
        RootRow row;
        row.action = action;
        row.label = label;
        return row;
    };
    RootRow separator;
    separator.separator = true;
    return {app(RootAction::Terminal, "Terminal", "terminal"),
            app(RootAction::Files, "Files", "files"),
            app(RootAction::Settings, "System Settings…", "settings"),
            app(RootAction::Tasks, "Task Manager", "tasks"),
            separator,
            plain(RootAction::ShowDesktop, "Show Desktop"),
            separator,
            plain(RootAction::LogOut, "Log Out…")};
}

UI::MenuModel MakeRootMenu(const std::vector<RootRow>& rows,
                           const std::function<void(RootAction action)>& choose)
{
    UI::MenuModel menu;
    for (const RootRow& row : rows)
    {
        if (row.separator)
        {
            menu.AddSeparator();
            continue;
        }
        const RootAction action = row.action;
        UI::MenuItem& added = menu.AddItem(row.label, [choose, action] { choose(action); });
        added.enabled = row.enabled;
    }
    return menu;
}

class DeskIconTile final : public UI::Widget
{
public:
    DeskIconTile(DeskIconsView& view, DeskIcon icon) : m_view(view), m_icon(icon) {}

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
        if (event.kind == UI::PointerKind::Press)
        {
            m_view.Select(m_icon);
            if (event.click_count >= 2 && m_view.m_callbacks.open)
            {
                m_view.m_callbacks.open(m_icon);
            }
            return true;
        }
        return event.kind == UI::PointerKind::Release;
    }

    std::optional<UI::DragData> DragContent(UI::Point) override
    {
        return m_view.m_callbacks.drag ? m_view.m_callbacks.drag(m_icon) : std::nullopt;
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point) override
    {
        const bool takes = m_icon != DeskIcon::System && info.kind == Wire::ClipboardKind::Files &&
                           (info.actions & Wire::DragMove) != 0;
        SetTarget(takes);
        return takes ? Wire::DragMove : 0;
    }

    void OnDragLeave() override
    {
        SetTarget(false);
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        const auto& drop =
            m_icon == DeskIcon::Trash ? m_view.m_callbacks.trash : m_view.m_callbacks.home;
        if (!drop)
        {
            return false;
        }
        drop(data);
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const UI::Rectangle bounds = Bounds();
        UI::AppTile tile;
        uint32_t glyph = Wire::GlyphByName("home", 4);
        if (m_icon == DeskIcon::System)
        {
            glyph = Wire::GlyphByName("gear", 4);
        }
        else if (m_icon == DeskIcon::Trash)
        {
            glyph = m_view.m_trash_full ? Wire::GlyphByName("trashfull", 9)
                                        : Wire::GlyphByName("trash", 5);
        }
        tile.glyph = GlyphOf(glyph);
        tile.color = theme.accent;
        tile.high_contrast = theme.family == UI::Family::HighContrast;
        tile.surface = theme.surface;
        tile.text = theme.text;
        const int32_t size = Px(DeskIconSize);
        const int32_t left = (bounds.width - size) / 2;
        const bool selected = m_view.m_selected == m_icon;
        if (selected || Hovered() || m_target)
        {
            canvas.FillRoundedRectangle({0, 0, bounds.width, bounds.height}, Px(LabelRadius),
                                        theme.accent_soft);
        }
        UI::DrawAppTile(canvas, {left, Px(LabelGap), size, size}, tile, UI::TileStyle::Full,
                        Scale());
        if (m_target)
        {
            canvas.StrokeRoundedRectangle({0, 0, bounds.width, bounds.height}, Px(LabelRadius),
                                          Px(2), theme.accent);
        }
        Text::Style style = UI::StyleOf(UI::TypeRole::Body, Scale());
        m_label.Set(std::string_view(DeskIconName(m_icon)), UI::FontSetOf(style), style, {});
        const auto extent = m_label.Extent();
        const UI::Rectangle text{(bounds.width - extent.width) / 2,
                                 Px(LabelGap) + size + Px(LabelGap), extent.width, extent.height};
        canvas.FillRoundedRectangle(
            {text.x - Px(LabelPadding), text.y, text.width + 2 * Px(LabelPadding), text.height},
            Px(LabelRadius), selected ? theme.accent : theme.bar);
        canvas.DrawLayout(m_label, text, selected ? theme.on_accent : theme.text);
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

    DeskIconsView& m_view;
    DeskIcon m_icon;
    bool m_target = false;
    Text::Layout m_label;
};

DeskIconsView::DeskIconsView(Callbacks callbacks) : m_callbacks(std::move(callbacks))
{
    for (size_t index = 0; index < DeskIconCount; ++index)
    {
        auto tile = std::make_unique<DeskIconTile>(*this, static_cast<DeskIcon>(index));
        tile->SetTip(DeskIconName(static_cast<DeskIcon>(index)));
        tile->SetLabel(DeskIconName(static_cast<DeskIcon>(index)));
        tile->SetRole(UI::Role::Button);
        // The dock has a Trash too, so a path needs the identifier.
        tile->SetIdentifier(std::string("desk-") + DeskIconName(static_cast<DeskIcon>(index)));
        m_tiles[index] = tile.get();
        Add(std::move(tile));
    }
}

DeskIconsView::~DeskIconsView() = default;

Wire::SetLayer DeskIconsView::Placement(int32_t scale)
{
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerDesktop;
    placement.edges = Wire::EdgeTop | Wire::EdgeRight;
    placement.margin[1] = UI::ScalePx(DeskIconsTop, scale);
    placement.margin[2] = UI::ScalePx(DeskIconsMargin, scale);
    placement.keyboard = Wire::KeyboardOnDemand;
    return placement;
}

UI::Size DeskIconsView::BufferSize(int32_t scale)
{
    return {UI::ScalePx(DeskIconsWidth, scale),
            UI::ScalePx(DeskIconsPitch * static_cast<int32_t>(DeskIconCount), scale)};
}

UI::Rectangle DeskIconsView::IconRect(DeskIcon icon, int32_t scale)
{
    return {0, UI::ScalePx(DeskIconsPitch * static_cast<int32_t>(icon), scale),
            UI::ScalePx(DeskIconsWidth, scale), UI::ScalePx(DeskIconsPitch, scale)};
}

void DeskIconsView::SetTrashFull(bool full)
{
    if (full != m_trash_full)
    {
        m_trash_full = full;
        Invalidate();
    }
}

void DeskIconsView::Select(DeskIcon icon)
{
    if (m_selected != icon)
    {
        m_selected = icon;
        for (DeskIconTile* tile : m_tiles)
        {
            tile->Invalidate();
        }
    }
    if (m_callbacks.select)
    {
        m_callbacks.select();
    }
}

void DeskIconsView::Leave()
{
    if (!m_selected.has_value())
    {
        return;
    }
    m_selected.reset();
    for (DeskIconTile* tile : m_tiles)
    {
        tile->Invalidate();
    }
    if (m_callbacks.leave)
    {
        m_callbacks.leave();
    }
}

bool DeskIconsView::OnKey(const UI::KeyEvent& event)
{
    if (!m_selected.has_value() || event.action == UI::KeyAction::Release)
    {
        return false;
    }
    const size_t index = static_cast<size_t>(*m_selected);
    switch (event.code)
    {
    case KeyUp:
        if (index > 0)
        {
            Select(static_cast<DeskIcon>(index - 1));
        }
        return true;
    case KeyDown:
        if (index + 1 < DeskIconCount)
        {
            Select(static_cast<DeskIcon>(index + 1));
        }
        return true;
    case UI::KeyEnter:
        if (event.action == UI::KeyAction::Press && m_callbacks.open)
        {
            m_callbacks.open(*m_selected);
        }
        return true;
    case UI::KeyEscape:
        Leave();
        return true;
    default:
        return false;
    }
}

void DeskIconsView::OnFocus(bool focused)
{
    if (!focused)
    {
        Leave();
    }
}

void DeskIconsView::Arrange(const UI::Rectangle& bounds)
{
    Widget::Arrange(bounds);
    for (size_t index = 0; index < DeskIconCount; ++index)
    {
        m_tiles[index]->Arrange(IconRect(static_cast<DeskIcon>(index), Scale()));
    }
}

} // namespace FeatherOS::Desktop::Shell
