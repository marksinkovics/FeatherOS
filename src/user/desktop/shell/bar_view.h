#ifndef FEATHEROS_USER_DESKTOP_SHELL_BAR_VIEW_H
#define FEATHEROS_USER_DESKTOP_SHELL_BAR_VIEW_H

#include "user/desktop/shell/bar_model.h"
#include "user/desktop/shell/bar_tracking.h"
#include "user/desktop/wire/messages.h"
#include "user/text/foreign.h"
#include "user/ui/geometry.h"
#include "user/ui/widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

constexpr int32_t BarHeight = 28;

class BarTile;

// The menu bar's picture (M42 1.7, A2a): the bar's background and bottom line, and one child per
// shown item of the model for the pointer's hover. Text of others is laid out as `Foreign` (I15).
class BarView final : public UI::Widget
{
public:
    struct Callbacks
    {
        // Any press on the bar, after the item's own handling.
        std::function<void()> press;
        // A press on an item that opens a menu, and the pointer reaching one.
        std::function<void(size_t item)> open;
        // A right press on an item.
        std::function<void(size_t item)> secondary;
        std::function<void(size_t item)> hover;
        // Keys while the bar has the keyboard (BarMode::Focused): Left and Right, Down, Enter and
        // Space, Escape.
        std::function<void(int delta)> move;
        std::function<void()> enter;
        std::function<void()> leave;
        // Customize mode: the × of a status item or Delete on the focused one, and a status item
        // dropped with the pointer at `x` of the bar.
        std::function<void(size_t item)> remove;
        std::function<void(size_t item, int32_t x)> drop;
    };

    BarView(const BarModel& model, Callbacks callbacks);
    ~BarView() override;

    // The layer of the bar: the top edge across, 28 design pixels high and exclusive.
    static Wire::SetLayer Placement(int32_t scale = 1000);
    // The text widths the model is arranged with: the bar's type at the interface scale.
    static int32_t Measure(const Text::Foreign& text, bool tabular);
    static BarMeasure MeasureAt(int32_t scale);

    // After BarModel::Arrange. The children are kept while the shown items, their places and
    // texts are unchanged, so the pointer's hover survives; false if nothing drawn changed.
    bool Rebuild();

    // The item that is open (accent) or has the keyboard (raised, ringed).
    void SetTracking(BarMode mode, size_t item);
    // Customize mode: the status items wear the outline and the ×, and no item opens a menu.
    void SetEditing(bool editing);
    bool Editing() const;
    // The widget of a shown item, null for another; the menu is placed under it.
    UI::Widget* TileOf(size_t item) const;

    void Arrange(const UI::Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool OnPointer(const UI::PointerEvent& event) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    bool OnKey(const UI::KeyEvent& event) override;
    void OnFocus(bool focused) override;

private:
    friend class BarTile;

    const BarModel& m_model;
    Callbacks m_callbacks;
    bool m_editing = false;
    BarMode m_mode = BarMode::Idle;
    size_t m_tracked = NoBarItem;
    std::vector<BarTile*> m_tiles;
    std::string m_built;
    std::string m_drawn;
};

} // namespace FeatherOS::Desktop::Shell

#endif
