#include "tabs.h"

#include "../fade.h"
#include "../fonts.h"

#include <algorithm>
#include <stdint.h>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;

} // namespace

TabBar::TabBar() : m_selected(SIZE_MAX), m_pressed(SIZE_MAX), m_pointer_x(0), m_pointer_in(false)
{
    SetRole(Role::TabList);
}

size_t TabBar::AddTab(std::string_view text)
{
    m_tabs.emplace_back(text);
    if (m_tabs.size() == 1)
    {
        m_selected = 0;
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
    return m_tabs.size() - 1;
}

size_t TabBar::TabCount() const
{
    return m_tabs.size();
}

const std::string& TabBar::TabText(size_t index) const
{
    static const std::string empty;
    return index < m_tabs.size() ? m_tabs[index] : empty;
}

size_t TabBar::Selected() const
{
    return std::min(m_selected, m_tabs.size());
}

void TabBar::SetSelected(size_t index)
{
    if (index < m_tabs.size() && index != m_selected)
    {
        m_selected = index;
        Invalidate();
    }
}

void TabBar::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

std::vector<int64_t> TabBar::Edges() const
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    std::vector<int64_t> edges{0};
    for (const std::string& tab : m_tabs)
    {
        edges.push_back(edges.back() + 2 * PaddingX + font.MeasureText(tab.c_str()) + TabGap);
    }
    return edges;
}

Rectangle TabBar::TabRectangle(size_t index) const
{
    if (index >= m_tabs.size())
    {
        return {0, 0, 0, 0};
    }
    const std::vector<int64_t> edges = Edges();
    return {Saturate(edges[index]), 0, Saturate(edges[index + 1] - TabGap - edges[index]),
            Bounds().height};
}

size_t TabBar::TabAt(int32_t x) const
{
    const std::vector<int64_t> edges = Edges();
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        if (x >= edges[index] && x < edges[index + 1] - TabGap)
        {
            return index;
        }
    }
    return m_tabs.size();
}

Size TabBar::Measure(int32_t available_width)
{
    const std::vector<int64_t> edges = Edges();
    const int64_t natural = m_tabs.empty() ? 0 : edges.back() - TabGap;
    const int32_t width = Saturate(natural);
    return {available_width == Unbounded ? width : std::min(width, available_width),
            FontOf(TypeRole::Body).LineHeight() + 2 * PaddingY + UnderlineHeight};
}

bool TabBar::Focusable() const
{
    return !m_tabs.empty();
}

bool TabBar::ShowsFocusRing() const
{
    return true;
}

int32_t TabBar::FocusRadius() const
{
    return RadiusSmall;
}

void TabBar::Choose(size_t index)
{
    if (index >= m_tabs.size() || index == m_selected)
    {
        return;
    }
    m_selected = index;
    Invalidate();
    Reveal(TabRectangle(index));
    if (m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(index);
    }
}

bool TabBar::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Enter:
    case PointerKind::Move:
    {
        const size_t before = m_pointer_in ? TabAt(m_pointer_x) : m_tabs.size();
        m_pointer_in = true;
        m_pointer_x = event.position.x;
        if (TabAt(m_pointer_x) != before)
        {
            Invalidate();
        }
        return false;
    }
    case PointerKind::Leave:
        if (m_pointer_in)
        {
            m_pointer_in = false;
            Invalidate();
        }
        return false;
    case PointerKind::Press:
        if (event.button != Button::Left)
        {
            return false;
        }
        m_pressed = TabAt(event.position.x);
        return true;
    case PointerKind::Release:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        const size_t pressed = m_pressed;
        m_pressed = SIZE_MAX;
        if (pressed >= m_tabs.size())
        {
            return false;
        }
        if (event.position.y >= 0 && event.position.y < Bounds().height &&
            TabAt(event.position.x) == pressed)
        {
            Choose(pressed);
        }
        return true;
    }
    case PointerKind::Cancel:
        m_pressed = SIZE_MAX;
        return false;
    default:
        return false;
    }
}

bool TabBar::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (m_tabs.empty() || (event.modifiers & blockers) != 0)
    {
        return false;
    }
    const size_t count = m_tabs.size();
    const size_t selected = Selected();
    size_t target;
    switch (event.code)
    {
    case KeyLeft:
    case KeyUp:
        target = selected >= count ? count - 1 : (selected + count - 1) % count;
        break;
    case KeyRight:
    case KeyDown:
        target = selected >= count ? 0 : (selected + 1) % count;
        break;
    case KeyHome:
        target = 0;
        break;
    case KeyEnd:
        target = count - 1;
        break;
    default:
        return false;
    }
    if (event.action != KeyAction::Release)
    {
        Choose(target);
    }
    return true;
}

void TabBar::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintBar(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintBar(scratch, context.theme); });
}

void TabBar::PaintBar(Graphics::Canvas& canvas, const Theme& theme)
{
    const Rectangle bounds = Bounds();
    const Graphics::Font& font = FontOf(TypeRole::Body);
    canvas.FillRectangle({0, bounds.height - 1, bounds.width, 1}, theme.line);
    const std::vector<int64_t> edges = Edges();
    const size_t hover = m_pointer_in ? TabAt(m_pointer_x) : m_tabs.size();
    const size_t selected = Selected();
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        const int32_t left = Saturate(edges[index]);
        const int32_t width = Saturate(edges[index + 1] - TabGap - edges[index]);
        if (index == selected)
        {
            canvas.FillRectangle({left, bounds.height - UnderlineHeight, width, UnderlineHeight},
                                 theme.accent);
        }
        canvas.DrawText(font, Saturate(int64_t{left} + PaddingX), PaddingY, m_tabs[index].c_str(),
                        index == selected || index == hover ? theme.text : theme.muted);
    }
}

} // namespace FeatherOS::UI
