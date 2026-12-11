#ifndef FEATHEROS_USER_UI_CONTROLS_SPARKLINE_H
#define FEATHEROS_USER_UI_CONTROLS_SPARKLINE_H

#include "../widget.h"
#include "label.h"

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace FeatherOS::UI
{

// A history graph (design M44 1.7; the prototype's `spark`): the last 40 values, oldest first, as
// a 2 px line in the tone's colour with a fill below it at 20% of that colour. The newest point
// is at the right edge; fewer than 40 points leave the left part empty, so a graph grows from the
// right. Values sit between 0 at the bottom and the scale at the top: a fixed maximum, or the
// largest point but never less than a floor. The geometry is integer: point i of n is at column
// (40 - n + i) * (width - 1) / 39, the columns between are interpolated and rounded, and every
// pixel column is one rectangle of line and one of fill. It takes no input and no focus; a reader
// sees an image with the label the owner set.
class Sparkline : public Widget
{
public:
    static constexpr size_t MaximumPoints = 40;
    static constexpr int32_t DefaultWidth = 200;
    static constexpr int32_t DefaultHeight = 48;
    static constexpr int32_t LineWidth = 2;
    static constexpr uint32_t FillAlpha = 51;

    explicit Sparkline(Tone tone = Tone::Accent);

    // Keeps the last MaximumPoints of the values.
    void SetPoints(const uint64_t* values, size_t count);
    size_t Count() const;
    uint64_t At(size_t index) const;

    // The top of the graph is exactly `maximum` (0: a flat graph at the bottom).
    void SetMaximum(uint64_t maximum);
    // The top of the graph is the largest point, or `floor` if that is more.
    void SetAutoMaximum(uint64_t floor);
    // What the top is now.
    uint64_t Ceiling() const;

    Tone GetTone() const;
    void SetTone(Tone tone);

    // The first row of the line at pixel column `x` of a graph `width` by `height` with a line
    // `line` rows thick, or -1 left of the oldest point and outside the graph.
    static int32_t LineTop(const uint64_t* values, size_t count, uint64_t scale, int32_t width,
                           int32_t height, int32_t line, int32_t x);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

private:
    std::vector<uint64_t> m_points;
    uint64_t m_maximum;
    bool m_automatic;
    Tone m_tone;
};

} // namespace FeatherOS::UI

#endif
