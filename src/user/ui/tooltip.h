#ifndef FEATHEROS_USER_UI_TOOLTIP_H
#define FEATHEROS_USER_UI_TOOLTIP_H

#include "widget.h"

#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// The text of a tooltip on a `text` rounded box, in `surface` (design 1.6): padding 3 7, radius 4.
// A tooltip takes no pointer event. The window shows it after 500 ms of hover over a widget with a
// tip, only while it has the key focus.
class TooltipView : public Widget
{
public:
    static constexpr uint32_t DelayMs = 500;
    static constexpr int32_t PaddingX = 7;
    static constexpr int32_t PaddingY = 3;

    explicit TooltipView(std::string_view text);

    const std::string& Text() const;

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    Rectangle HitBounds() const override;

private:
    std::string m_text;
};

} // namespace FeatherOS::UI

#endif
