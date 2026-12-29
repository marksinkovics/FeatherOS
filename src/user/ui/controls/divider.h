#ifndef FEATHEROS_USER_UI_CONTROLS_DIVIDER_H
#define FEATHEROS_USER_UI_CONTROLS_DIVIDER_H

#include "../widget.h"

#include <stdint.h>

#include <functional>

namespace FeatherOS::UI
{

// A thin bar between two panes. A drag reports how far the pointer moved since the press, in
// window pixels: up for a horizontal bar (a bottom pane that grows upward), right for a vertical
// bar (a left pane that grows rightward).
class Divider : public Widget
{
public:
    enum class Orientation : uint8_t
    {
        Horizontal,
        Vertical,
    };

    static constexpr int32_t Thickness = 5;

    Divider(Orientation orientation, std::function<void(int32_t)> on_drag);

    // Called when a drag starts, so the owner can take the size it is resizing from.
    void SetOnPress(std::function<void()> on_press);
    void SetOnRelease(std::function<void()> on_release);
    void SetOnDoubleClick(std::function<void()> on_double_click);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;

private:
    int32_t WindowCoordinate(const PointerEvent& event) const;
    int32_t Moved(const PointerEvent& event) const;

    Orientation m_orientation;
    std::function<void(int32_t)> m_on_drag;
    std::function<void()> m_on_press;
    std::function<void()> m_on_release;
    std::function<void()> m_on_double_click;
    bool m_dragging = false;
    int32_t m_press = 0;
};

} // namespace FeatherOS::UI

#endif
