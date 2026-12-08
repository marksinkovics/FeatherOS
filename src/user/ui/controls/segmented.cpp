#include "segmented.h"

#include "../fade.h"
#include "../fonts.h"

#include <algorithm>
#include <stdint.h>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;

int32_t Clamp32(int64_t value)
{
    return Saturate(value);
}

} // namespace

SegmentedControl::SegmentedControl() : m_selected(SIZE_MAX), m_pressed(SIZE_MAX)
{
    SetRole(Role::SegmentedControl);
}

size_t SegmentedControl::AddItem(std::string_view text)
{
    m_items.emplace_back(text);
    m_keys.Add();
    Invalidate();
    InvalidateLayout();
    Notify(SemanticEvent::Children);
    return m_items.size() - 1;
}

size_t SegmentedControl::ItemCount() const
{
    return m_items.size();
}

const std::string& SegmentedControl::ItemText(size_t index) const
{
    static const std::string empty;
    return index < m_items.size() ? m_items[index] : empty;
}

size_t SegmentedControl::Selected() const
{
    return std::min(m_selected, m_items.size());
}

void SegmentedControl::SetSelected(size_t index)
{
    if (index != m_selected && (index < m_items.size() || m_selected < m_items.size()))
    {
        m_selected = index < m_items.size() ? index : SIZE_MAX;
        Invalidate();
        Notify(SemanticEvent::Selection);
    }
}

void SegmentedControl::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

uint32_t SegmentedControl::KeyAt(size_t index) const
{
    return m_keys.KeyAt(index);
}

size_t SegmentedControl::IndexOf(uint32_t key) const
{
    const size_t index = m_keys.IndexOf(key);
    return index == SIZE_MAX ? m_items.size() : index;
}

bool SegmentedControl::Describe(uint32_t sub, SemanticNode* node) const
{
    if (sub == 0)
    {
        if (!Widget::Describe(0, node))
        {
            return false;
        }
        node->set_size = static_cast<uint32_t>(m_items.size());
        if (Selected() < m_items.size())
        {
            node->value = m_items[Selected()];
        }
        return true;
    }
    const size_t index = IndexOf(sub);
    if (index >= m_items.size())
    {
        return false;
    }
    const std::vector<int64_t> edges = Edges(Bounds().width);
    const Rectangle area{Saturate(edges[index]), 0, Saturate(edges[index + 1] - edges[index]),
                         Bounds().height};
    DescribeItem(node, sub, {Id(), 0}, Role::Button, m_items[index], area,
                 Mask(Action::Press) | Mask(Action::Select));
    node->states |= index == Selected() ? Mask(State::Selected) : 0;
    node->set_size = static_cast<uint32_t>(m_items.size());
    node->set_index = static_cast<uint32_t>(index + 1);
    return true;
}

size_t SegmentedControl::SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                          size_t* total) const
{
    std::vector<NodeId> nodes;
    if (sub == 0)
    {
        for (size_t index = 0; index < m_items.size(); ++index)
        {
            nodes.push_back({Id(), m_keys.KeyAt(index)});
        }
    }
    return SliceNodes(nodes, first, out, capacity, total);
}

bool SegmentedControl::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    const size_t index = sub == 0 ? m_items.size() : IndexOf(sub);
    if (index >= m_items.size())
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
        Reveal({0, 0, Bounds().width, Bounds().height});
        return true;
    default:
        return false;
    }
}

std::vector<int64_t> SegmentedControl::Edges(int32_t width) const
{
    const Text::Style style = TextStyle(TypeRole::Body);
    const int64_t count = static_cast<int64_t>(m_items.size());
    std::vector<int64_t> natural;
    const int32_t one = Px(1);
    int64_t total = count == 0 ? 0 : one;
    for (const std::string& item : m_items)
    {
        natural.push_back(one + m_cache.Width(item, style) + 2 * Px(PaddingX));
        total += natural.back();
    }
    const int64_t extra = std::max<int64_t>(0, static_cast<int64_t>(width) - total);
    std::vector<int64_t> edges{0};
    for (int64_t index = 0; index < count; ++index)
    {
        const int64_t share = extra * (index + 1) / count - extra * index / count;
        edges.push_back(edges.back() + natural[static_cast<size_t>(index)] + share +
                        (index == count - 1 ? one : 0));
    }
    return edges;
}

