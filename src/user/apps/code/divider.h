#ifndef FEATHEROS_USER_APPS_CODE_DIVIDER_H
#define FEATHEROS_USER_APPS_CODE_DIVIDER_H

#include "user/ui/widget.h"

#include <stdint.h>

#include <functional>

namespace FeatherOS::CodeApp
{

// A thin horizontal bar between the editor and the bottom panel. A drag reports how far the
// pointer moved up since the press, in window pixels.
class PanelDivider : public UI::Widget
{
public:
    static constexpr int32_t Height = 5;

    explicit PanelDivider(std::function<void(int32_t)> on_drag);

    // Called when a drag starts, so the owner can take the height it is resizing from.
    void SetOnPress(std::function<void()> on_press);

    UI::Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const UI::PointerEvent& event) override;

private:
    int32_t WindowY(const UI::PointerEvent& event) const;

    std::function<void(int32_t)> m_on_drag;
    std::function<void()> m_on_press;
    bool m_dragging = false;
    int32_t m_press_y = 0;
};

} // namespace FeatherOS::CodeApp

#endif
