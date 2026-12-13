#ifndef FEATHEROS_USER_DESKTOP_SHELL_DOCK_VIEW_H
#define FEATHEROS_USER_DESKTOP_SHELL_DOCK_VIEW_H

#include "user/desktop/shell/dock_model.h"
#include "user/ui/animation.h"
#include "user/ui/drag.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/geometry.h"
#include "user/ui/menu.h"
#include "user/ui/widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// Design pixels. The shadow's part of the dock layer's buffer around the box: the margin on the
// edge side is the margin from the screen's edge, and the screen clips what is under it.
constexpr int32_t DockInsetSide = 18;
constexpr int32_t DockInsetBottom = DockMargin;
constexpr int32_t DockHoverLift = 2;
constexpr int32_t DockLift = 4;        // a tile's room above its slot, for the lift
constexpr int32_t DockRevealStrip = 4; // what a hidden dock takes the pointer on

class DockTile;

// The dock's picture (M42 1.7, A3b): paints the box the model's layout describes, with one child
// per item for the pointer and the tip, and hands what it hears to callbacks. The layer's buffer
// is the box with its insets.
class DockView final : public UI::Widget
{
public:
    struct Callbacks
    {
        std::function<void(size_t item)> click;
        // A press of the right button, `at` in the view's coordinates.
        std::function<void(size_t item, UI::Point at)> menu;
        std::function<void(int delta)> move;
        std::function<void()> enter;
        std::function<void()> keyboard_menu;
        std::function<void()> leave;
        // Customize mode: the × of a pinned item or Delete on the focused one, and a pinned item
        // dropped with the pointer at a point of the box (from its top left corner).
        std::function<void(size_t item)> remove;
        std::function<void(size_t item, UI::Point at)> drop;
        // Files were dropped on an item that takes them (DockDropAction).
        std::function<void(size_t item, const UI::DropData& data)> files;
        // A slide asked for by SlideTo has ended.
        std::function<void(bool hidden)> slid;
    };

    DockView(const DockModel& model, Callbacks callbacks);
    ~DockView() override;

    static UI::Size BufferSize(const DockLayout& layout, int32_t scale = 1000,
                               DockPosition position = DockPosition::Bottom);
    // The layer's placement: on the edge, centred along it, the box 6 px from the edge, the
    // exclusive zone size + 18.
    static Wire::SetLayer Placement(int32_t size, int32_t scale = 1000,
                                    DockPosition position = DockPosition::Bottom);
    // The box inside the buffer.
    static UI::Rectangle BoxOf(const DockLayout& layout, int32_t scale = 1000,
                               DockPosition position = DockPosition::Bottom);

    // The layer of a dock that hides by itself: it reserves nothing and takes the pointer to the
    // screen's edge, so moving into it from the edge does not leave it; hidden, only on a strip
    // there. The buffer does not move.
    static Wire::SetLayer AutoHidePlacement(Wire::SetLayer placement, UI::Size buffer, bool hidden,
                                            int32_t scale = 1000);

    // Slides the box out past the edge or back, over 180 ms; at once without `animate`.
    void SlideTo(bool hidden, bool animate = true);
    bool SlidOut() const;

    // Customize mode: pinned items wear the outline and the ×; a click launches nothing.
    void SetEditing(bool editing);
    bool Editing() const;
    // Follows the model's items and layout.
    void Rebuild();
    // An item's slot in the buffer, a zero rectangle for one that is not shown.
    UI::Rectangle ItemRect(size_t item) const;

    void Arrange(const UI::Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    bool OnKey(const UI::KeyEvent& event) override;
    void OnFocus(bool focused) override;
    bool OnAnimate(uint64_t now_ms) override;

private:
    friend class DockTile;

    // The box in the buffer, moved by the slide.
    UI::Rectangle Box() const;
    void SetSlide(int32_t progress);

    const DockModel& m_model;
    Callbacks m_callbacks;
    std::vector<DockTile*> m_tiles;
    bool m_editing = false;
    UI::Animation m_slide;
    int32_t m_progress = 0; // thousandths of the way out
    bool m_hidden = false;
    bool m_slide_pending = false;
};

// The menu of the model's rows, whose action is `choose(row)`.
UI::MenuModel MakeDockMenu(const std::vector<DockMenuItem>& rows,
                           const std::function<void(size_t row)>& choose);

} // namespace FeatherOS::Desktop::Shell

#endif