size_t SegmentedControl::ItemAt(int32_t x) const
{
    const std::vector<int64_t> edges = Edges(Bounds().width);
    for (size_t index = 0; index + 1 < edges.size(); ++index)
    {
        if (x >= edges[index] && x < edges[index + 1])
        {
            return index;
        }
    }
    return m_items.size();
}

Size SegmentedControl::Measure(int32_t available_width)
{
    const std::vector<int64_t> edges = Edges(0);
    const int32_t wanted = Clamp32(m_items.empty() ? int64_t{2} * Px(1) : edges.back());
    return {available_width == Unbounded ? wanted : std::min(wanted, available_width),
            FontSetOf(TextStyle(TypeRole::Body)).LineHeight() + 2 * Px(PaddingY) + 2 * Px(1)};
}

bool SegmentedControl::Focusable() const
{
    return !m_items.empty();
}

bool SegmentedControl::ShowsFocusRing() const
{
    return true;
}

int32_t SegmentedControl::FocusRadius() const
{
    return Px(RadiusSmall);
}

// A press or a hover changes nothing in the picture; the root draws the ring.
bool SegmentedControl::StateAffectsPaint() const
{
    return false;
}

void SegmentedControl::Choose(size_t index)
{
    if (index >= m_items.size() || index == m_selected)
    {
        return;
    }
    m_selected = index;
    Invalidate();
    Notify(SemanticEvent::Selection);
    if (m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(index);
    }
}

bool SegmentedControl::OnPointer(const PointerEvent& event)
{
    if (event.button != Button::Left)
    {
        return false;
    }
    switch (event.kind)
    {
    case PointerKind::Press:
        m_pressed = ItemAt(event.position.x);
        return true;
    case PointerKind::Release:
    {
        const size_t pressed = m_pressed;
        m_pressed = SIZE_MAX;
        if (pressed >= m_items.size())
        {
            return false;
        }
        const Rectangle bounds = Bounds();
        if (event.position.y >= 0 && event.position.y < bounds.height &&
            ItemAt(event.position.x) == pressed)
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

bool SegmentedControl::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (m_items.empty() || (event.modifiers & blockers) != 0)
    {
        return false;
    }
    const size_t count = m_items.size();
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
    default:
        return false;
    }
    if (event.action != KeyAction::Release)
    {
        Choose(target);
    }
    return true;
}

void SegmentedControl::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintControl(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintControl(scratch, context.theme); });
}

void SegmentedControl::PaintControl(Graphics::Canvas& canvas, const Theme& theme)
{
    const Rectangle bounds = Bounds();
    const Text::Style style = TextStyle(TypeRole::Body);
    const int32_t border = BorderWidth(theme);
    const int32_t radius = Px(RadiusSmall);
    const Rectangle box{0, 0, bounds.width, bounds.height};
    canvas.FillRoundedRectangle(box, radius, theme.sunken);
    const std::vector<int64_t> edges = Edges(bounds.width);
    const size_t selected = Selected();
    if (selected < m_items.size() && canvas.Save())
    {
        canvas.ClipTo({Clamp32(edges[selected]), 0, Clamp32(edges[selected + 1] - edges[selected]),
                       bounds.height});
        canvas.FillRoundedRectangle({border, border, std::max(0, bounds.width - 2 * border),
                                     std::max(0, bounds.height - 2 * border)},
                                    std::max(0, radius - border), theme.accent);
        canvas.Restore();
    }
    const int32_t line = FontSetOf(style).LineHeight();
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        const int64_t left = edges[index] + Px(1) + Px(PaddingX);
        const int64_t right =
            edges[index + 1] - (index + 1 == m_items.size() ? Px(1) : 0) - Px(PaddingX);
        const int32_t width = Clamp32(std::max<int64_t>(0, right - left));
        canvas.DrawLayout(m_cache.Line(m_items[index], style, width),
                          {Clamp32(left), (bounds.height - line) / 2, width, line},
                          index == selected ? theme.on_accent : theme.text);
    }
    for (size_t index = 1; index < m_items.size(); ++index)
    {
        canvas.FillRectangle(
            {Clamp32(edges[index]), border, border, std::max(0, bounds.height - 2 * border)},
            theme.line);
    }
    canvas.StrokeRoundedRectangle(box, radius, border, theme.line);
}

} // namespace FeatherOS::UI
