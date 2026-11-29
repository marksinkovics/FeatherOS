#ifndef FEATHEROS_USER_UI_WIDGET_H
#define FEATHEROS_USER_UI_WIDGET_H

#include "../graphics/canvas.h"
#include "event.h"
#include "geometry.h"
#include "pointer_ids.h"
#include "tokens.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::UI
{

class Root;
class Window;

struct PaintContext
{
    const Theme& theme;
    uint64_t now_ms;
};

enum class Align : uint8_t
{
    Start,
    Center,
    End,
    Fill,
};

// What a widget asks of the layout that holds it; layouts read it, nothing else does.
struct LayoutParams
{
    // Share of the space left over along a Box's main axis, as a weight; 0 takes none.
    int32_t stretch = 0;
    // Position across a Box's main axis.
    Align align = Align::Fill;
    // A Grid child that takes a row of its own, across every column.
    bool span = false;
};

// A node of one surface's retained tree. The parent owns its children. Bounds are in the parent's
// coordinates, never negative in size. Measure must depend on nothing but the widget's own state
// and the width.
//
// A handler may remove any widget, its own included: a removed widget gets no further event or
// timer and is destroyed after the outermost dispatch that removed it, never during it.
class Widget
{
public:
    Widget();
    virtual ~Widget();
    Widget(const Widget&) = delete;
    Widget& operator=(const Widget&) = delete;
    Widget(Widget&&) = delete;
    Widget& operator=(Widget&&) = delete;

    // `child` must not be null nor an ancestor of this widget. Returns the child.
    Widget& Add(std::unique_ptr<Widget> child);
    // Null when `child` is not a child of this widget. While the root is laying out, painting or
    // dispatching, a removed widget stays alive in the root until that pass ends and this returns
    // null.
    std::unique_ptr<Widget> Remove(Widget& child);
    Widget* Parent() const;
    size_t ChildCount() const;
    Widget* ChildAt(size_t index) const;
    Root* GetRoot() const;
    // True for `ancestor` itself and everything below it.
    bool Within(const Widget& ancestor) const;

    Rectangle Bounds() const;
    // The size the widget wants at this width, from the widget's own state and its children; -1 is
    // an unbounded width. A layout calls it at most once per child and width.
    virtual Size Measure(int32_t available_width);
    // Takes the bounds; a layout also arranges the children. A change of bounds damages the old and
    // the new area.
    virtual void Arrange(const Rectangle& bounds);
    // Draws the widget's own pixels in its own coordinates: the canvas is translated to the widget
    // and clipped to its bounds and its ancestors'. Children are painted after it, in order.
    virtual void Paint(Graphics::Canvas& canvas, const PaintContext& context);

    bool Visible() const;
    // A hidden widget and its children take no space, paint nothing and damage nothing.
    void SetVisible(bool visible);
    const LayoutParams& Layout() const;
    void SetLayout(const LayoutParams& params);

    // A disabled widget and everything below it takes no pointer event, no focus and no key.
    bool Enabled() const;
    void SetEnabled(bool enabled);
    // Visible and enabled all the way up, and in a root.
    bool Active() const;
    bool Hovered() const;
    bool Pressed() const;
    bool Focused() const;
    // True while the root's window wants reduced motion.
    bool ReduceMotion() const;

    // In the parent's coordinates, like Bounds: where a pointer finds the widget, cut by every
    // ancestor's HitBounds. A row may grow it past its picture.
    virtual Rectangle HitBounds() const;
    virtual bool Focusable() const;
    // A widget whose Focusable() changed says so; a focus it can no longer hold moves on.
    void FocusableChanged();
    // Drawn by the root around the focus when focus came by the keyboard.
    virtual bool ShowsFocusRing() const;
    virtual int32_t FocusRadius() const;
    // Whether a change of Hovered, Pressed or Focused changes the widget's own pixels, which the
    // root then repaints. A layout says no.
    virtual bool StateAffectsPaint() const;

    // True stops the event. The position of a pointer event is in this widget's coordinates.
    virtual bool OnPointer(const PointerEvent& event);
    virtual bool OnKey(const KeyEvent& event);
    virtual bool OnText(char32_t code_point);
    virtual void OnFocus(bool focused);
    // Called once per frame after Animate(), with the frame's time; true asks for another frame.
    virtual bool OnAnimate(uint64_t now_ms);
    // Asks for OnAnimate on the next frames until it returns false.
    void Animate();

    Role GetRole() const;
    void SetRole(Role role);
    const std::string& Label() const;
    void SetLabel(std::string label);
    // The first widget below this one (itself included), in tree order, with the role and label.
    Widget* Find(Role role, const std::string& label);

    // The pointer's shape over the widget; unset, the parent's.
    std::optional<PointerId> PointerShape() const;
    void SetPointerShape(PointerId shape);
    void ClearPointerShape();

    void Invalidate();
    void Invalidate(const Rectangle& area);
    void InvalidateLayout();

    // Asks every ancestor, the nearest first, to scroll so that `area`, in this widget's
    // coordinates, shows (OnReveal); each sees it in its own coordinates as the ones below left it.
    void Reveal(const Rectangle& area);
    // A scrolling widget moves its content so that `area`, in its own coordinates, is inside its
    // viewport. Nothing by default.
    virtual void OnReveal(const Rectangle& area);

private:
    friend class Root;
    friend class Window;

    struct Area
    {
        int64_t left;
        int64_t top;
        int64_t right;
        int64_t bottom;
    };

    bool ToRoot(Area area, Area* result) const;
    void DamageInParent(const Rectangle& area);

    Widget* m_parent;
    Root* m_root;
    std::vector<std::unique_ptr<Widget>> m_children;
    Rectangle m_bounds;
    LayoutParams m_layout;
    bool m_visible;
    bool m_enabled;
    bool m_hovered;
    bool m_pressed;
    bool m_focused;
    Role m_role;
    std::string m_label;
    std::optional<PointerId> m_pointer;
};

} // namespace FeatherOS::UI

#endif
