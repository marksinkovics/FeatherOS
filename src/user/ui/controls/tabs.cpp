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
    m_keys.Add();
    if (m_tabs.size() == 1)
    {
        m_selected = 0;
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
    Notify(SemanticEvent::Children);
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
        Notify(SemanticEvent::Selection);
    }
}

void TabBar::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

std::vector<int64_t> TabBar::Edges() const
{
    const Text::Style style = TextStyle(TypeRole::Body);
    std::vector<int64_t> edges{0};
    for (const std::string& tab : m_tabs)
    {
        edges.push_back(edges.back() + 2 * PaddingX + m_cache.Width(tab, style) + TabGap);
    }
    return edges;
}

uint32_t TabBar::KeyAt(size_t index) const
{
    return m_keys.KeyAt(index);
}

size_t TabBar::IndexOf(uint32_t key) const
{
    const size_t index = m_keys.IndexOf(key);
    return index == SIZE_MAX ? m_tabs.size() : index;
}

bool TabBar::Describe(uint32_t sub, SemanticNode* node) const
{
    if (sub == 0)
    {
        if (!Widget::Describe(0, node))
        {
            return false;
        }
        node->set_size = static_cast<uint32_t>(m_tabs.size());
        if (Selected() < m_tabs.size())
        {
            node->value = m_tabs[Selected()];
        }
        return true;
    }
    const size_t index = IndexOf(sub);
    if (index >= m_tabs.size())
    {
        return false;
    }
    DescribeItem(node, sub, {Id(), 0}, Role::Tab, m_tabs[index], TabRectangle(index),
                 Mask(Action::Press) | Mask(Action::Select));
    node->states |= index == Selected() ? Mask(State::Selected) : 0;
    node->set_size = static_cast<uint32_t>(m_tabs.size());
    node->set_index = static_cast<uint32_t>(index + 1);
    return true;
}

size_t TabBar::SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                size_t* total) const
{
    std::vector<NodeId> nodes;
    if (sub == 0)
    {
        for (size_t index = 0; index < m_tabs.size(); ++index)
        {
            nodes.push_back({Id(), m_keys.KeyAt(index)});
        }
    }
    return SliceNodes(nodes, first, out, capacity, total);
}

bool TabBar::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    const size_t index = sub == 0 ? m_tabs.size() : IndexOf(sub);
    if (index >= m_tabs.size())
    {
        return Widget::Perform(sub, action, value, text);
    }
    switch (action)
    {
    case Action::Press:
    case Action::Select:
        Choose(index);
        return true;
    case Action::Reveal:
        Reveal(TabRectangle(index));
        return true;
    default:
        return false;
    }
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
            FontSetOf(TextStyle(TypeRole::Body)).LineHeight() + 2 * PaddingY + UnderlineHeight};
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
    Notify(SemanticEvent::Selection);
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
    const Text::Style style = TextStyle(TypeRole::Body);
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
        m_cache.Lay(m_tabs[index], style)
            .Draw(canvas, {Saturate(int64_t{left} + PaddingX), PaddingY},
                  index == selected || index == hover ? theme.text : theme.muted);
    }
}

} // namespace FeatherOS::UI
