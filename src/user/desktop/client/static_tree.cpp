#include "user/desktop/client/static_tree.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

StaticTree::StaticTree(uint32_t surface) : m_surface(surface) {}

uint32_t StaticTree::Surface() const
{
    return m_surface;
}

void StaticTree::SetSurface(uint32_t surface)
{
    m_surface = surface;
}

bool StaticTree::Add(Node node)
{
    if (node.id == 0 || m_nodes.size() >= MaxNodes || Find(node.id) != nullptr ||
        (node.parent != 0 && Find(node.parent) == nullptr))
    {
        return false;
    }
    m_nodes.push_back(std::move(node));
    return true;
}

StaticTree::Node* StaticTree::Find(uint32_t id)
{
    for (Node& node : m_nodes)
    {
        if (node.id == id)
        {
            return &node;
        }
    }
    return nullptr;
}

size_t StaticTree::Size() const
{
    return m_nodes.size();
}

void StaticTree::SetActionHandler(ActionHandler handler)
{
    m_handler = std::move(handler);
}

size_t StaticTree::ChildCount(uint32_t parent) const
{
    return static_cast<size_t>(std::count_if(m_nodes.begin(), m_nodes.end(),
                                             [parent](const Node& node)
                                             { return node.parent == parent; }));
}

uint32_t StaticTree::OnNode(uint32_t surface, AccessRef ref, AccessNodeData* data)
{
    if (surface != m_surface || ref.sub != 0)
    {
        return Wire::AccessNoSuchNode;
    }
    if (ref.widget == 0)
    {
        data->states = EnabledState | VisibleState;
        data->child_count = static_cast<uint32_t>(ChildCount(0));
        return Wire::AccessOk;
    }
    const Node* node = Find(ref.widget);
    if (node == nullptr)
    {
        return Wire::AccessNoSuchNode;
    }
    data->parent = {node->parent, 0};
    data->role = node->role;
    data->states = node->states;
    data->actions = node->actions;
    data->x = node->x;
    data->y = node->y;
    data->width = node->width;
    data->height = node->height;
    data->child_count = static_cast<uint32_t>(ChildCount(node->id));
    data->text_length = static_cast<uint32_t>(node->text.size());
    data->name = node->name;
    data->text = node->text;
    data->description = node->description;
    data->shortcut = node->shortcut;
    data->identifier = node->identifier;
    return Wire::AccessOk;
}

uint32_t StaticTree::OnChildren(uint32_t surface, AccessRef ref, uint32_t first, AccessRef* out,
                                uint32_t capacity, uint32_t* count, uint32_t* total)
{
    *count = 0;
    *total = 0;
    if (surface != m_surface || ref.sub != 0 || (ref.widget != 0 && Find(ref.widget) == nullptr))
    {
        return Wire::AccessNoSuchNode;
    }
    for (const Node& node : m_nodes)
    {
        if (node.parent != ref.widget)
        {
            continue;
        }
        if (*total >= first && *count < capacity)
        {
            out[(*count)++] = {node.id, 0};
        }
        ++*total;
    }
    return Wire::AccessOk;
}

uint32_t StaticTree::OnNodeAt(uint32_t surface, int32_t x, int32_t y, AccessRef* ref)
{
    if (surface != m_surface)
    {
        return Wire::AccessNoSuchNode;
    }
    // The last node added is the one drawn on top.
    for (size_t index = m_nodes.size(); index-- > 0;)
    {
        const Node& node = m_nodes[index];
        if ((node.states & VisibleState) != 0 && x >= node.x && y >= node.y &&
            int64_t{x} < int64_t{node.x} + node.width && int64_t{y} < int64_t{node.y} + node.height)
        {
            *ref = {node.id, 0};
            return Wire::AccessOk;
        }
    }
    return Wire::AccessNoSuchNode;
}

uint32_t StaticTree::OnAction(uint32_t surface, AccessRef ref, uint32_t action, int32_t value,
                              std::string_view text)
{
    const Node* node = surface == m_surface && ref.sub == 0 ? Find(ref.widget) : nullptr;
    if (node == nullptr)
    {
        return Wire::AccessNoSuchNode;
    }
    if ((node->states & EnabledState) == 0 || (node->actions & action) == 0 || !m_handler)
    {
        return Wire::AccessRefused;
    }
    return m_handler(node->id, action, value, text) ? Wire::AccessOk : Wire::AccessRefused;
}

} // namespace FeatherOS::Desktop
