#include "doc_tab.h"

#include "../art.h"
#include "../fonts.h"

#include <algorithm>

namespace FeatherOS::UI
{

DocTab::DocTab(std::string_view name, std::string_view label, bool dirty, bool selected)
    : m_name(name), m_dirty(dirty), m_selected(selected)
{
    SetRole(Role::Tab);
    SetLabel(std::string(label));
}

void DocTab::SetOnSelect(std::function<void()> callback)
{
    m_on_select = std::move(callback);
}

void DocTab::SetOnClose(std::function<void()> callback)
{
    m_on_close = std::move(callback);
}

Rectangle DocTab::CloseRectangle() const
{
    const Rectangle bounds = Bounds();
    const int32_t size = Px(CloseSize);
    return {bounds.width - Px(PaddingX) - size, (bounds.height - size) / 2, size, size};
}

Size DocTab::Measure(int32_t available_width)
{
    const int32_t width = 2 * Px(PaddingX) + m_cache.Width(m_name, TextStyle(TypeRole::Body)) +
                          Px(Gap) + Px(CloseSize);
    return {available_width == Unbounded ? width : std::min(width, available_width), Px(Height)};
}

bool DocTab::CloseShown() const
{
    return m_selected || Hovered() || m_dirty;
}

void DocTab::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Theme& theme = context.theme;
    const Rectangle bounds = Bounds();
    if (m_selected)
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.sunken);
        canvas.FillRectangle({0, 0, bounds.width, Px(BarHeight)}, theme.accent);
    }
    else if (Hovered())
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.raised);
    }
    const Text::Style style = TextStyle(TypeRole::Body);
    const int32_t text_width =
        std::max(0, bounds.width - 2 * Px(PaddingX) - Px(Gap) - Px(CloseSize));
    const int32_t line = FontSetOf(style).LineHeight();
    canvas.DrawLayout(m_cache.Line(m_name, style, text_width),
                      {Px(PaddingX), (bounds.height - line) / 2, text_width, line},
                      m_selected || Hovered() ? theme.text : theme.muted);
    if (!CloseShown())
    {
        return;
    }
    const Rectangle close = CloseRectangle();
    if (m_dirty && !Hovered())
    {
        const int32_t dot = close.width / 2;
        canvas.FillRoundedRectangle(
            {close.x + (close.width - dot) / 2, close.y + (close.height - dot) / 2, dot, dot},
            dot / 2, theme.accent);
        return;
    }
    const int32_t inner = close.width * 2 / 3;
    DrawGlyph(
        canvas, GlyphId::Close,
        {close.x + (close.width - inner) / 2, close.y + (close.height - inner) / 2, inner, inner},
        theme.muted);
}

bool DocTab::StateAffectsPaint() const
{
    return true;
}

bool DocTab::OnPointer(const PointerEvent& event)
{
    if (event.button != Button::Left)
    {
        return false;
    }
    const Rectangle close = CloseRectangle();
    const bool on_close = CloseShown() && event.position.x >= close.x - Px(2) &&
                          event.position.x < close.x + close.width + Px(2) &&
                          event.position.y >= close.y && event.position.y < close.y + close.height;
    if (event.kind == PointerKind::Press)
    {
        m_down = true;
        m_down_on_close = on_close;
        return true;
    }
    if (event.kind != PointerKind::Release || !m_down)
    {
        return false;
    }
    m_down = false;
    const bool close_it = m_down_on_close && on_close;
    const bool select_it = !m_down_on_close;
    const Rectangle bounds = Bounds();
    const bool inside = event.position.x >= 0 && event.position.y >= 0 &&
                        event.position.x < bounds.width && event.position.y < bounds.height;
    if (inside && close_it && m_on_close)
    {
        const std::function<void()> callback = m_on_close;
        callback();
    }
    else if (inside && select_it && m_on_select)
    {
        const std::function<void()> callback = m_on_select;
        callback();
    }
    return true;
}

bool DocTab::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->states |= m_selected ? Mask(State::Selected) : 0;
    node->actions |= AllowedActions(Mask(Action::Press));
    return true;
}

bool DocTab::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub == 0 && action == Action::Press)
    {
        if (m_on_select && Active())
        {
            const std::function<void()> callback = m_on_select;
            callback();
        }
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

} // namespace FeatherOS::UI
