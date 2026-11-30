#ifndef FEATHEROS_USER_UI_CONTROLS_SEGMENTED_H
#define FEATHEROS_USER_UI_CONTROLS_SEGMENTED_H

#include "../text_cache.h"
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
    // The key of the item at `index` (0 past the last) and the index of a key (the count for none).
    uint32_t KeyAt(size_t index) const;
    size_t IndexOf(uint32_t key) const;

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
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                            size_t* total) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    // The x where each item begins (its divider included), then the end: ItemCount() + 1 values.
    std::vector<int64_t> Edges(int32_t width) const;
    size_t ItemAt(int32_t x) const;
    void PaintControl(Graphics::Canvas& canvas, const Theme& theme);
    void Choose(size_t index);

    mutable TextCache m_cache;
    std::vector<std::string> m_items;
    ItemKeys m_keys;
    size_t m_selected;
    size_t m_pressed;
    std::function<void(size_t)> m_on_changed;
};

} // namespace FeatherOS::UI

#endif
