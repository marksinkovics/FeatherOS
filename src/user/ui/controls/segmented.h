#ifndef FEATHEROS_USER_UI_CONTROLS_SEGMENTED_H
#define FEATHEROS_USER_UI_CONTROLS_SEGMENTED_H

#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// Items side by side in one rounded box (design 1.6): a 1 px `line` border, `sunken`, items padded
// 4 10 with a 1 px `line` between them, the selected one in `accent` with `on_accent` text. A
// width beyond the natural one is shared among the items.
//
// One Tab stop: arrow keys move the selection (and wrap), a click selects the item under both its
// press and its release. The callback runs last and may remove the control.
class SegmentedControl : public Widget
{
public:
    static constexpr int32_t PaddingX = 10;
    static constexpr int32_t PaddingY = 4;

    SegmentedControl();

    size_t AddItem(std::string_view text);
    size_t ItemCount() const;
    const std::string& ItemText(size_t index) const;
    // The count when nothing is selected. An index past the last clears the selection. Never
    // calls the callback.
    size_t Selected() const;
    void SetSelected(size_t index);
    // Called with the index after a click or a key changed the selection.
    void SetOnChanged(std::function<void(size_t)> callback);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    int32_t FocusRadius() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;

private:
    // The x where each item begins (its divider included), then the end: ItemCount() + 1 values.
    std::vector<int64_t> Edges(int32_t width) const;
    size_t ItemAt(int32_t x) const;
    void PaintControl(Graphics::Canvas& canvas, const Theme& theme);
    void Choose(size_t index);

    std::vector<std::string> m_items;
    size_t m_selected;
    size_t m_pressed;
    std::function<void(size_t)> m_on_changed;
};

} // namespace FeatherOS::UI

#endif
