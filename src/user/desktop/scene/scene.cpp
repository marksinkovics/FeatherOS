#include "user/desktop/scene/scene.h"

#include "user/graphics/blend.h"
#include "user/graphics/canvas.h"
#include "user/graphics/corner_mask.h"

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

int32_t ClampSize(int64_t value)
{
    return static_cast<int32_t>(value < 0 ? 0 : (value > Limit ? Limit : value));
}

int64_t Smaller(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

int64_t Larger(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

bool IsEmpty(const Rectangle& rectangle)
{
    return rectangle.width <= 0 || rectangle.height <= 0;
}

// The sums are 64-bit, so edges near the int32 limits cannot wrap.
Rectangle Intersection(const Rectangle& a, const Rectangle& b)
{
    if (IsEmpty(a) || IsEmpty(b))
    {
        return {0, 0, 0, 0};
    }
    const int64_t left = Larger(a.x, b.x);
    const int64_t top = Larger(a.y, b.y);
    const int64_t right =
        Smaller(static_cast<int64_t>(a.x) + a.width, static_cast<int64_t>(b.x) + b.width);
    const int64_t bottom =
        Smaller(static_cast<int64_t>(a.y) + a.height, static_cast<int64_t>(b.y) + b.height);
    if (left >= right || top >= bottom)
    {
        return {0, 0, 0, 0};
    }
    return {static_cast<int32_t>(left), static_cast<int32_t>(top),
            static_cast<int32_t>(right - left), static_cast<int32_t>(bottom - top)};
}

uint32_t MixArgb(uint32_t destination, uint32_t source, uint32_t alpha)
{
    uint32_t result = 0;
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        result |=
            Graphics::MixChannel((source >> shift) & 0xFFU, (destination >> shift) & 0xFFU, alpha)
            << shift;
    }
    return result;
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

bool Scene::HasContent(const Node& node)
{
    return node.source != nullptr || node.painter != nullptr;
}

uint8_t Scene::DrawnOpacity(const Node& node)
{
    return node.painter != nullptr ? uint8_t{255} : node.opacity;
}

Rectangle Scene::NodeRectangle(const Node& node)
{
    if (node.painter == nullptr && node.extras.windowed)
    {
        return {0, 0, node.extras.window_width, node.extras.window_height};
    }
    return {0, 0, node.width, node.height};
}

Rectangle Scene::ContentRectangle(const Node& node)
{
    if (!HasContent(node))
    {
        return {0, 0, 0, 0};
    }
    if (node.painter != nullptr || !node.extras.windowed)
    {
        return NodeRectangle(node);
    }
    return Intersection(NodeRectangle(node),
                        {-node.extras.window_x, -node.extras.window_y, node.width, node.height});
}

Region Scene::Area(const Node& node)
{
    Region area(ContentRectangle(node));
    if (node.extras.shaped)
    {
        area.Intersect(node.extras.shape);
    }
    return area;
}

int32_t Scene::EffectiveRadius(const Node& node, int32_t radius)
{
    if (node.painter != nullptr)
    {
        return 0;
    }
    const Rectangle rectangle = NodeRectangle(node);
    const int64_t limit = Smaller(MaximumRadius, Smaller(rectangle.width / 2, rectangle.height));
    return static_cast<int32_t>(Larger(0, Smaller(radius, limit)));
}

Rectangle Scene::CornerSquare(const Node& node, int32_t radius, bool right)
{
    const Rectangle rectangle = NodeRectangle(node);
    return {node.x + (right ? rectangle.width - radius : 0), node.y + rectangle.height - radius,
            radius, radius};
}

Region Scene::CornerSquares(const Node& node, int32_t radius)
{
    const int32_t effective = EffectiveRadius(node, radius);
    Region squares;
    if (effective > 0)
    {
        squares.Add(CornerSquare(node, effective, false));
        squares.Add(CornerSquare(node, effective, true));
    }
    return squares;
}

uint32_t Scene::CornerCoverageAt(const Node& node, int32_t x, int32_t y)
{
    const int32_t radius = EffectiveRadius(node, node.extras.radius);
    const Rectangle rectangle = NodeRectangle(node);
    const int64_t row = static_cast<int64_t>(y) - (rectangle.height - radius);
    if (radius == 0 || row < 0)
    {
        return 255;
    }
    int64_t column = x;
    if (x >= rectangle.width - radius)
    {
        column = radius - 1 - (static_cast<int64_t>(x) - (rectangle.width - radius));
    }
    else if (x >= radius)
    {
        return 255;
    }
    Graphics::CornerCoverage coverage(radius);
    return coverage.Row(static_cast<int32_t>(radius - 1 - row))[column];
}

bool Scene::Shows(const Node& node) const
{
    if (!node.extras.visible)
    {
        return false;
    }
    if (node.painter != nullptr)
    {
        return true;
    }
    const Graphics::Surface* source = node.source;
    return source != nullptr && node.opacity != 0 && source->Valid() &&
           source->Width() == node.width && source->Height() == node.height &&
           source->Format() == node.format;
}

Region Scene::Footprint(const Node& node) const
{
    if (!HasContent(node))
    {
        return Region();
    }
    if (node.painter == nullptr && !node.extras.windowed && !node.extras.shaped)
    {
        return Region(Rectangle{node.x, node.y, node.width, node.height});
    }
    Region area = Area(node);
    area.Translate(node.x, node.y);
    return area;
}

Region Scene::OpaqueArea(const Node& node) const
{
    if (DrawnOpacity(node) != 255)
    {
        return Region();
    }
    if (node.source != nullptr && node.format == Graphics::PixelFormat::Xrgb)
    {
        Region whole = Footprint(node);
        if (node.extras.radius > 0)
        {
            whole.Subtract(CornerSquares(node, node.extras.radius));
        }
        return whole;
    }
    Region area = node.opaque;
    area.Intersect(Area(node));
    area.Translate(node.x, node.y);
    if (node.extras.radius > 0)
    {
        area.Subtract(CornerSquares(node, node.extras.radius));
    }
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
    m_visible_valid = false;
    if (m_painting)
    {
        return;
    }
    m_output = Region(Rectangle{0, 0, Clamp(width), Clamp(height)});
    m_damage = m_output;
}

NodeId Scene::Add(Layer layer)
{
    m_visible_valid = false;
    if (m_painting)
    {
        return 0;
    }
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
    m_nodes.insert(m_nodes.begin() + static_cast<std::ptrdiff_t>(position),
                   Node{id, layer, nullptr, 0, 0, Graphics::PixelFormat::Xrgb, Region(), 0, 0, 255,
                        nullptr, Extras()});
    return id;
}

void Scene::Remove(NodeId node)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
    {
        return;
    }
    AddDamage(Footprint(m_nodes[index]));
    m_nodes.erase(m_nodes.begin() + static_cast<std::ptrdiff_t>(index));
}

void Scene::SetSource(NodeId node, const Graphics::Surface* source)
{
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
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
    if (!same || source != entry.source)
    {
        m_visible_valid = false;
    }
    if (!same)
    {
        AddDamage(Footprint(entry));
    }
    entry.source = source;
    entry.painter = nullptr;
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
    if (m_painting || index == m_nodes.size())
    {
        return;
    }
    Node& entry = m_nodes[index];
    if (entry.opaque == region)
    {
        return;
    }
    m_visible_valid = false;
    if (HasContent(entry) && entry.format == Graphics::PixelFormat::PremultipliedArgb &&
        DrawnOpacity(entry) == 255)
    {
        Region changed = entry.opaque;
        changed.Subtract(region);
        Region added = region;
        added.Subtract(entry.opaque);
        changed.Add(added);
        changed.Intersect(Area(entry));
        changed.Translate(entry.x, entry.y);
        AddDamage(std::move(changed));
    }
    entry.opaque = region;
}

void Scene::SetPosition(NodeId node, int32_t x, int32_t y)
{
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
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
    m_visible_valid = false;
    AddDamage(Footprint(entry));
    entry.x = x;
    entry.y = y;
    AddDamage(Footprint(entry));
}

void Scene::SetOpacity(NodeId node, uint8_t opacity)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size() || m_nodes[index].opacity == opacity)
    {
        return;
    }
    m_nodes[index].opacity = opacity;
    if (m_nodes[index].painter == nullptr)
    {
        AddDamage(Footprint(m_nodes[index]));
    }
}

