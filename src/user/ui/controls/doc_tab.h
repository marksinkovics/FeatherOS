#ifndef FEATHEROS_USER_UI_CONTROLS_DOC_TAB_H
#define FEATHEROS_USER_UI_CONTROLS_DOC_TAB_H

#include "../text_cache.h"
#include "../widget.h"

#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// One tab of a document strip: the name, and at its right a close x (a dot in `accent` while the
// document has unsaved changes and the pointer is away). The selected tab is `sunken` with a 2 px
// `accent` bar on top, so it joins the editor below it. A press on the x closes; anywhere else
// selects.
class DocTab : public Widget
{
public:
    static constexpr int32_t Height = 34;
    static constexpr int32_t PaddingX = 12;
    static constexpr int32_t Gap = 8;
    static constexpr int32_t CloseSize = 14;
    static constexpr int32_t BarHeight = 2;

    // `label` is what readers and tests see; `name` is what is drawn.
    DocTab(std::string_view name, std::string_view label, bool dirty, bool selected);

    void SetOnSelect(std::function<void()> callback);
    void SetOnClose(std::function<void()> callback);
    Rectangle CloseRectangle() const;

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    bool CloseShown() const;

    std::string m_name;
    bool m_dirty;
    bool m_selected;
    bool m_down_on_close = false;
    bool m_down = false;
    mutable TextCache m_cache;
    std::function<void()> m_on_select;
    std::function<void()> m_on_close;
};

} // namespace FeatherOS::UI

#endif
