#ifndef FEATHEROS_USER_DESKTOP_SCENE_SCENE_H
#define FEATHEROS_USER_DESKTOP_SCENE_SCENE_H

#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace FeatherOS::Desktop
{

enum class Layer : uint8_t
{
    Background,
    Normal,
    Overlay,
};

using NodeId = uint32_t; // 0 is none

// Surfaces placed at positions, stacked in layers, painted into a target with the damage kept
// between paints. Every call with an unknown node does nothing. Positions are clamped to
// +-Graphics::Region::Limit and so are the output's size and every region passed in.
//
// A node's pixels follow from the scene alone, never from what the target held, so painting the
// damage gives the same picture as painting the whole output (I1). A source whose size or format
// changed behind the scene's back is not drawn until SetSource names it again.
class Scene
{
public:
    // Damages the whole output.
    void SetOutput(int32_t width, int32_t height);
    // On top of its layer, hidden, at (0, 0), opaque.
    NodeId Add(Layer layer);
    void Remove(NodeId node);
    // Borrowed. Null, or an invalid surface, hides the node. The same size and format keeps the
    // damage to what Damage said; anything else damages the old and the new area.
    void SetSource(NodeId node, const Graphics::Surface* source);
    // Node coordinates. Only an ARGB source at full opacity claims opaque pixels: below the claimed
    // area nothing is drawn, and the area is blended over black. An XRGB source is opaque whole.
    void SetOpaque(NodeId node, const Graphics::Region& region);
    void SetPosition(NodeId node, int32_t x, int32_t y);
    void SetOpacity(NodeId node, uint8_t opacity);
    // A node with input off is drawn but never returned by NodeAt (a tooltip). On by default.
    void SetInput(NodeId node, bool input);
    // To the top of its layer.
    void Raise(NodeId node);
    // Node coordinates.
    void Damage(NodeId node, const Graphics::Rectangle& part);

    // The topmost node with a source and input whose rectangle holds the point, whatever its
    // opacity and the output's size; nodes of the Background layer are never returned. 0 when
    // there is none.
    NodeId NodeAt(int32_t x, int32_t y) const;
    // True when painting the whole output would draw nothing of the node: it is hidden, off the
    // output, fully transparent or entirely under opaque parts above.
    bool Covered(NodeId node) const;
    // The nodes Covered says no for, sorted by number, from one pass over the scene however many
    // there are: asking Covered for each of n nodes costs n passes.
    std::vector<NodeId> VisibleNodes() const;
    // How many passes over the scene the visibility questions have made, for tests that count work.
    uint64_t VisibilityPasses() const;

    // The damage is kept as a region of at most this many rectangles; past that it becomes its
    // bounding box, which paints more but never less.
    static constexpr size_t MaxDamageRectangles = 128;
    // Inside the output.
    const Graphics::Region& Damaged() const;
    // Paints the damage inside the output and the target into an XRGB target, clears the damage,
    // and returns what it painted. Nothing outside that is written. A target that is not a valid
    // XRGB surface paints nothing and keeps the damage.
    Graphics::Region Paint(Graphics::Surface* target);

private:
    struct Node
    {
        NodeId id;
        Layer layer;
        const Graphics::Surface* source;
        int32_t width;
        int32_t height;
        Graphics::PixelFormat format;
        Graphics::Region opaque;
        int32_t x;
        int32_t y;
        uint8_t opacity;
        bool input = true;
    };

    size_t Find(NodeId node) const;
    bool Shows(const Node& node) const;
    Graphics::Region Footprint(const Node& node) const;
    Graphics::Region OpaqueArea(const Node& node) const;
    void AddDamage(Graphics::Region region);
    std::vector<Graphics::Region> VisibleParts(const Graphics::Region& damage) const;

    std::vector<Node> m_nodes; // bottom to top
    Graphics::Region m_damage;
    Graphics::Region m_output;
    NodeId m_last = 0;
    mutable uint64_t m_visibility_passes = 0;
};

} // namespace FeatherOS::Desktop

#endif
