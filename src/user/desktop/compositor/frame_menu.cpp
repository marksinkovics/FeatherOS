#include "user/desktop/compositor/frame_menu.h"

#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/art.h"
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

// `.mi`: padding 0 8, gap 8; `.ck` 12 wide; the glyph 14; `.k` padding-left 18.
constexpr int32_t RowPadding = 8;
constexpr int32_t RowGap = 8;
constexpr int32_t CheckWidth = 12;
constexpr int32_t IconSize = 14;
constexpr int32_t ShortcutGap = 18;
constexpr int32_t Inset = Wm::MenuBorder + Wm::MenuPadding;

UI::GlyphId GlyphOf(Wm::MenuIcon icon)
{
    switch (icon)
    {
    case Wm::MenuIcon::Minimize:
        return UI::GlyphId::Min;
    case Wm::MenuIcon::Maximize:
        return UI::GlyphId::Max;
    case Wm::MenuIcon::Close:
        return UI::GlyphId::Close;
    case Wm::MenuIcon::None:
        break;
    }
    return UI::GlyphId::Shapes;
}

int32_t RowWidth(const Wm::MenuItem& item)
{
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    int32_t width = 2 * RowPadding + body.MeasureText(item.text.c_str());
    if (item.check)
    {
        width += CheckWidth + RowGap;
    }
    if (item.icon != Wm::MenuIcon::None)
    {
        width += IconSize + RowGap;
    }
    if (!item.shortcut.empty())
    {
        width += RowGap + ShortcutGap +
                 UI::FontOf(UI::TypeRole::Mono).MeasureText(item.shortcut.c_str());
    }
    return width;
}

Rectangle BoxOf(const MenuLook& look)
{
    return {0, 0, look.box.width, look.box.height};
}

bool MenuHasShadow(const MenuLook& look)
{
    return (look.theme.shadow >> 24) != 0;
}

} // namespace

bool MenuLook::SameAs(const MenuLook& other) const
{
    if (selected != other.selected || scroll != other.scroll || !(box == other.box) ||
        theme.id != other.theme.id || items.size() != other.items.size() ||
        theme.raised != other.theme.raised || theme.line != other.theme.line ||
        theme.text != other.theme.text || theme.muted != other.theme.muted ||
        theme.accent != other.theme.accent || theme.on_accent != other.theme.on_accent ||
        theme.shadow != other.theme.shadow)
    {
        return false;
    }
    for (size_t index = 0; index < items.size(); ++index)
    {
        const Wm::MenuItem& a = items[index];
        const Wm::MenuItem& b = other.items[index];
        if (a.kind != b.kind || a.icon != b.icon || a.check != b.check || a.checked != b.checked ||
            a.text != b.text || a.shortcut != b.shortcut)
        {
            return false;
        }
    }
    return true;
}

int32_t MenuWidth(const std::vector<Wm::MenuItem>& items)
{
    int32_t widest = 0;
    for (const Wm::MenuItem& item : items)
    {
        if (item.kind == Wm::MenuItem::Kind::Action)
        {
            widest = std::max(widest, RowWidth(item));
        }
    }
    return std::max(Wm::MenuMinimumWidth, widest + 2 * Inset);
}

MenuLook MakeMenuLook(const Wm::Menu& menu, int32_t width, const UI::Theme& theme)
{
    MenuLook look;
    look.items = menu.Items();
    look.selected = menu.Selected();
    look.scroll = menu.Scroll();
    look.box = {width, menu.ShownHeight()};
    look.theme = theme;
    return look;
}

Rectangle MenuNodeRectangle(const MenuLook& look)
{
    if (!MenuHasShadow(look))
    {
        return BoxOf(look);
    }
    const UI::ShadowSpec& spec = UI::ShadowSpecOf(UI::ShadowRole::Menu);
    return Graphics::ShadowBounds(BoxOf(look), spec.offset_y, spec.blur);
}