void Scene::SetInput(NodeId node, bool input)
{
    const size_t index = Find(node);
    if (index != m_nodes.size())
    {
        m_nodes[index].input = input;
    }
}

void Scene::SetInputRect(NodeId node, const Rectangle& rectangle)
{
    const size_t index = Find(node);
    if (index != m_nodes.size())
    {
        m_nodes[index].extras.input_limited = true;
        m_nodes[index].extras.input_rect = rectangle;
    }
}

void Scene::ClearInputRect(NodeId node)
{
    const size_t index = Find(node);
    if (index != m_nodes.size())
    {
        m_nodes[index].extras.input_limited = false;
    }
}

void Scene::Raise(NodeId node)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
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

void Scene::SetLayer(NodeId node, Layer layer)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size() || m_nodes[index].layer == layer)
    {
        return;
    }
    Node moved = std::move(m_nodes[index]);
    m_nodes.erase(m_nodes.begin() + static_cast<std::ptrdiff_t>(index));
    moved.layer = layer;
    size_t position = m_nodes.size();
    while (position > 0 && m_nodes[position - 1].layer > layer)
    {
        --position;
    }
    m_nodes.insert(m_nodes.begin() + static_cast<std::ptrdiff_t>(position), std::move(moved));
    AddDamage(Footprint(m_nodes[position]));
}

