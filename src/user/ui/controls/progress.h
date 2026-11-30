#ifndef FEATHEROS_USER_UI_CONTROLS_PROGRESS_H
#define FEATHEROS_USER_UI_CONTROLS_PROGRESS_H

#include "../widget.h"

#include <stdint.h>

namespace FeatherOS::UI
{

// A 6 px bar in `line` with an `accent` fill (design 1.6), the fill in thousandths of the width.
// Indeterminate, a block 32% wide runs from -32% to +102.4% of the width in 1.3 s, linear, and
// repeats; it asks for frames only while the bar is painted, and under reduced motion it stands
// at 34% to 66%. It takes no input and no focus.
class ProgressBar : public Widget
{
public:
    static constexpr int32_t Height = 6;
    static constexpr int32_t DefaultWidth = 140;
    static constexpr int32_t Full = 1000;
    static constexpr uint32_t LoopMs = 1300;

    ProgressBar();

    int32_t Value() const;
    // In thousandths, cut to 0 to 1000.
    void SetValue(int32_t milli);
    bool Indeterminate() const;
    void SetIndeterminate(bool indeterminate);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;
    bool OnAnimate(uint64_t now_ms) override;
    bool Describe(uint32_t sub, SemanticNode* node) const override;

private:
    bool ShownOnScreen() const;
    void PaintBar(Graphics::Canvas& canvas, const Theme& theme, uint64_t now_ms);

    int32_t m_value;
    bool m_indeterminate;
};

} // namespace FeatherOS::UI

#endif
