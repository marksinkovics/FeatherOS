#include "user/desktop/scene/scene.h"

#include "user/graphics/canvas.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

using Graphics::Rectangle;
using Graphics::Region;

constexpr int32_t Limit = Region::Limit;

int32_t Clamp(int64_t value)
{
    return static_cast<int32_t>(value < -Limit ? -Limit : (value > Limit ? Limit : value));
}

} // namespace

size_t Scene::Find(NodeId node) const
{
    if (node != 0)
    {
        for (size_t index = 0; index < m_nodes.size(); ++index)
        {
            if (m_nodes[index].id == node)
            {
                return index;
            }
        }
    }
    return m_nodes.size();
}

bool Scene::Shows(const Node& node) const
{
    const Graphics::Surface* source = node.source;
    return source != nullptr && node.opacity != 0 && source->Valid() &&
           source->Width() == node.width && source->Height() == node.height &&
           source->Format() == node.format;
}

Region Scene::Footprint(const Node& node) const
{
    if (node.source == nullptr)
    {
        return Region();
    }
    return Region(Rectangle{node.x, node.y, node.width, node.height});
}

Region Scene::OpaqueArea(const Node& node) const
{
    if (node.opacity != 255)
    {
        return Region();
    }
    if (node.format == Graphics::PixelFormat::Xrgb)
    {
        return Footprint(node);
    }
    Region area = node.opaque;
    area.Intersect(Rectangle{0, 0, node.width, node.height});
    area.Translate(node.x, node.y);
    return area;
}

void Scene::AddDamage(Region region)
{
    region.Intersect(m_output);
    m_damage.Add(region);
    // Each Add costs the size of the damage, so a client that damages single pixels all over its
    // window between two frames would make the loop slower with each one, and the frames longer.
    if (m_damage.RectangleCount() > MaxDamageRectangles)
    {
        m_damage = Region(m_damage.Bounds());
    }
}

void Scene::SetOutput(int32_t width, int32_t height)
{
    m_output = Region(Rectangle{0, 0, Clamp(width), Clamp(height)});
    m_damage = m_output;
}

NodeId Scene::Add(Layer layer)
{
    NodeId id = m_last;
    do
    {
        id = id == UINT32_MAX ? 1 : id + 1;
    } while (Find(id) != m_nodes.size());
    m_last = id;
    size_t position = m_nodes.size();
    while (position > 0 && m_nodes[position - 1].layer > layer)
    {
        --position;
    }
    m_nodes.insert(
        m_nodes.begin() + static_cast<std::ptrdiff_t>(position),
        Node{id, layer, nullptr, 0, 0, Graphics::PixelFormat::Xrgb, Region(), 0, 0, 255});
    return id;
}

void Scene::Remove(NodeId node)
{
    const size_t index = Find(node);
    if (index == m_nodes.size())
    {
        return;
    }
    AddDamage(Footprint(m_nodes[index]));
    m_nodes.erase(m_nodes.begin() + static_cast<std::ptrdiff_t>(index));
}

void Scene::SetSource(NodeId node, const Graphics::Surface* source)
{
    const size_t index = Find(node);
    if (index == m_nodes.size())
    {
        return;
    }
    Node& entry = m_nodes[index];
    if (source != nullptr && !source->Valid())
    {
        source = nullptr;
    }
    const bool same = source != nullptr && entry.source != nullptr &&
                      source->Width() == entry.width && source->Height() == entry.height &&
                      source->Format() == entry.format;
    if (!same)
    {
        AddDamage(Footprint(entry));
    }
    entry.source = source;
    entry.width = source != nullptr ? source->Width() : 0;
    entry.height = source != nullptr ? source->Height() : 0;
    if (source != nullptr)
    {
        entry.format = source->Format();
    }
    if (!same)
    {
        AddDamage(Footprint(entry));
    }
}

void Scene::SetOpaque(NodeId node, const Region& region)
{
    const size_t index = Find(node);
    if (index == m_nodes.size())
    {
        return;
    }
    Node& entry = m_nodes[index];
    if (entry.source != nullptr && entry.format == Graphics::PixelFormat::PremultipliedArgb &&
        entry.opacity == 255)
    {
        Region changed = entry.opaque;
        changed.Subtract(region);
        Region added = region;
        added.Subtract(entry.opaque);
        changed.Add(added);
        changed.Intersect(Rectangle{0, 0, entry.width, entry.height});
        changed.Translate(entry.x, entry.y);
        AddDamage(std::move(changed));
    }
    entry.opaque = region;
}

void Scene::SetPosition(NodeId node, int32_t x, int32_t y)
{
    const size_t index = Find(node);
    if (index == m_nodes.size())
    {
        return;
    }
    Node& entry = m_nodes[index];
    x = Clamp(x);
    y = Clamp(y);
    if (x == entry.x && y == entry.y)
    {
        return;
    }
    AddDamage(Footprint(entry));
    entry.x = x;
    entry.y = y;
    AddDamage(Footprint(entry));
}

