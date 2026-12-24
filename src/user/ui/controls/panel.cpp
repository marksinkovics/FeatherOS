#include "panel.h"

#include "../fonts.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

Graphics::Color FillColor(const Theme& theme, Panel::Fill fill)
{
    switch (fill)
    {
    case Panel::Fill::Surface:
        return theme.surface;
    case Panel::Fill::Raised:
        return theme.raised;
    case Panel::Fill::Sunken:
        return theme.sunken;
    case Panel::Fill::Bar:
        return theme.bar;
    case Panel::Fill::None:
        break;
    }
    return 0;
}

} // namespace

Panel::Panel(Direction direction, Fill fill) : Box(direction), m_fill(fill)
{
    SetRole(Role::Group);
}

void Panel::SetFixedWidth(int32_t design)
{
    m_width = design;
    InvalidateLayout();
}

void Panel::SetFixedHeight(int32_t design)
{
    m_height = design;
    InvalidateLayout();
}

void Panel::SetEdge(Edge edge)
{
    m_edge = edge;
    Invalidate();
}

void Panel::SetCard(bool card)
{
    m_card = card;
    Invalidate();
}

Size Panel::Measure(int32_t available_width)
{
    int32_t width = m_width > 0 ? Px(m_width) : -1;
    if (width >= 0 && available_width != Unbounded)
    {
        width = std::min(width, available_width);
    }
    Size size = Box::Measure(width >= 0 ? width : available_width);
    if (width >= 0)
    {
        size.width = width;
    }
    if (m_height > 0)
    {
        size.height = Px(m_height);
    }
    return size;
}

void Panel::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Theme& theme = context.theme;
    const Rectangle bounds = Bounds();
    const int32_t width = bounds.width;
    const int32_t height = bounds.height;
    if (m_card)
    {
        const int32_t border = BorderWidth(theme);
        canvas.FillRoundedRectangle({0, 0, width, height}, Px(RadiusMedium), theme.line);
        canvas.FillRoundedRectangle(
            {border, border, std::max(0, width - 2 * border), std::max(0, height - 2 * border)},
            std::max(0, Px(RadiusMedium) - border), theme.raised);
        return;
    }
    if (m_fill != Fill::None)
    {
        canvas.FillRectangle({0, 0, width, height}, FillColor(theme, m_fill));
    }
    const int32_t edge = BorderWidth(theme);
    switch (m_edge)
    {
    case Edge::Left:
        canvas.FillRectangle({0, 0, edge, height}, theme.line);
        break;
    case Edge::Right:
        canvas.FillRectangle({width - edge, 0, edge, height}, theme.line);
        break;
    case Edge::Top:
        canvas.FillRectangle({0, 0, width, edge}, theme.line);
        break;
    case Edge::Bottom:
        canvas.FillRectangle({0, height - edge, width, edge}, theme.line);
        break;
    case Edge::None:
        break;
    }
}

Size Overlay::Measure(int32_t available_width)
{
    return ChildCount() > 0 && ChildAt(0)->Visible() ? ChildAt(0)->Measure(available_width)
                                                     : Size{0, 0};
}

void Overlay::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const Rectangle own = Bounds();
    const int32_t margin = Px(Margin);
    for (size_t index = 0; index < ChildCount(); ++index)
    {
        Widget* child = ChildAt(index);
        if (!child->Visible())
        {
            continue;
        }
        if (index == 0)
        {
            child->Arrange({0, 0, own.width, own.height});
            continue;
        }
        const Size size = child->Measure(std::max(0, own.width - 2 * margin));
        const int32_t width = std::min(size.width, std::max(0, own.width - 2 * margin));
        const int32_t height = std::min(size.height, std::max(0, own.height - 2 * margin));
        child->Arrange({std::max(margin, own.width - margin - width), margin, width, height});
    }
}

bool Overlay::StateAffectsPaint() const
{
    return false;
}

DashedChip::DashedChip(std::string_view text) : m_text(text)
{
    SetRole(Role::Label);
    SetLabel(m_text);
}

Size DashedChip::Measure(int32_t available_width)
{
    const Text::Style style = TextStyle(TypeRole::Body);
    const int32_t width = m_cache.Width(m_text, style) + 2 * Px(PaddingX);
    return {available_width == Unbounded ? width : std::min(width, available_width),
            FontSetOf(style).LineHeight() + 2 * Px(PaddingY)};
}

void DashedChip::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle bounds = Bounds();
    const Graphics::Color color = context.theme.muted;
    const int32_t dash = Px(4);
    const int32_t gap = Px(3);
    for (int32_t x = 0; x < bounds.width; x += dash + gap)
    {
        const int32_t length = std::min(dash, bounds.width - x);
        canvas.DrawHorizontalLine(x, 0, length, color);
        canvas.DrawHorizontalLine(x, bounds.height - 1, length, color);
    }
    for (int32_t y = 0; y < bounds.height; y += dash + gap)
    {
        const int32_t length = std::min(dash, bounds.height - y);
        canvas.DrawVerticalLine(0, y, length, color);
        canvas.DrawVerticalLine(bounds.width - 1, y, length, color);
    }
    canvas.DrawLayout(m_cache.Line(m_text, TextStyle(TypeRole::Body),
                                   std::max(0, bounds.width - 2 * Px(PaddingX))),
                      {Px(PaddingX), Px(PaddingY), std::max(0, bounds.width - 2 * Px(PaddingX)),
                       std::max(0, bounds.height - 2 * Px(PaddingY))},
                      color);
}

bool DashedChip::StateAffectsPaint() const
{
    return false;
}

} // namespace FeatherOS::UI
