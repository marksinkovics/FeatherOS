#ifndef FEATHEROS_USER_DESKTOP_SCENE_SCENE_H
#define FEATHEROS_USER_DESKTOP_SCENE_SCENE_H

#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace FeatherOS::Graphics
{
class Canvas;
}

namespace FeatherOS::Desktop
{

// Bottom to top, after the prototype's z-index (M42 1.3). Desktop is the shell's icons, below the
// windows; Effect (snap preview, snapshots) is above them, then the shell's Dock, then Flight (the
// outline between a window and its dock item), the Bar, Fullscreen (the one window that has the
// focus and the whole screen, M44 F1a), Overlay (popups and popovers), Notice, Top (window menu,
// switcher, overview) and Modal. Above Modal come Lock (the curtain and the lock's
// layers, M43 1.2) and Veil (the boot handover). NodeAt ignores Background, Effect, Flight and
// Veil.
enum class Layer : uint8_t
{
    Background,
    Desktop,
    Normal,
    Effect,
    Dock,
    Flight,
    Bar,
    Fullscreen,
    Overlay,
    Notice,
    Top,
    Modal,
    Lock,
    Veil,
};

using NodeId = uint32_t; // 0 is none

// Code that draws a node. It must be a pure function of the node's own coordinates: the same
// pixels whatever the clip, since the scene calls it once per visible rectangle and a later paint
// calls it for other rectangles. It reads nothing from the target. Inside the node's opaque claim
// it must write every pixel (opaque colours); outside, it blends over what is below.
class NodePainter
{
public:
    virtual ~NodePainter() = default;

    // The canvas's origin is the node's. Its clip is one rectangle inside the node's shape and the
    // damage, and a Restore past what the painter saved cannot widen it. A painter that writes
    // through Canvas::Target() is outside the contract. While it runs, every call that changes the
    // scene (and Paint and Snapshot) does nothing.
    virtual void Paint(Graphics::Canvas& canvas) const = 0;
};

// Surfaces placed at positions, stacked in layers, painted into a target with the damage kept
// between paints. Every call with an unknown node does nothing. Positions are clamped to
// +-Graphics::Region::Limit and so are the output's size and every region passed in.
//
// A node's pixels follow from the scene alone, never from what the target held, so painting the
// damage gives the same picture as painting the whole output (I1). A source whose size or format
// changed behind the scene's back is not drawn until SetSource names it again.
//
// A node shows a source or a painter, never both: SetSource and SetPainter each replace the other.
// Node coordinates have their origin at the node's top-left; for a node with a source offset they
// are the window's, not the source's.
class Scene
{
public:
    // The most rectangles a shape keeps; a shape with more is replaced by its bounds.
    static constexpr size_t MaximumShapeRectangles = 256;
    // The most nodes one Snapshot names.
    static constexpr size_t MaximumSnapshotNodes = 4096;
    // The largest bottom radius of a source.
    static constexpr int32_t MaximumRadius = 16;

