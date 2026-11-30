#include "tooltip.h"

#include "fonts.h"

#include <algorithm>

namespace FeatherOS::UI
{

TooltipView::TooltipView(std::string_view text) : m_text(text)
{
    SetRole(Role::Tooltip);
    SetLabel(m_text);
}

const std::string& TooltipView::Text() const
{
    return m_text;
}

Size TooltipView::Measure(int32_t)
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    return {Saturate(int64_t{font.MeasureText(m_text.c_str())} + 2 * PaddingX),
            Saturate(int64_t{font.LineHeight()} + 2 * PaddingY)};
}

void TooltipView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle bounds = Bounds();
    const Graphics::Font& font = FontOf(TypeRole::Body);
    canvas.FillRoundedRectangle({0, 0, bounds.width, bounds.height}, RadiusSmall,
                                context.theme.text);
    canvas.DrawTextEllipsis(
        font, {PaddingX, PaddingY, std::max(0, bounds.width - 2 * PaddingX), font.LineHeight()},
        m_text.c_str(), context.theme.surface);
}

Rectangle TooltipView::HitBounds() const
{
    return {0, 0, 0, 0};
}

} // namespace FeatherOS::UI