void Scene::Damage(NodeId node, const Rectangle& part)
{
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size() || !HasContent(m_nodes[index]))
    {
        return;
    }
    const Node& entry = m_nodes[index];
    Region area(part);
    area.Intersect(Area(entry));
    area.Translate(entry.x, entry.y);
    AddDamage(std::move(area));
}

void Scene::SetPainter(NodeId node, const NodePainter* painter, int32_t width, int32_t height)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
    {
        return;
    }
    Node& entry = m_nodes[index];
    const int32_t painted_width = painter != nullptr ? ClampSize(width) : 0;
    const int32_t painted_height = painter != nullptr ? ClampSize(height) : 0;
    const bool same = painter != nullptr && entry.painter == painter &&
                      entry.width == painted_width && entry.height == painted_height;
    if (!same)
    {
        AddDamage(Footprint(entry));
    }
    entry.source = nullptr;
    entry.painter = painter;
    entry.width = painted_width;
    entry.height = painted_height;
    entry.format = Graphics::PixelFormat::PremultipliedArgb;
    if (!same)
    {
        AddDamage(Footprint(entry));
    }
}

void Scene::SetShape(NodeId node, const Region* shape)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
    {
        return;
    }
    Node& entry = m_nodes[index];
    const Region before = Footprint(entry);
    entry.extras.shaped = shape != nullptr;
    entry.extras.shape = shape == nullptr ? Region() : *shape;
    if (shape != nullptr && shape->RectangleCount() > MaximumShapeRectangles)
    {
        entry.extras.shape = Region(shape->Bounds());
    }
    const Region after = Footprint(entry);
    // Pixels in both shapes are drawn as they were.
    Region changed = before;
    changed.Subtract(after);
    Region added = after;
    added.Subtract(before);
    changed.Add(added);
    AddDamage(std::move(changed));
}

void Scene::SetSourceOffset(NodeId node, int32_t x, int32_t y, int32_t width, int32_t height)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
    {
        return;
    }
    Extras& extras = m_nodes[index].extras;
    x = Clamp(x);
    y = Clamp(y);
    width = ClampSize(width);
    height = ClampSize(height);
    if (extras.windowed && extras.window_x == x && extras.window_y == y &&
        extras.window_width == width && extras.window_height == height)
    {
        return;
    }
    AddDamage(Footprint(m_nodes[index]));
    extras.windowed = true;
    extras.window_x = x;
    extras.window_y = y;
    extras.window_width = width;
    extras.window_height = height;
    AddDamage(Footprint(m_nodes[index]));
}

