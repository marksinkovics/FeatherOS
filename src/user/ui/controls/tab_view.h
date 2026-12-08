#ifndef FEATHEROS_USER_UI_CONTROLS_TAB_VIEW_H
#define FEATHEROS_USER_UI_CONTROLS_TAB_VIEW_H

#include "../widget.h"
#include "tabs.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// A TabBar and one page per tab. Only the selected page is visible, so only it is laid out, in
// the focus order and in the semantic tree; the bar comes first in both. Each page sits in a
// TabPanel node named after its tab and fills the area beside the bar, which is as wide (Left,
// Right) or as tall (Top, Bottom) as it needs, with no gap. The view measures as the largest page
// plus the bar, so a change of page never resizes it. The first tab added is selected.
class TabView : public Widget
{
public:
    TabView();

    // Adds a tab with its page; returns its index.
    size_t AddTab(std::string_view text, std::unique_ptr<Widget> page);
    size_t TabCount() const;
    // The page of a tab, null past the last.
    Widget* PageAt(size_t index) const;
    TabBar& Bar() const;

    size_t Selected() const;
    // Shows that page. An index past the last is ignored. Never calls the callback.
    void SetSelected(size_t index);
    TabPosition Position() const;
    void SetPosition(TabPosition position);
    // Called with the index after a click or a key changed the selection.
    void SetOnChanged(std::function<void(size_t)> callback);

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    bool StateAffectsPaint() const override;

private:
    void ShowSelected();

    TabBar* m_bar;
    std::vector<Widget*> m_panels;
    std::function<void(size_t)> m_on_changed;
};

} // namespace FeatherOS::UI

#endif
