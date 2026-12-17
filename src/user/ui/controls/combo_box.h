#ifndef FEATHEROS_USER_UI_CONTROLS_COMBO_BOX_H
#define FEATHEROS_USER_UI_CONTROLS_COMBO_BOX_H

#include "../text_cache.h"
#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class Window;

// A drop-down list: the selected label and a chevron in a `raised` box with a 1 px border, 26 px
// high. A left press and release inside it, or Space, Enter and Down, open the window's menu under
// it (Window::OpenMenu), at least as wide as the box, the selected item checked and active. The
// menu's arrows, Enter and Escape and the pointer choose and close; the callback runs after the
// menu closed. Its role is Button with HasPopup, and Expanded while its menu is open.
//
// One Tab stop. An item chosen again changes nothing. The callback may remove the control; a menu
// open for a removed control does nothing when a row is chosen.
class ComboBox : public Widget
{
public:
    static constexpr int32_t PaddingX = 10;
    static constexpr int32_t ChevronGap = 8;
    static constexpr int32_t ChevronSize = 8;

    explicit ComboBox(Window& window);

    size_t AddItem(std::string_view text);
    size_t ItemCount() const;
    const std::string& ItemText(size_t index) const;
    // The count when nothing is selected. An index past the last clears the selection. Never
    // calls the callback.
    size_t Selected() const;
    void SetSelected(size_t index);
    // The least width, in design pixels, whatever the items; 0 for none.
    void SetMinimumWidth(int32_t width);

    // Called with the index after the user chose another item.
    void SetOnChanged(std::function<void(size_t)> callback);
    // False when the control is disabled, empty or detached, or the host cannot make a popup.
    bool Open();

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
    bool Expanded() const;
    void PaintControl(Graphics::Canvas& canvas, const Theme& theme);
    void Choose(size_t index);

    Window& m_window;
    mutable TextCache m_cache;
    std::vector<std::string> m_items;
    size_t m_selected;
    int32_t m_minimum_width;
    bool m_pressed;
    std::function<void(size_t)> m_on_changed;
    std::shared_ptr<bool> m_alive;
};

} // namespace FeatherOS::UI

#endif
