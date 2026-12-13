#include "widget.h"

#include "fonts.h"
#include "root.h"

#include <algorithm>
#include <atomic>

namespace FeatherOS::UI
{

namespace
{

// Ids are never reused within the 2^32 - 1 widgets a process can make; past that the counter stays
// at its last value.
uint32_t NextWidgetId()
{
    static std::atomic<uint32_t> counter{0};
    uint32_t current = counter.load(std::memory_order_relaxed);
    while (current != UINT32_MAX &&
           !counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
    {
    }
    return current == UINT32_MAX ? UINT32_MAX : current + 1;
}

void AppendNodes(const Widget& widget, std::vector<NodeId>* nodes)
{
    for (size_t index = 0; index < widget.ChildCount(); ++index)
    {
        const Widget* child = widget.ChildAt(index);
        if (!child->Visible())
        {
            continue;
        }
        if (child->SemanticTransparent())
        {
            AppendNodes(*child, nodes);
        }
        else
        {
            nodes->push_back({child->Id(), 0});
        }
    }
}

} // namespace

Widget::Widget()
    : m_parent(nullptr), m_root(nullptr), m_bounds{0, 0, 0, 0}, m_visible(true), m_enabled(true),
      m_hovered(false), m_pressed(false), m_focused(false), m_role(Role::Generic),
      m_id(NextWidgetId())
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
        Notify(SemanticEvent::Children);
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
    Notify(SemanticEvent::Children);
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
    if (const Widget* parent = SemanticParent())
    {
        const_cast<Widget*>(parent)->Notify(SemanticEvent::Children);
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
    NotifySubtree(SemanticEvent::State);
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

int32_t Widget::TextScale() const
{
    const Root* root = GetRoot();
    if (root == nullptr)
    {
        return Scale();
    }
    return Saturate(static_cast<int64_t>(root->TextScale()) * root->Scale() / 1000);
}

int32_t Widget::Scale() const
{
    const Root* root = GetRoot();
    if (root != nullptr)
    {
        return root->Scale();
    }
    return Parent() != nullptr ? Parent()->Scale() : m_detached_scale;
}

void Widget::SetDetachedScale(int32_t scale)
{
    m_detached_scale = scale;
}

int32_t Widget::Px(int32_t design) const
{
    return ScalePx(design, Scale());
}

int32_t Widget::BorderWidth(const Theme& theme) const
{
    return Px(theme.family == Family::HighContrast ? ContrastBorderWidth : 1);
}

Text::Style Widget::TextStyle(TypeRole role) const
{
    return StyleOf(role, TextScale());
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
    return Px(RadiusSmall);
}

bool Widget::FramedContent() const
{
    return false;
}

bool Widget::StateAffectsPaint() const
{
    return true;
}

std::optional<DragData> Widget::DragContent(Point)
{
    return std::nullopt;
}

uint32_t Widget::OnDragOver(const DragInfo&, Point)
{
    return 0;
}

void Widget::OnDragLeave() {}

bool Widget::OnDrop(const DropData&, Point, uint32_t)
{
    return false;
}

bool Widget::OnPointer(const PointerEvent&)
{
    return false;
}

bool Widget::OnKey(const KeyEvent&)
{
    return false;
}

bool Widget::OnCommit(std::string_view)
{
    return false;
}

bool Widget::OnPreedit(const Preedit&)
{
    return false;
}

void Widget::OnPreeditEnd() {}

bool Widget::TextInput(TextInputInfo*) const
{
    return false;
}

bool Widget::OnText(char32_t)
{
    return false;
}

void Widget::OnFocus(bool) {}

bool Widget::LayerTransition(uint64_t, uint8_t*, Point*) const
{
    return false;
}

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
    if (m_role != role)
    {
        m_role = role;
        Notify(SemanticEvent::State);
    }
}

const std::string& Widget::Label() const
{
    return m_label;
}

void Widget::SetLabel(std::string label)
{
    if (m_label != label)
    {
        m_label = std::move(label);
        Notify(SemanticEvent::State);
    }
}

const std::string& Widget::Tip() const
{
    return m_tip;
}

void Widget::SetTip(std::string tip)
{
    m_tip = std::move(tip);
}

const std::string& Widget::Identifier() const
{
    return m_identifier;
}

void Widget::SetIdentifier(std::string_view id)
{
    m_identifier.assign(id.substr(0, MaximumIdentifier));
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

uint32_t Widget::Id() const
{
    return m_id;
}

bool Widget::DescribeWidget(SemanticNode* node) const
{
    bool enabled = true;
    bool visible = true;
    const Widget* top = this;
    for (const Widget* widget = this; widget != nullptr; widget = widget->m_parent)
    {
        enabled = enabled && widget->m_enabled;
        visible = visible && widget->m_visible;
        top = widget;
    }
    visible = visible && top->m_root != nullptr;
    const bool active = enabled && visible;
    node->id = {m_id, 0};
    const Widget* parent = SemanticParent();
    node->parent = parent != nullptr ? NodeId{parent->m_id, 0} : NodeId{0, 0};
    node->role = m_role;
    node->name = m_label;
    uint32_t states = 0;
    states |= enabled ? Mask(State::Enabled) : 0;
    states |= visible ? Mask(State::Visible) : 0;
    states |= active && Focusable() ? Mask(State::Focusable) : 0;
    states |= m_focused ? Mask(State::Focused) : 0;
    states |= m_pressed ? Mask(State::Pressed) : 0;
    node->states = states;
    node->bounds = ToSurface(*this, {0, 0, m_bounds.width, m_bounds.height});
    node->actions =
        AllowedActions(((Focusable() ? Mask(Action::Focus) : 0) | Mask(Action::Reveal)));
    return true;
}

bool Widget::Describe(uint32_t sub, SemanticNode* node) const
{
    return sub == 0 && DescribeWidget(node);
}

size_t Widget::SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                size_t* total) const
{
    if (sub != 0)
    {
        *total = 0;
        return 0;
    }
    std::vector<NodeId> nodes;
    AppendNodes(*this, &nodes);
    return SliceNodes(nodes, first, out, capacity, total);
}

bool Widget::Perform(uint32_t sub, Action action, int32_t, std::string_view)
{
    if (sub != 0 || action != Action::ShowMenu)
    {
        return false;
    }
    OnContextMenu(ContextPoint(), true);
    return true;
}

void Widget::OnContextMenu(Point point, bool from_keyboard)
{
    if (m_parent != nullptr)
    {
        m_parent->OnContextMenu(
            {Saturate(int64_t{point.x} + m_bounds.x), Saturate(int64_t{point.y} + m_bounds.y)},
            from_keyboard);
    }
}

Point Widget::ContextPoint() const
{
    return {m_bounds.width / 2, m_bounds.height / 2};
}

bool Widget::SemanticTransparent() const
{
    return false;
}

const Widget* Widget::SemanticParent() const
{
    for (const Widget* widget = m_parent; widget != nullptr; widget = widget->m_parent)
    {
        if (!widget->SemanticTransparent())
        {
            return widget;
        }
    }
    return nullptr;
}

void Widget::Notify(SemanticEvent event, uint32_t sub)
{
    if (SemanticTransparent())
    {
        // An internal widget speaks for the node it is part of.
        if (const Widget* node = SemanticParent())
        {
            const_cast<Widget*>(node)->Notify(event, sub);
        }
        return;
    }
    Root* root = GetRoot();
    if (root != nullptr && root->SemanticListening())
    {
        root->SendSemantic(*this, event, sub);
    }
}

void Widget::NotifySubtree(SemanticEvent event)
{
    Root* root = GetRoot();
    if (root == nullptr || !root->SemanticListening())
    {
        return;
    }
    std::vector<Widget*> pending{this};
    while (!pending.empty())
    {
        Widget* widget = pending.back();
        pending.pop_back();
        if (!widget->SemanticTransparent())
        {
            root->SendSemantic(*widget, event, 0);
        }
        for (const std::unique_ptr<Widget>& child : widget->m_children)
        {
            pending.push_back(child.get());
        }
    }
}

uint32_t Widget::AllowedActions(uint32_t mask) const
{
    return Active() ? mask : 0;
}

bool Widget::DescribeItem(SemanticNode* node, uint32_t sub, NodeId parent, Role role,
                          std::string_view name, const Rectangle& area, uint32_t mask) const
{
    DescribeWidget(node);
    node->id = {m_id, sub};
    node->parent = parent;
    node->role = role;
    node->name = name;
    node->states &= ~(Mask(State::Focusable) | Mask(State::Focused) | Mask(State::Pressed));
    node->bounds = ToSurface(*this, area);
    Rectangle visible;
    if ((node->states & Mask(State::Visible)) != 0 && !VisiblePart(*this, area, &visible))
    {
        node->states |= Mask(State::Clipped);
    }
    node->actions = AllowedActions(mask | Mask(Action::Reveal));
    return true;
}

size_t Widget::SliceNodes(const std::vector<NodeId>& nodes, size_t first, NodeId* out,
                          size_t capacity, size_t* total)
{
    *total = nodes.size();
    size_t count = 0;
    for (size_t index = first; index < nodes.size() && count < capacity; ++index)
    {
        out[count++] = nodes[index];
    }
    return count;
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