    // Damages the whole output.
    void SetOutput(int32_t width, int32_t height);
    // On top of its layer, hidden, at (0, 0), opaque.
    NodeId Add(Layer layer);
    void Remove(NodeId node);
    // Borrowed. Null, or an invalid surface, hides the node. The same size and format keeps the
    // damage to what Damage said; anything else damages the old and the new area.
    void SetSource(NodeId node, const Graphics::Surface* source);
    // Borrowed, a width x height node (each clamped to 0 to Region::Limit); null hides the node.
    // The same painter and size keeps the damage to what Damage said. A painter's node is opaque
    // only where SetOpaque says, ignores SetOpacity (it is drawn at 255) and takes no radius.
    void SetPainter(NodeId node, const NodePainter* painter, int32_t width, int32_t height);
    // Node coordinates. Only an ARGB source or a painter at full opacity claims opaque pixels:
    // below the claimed area nothing is drawn, and the area is blended over black. An XRGB source
    // is opaque whole. Only what the node draws can be opaque: the claim is cut to the node's
    // shape, its source window and what its rounded corners leave.
    void SetOpaque(NodeId node, const Graphics::Region& region);
    void SetPosition(NodeId node, int32_t x, int32_t y);
    void SetOpacity(NodeId node, uint8_t opacity);
    // A node with input off is drawn but never returned by NodeAt (a tooltip). On by default.
    void SetInput(NodeId node, bool input);
    // NodeAt returns the node only inside this rectangle (node coordinates): a layer's shadow is
    // drawn and takes no input. An empty rectangle takes none. Cleared by ClearInputRect.
    void SetInputRect(NodeId node, const Graphics::Rectangle& rectangle);
    void ClearInputRect(NodeId node);
    // To the top of its layer.
    void Raise(NodeId node);
    // To the top of another layer; damages the node's footprint, which is the same where it stays.
    void SetLayer(NodeId node, Layer layer);
    // Node coordinates, cut to what the node draws.
    void Damage(NodeId node, const Graphics::Rectangle& part);

    // Node coordinates; null restores the node's rectangle. Bounds painting, opacity, damage and
    // NodeAt. A moved shaped node damages its old and new shape, not its rectangle.
    void SetShape(NodeId node, const Graphics::Region* shape);
    // Shows a width x height window (each clamped to 0 to Region::Limit) of the source from (x, y):
    // node pixel (px, py) is source pixel (x + px, y + py), and what the source does not cover is
    // not drawn. It stays when the source is replaced; it is how a too large or too small buffer is
    // clipped. Painters ignore it.
    void SetSourceOffset(NodeId node, int32_t x, int32_t y, int32_t width, int32_t height);
    // Cuts the two bottom corners of a source (of its window, if it has one) to a quarter disc: 0
    // to MaximumRadius, at most half the width and at most the height. Those squares leave the
    // opaque area, and are painted by saving the target, drawing, and blending the saved pixels
    // back with the inverse of the corner's coverage.
    void SetBottomRadius(NodeId node, int32_t radius);
    // A node that is not visible is not drawn, not hit and not in a snapshot, and keeps its state.
    void SetVisible(NodeId node, bool visible);

    // The topmost visible node with input and a source or a painter that draws the point (inside
    // its shape and its window, and not where a rounded corner covers nothing), whatever its
    // opacity and the output's size; nodes of the Background, Effect and Flight layers are never
    // returned.
    // 0 when there is none.
    NodeId NodeAt(int32_t x, int32_t y) const;
    // True when painting the whole output would draw nothing of the node: it is hidden, off the
    // output, fully transparent or entirely under opaque parts above. A painter and a rounded
    // corner count as drawing wherever they might.
    bool Covered(NodeId node) const;
    // True when some node drawn above `node`, other than those in `mine`, may draw over any of
    // it, however transparent: what the user sees of `node` may not be all its own. A hidden or
    // unknown `node` counts as overlapped.
    bool Overlapped(NodeId node, const std::vector<NodeId>& mine) const;
    // The nodes Covered says no for, sorted by number, from one pass over the scene however many
    // there are: asking Covered for each of n nodes costs n passes. The answer is kept until a call
    // changes a node, so asking again between two such calls costs no pass (a source that changed
    // behind the scene's back is not noticed until then either).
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

    // Draws the named nodes, bottom to top, into `argb` after clearing it, with the scene point
    // (x, y) at its pixel (0, 0). Nothing refers to a source or a painter afterwards. Unknown and
    // invisible nodes are left out; the others are drawn as Paint would, over transparency. False,
    // and `argb` untouched, for a surface that is not valid premultiplied ARGB, one with more
    // pixels than the output, a null list, more than MaximumSnapshotNodes names, or a call made
    // from a painter.
    bool Snapshot(const NodeId* nodes, size_t count, int32_t x, int32_t y, Graphics::Surface* argb);
    // The same into an XRGB surface. A blend into ARGB rounds twice, so only this one gives
    // Paint's pixels.
    bool SnapshotXrgb(const NodeId* nodes, size_t count, int32_t x, int32_t y,
                      Graphics::Surface* xrgb);