Region MenuOpaque(const MenuLook& look)
{
    Region opaque(BoxOf(look));
    const int32_t radius = std::min({UI::RadiusMedium, look.box.width / 2, look.box.height / 2});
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

MenuPainter::MenuPainter(const MenuLook& look) : m_look(look) {}

void MenuPainter::Paint(Canvas& canvas) const
{
    const MenuLook& look = m_look;
    const UI::Theme& theme = look.theme;
    if (look.box.width <= 0 || look.box.height <= 0)
    {
        return;
    }
    // The node's origin is the box's less the shadow's reach.
    const Rectangle node = MenuNodeRectangle(look);
    const int32_t left = -node.x;
    const int32_t top = -node.y;
    const Rectangle box{left, top, look.box.width, look.box.height};
    canvas.ClipTo({0, 0, node.width, node.height});
    if (MenuHasShadow(look))
    {
        const UI::ShadowSpec& spec = UI::ShadowSpecOf(UI::ShadowRole::Menu);
        canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Menu),
                             Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                             true);
    }
    canvas.FillRoundedRectangle(box, UI::RadiusMedium, theme.line);
    const Rectangle inner{box.x + Wm::MenuBorder, box.y + Wm::MenuBorder,
                          box.width - 2 * Wm::MenuBorder, box.height - 2 * Wm::MenuBorder};
    canvas.FillRoundedRectangle(inner, UI::RadiusMedium - Wm::MenuBorder, theme.raised);

    // Scrolled rows are cut at the padding box, as `overflow: auto` cuts them.
    canvas.Save();
    canvas.ClipTo(inner);
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    const Graphics::Font& mono = UI::FontOf(UI::TypeRole::Mono);
    int32_t y = box.y + Inset - look.scroll;
    const int32_t row_x = box.x + Inset;
    const int32_t row_width = box.width - 2 * Inset;
    for (size_t index = 0; index < look.items.size(); ++index)
    {
        const Wm::MenuItem& item = look.items[index];
        switch (item.kind)
        {
        case Wm::MenuItem::Kind::Separator:
            canvas.DrawHorizontalLine(row_x + 2, y + 4, row_width - 4, theme.line);
            y += Wm::MenuSeparatorHeight;
            continue;
        case Wm::MenuItem::Kind::Header:
            canvas.DrawText(body, row_x + RowPadding, y + 5, item.text.c_str(), theme.muted);
            y += Wm::MenuHeaderHeight;
            continue;
        case Wm::MenuItem::Kind::Action:
            break;
        }
        const Rectangle row{row_x, y, row_width, Wm::MenuRowHeight};
        const bool selected = static_cast<int>(index) == look.selected;
        if (selected)
        {
            canvas.FillRoundedRectangle(row, UI::RadiusSmall, theme.accent);
        }
        const Color ink = selected ? theme.on_accent : theme.text;
        const Color quiet = selected ? theme.on_accent : theme.muted;
        int32_t x = row.x + RowPadding;
        if (item.check)
        {
            if (item.checked)
            {
                UI::DrawGlyph(canvas, UI::GlyphId::Check,
                              {x, row.y + (row.height - CheckWidth) / 2, CheckWidth, CheckWidth},
                              ink);
            }
            x += CheckWidth + RowGap;
        }
        if (item.icon != Wm::MenuIcon::None)
        {
            UI::DrawGlyph(canvas, GlyphOf(item.icon),
                          {x, row.y + (row.height - IconSize) / 2, IconSize, IconSize}, ink);
            x += IconSize + RowGap;
        }
        canvas.DrawText(body, x, row.y + (row.height - body.LineHeight()) / 2, item.text.c_str(),
                        ink);
        if (!item.shortcut.empty())
        {
            const int32_t width = mono.MeasureText(item.shortcut.c_str());
            canvas.DrawText(mono, row.x + row.width - RowPadding - width,
                            row.y + (row.height - mono.LineHeight()) / 2, item.shortcut.c_str(),
                            quiet);
        }
        y += Wm::MenuRowHeight;
    }
    canvas.Restore();
}

FrameMenu::FrameMenu() : m_painter(m_look) {}

const MenuLook& FrameMenu::Look() const
{
    return m_look;
}

void FrameMenu::Apply(Scene& scene, NodeId node, int32_t x, int32_t y, const MenuLook& look)
{
    const bool changed = !m_applied || !m_look.SameAs(look);
    m_look = look;
    m_applied = true;
    const Rectangle bounds = MenuNodeRectangle(m_look);
    scene.SetPainter(node, &m_painter, bounds.width, bounds.height);
    scene.SetShape(node, nullptr);
    scene.SetOpaque(node,
                    [&]
                    {
                        Region opaque = MenuOpaque(m_look);
                        opaque.Translate(-bounds.x, -bounds.y);
                        return opaque;
                    }());
    scene.SetPosition(node, x + bounds.x, y + bounds.y);
    scene.SetVisible(node, true);
    if (changed)
    {
        scene.Damage(node, {0, 0, bounds.width, bounds.height});
    }
}

void FrameMenu::Hide(Scene& scene, NodeId node)
{
    scene.SetPainter(node, nullptr, 0, 0);
    m_applied = false;
}

} // namespace FeatherOS::Desktop
