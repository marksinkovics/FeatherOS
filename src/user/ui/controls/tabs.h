#ifndef FEATHEROS_USER_UI_CONTROLS_TABS_H
#define FEATHEROS_USER_UI_CONTROLS_TABS_H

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

// The side of the pages a TabBar sits on: a row above (Top) or below them, or a column left or
// right of them.
enum class TabPosition : uint8_t
{
    Top,
    Bottom,
    Left,
    Right,
};

// A row of tabs over a 1 px `line` (design 1.6): padded 7 10, 2 px apart, `muted` text, `text` when
// hovered or selected, and under the selected one a 2 px `accent` underline that covers the line.
// The first tab added is selected. The bar is as tall as a line of text plus 16 and as wide as its
// tabs; wider, the line goes on across it, narrower, the tabs are cut (put it in a horizontal
// ScrollView, which a keyboard selection reveals).
//
// One Tab stop: arrow keys move the selection and wrap, Home and End go to the first and the last;
// the focus ring surrounds the bar.
//
// Bottom mirrors the row: the `line` above the tabs and the accent mark on its top side. Left and
// Right stack the tabs, each as wide as the widest with its text at the left, 2 px apart, beside
// a 1 px `line` on the pages' side and a 2 px `accent` bar over it; the bar is as wide as the
// widest tab plus 22 and as tall as its tabs. Up and Down move the selection instead of Left and
// Right (Top and Bottom take Up and Down too). A click selects the tab under both its press and its
// release. The callback runs last and may remove the bar.
class TabBar : public Widget
{
public:
    static constexpr int32_t PaddingX = 10;
    static constexpr int32_t PaddingY = 7;
    static constexpr int32_t TabGap = 2;
    static constexpr int32_t UnderlineHeight = 2;

    TabBar();

    size_t AddTab(std::string_view text);
    size_t TabCount() const;
    const std::string& TabText(size_t index) const;
    // The index of the selected tab, or the count when there is none. An index past the last is
    // ignored. Never calls the callback.
    size_t Selected() const;
    void SetSelected(size_t index);
    // Called with the index after a click or a key changed the selection.
    void SetOnChanged(std::function<void(size_t)> callback);

    TabPosition Position() const;
    void SetPosition(TabPosition position);

    // The key of the tab at `index` (0 past the last) and the index of a key (the count for none).
    uint32_t KeyAt(size_t index) const;
    size_t IndexOf(uint32_t key) const;

    // Each tab's rectangle in the bar, for the current font.
    Rectangle TabRectangle(size_t index) const;

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    int32_t FocusRadius() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                            size_t* total) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    bool Vertical() const;
    int32_t TabHeight() const;
    int32_t Along(Point point) const;
    std::vector<int64_t> Edges() const;
    size_t TabAt(int32_t x) const;
    void PaintBar(Graphics::Canvas& canvas, const Theme& theme);
    void Choose(size_t index);

    mutable TextCache m_cache;
    std::vector<std::string> m_tabs;
    ItemKeys m_keys;
    size_t m_selected;
    size_t m_pressed;
    int32_t m_pointer;
    TabPosition m_position;
    bool m_pointer_in;
    std::function<void(size_t)> m_on_changed;
};

} // namespace FeatherOS::UI

#endif
