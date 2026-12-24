#ifndef FEATHEROS_USER_UI_CONTROLS_ACTIVITY_BUTTON_H
#define FEATHEROS_USER_UI_CONTROLS_ACTIVITY_BUTTON_H

#include "../glyph_ids.h"
#include "../widget.h"

#include <stdint.h>

#include <functional>
#include <string_view>

namespace FeatherOS::UI
{

// One button of a vertical activity bar: a square with a glyph. The selected one is `raised` with
// a 3 px `accent` bar on its left edge. A planned one is dimmed, takes no focus and does nothing
// when pressed, but still shows its tooltip.
class ActivityButton : public Widget
{
public:
    static constexpr int32_t Extent = 44;
    static constexpr int32_t GlyphSize = 22;
    static constexpr int32_t BarWidth = 3;

    ActivityButton(GlyphId glyph, std::string_view label);

    bool Selected() const;
    void SetSelected(bool selected);
    bool Planned() const;
    void SetPlanned(bool planned);
    void SetOnActivated(std::function<void()> callback);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    void Activate();

    GlyphId m_glyph;
    bool m_selected = false;
    bool m_planned = false;
    bool m_down = false;
    std::function<void()> m_on_activated;
};

} // namespace FeatherOS::UI

#endif
