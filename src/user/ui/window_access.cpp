#include "window_access.h"

#include "root.h"
#include "semantic.h"
#include "widget.h"
#include "window.h"

#include "user/desktop/client/connection.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

namespace Wire = Desktop::Wire;

static_assert(Desktop::AccessStateProtected == Mask(State::Protected));
static_assert(Desktop::AccessEventReset == static_cast<uint32_t>(SemanticEvent::Reset));
static_assert(Wire::AccessOk == static_cast<uint32_t>(AccessStatus::Ok) &&
              Wire::AccessNoSuchNode == static_cast<uint32_t>(AccessStatus::NoSuchNode) &&
              Wire::AccessRefused == static_cast<uint32_t>(AccessStatus::Refused));
static_assert(Wire::AccessActionBits == (Mask(Action::Reveal) << 1) - 1);

uint32_t TopCount(const Root& root)
{
    return static_cast<uint32_t>((root.Content() != nullptr ? 1 : 0) + root.LayerCount());
}

} // namespace

WindowAccess::WindowAccess(Window& window, Desktop::Connection& connection,
                           std::function<uint32_t()> surface, std::function<int64_t()> now_ms)
    : m_window(window), m_connection(connection), m_surface(std::move(surface)),
      m_now_ms(std::move(now_ms))
{
}

bool WindowAccess::Closing() const
{
    return m_window.Quitting();
}

bool WindowAccess::Mine(uint32_t surface) const
{
    return surface != 0 && surface == m_surface();
}

uint32_t WindowAccess::OnNode(uint32_t surface, Desktop::AccessRef ref,
                              Desktop::AccessNodeData* data)
{
    if (!Mine(surface))
    {
        return Wire::AccessNoSuchNode;
    }
    if (Closing())
    {
        return Wire::AccessGone;
    }
    if (ref.widget == 0 && ref.sub == 0)
    {
        data->states = Mask(State::Enabled) | Mask(State::Visible);
        data->child_count = TopCount(m_window.GetRoot());
        return Wire::AccessOk;
    }
    SemanticNode node;
    const AccessStatus status = DescribeNode(m_window, {ref.widget, ref.sub}, &node);
    if (status != AccessStatus::Ok)
    {
        return static_cast<uint32_t>(status);
    }
    data->parent = {node.parent.widget, node.parent.sub};
    data->role = static_cast<uint32_t>(node.role);
    data->states = node.states;
    data->actions = node.actions;
    data->x = node.bounds.x;
    data->y = node.bounds.y;
    data->width = node.bounds.width;
    data->height = node.bounds.height;
    if (node.has_range)
    {
        data->value = node.number;
        data->minimum = node.minimum;
        data->maximum = node.maximum;
        data->step = node.step;
    }
    data->set_size = node.set_size;
    data->set_index = node.set_index > 0 ? node.set_index - 1 : 0;
    data->protected_in_clusters = true;
    data->text_length = node.text_length == NoOffset ? 0 : node.text_length;
    data->caret = node.caret;
    data->anchor = node.anchor;
    data->relation = static_cast<uint32_t>(node.relation);
    data->relation_node = {node.relation_node.widget, node.relation_node.sub};
    data->name = node.name;
    data->text = node.value;
    data->description = node.description;
    data->shortcut = node.shortcut;
    data->identifier = node.identifier;
    size_t count = 0;
    size_t total = 0;
    NodeId none[1];
    ListChildren(m_window, {ref.widget, ref.sub}, 0, none, 0, &count, &total);
    data->child_count = static_cast<uint32_t>(std::min<size_t>(total, UINT32_MAX));
    return Wire::AccessOk;
}

