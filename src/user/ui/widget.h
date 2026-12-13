#ifndef FEATHEROS_USER_UI_WIDGET_H
#define FEATHEROS_USER_UI_WIDGET_H

#include "../graphics/canvas.h"
#include "../text/style.h"
#include "event.h"
#include "geometry.h"
#include "pointer_ids.h"
#include "semantic.h"
#include "text_input.h"
#include "tokens.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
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
    // The root's text scale times its interface scale, in thousandths, 1000 without a root.
    int32_t TextScale() const;
    // The root's interface scale in thousandths, 1000 without a root, and a design pixel value at
    // that scale.
    int32_t Scale() const;
    // For a widget measured before it has a root (a popup's content).
    void SetDetachedScale(int32_t scale);
    int32_t Px(int32_t design) const;
    // A border's width: 1 design pixel, 2 in a high-contrast theme.
    int32_t BorderWidth(const Theme& theme) const;
    // The style of a type role at that scale.
    Text::Style TextStyle(TypeRole role) const;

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
    // Whether, as the content of a ScrollView, the widget leaves its sunken field, border and focus
    // ring to the view, which keeps them on its viewport while only the content scrolls.
    virtual bool FramedContent() const;
    // A layer's root says that its picture, focus ring included, is drawn faded to `opacity` and
    // moved by `offset` (a dialog or a toast coming and going); false draws it as it is. The owner
    // invalidates the layer while the answer changes.
    virtual bool LayerTransition(uint64_t now_ms, uint8_t* opacity, Point* offset) const;

    // True stops the event. The position of a pointer event is in this widget's coordinates.
    virtual bool OnPointer(const PointerEvent& event);
    // Drag and drop, in the widget's coordinates. DragContent is asked once a press, after it
    // moved 4 design pixels. OnDragOver returns the action it would take, 0 for none, and is
    // asked again on every motion; a widget that returned one gets OnDragLeave when the drag
    // goes elsewhere, ends, or was dropped.
    virtual std::optional<DragData> DragContent(Point position);
    virtual uint32_t OnDragOver(const DragInfo& info, Point position);
    virtual void OnDragLeave();
    virtual bool OnDrop(const DropData& data, Point position, uint32_t action);
    virtual bool OnKey(const KeyEvent& event);
    virtual bool OnText(char32_t code_point);
    // Text an input method made final, as one string; true takes it. Nothing by default.
    virtual bool OnCommit(std::string_view text);
    // The input method's uncommitted text (design 1.11); true takes it. Nothing by default.
    virtual bool OnPreedit(const Preedit& preedit);
    // The input method's composition ended without a commit: a widget that shows a preedit makes it
    // text as it stands.
    virtual void OnPreeditEnd();
    // True when this widget takes typed text from an input method, with its purpose and its caret
    // in its own coordinates. False by default.
    virtual bool TextInput(TextInputInfo* info) const;
    virtual void OnFocus(bool focused);
    // Called once per frame after Animate(), with the frame's time; true asks for another frame.
    virtual bool OnAnimate(uint64_t now_ms);
    // Asks for OnAnimate on the next frames until it returns false.
    void Animate();

    Role GetRole() const;
    void SetRole(Role role);
    const std::string& Label() const;
    void SetLabel(std::string label);
    // The text a tooltip shows after the pointer rests on the widget (or a descendant without one
    // of its own); empty for none.
    const std::string& Tip() const;
    void SetTip(std::string tip);
    // A name for tests that survives a change of label; cut to MaximumIdentifier bytes. Only the
    // widget itself has one, never its items, and it is not part of the access protocol.
    static constexpr size_t MaximumIdentifier = 255;
    const std::string& Identifier() const;
    void SetIdentifier(std::string_view id);
    // The first widget below this one (itself included), in tree order, with the role and label.
    Widget* Find(Role role, const std::string& label);

    // Never 0 and never given to another widget of the process (design 2.2). A removed widget's id
    // names nothing.
    uint32_t Id() const;
    // Fills the node of this widget (sub 0) or of one of its items; false for a sub that names
    // nothing. The default gives the role, the label, the flags every widget has and the bounds.
    virtual bool Describe(uint32_t sub, SemanticNode* node) const;
    // The children of the node `sub` as a reader sees them, from `first`, at most `capacity` of
    // them into `out`; `total` is how many there are. The default lists the visible child widgets.
    virtual size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                    size_t* total) const;
    // A reader's action on the node: the effect of its keyboard path. The caller has checked that
    // the node is active and lists the action (PerformAction). The default only knows ShowMenu.
    virtual bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text);
    // The user asked for this widget's menu: a right click (`point` in its coordinates) or
    // Shift+F10 and the Menu key (`from_keyboard`, at ContextPoint). The default hands it to the
    // parent, so a container can answer for what has no menu of its own.
    virtual void OnContextMenu(Point point, bool from_keyboard);
    // Where a menu asked for from the keyboard opens, in this widget's coordinates: its caret or
    // its centre.
    virtual Point ContextPoint() const;
    // A widget that is no node of its own: a reader sees its children in its place.
    virtual bool SemanticTransparent() const;
    // The nearest ancestor that is a node.
    const Widget* SemanticParent() const;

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

protected:
    // Tells the window's listener that this node changed, and does nothing when none listens. Takes
    // no string, so a call costs a test of one flag (design I21).
    void Notify(SemanticEvent event, uint32_t sub = 0);
    // Notify for this widget and everything below it.
    void NotifySubtree(SemanticEvent event);
    // `mask` for an active widget, none for one that cannot act.
    uint32_t AllowedActions(uint32_t mask) const;
    // The node of one item of this widget: its flags, `area` (in this widget's coordinates) as its
    // rectangle, Clipped when no part of it shows, and the actions of an item, `mask` and Reveal.
    bool DescribeItem(SemanticNode* node, uint32_t sub, NodeId parent, Role role,
                      std::string_view name, const Rectangle& area, uint32_t mask) const;
    // Writes `nodes` as SemanticChildren answers: from `first`, at most `capacity`.
    static size_t SliceNodes(const std::vector<NodeId>& nodes, size_t first, NodeId* out,
                             size_t capacity, size_t* total);
    // Fills what every node has; Describe overrides start from it.
    bool DescribeWidget(SemanticNode* node) const;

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
    int32_t m_detached_scale = 1000;
    bool m_visible;
    bool m_enabled;
    bool m_hovered;
    bool m_pressed;
    bool m_focused;
    Role m_role;
    std::string m_label;
    std::string m_tip;
    std::string m_identifier;
    std::optional<PointerId> m_pointer;
    uint32_t m_id;
};

} // namespace FeatherOS::UI

#endif
