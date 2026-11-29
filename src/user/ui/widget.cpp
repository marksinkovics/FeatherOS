#include "widget.h"

#include "root.h"

#include <algorithm>

namespace FeatherOS::UI
{

Widget::Widget()
    : m_parent(nullptr), m_root(nullptr), m_bounds{0, 0, 0, 0}, m_visible(true), m_enabled(true),
      m_hovered(false), m_pressed(false), m_focused(false), m_role(Role::Generic)
{
}

Widget::~Widget() = default;

Widget& Widget::Add(std::unique_ptr<Widget> child)
{
    Widget& added = *child;
    added.m_parent = this;
    m_children.push_back(std::move(child));
    if (Root* root = GetRoot())
    {
        root->NoteStructureChange();
        added.DamageInParent(added.m_bounds);
        root->RequestLayout();
    }
    return added;
}

std::unique_ptr<Widget> Widget::Remove(Widget& child)
{
    const auto found = std::find_if(m_children.begin(), m_children.end(),
                                    [&child](const std::unique_ptr<Widget>& entry)
                                    { return entry.get() == &child; });
    if (found == m_children.end())
    {
        return nullptr;
    }
    Root* root = GetRoot();
    if (root != nullptr)
    {
        child.DamageInParent(child.m_bounds);
        root->NoteRemoval(child);
    }
    std::unique_ptr<Widget> removed = std::move(*found);
    m_children.erase(found);
    removed->m_parent = nullptr;
    if (root == nullptr)
    {
        return removed;
    }
    root->NoteStructureChange();
    root->RequestLayout();
    if (root->Busy())
    {
        // A painting loop over these children may have skipped the one that moved into the
        // removed one's place; the next frame paints them all.
        Invalidate();
        root->Bury(std::move(removed));
        return nullptr;
    }
    root->RequestSettle();
    return removed;
}

Widget* Widget::Parent() const
{
    return m_parent;
}

size_t Widget::ChildCount() const
{
    return m_children.size();
}

Widget* Widget::ChildAt(size_t index) const
{
    return index < m_children.size() ? m_children[index].get() : nullptr;
}

Root* Widget::GetRoot() const
{
    const Widget* top = this;
    while (top->m_parent != nullptr)
    {
        top = top->m_parent;
    }
    return top->m_root;
}

bool Widget::Within(const Widget& ancestor) const
{
    for (const Widget* widget = this; widget != nullptr; widget = widget->m_parent)
    {
        if (widget == &ancestor)
        {
            return true;
        }
    }
    return false;
}

Rectangle Widget::Bounds() const
{
    return m_bounds;
}

Size Widget::Measure(int32_t)
{
    return {0, 0};
}

void Widget::Arrange(const Rectangle& bounds)
{
    const Rectangle next{bounds.x, bounds.y, std::max(bounds.width, 0), std::max(bounds.height, 0)};
    if (next.x == m_bounds.x && next.y == m_bounds.y && next.width == m_bounds.width &&
        next.height == m_bounds.height)
    {
        return;
    }
    DamageInParent(m_bounds);
    m_bounds = next;
    DamageInParent(m_bounds);
    if (Root* root = GetRoot())
    {
        // Hover and the focus ring follow what moved.
        root->m_settle_pending = true;
    }
}

void Widget::Paint(Graphics::Canvas&, const PaintContext&) {}

bool Widget::Visible() const
{
    return m_visible;
}

void Widget::SetVisible(bool visible)
{
    if (visible == m_visible)
    {
        return;
    }
    if (!visible)
    {
        DamageInParent(m_bounds);
    }
    m_visible = visible;
    if (visible)
    {
        DamageInParent(m_bounds);
    }
    InvalidateLayout();
    if (Root* root = GetRoot())
    {
        root->RequestSettle();
    }
}

bool Widget::Enabled() const
{
    return m_enabled;
}

void Widget::SetEnabled(bool enabled)
{
    if (enabled == m_enabled)
    {
        return;
    }
    m_enabled = enabled;
    Invalidate();
    if (Root* root = GetRoot())
    {
        root->RequestSettle();
    }
}

bool Widget::Active() const
{
    const Widget* top = this;
    for (const Widget* widget = this; widget != nullptr; widget = widget->m_parent)
    {
        if (!widget->m_visible || !widget->m_enabled)
        {
            return false;
        }
        top = widget;
    }
    return top->m_root != nullptr;
}

bool Widget::Hovered() const
{
    return m_hovered;
}

bool Widget::Pressed() const
{
    return m_pressed;
}

bool Widget::Focused() const
{
    return m_focused;
}

bool Widget::ReduceMotion() const
{
    const Root* root = GetRoot();
    return root != nullptr && root->ReduceMotion();
}

Rectangle Widget::HitBounds() const
{
    return m_bounds;
}

bool Widget::Focusable() const
{
    return false;
}

void Widget::FocusableChanged()
{
    if (Root* root = GetRoot())
    {
        root->RequestSettle();
    }
}

bool Widget::ShowsFocusRing() const
{
    return true;
}

int32_t Widget::FocusRadius() const
{
    return RadiusSmall;
}

bool Widget::StateAffectsPaint() const
{
    return true;
}

bool Widget::OnPointer(const PointerEvent&)
{
    return false;
}

bool Widget::OnKey(const KeyEvent&)
{
    return false;
}

bool Widget::OnText(char32_t)
{
    return false;
}

void Widget::OnFocus(bool) {}

bool Widget::OnAnimate(uint64_t)
{
    return false;
}

void Widget::Animate()
{
    if (Root* root = GetRoot(); root != nullptr && root->m_observer != nullptr)
    {
        root->m_observer->OnAnimate(*this);
    }
}

Role Widget::GetRole() const
{
    return m_role;
}

void Widget::SetRole(Role role)
{
    m_role = role;
}

const std::string& Widget::Label() const
{
    return m_label;
}

void Widget::SetLabel(std::string label)
{
    m_label = std::move(label);
}

Widget* Widget::Find(Role role, const std::string& label)
{
    std::vector<Widget*> pending{this};
    while (!pending.empty())
    {
        Widget* widget = pending.back();
        pending.pop_back();
        if (widget->m_role == role && widget->m_label == label)
        {
            return widget;
        }
        for (size_t index = widget->m_children.size(); index-- > 0;)
        {
            pending.push_back(widget->m_children[index].get());
        }
    }
    return nullptr;
}

std::optional<PointerId> Widget::PointerShape() const
{
    return m_pointer;
}

void Widget::SetPointerShape(PointerId shape)
{
    m_pointer = shape;
    if (Root* root = GetRoot())
    {
        root->RequestSettle();
    }
}

void Widget::ClearPointerShape()
{
    m_pointer.reset();
    if (Root* root = GetRoot())
    {
        root->RequestSettle();
    }
}

const LayoutParams& Widget::Layout() const
{
    return m_layout;
}

void Widget::SetLayout(const LayoutParams& params)
{
    m_layout = params;
    InvalidateLayout();
}

void Widget::Invalidate()
{
    Invalidate({0, 0, m_bounds.width, m_bounds.height});
}

void Widget::Invalidate(const Rectangle& area)
{
    Root* root = GetRoot();
    Area result;
    if (root != nullptr && ToRoot({area.x, area.y, static_cast<int64_t>(area.x) + area.width,
                                   static_cast<int64_t>(area.y) + area.height},
                                  &result))
    {
        root->AddDamage(result.left, result.top, result.right, result.bottom);
    }
}

void Widget::InvalidateLayout()
{
    if (Root* root = GetRoot())
    {
        root->RequestLayout();
    }
}

void Widget::Reveal(const Rectangle& area)
{
    for (Widget* ancestor = m_parent; ancestor != nullptr; ancestor = ancestor->m_parent)
    {
        int64_t x = area.x;
        int64_t y = area.y;
        for (const Widget* widget = this; widget != ancestor; widget = widget->m_parent)
        {
            x += widget->m_bounds.x;
            y += widget->m_bounds.y;
        }
        ancestor->OnReveal({Saturate(x), Saturate(y), area.width, area.height});
    }
}

void Widget::OnReveal(const Rectangle&) {}

// The part of `area` (in this widget's coordinates) that shows in the root: cut to every
// ancestor's bounds on the way up, and nothing when this widget or an ancestor is hidden.
bool Widget::ToRoot(Area area, Area* result) const
{
    const Widget* widget = this;
    const Widget* top = this;
    while (widget != nullptr)
    {
        if (!widget->m_visible)
        {
            return false;
        }
        area.left = std::max<int64_t>(area.left, 0);
        area.top = std::max<int64_t>(area.top, 0);
        area.right = std::min<int64_t>(area.right, widget->m_bounds.width);
        area.bottom = std::min<int64_t>(area.bottom, widget->m_bounds.height);
        if (area.left >= area.right || area.top >= area.bottom)
        {
            return false;
        }
        area.left += widget->m_bounds.x;
        area.right += widget->m_bounds.x;
        area.top += widget->m_bounds.y;
        area.bottom += widget->m_bounds.y;
        top = widget;
        widget = widget->m_parent;
    }
    if (top->m_root == nullptr)
    {
        return false;
    }
    *result = area;
    return true;
}

// `area` is in the parent's coordinates, or the root's for the top widget.
void Widget::DamageInParent(const Rectangle& area)
{
    Root* root = GetRoot();
    if (root == nullptr || !m_visible)
    {
        return;
    }
    const Area wanted{area.x, area.y, static_cast<int64_t>(area.x) + area.width,
                      static_cast<int64_t>(area.y) + area.height};
    if (m_parent == nullptr)
    {
        root->AddDamage(wanted.left, wanted.top, wanted.right, wanted.bottom);
        return;
    }
    Area result;
    if (m_parent->ToRoot(wanted, &result))
    {
        root->AddDamage(result.left, result.top, result.right, result.bottom);
    }
}

} // namespace FeatherOS::UI