uint32_t WindowAccess::OnChildren(uint32_t surface, Desktop::AccessRef ref, uint32_t first,
                                  Desktop::AccessRef* out, uint32_t capacity, uint32_t* count,
                                  uint32_t* total)
{
    *count = 0;
    *total = 0;
    if (!Mine(surface))
    {
        return Wire::AccessNoSuchNode;
    }
    if (Closing())
    {
        return Wire::AccessGone;
    }
    if (ref.widget == 0 && ref.sub == 0)
    {
        const Root& root = m_window.GetRoot();
        uint32_t place = 0;
        const auto add = [&](const Widget* top)
        {
            if (place >= first && *count < capacity)
            {
                out[(*count)++] = {top->Id(), 0};
            }
            ++place;
        };
        if (root.Content() != nullptr)
        {
            add(root.Content());
        }
        for (size_t layer = 0; layer < root.LayerCount(); ++layer)
        {
            add(root.LayerAt(layer));
        }
        *total = place;
        return Wire::AccessOk;
    }
    NodeId ids[Wire::MaxAccessChildren];
    size_t listed = 0;
    size_t all = 0;
    const AccessStatus status =
        ListChildren(m_window, {ref.widget, ref.sub}, first, ids,
                     std::min<size_t>(capacity, Wire::MaxAccessChildren), &listed, &all);
    if (status != AccessStatus::Ok)
    {
        return static_cast<uint32_t>(status);
    }
    listed = std::min<size_t>(listed, std::min<size_t>(capacity, Wire::MaxAccessChildren));
    for (size_t index = 0; index < listed; ++index)
    {
        out[index] = {ids[index].widget, ids[index].sub};
    }
    *count = static_cast<uint32_t>(listed);
    *total = static_cast<uint32_t>(std::min<size_t>(all, UINT32_MAX));
    return Wire::AccessOk;
}

uint32_t WindowAccess::OnNodeAt(uint32_t surface, int32_t x, int32_t y, Desktop::AccessRef* ref)
{
    if (!Mine(surface))
    {
        return Wire::AccessNoSuchNode;
    }
    if (Closing())
    {
        return Wire::AccessGone;
    }
    bool found = false;
    for (const WalkedNode& walked : WalkTree(m_window))
    {
        const SemanticNode& node = walked.node;
        const Rectangle& box = node.bounds;
        if ((node.states & Mask(State::Visible)) != 0 && x >= box.x && y >= box.y &&
            int64_t{x} < int64_t{box.x} + box.width && int64_t{y} < int64_t{box.y} + box.height)
        {
            *ref = {node.id.widget, node.id.sub};
            found = true;
        }
    }
    return found ? Wire::AccessOk : Wire::AccessNoSuchNode;
}

uint32_t WindowAccess::OnAction(uint32_t surface, Desktop::AccessRef ref, uint32_t action,
                                int32_t value, std::string_view text)
{
    if (!Mine(surface))
    {
        return Wire::AccessNoSuchNode;
    }
    if (Closing())
    {
        return Wire::AccessGone;
    }
    if (ref.widget == 0)
    {
        return Wire::AccessRefused;
    }
    return static_cast<uint32_t>(
        PerformAction(m_window, {ref.widget, ref.sub}, static_cast<Action>(action), value, text));
}

void WindowAccess::OnFlags(uint32_t flags)
{
    if ((flags & Wire::AccessSendFocusEvents) == 0)
    {
        m_window.SetAccessListener({});
        return;
    }
    m_window.SetAccessListener(
        [this](NodeId id, SemanticEvent kind)
        {
            Wire::AccessEvent event = {};
            event.kind = static_cast<uint32_t>(kind);
            event.widget = id.widget;
            event.sub = id.sub;
            if (kind == SemanticEvent::Focus || kind == SemanticEvent::Caret ||
                kind == SemanticEvent::Selection)
            {
                SemanticNode node;
                if (DescribeNode(m_window, id, &node) == AccessStatus::Ok)
                {
                    event.x = node.bounds.x;
                    event.y = node.bounds.y;
                    event.width = node.bounds.width;
                    event.height = node.bounds.height;
                    event.a = node.caret;
                    event.b = node.anchor;
                    event.c = node.text_length == NoOffset ? 0 : node.text_length;
                }
            }
            Event(m_connection, m_surface(), event, m_now_ms());
        });
}

} // namespace FeatherOS::UI