void Scene::SetBottomRadius(NodeId node, int32_t radius)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size())
    {
        return;
    }
    Node& entry = m_nodes[index];
    const int32_t previous = entry.extras.radius;
    radius = static_cast<int32_t>(Larger(0, Smaller(radius, MaximumRadius)));
    if (radius == previous)
    {
        return;
    }
    entry.extras.radius = radius;
    Region squares = CornerSquares(entry, static_cast<int32_t>(Larger(radius, previous)));
    squares.Intersect(Footprint(entry));
    AddDamage(std::move(squares));
}

void Scene::SetVisible(NodeId node, bool visible)
{
    m_visible_valid = false;
    const size_t index = Find(node);
    if (m_painting || index == m_nodes.size() || m_nodes[index].extras.visible == visible)
    {
        return;
    }
    m_nodes[index].extras.visible = visible;
    AddDamage(Footprint(m_nodes[index]));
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
        if (entry.layer == Layer::Effect || entry.layer == Layer::Flight ||
            entry.layer == Layer::Veil || !HasContent(entry) || !entry.extras.visible ||
            !entry.input)
        {
            continue;
        }
        const Rectangle content = ContentRectangle(entry);
        const int64_t dx = static_cast<int64_t>(x) - entry.x;
        const int64_t dy = static_cast<int64_t>(y) - entry.y;
        if (dx < content.x || dy < content.y ||
            dx >= static_cast<int64_t>(content.x) + content.width ||
            dy >= static_cast<int64_t>(content.y) + content.height)
        {
            continue;
        }
        if (entry.extras.input_limited)
        {
            const Rectangle& limit = entry.extras.input_rect;
            if (dx < limit.x || dy < limit.y || dx >= static_cast<int64_t>(limit.x) + limit.width ||
                dy >= static_cast<int64_t>(limit.y) + limit.height)
            {
                continue;
            }
        }
        if (entry.extras.shaped &&
            !entry.extras.shape.Contains(static_cast<int32_t>(dx), static_cast<int32_t>(dy)))
        {
            continue;
        }
        if (entry.extras.radius > 0 &&
            CornerCoverageAt(entry, static_cast<int32_t>(dx), static_cast<int32_t>(dy)) == 0)
        {
            continue;
        }
        return entry.id;
    }
    return 0;
}