    // Draws the node's source, cut to its window, scaled so that the whole window fills `to`, into
    // `out` and inside `clip` (both in `out`'s pixels): a destination pixel is the mean of the
    // source pixels it covers, and one the source does not reach is left as it was, so the caller
    // fills those first. A pixel does not depend on the clip, so pieces drawn one after another
    // meet. It reads the source the node has now, never more than its pixels, copies none of it
    // and keeps no reference; the node need not be visible. False, and `out` untouched, for a
    // call from a painter, an unknown node, a painter's node, one with no source or one whose
    // source changed size or format behind the scene's back, or an `out` that is not valid.
    bool DrawScaled(NodeId node, const Graphics::Rectangle& to, const Graphics::Rectangle& clip,
                    Graphics::Surface* out) const;

private:
    // What the additions put on a node, in one member so that other additions do not touch it.
    struct Extras
    {
        bool visible = true;
        bool windowed = false;
        int32_t window_x = 0;
        int32_t window_y = 0;
        int32_t window_width = 0;
        int32_t window_height = 0;
        int32_t radius = 0;
        bool shaped = false;
        Graphics::Region shape;
        bool input_limited = false;
        Graphics::Rectangle input_rect{0, 0, 0, 0};
    };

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
        const NodePainter* painter = nullptr;
        Extras extras;
        bool input = true;
    };

    size_t Find(NodeId node) const;
    bool Shows(const Node& node) const;
    Graphics::Region Footprint(const Node& node) const;
    Graphics::Region OpaqueArea(const Node& node) const;
    void AddDamage(Graphics::Region region);
    // `only`, when given, has one entry per node and leaves out those that are 0.
    std::vector<Graphics::Region> VisibleParts(const Graphics::Region& damage,
                                               const std::vector<uint8_t>* only = nullptr) const;

    static bool HasContent(const Node& node);
    static uint8_t DrawnOpacity(const Node& node);
    // The node's rectangle, which a radius is taken from, and where its content draws, in node
    // coordinates.
    static Graphics::Rectangle NodeRectangle(const Node& node);
    static Graphics::Rectangle ContentRectangle(const Node& node);
    // What the node draws, in node coordinates.
    static Graphics::Region Area(const Node& node);
    static int32_t EffectiveRadius(const Node& node, int32_t radius);
    // One bottom corner's square for an effective radius, and both, in scene coordinates.
    static Graphics::Rectangle CornerSquare(const Node& node, int32_t radius, bool right);
    static Graphics::Region CornerSquares(const Node& node, int32_t radius);
    // 255 outside the rounded corners.
    static uint32_t CornerCoverageAt(const Node& node, int32_t x, int32_t y);
    void DrawCorner(Graphics::Canvas& canvas, const Node& node, const Graphics::Rectangle& part,
                    bool right, int32_t dx, int32_t dy);
    bool DrawSnapshot(const NodeId* nodes, size_t count, int32_t x, int32_t y,
                      Graphics::PixelFormat format, Graphics::Surface* target);
    // Scene coordinates are drawn at (x + dx, y + dy) in the target.
    void DrawNodes(Graphics::Surface* target, int32_t dx, int32_t dy,
                   const std::vector<Graphics::Region>& parts);

    std::vector<Node> m_nodes; // bottom to top
    Graphics::Region m_damage;
    Graphics::Region m_output;
    NodeId m_last = 0;
    bool m_painting = false;
    mutable uint64_t m_visibility_passes = 0;
    mutable bool m_visible_valid = false;
    mutable std::vector<NodeId> m_visible;
};

} // namespace FeatherOS::Desktop

#endif
