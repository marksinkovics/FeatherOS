#ifndef FEATHEROS_USER_UI_CONTROLS_SLIDER_H
#define FEATHEROS_USER_UI_CONTROLS_SLIDER_H

#include "../widget.h"

#include <stdint.h>

#include <functional>

namespace FeatherOS::UI
{

// A value in a range, in steps (design 1.6): 16 high, a 4 px track in `accent` up to the thumb and
// `line` after it, a 14 px thumb in `text` with a 2 px `accent` border. A press on the thumb drags
// it by where it was taken; a press on the track puts the thumb there; both clamp at the ends.
// Left, Down, Right and Up move one step, Page Up and Down ten, Home and End to the ends. The value
// is always the minimum plus a whole number of steps, or the maximum.
//
// The thumb travels the width less its own; the arithmetic is 64-bit, so any int32 range is exact.
// The callback runs last and may remove the slider; SetValue never calls it.
class Slider : public Widget
{
public:
    static constexpr int32_t Height = 16;
    static constexpr int32_t TrackHeight = 4;
    static constexpr int32_t ThumbSize = 14;
    static constexpr int32_t DefaultWidth = 140;
    static constexpr int32_t PageSteps = 10;

    Slider();

    int32_t Minimum() const;
    int32_t Maximum() const;
    // A maximum below the minimum is the minimum.
    void SetRange(int32_t minimum, int32_t maximum);
    int32_t Step() const;
    // At least 1.
    void SetStep(int32_t step);
    int32_t Value() const;
    void SetValue(int32_t value);
    void SetOnChanged(std::function<void(int32_t)> callback);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    int32_t FocusRadius() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    int32_t Snap(int64_t value) const;
    int32_t ThumbLeft() const;
    int32_t ValueAt(int64_t left) const;
    int32_t Moved(int64_t steps) const;
    void SetByUser(int32_t value);
    void PaintSlider(Graphics::Canvas& canvas, const Theme& theme);

    int32_t m_minimum;
    int32_t m_maximum;
    int32_t m_step;
    int32_t m_value;
    bool m_dragging;
    int32_t m_grab;
    std::function<void(int32_t)> m_on_changed;
};

} // namespace FeatherOS::UI

#endif