std::vector<Region> Scene::VisibleParts(const Region& damage,
                                        const std::vector<uint8_t>* only) const
{
    ++m_visibility_passes;
    std::vector<Region> parts(m_nodes.size());
    Region left = damage;
    for (size_t index = m_nodes.size(); index > 0 && !left.Empty(); --index)
    {
        const Node& entry = m_nodes[index - 1];
        if (!Shows(entry) || (only != nullptr && (*only)[index - 1] == 0))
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

bool Scene::Overlapped(NodeId node, const std::vector<NodeId>& mine) const
{
    const size_t index = Find(node);
    if (index == m_nodes.size() || !Shows(m_nodes[index]))
    {
        return true;
    }
    const Region own = Footprint(m_nodes[index]);
    for (size_t above = index + 1; above < m_nodes.size(); ++above)
    {
        const Node& entry = m_nodes[above];
        if (!Shows(entry) || std::find(mine.begin(), mine.end(), entry.id) != mine.end())
        {
            continue;
        }
        Region shared = Footprint(entry);
        shared.Intersect(own);
        if (!shared.Empty())
        {
            return true;
        }
    }
    return false;
}

std::vector<NodeId> Scene::VisibleNodes() const
{
    if (m_visible_valid)
    {
        return m_visible;
    }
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
    m_visible = visible;
    m_visible_valid = true;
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

void Scene::DrawCorner(Graphics::Canvas& canvas, const Node& node, const Rectangle& part,
                       bool right, int32_t dx, int32_t dy)
{
    Graphics::Surface& target = canvas.Target();
    const int32_t radius = EffectiveRadius(node, node.extras.radius);
    const Rectangle square = CornerSquare(node, radius, right);
    const int32_t width = part.width;
    const int32_t height = part.height;
    const int32_t left = part.x + dx;
    const int32_t top = part.y + dy;
    const auto stride = static_cast<size_t>(target.Width());
    const auto at = [&](int32_t row, int32_t column)
    { return static_cast<size_t>(top + row) * stride + static_cast<size_t>(left + column); };
    // The part lies inside one corner square, which holds at most MaximumRadius squared pixels.
    uint32_t saved[MaximumRadius * MaximumRadius];
    for (int32_t row = 0; row < height; ++row)
    {
        for (int32_t column = 0; column < width; ++column)
        {
            saved[row * width + column] = target.Pixels()[at(row, column)];
        }
    }
    canvas.Save();
    canvas.ClipTo(part);
    canvas.DrawSurfaceFaded(
        *node.source, node.x - (node.extras.windowed ? node.extras.window_x : 0),
        node.y - (node.extras.windowed ? node.extras.window_y : 0), node.opacity);
    canvas.Restore();

    const bool premultiplied = target.Format() == Graphics::PixelFormat::PremultipliedArgb;
    Graphics::CornerCoverage coverage(radius);
    for (int32_t row = 0; row < height; ++row)
    {
        const uint8_t* line = coverage.Row(radius - 1 - (part.y + row - square.y));
        for (int32_t column = 0; column < width; ++column)
        {
            const int32_t offset = part.x + column - square.x;
            const uint32_t alpha = line[right ? radius - 1 - offset : offset];
            if (alpha == 255)
            {
                continue;
            }
            uint32_t& pixel = target.Pixels()[at(row, column)];
            const uint32_t before = saved[row * width + column];
            if (alpha == 0)
            {
                pixel = before;
            }
            else
            {
                pixel = premultiplied ? MixArgb(before, pixel, alpha)
                                      : Graphics::MixPixel(before, pixel, alpha);
            }
        }
    }
}

void Scene::DrawNodes(Graphics::Surface* target, int32_t dx, int32_t dy,
                      const std::vector<Region>& parts)
{
    Graphics::Canvas canvas(*target);
    canvas.Translate(dx, dy);
    for (size_t index = 0; index < m_nodes.size(); ++index)
    {
        const Node& entry = m_nodes[index];
        if (entry.painter != nullptr)
        {
            for (size_t part = 0; part < parts[index].RectangleCount(); ++part)
            {
                // A canvas of its own, so that the painter cannot restore past its clip.
                Graphics::Canvas own(*target);
                own.Translate(dx, dy);
                own.ClipTo(parts[index].RectangleAt(part));
                own.Translate(entry.x, entry.y);
                entry.painter->Paint(own);
            }
            continue;
        }
        const int32_t source_x = entry.x - (entry.extras.windowed ? entry.extras.window_x : 0);
        const int32_t source_y = entry.y - (entry.extras.windowed ? entry.extras.window_y : 0);
        const Region squares =
            entry.extras.radius > 0 ? CornerSquares(entry, entry.extras.radius) : Region();
        for (size_t part = 0; part < parts[index].RectangleCount(); ++part)
        {
            const Rectangle rectangle = parts[index].RectangleAt(part);
            if (squares.Empty())
            {
                canvas.Save();
                canvas.ClipTo(rectangle);
                canvas.DrawSurfaceFaded(*entry.source, source_x, source_y, entry.opacity);
                canvas.Restore();
                continue;
            }
            Region plain(rectangle);
            plain.Subtract(squares);
            for (size_t piece = 0; piece < plain.RectangleCount(); ++piece)
            {
                canvas.Save();
                canvas.ClipTo(plain.RectangleAt(piece));
                canvas.DrawSurfaceFaded(*entry.source, source_x, source_y, entry.opacity);
                canvas.Restore();
            }
            const int32_t radius = EffectiveRadius(entry, entry.extras.radius);
            for (const bool right : {false, true})
            {
                const Rectangle inside =
                    Intersection(rectangle, CornerSquare(entry, radius, right));
                if (!IsEmpty(inside))
                {
                    DrawCorner(canvas, entry, inside, right, dx, dy);
                }
            }
        }
    }
}

Region Scene::Paint(Graphics::Surface* target)
{
    if (m_painting || target == nullptr || !target->Valid() ||
        target->Format() != Graphics::PixelFormat::Xrgb)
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
    // not drawn. A rounded corner's squares are blended, not copied.
    Region black = painted;
    for (size_t index = 0; index < m_nodes.size(); ++index)
    {
        const Node& entry = m_nodes[index];
        if (entry.format == Graphics::PixelFormat::Xrgb && entry.opacity == 255)
        {
            if (entry.extras.radius > 0)
            {
                Region copied = parts[index];
                copied.Subtract(CornerSquares(entry, entry.extras.radius));
                black.Subtract(copied);
            }
            else
            {
                black.Subtract(parts[index]);
            }
        }
    }
    for (size_t index = 0; index < black.RectangleCount(); ++index)
    {
        const Rectangle part = black.RectangleAt(index);
        target->FillRectangle(part.x, part.y, part.width, part.height, 0);
    }

    m_painting = true;
    DrawNodes(target, 0, 0, parts);
    m_painting = false;
    return painted;
}

bool Scene::Snapshot(const NodeId* nodes, size_t count, int32_t x, int32_t y,
                     Graphics::Surface* argb)
{
    return DrawSnapshot(nodes, count, x, y, Graphics::PixelFormat::PremultipliedArgb, argb);
}

bool Scene::SnapshotXrgb(const NodeId* nodes, size_t count, int32_t x, int32_t y,
                         Graphics::Surface* xrgb)
{
    return DrawSnapshot(nodes, count, x, y, Graphics::PixelFormat::Xrgb, xrgb);
}

bool Scene::DrawSnapshot(const NodeId* nodes, size_t count, int32_t x, int32_t y,
                         Graphics::PixelFormat format, Graphics::Surface* target)
{
    if (m_painting || target == nullptr || !target->Valid() || target->Format() != format ||
        (nodes == nullptr && count > 0) || count > MaximumSnapshotNodes)
    {
        return false;
    }
    const Rectangle output = m_output.Bounds();
    if (static_cast<int64_t>(target->Width()) * target->Height() >
        static_cast<int64_t>(output.width) * output.height)
    {
        return false;
    }
    target->Fill(0);
    std::vector<uint8_t> named(m_nodes.size(), 0);
    for (size_t index = 0; index < count; ++index)
    {
        const size_t found = Find(nodes[index]);
        if (found != m_nodes.size())
        {
            named[found] = 1;
        }
    }
    x = Clamp(x);
    y = Clamp(y);
    const std::vector<Region> parts =
        VisibleParts(Region(Rectangle{x, y, target->Width(), target->Height()}), &named);
    m_painting = true;
    DrawNodes(target, -x, -y, parts);
    m_painting = false;
    return true;
}
bool Scene::DrawScaled(NodeId node, const Rectangle& to, const Rectangle& clip,
                       Graphics::Surface* out) const
{
    const size_t index = Find(node);
    if (m_painting || out == nullptr || !out->Valid() || index == m_nodes.size())
    {
        return false;
    }
    const Node& entry = m_nodes[index];
    const Graphics::Surface* source = entry.source;
    if (entry.painter != nullptr || source == nullptr || !source->Valid() ||
        source->Width() != entry.width || source->Height() != entry.height ||
        source->Format() != entry.format)
    {
        return false;
    }
    Rectangle window{0, 0, source->Width(), source->Height()};
    if (entry.extras.windowed)
    {
        window = {entry.extras.window_x, entry.extras.window_y, entry.extras.window_width,
                  entry.extras.window_height};
    }
    Graphics::Canvas canvas(*out);
    canvas.ClipTo(clip);
    canvas.DrawSurfaceScaledFrom(*source, window, to);
    return true;
}

} // namespace FeatherOS::Desktop
