#ifndef FEATHEROS_USER_UI_CONTROLS_BAR_H
#define FEATHEROS_USER_UI_CONTROLS_BAR_H

#include "../widget.h"

#include <stdint.h>

#include <memory>

namespace FeatherOS::UI
{

// A horizontal bar on the theme's `surface` with a hairline on one edge: a leading slot packed
// from the left, a middle child that takes the width the slots leave, and a trailing slot packed
// from the right. Children sit centred on the bar's height. The bar is as tall as the control
// height or its tallest child, plus padding, at the display scale.
//
// A hidden child (SetVisible, or SetChildVisible) takes no space, is not painted and is out of
// the focus order and the semantic tree; a slot with no visible child takes none either, with
// the gap beside it. Focus runs leading, middle, trailing, whatever the order of the Add calls.
// Leading and trailing slots keep their natural width and are cut when the bar is narrower; the
// middle child shrinks to nothing first. A reader sees a Group named by the label (the roles have
// no toolbar).
class ControlBar : public Widget
{
public:
    enum class Edge : uint8_t
    {
        Top,
        Bottom,
    };

    static constexpr int32_t Padding = 6;
    static constexpr int32_t Gap = 6;
    // How far a slot reaches past its first and last child.
    static constexpr int32_t RingRoom = 4;

    Widget& AddLeading(std::unique_ptr<Widget> child);
    // Replaces the middle child; it grows to the width that is left.
    Widget& SetMiddle(std::unique_ptr<Widget> child);
    Widget& AddTrailing(std::unique_ptr<Widget> child);
    Widget* Middle() const;
    // False when `child` is in none of the slots.
    bool SetChildVisible(Widget& child, bool visible);

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

protected:
    ControlBar(Edge line, const char* label);

private:
    Widget& Place(Widget& slot, std::unique_ptr<Widget> child);

    Edge m_line;
    Widget* m_leading;
    Widget* m_middle;
    Widget* m_trailing;
};

} // namespace FeatherOS::UI

#endif
