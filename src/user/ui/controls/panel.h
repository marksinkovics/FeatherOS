#ifndef FEATHEROS_USER_UI_CONTROLS_PANEL_H
#define FEATHEROS_USER_UI_CONTROLS_PANEL_H

#include "../layout.h"
#include "../text_cache.h"

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// A Box with a theme fill, an optional fixed size in design pixels, a 1 px `line` on one edge or
// a rounded border all round (a card). The fixed size wins over the content's.
class Panel : public Box
{
public:
    enum class Fill : uint8_t
    {
        None,
        Surface,
        Raised,
        Sunken,
        Bar,
    };

    enum class Edge : uint8_t
    {
        None,
        Left,
        Right,
        Top,
        Bottom,
    };

    Panel(Direction direction, Fill fill);

    // 0 is the content's own size.
    void SetFixedWidth(int32_t design);
    void SetFixedHeight(int32_t design);
    void SetEdge(Edge edge);
    void SetCard(bool card);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;

private:
    Fill m_fill;
    Edge m_edge = Edge::None;
    bool m_card = false;
    int32_t m_width = 0;
    int32_t m_height = 0;
};

// The first child fills the overlay; every other child floats at its own size in the top right
// corner, `margin` design pixels in, over it. A pointer outside a floating child reaches the base.
class Overlay : public Widget
{
public:
    static constexpr int32_t Margin = 8;

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    bool StateAffectsPaint() const override;
};

// A label with a dashed `muted` outline, for what is planned and not there yet.
class DashedChip : public Widget
{
public:
    static constexpr int32_t PaddingX = 8;
    static constexpr int32_t PaddingY = 2;

    explicit DashedChip(std::string_view text);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

private:
    std::string m_text;
    mutable TextCache m_cache;
};

} // namespace FeatherOS::UI

#endif