void Scene::SetOpacity(NodeId node, uint8_t opacity)
{
    const size_t index = Find(node);
    if (index == m_nodes.size() || m_nodes[index].opacity == opacity)
    {
        return;
    }
    m_nodes[index].opacity = opacity;
    AddDamage(Footprint(m_nodes[index]));
}

void Scene::SetInput(NodeId node, bool input)
{
    const size_t index = Find(node);
    if (index != m_nodes.size())
    {
        m_nodes[index].input = input;
    }
}

void Scene::Raise(NodeId node)
{
    const size_t index = Find(node);
    if (index == m_nodes.size())
    {
        return;
    }
    size_t top = index;
    while (top + 1 < m_nodes.size() && m_nodes[top + 1].layer == m_nodes[index].layer)
    {
        ++top;
    }
    if (top == index)
    {
        return;
    }
    Node moved = std::move(m_nodes[index]);
    m_nodes.erase(m_nodes.begin() + static_cast<std::ptrdiff_t>(index));
    m_nodes.insert(m_nodes.begin() + static_cast<std::ptrdiff_t>(top), std::move(moved));
    AddDamage(Footprint(m_nodes[top]));
}

void Scene::Damage(NodeId node, const Rectangle& part)
{
    const size_t index = Find(node);
    if (index == m_nodes.size() || m_nodes[index].source == nullptr)
    {
        return;
    }
    const Node& entry = m_nodes[index];
    Region area(part);
    area.Intersect(Rectangle{0, 0, entry.width, entry.height});
    area.Translate(entry.x, entry.y);
    AddDamage(std::move(area));
}

NodeId Scene::NodeAt(int32_t x, int32_t y) const
{
    for (size_t index = m_nodes.size(); index > 0; --index)
    {
        const Node& entry = m_nodes[index - 1];
        if (entry.layer == Layer::Background)
        {
            break;
        }
        const int64_t dx = static_cast<int64_t>(x) - entry.x;
        const int64_t dy = static_cast<int64_t>(y) - entry.y;
        if (entry.input && entry.source != nullptr && dx >= 0 && dy >= 0 && dx < entry.width &&
            dy < entry.height)
        {
            return entry.id;
        }
    }
    return 0;
}

std::vector<Region> Scene::VisibleParts(const Region& damage) const
{
    ++m_visibility_passes;
    std::vector<Region> parts(m_nodes.size());
    Region left = damage;
    for (size_t index = m_nodes.size(); index > 0 && !left.Empty(); --index)
    {
        const Node& entry = m_nodes[index - 1];
        if (!Shows(entry))
        {
            continue;
        }
        Region shown = left;
        shown.Intersect(Footprint(entry));
        if (shown.Empty())
        {
            continue;
        }
        parts[index - 1] = std::move(shown);
        left.Subtract(OpaqueArea(entry));
    }
    return parts;
}

bool Scene::Covered(NodeId node) const
{
    const size_t index = Find(node);
    return index == m_nodes.size() || VisibleParts(m_output)[index].Empty();
}

std::vector<NodeId> Scene::VisibleNodes() const
{
    const std::vector<Region> parts = VisibleParts(m_output);
    std::vector<NodeId> visible;
    for (size_t index = 0; index < m_nodes.size(); ++index)
    {
        if (!parts[index].Empty())
        {
            visible.push_back(m_nodes[index].id);
        }
    }
    std::sort(visible.begin(), visible.end());
    return visible;
}

uint64_t Scene::VisibilityPasses() const
{
    return m_visibility_passes;
}

const Region& Scene::Damaged() const
{
    return m_damage;
}

Region Scene::Paint(Graphics::Surface* target)
{
    if (target == nullptr || !target->Valid() || target->Format() != Graphics::PixelFormat::Xrgb)
    {
        return Region();
    }
    Region painted = m_damage;
    painted.Intersect(Rectangle{0, 0, target->Width(), target->Height()});
    m_damage.Clear();
    if (painted.Empty())
    {
        return painted;
    }

    const std::vector<Region> parts = VisibleParts(painted);

    // Pixels no node copies start black: nothing below, or a claimed area whose lower nodes were
    // not drawn.
    Region black = painted;
    for (size_t index = 0; index < m_nodes.size(); ++index)
    {
        const Node& entry = m_nodes[index];
        if (entry.format == Graphics::PixelFormat::Xrgb && entry.opacity == 255)
        {
            black.Subtract(parts[index]);
        }
    }
    for (size_t index = 0; index < black.RectangleCount(); ++index)
    {
        const Rectangle part = black.RectangleAt(index);
        target->FillRectangle(part.x, part.y, part.width, part.height, 0);
    }

    Graphics::Canvas canvas(*target);
    for (size_t index = 0; index < m_nodes.size(); ++index)
    {
        const Node& entry = m_nodes[index];
        for (size_t part = 0; part < parts[index].RectangleCount(); ++part)
        {
            canvas.Save();
            canvas.ClipTo(parts[index].RectangleAt(part));
            canvas.DrawSurfaceFaded(*entry.source, entry.x, entry.y, entry.opacity);
            canvas.Restore();
        }
    }
    return painted;
}

} // namespace FeatherOS::Desktop
