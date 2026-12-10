#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_EFFECTS_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_EFFECTS_H

#include "user/desktop/scene/scene.h"
#include "user/graphics/color.h"
#include "user/graphics/dirty_region.h"
#include "user/graphics/surface.h"
#include "user/ui/tokens.h"

#include <stdint.h>

#include <memory>
#include <vector>

// What the compositor draws over the windows that is no window's (design M40 1.6): the snap
// preview, as one painted node in the Effect layer, and the snapshot a fade moves. `guirender` and
// the tests draw the same.
namespace FeatherOS::Desktop
{

// The zone a title drag would snap to: the prototype's `#snap`, a 2 px `accent` border of radius
// 6 round `accent` at 16%. It appears and goes at once; A4b gives its edges their 80 ms.
class SnapPreview final : public NodePainter
{
public:
    SnapPreview() = default;
    SnapPreview(const SnapPreview&) = delete;
    SnapPreview& operator=(const SnapPreview&) = delete;

    // Shows the preview over `zone`, in the output's coordinates, in the theme's accent. The node
    // is damaged only where the picture changes. The scene borrows this object until Hide.
    void Show(Scene& scene, NodeId node, const Graphics::Rectangle& zone, const UI::Theme& theme,
              int32_t scale = 1000);
    void Hide(Scene& scene, NodeId node);
    bool Shown() const;
    const Graphics::Rectangle& Zone() const;

    // The canvas's origin is the zone's top-left.
    void Paint(Graphics::Canvas& canvas) const override;

private:
    Graphics::Rectangle m_zone{0, 0, 0, 0};
    Graphics::Color m_accent = 0;
    int32_t m_scale = 1000;
    bool m_shown = false;
};

// The outline that flies between a window and its dock item when it is minimized or restored (the
// prototype's `flight`): a 2 px `accent` border of radius 6, one shaped node of the Effect layer.
// The node's shape is the border and nothing else (the four strips of the rectangle's edges, as
// wide as the radius so that the corner arcs lie inside them), so a flight that moves damages only
// those and never the window it flies over. The scene borrows this object until Hide.
class OutlineFlight final : public NodePainter
{
public:
    OutlineFlight() = default;
    OutlineFlight(const OutlineFlight&) = delete;
    OutlineFlight& operator=(const OutlineFlight&) = delete;

    // The outline's rectangle, in the output's coordinates; one with no area hides it.
    void Show(Scene& scene, NodeId node, const Graphics::Rectangle& rectangle,
              const UI::Theme& theme, int32_t scale = 1000);
    void Hide(Scene& scene, NodeId node);
    bool Shown() const;
    // The outline's shape in its own coordinates.
    static Graphics::Region ShapeOf(int32_t width, int32_t height, int32_t scale = 1000);

    void Paint(Graphics::Canvas& canvas) const override;

private:
    Graphics::Rectangle m_rectangle{0, 0, 0, 0};
    Graphics::Color m_accent = 0;
    int32_t m_scale = 1000;
    bool m_shown = false;
};

// The flat tint under a modal layer (M42 D5): one painted node of the layer's own scene layer the
// size of the output, so that no ARGB buffer of that size exists. The scene borrows this object
// until the node goes.
class ScrimPainter final : public NodePainter
{
public:
    ScrimPainter() = default;
    ScrimPainter(const ScrimPainter&) = delete;
    ScrimPainter& operator=(const ScrimPainter&) = delete;

    // 0xAARRGGBB with straight alpha.
    void SetColor(Graphics::Color color);
    Graphics::Color Color() const;

    void Paint(Graphics::Canvas& canvas) const override;

private:
    Graphics::Color m_color = 0;
};

// The reader's highlight (design 2.3 rule 9): a border of `border` pixels inside its node and
// nothing else, so one node of the Overlay layer shows it over whatever lies below.
class RingPainter final : public NodePainter
{
public:
    RingPainter() = default;
    RingPainter(const RingPainter&) = delete;
    RingPainter& operator=(const RingPainter&) = delete;

    void Set(int32_t width, int32_t height, int32_t border, Graphics::Color color);
    void Paint(Graphics::Canvas& canvas) const override;

private:
    int32_t m_width = 0;
    int32_t m_height = 0;
    int32_t m_border = 0;
    Graphics::Color m_color = 0;
};

// The pixels of some nodes, drawn once into an ARGB surface of the compositor's own (design D9,
// I13) and shown by one node of the Effect layer that the caller owns. It holds nothing of a
// client: the nodes are drawn when Capture is called and never read again, so what they showed may
// go (a window unmapped, a client gone) the moment Capture returns. The scene borrows the surface
// from Show until Release, so Release comes before the scene or the node goes.
class SnapshotFade
{
public:
    SnapshotFade() = default;
    SnapshotFade(const SnapshotFade&) = delete;
    SnapshotFade& operator=(const SnapshotFade&) = delete;

    // Draws `nodes`, bottom to top, cut to `box` and to the output, which spans (0, 0) to its size.
    // False, and nothing held, when that leaves no pixel or the scene refuses (a call made from a
    // painter, a box with more pixels than the output) or one is held already: the scene may still
    // borrow it, so Release comes first.
    bool Capture(Scene& scene, const std::vector<NodeId>& nodes, const Graphics::Rectangle& box,
                 int32_t output_width, int32_t output_height);
    bool Held() const;
    // What Capture drew, in the output's coordinates.
    const Graphics::Rectangle& Box() const;
    // Pixels held, 0 for none.
    uint64_t Pixels() const;
    // Pixels of the storage kept for the next Capture, held or not (4 bytes each): the largest one
    // drawn since the last Trim, never more than the output had. 0 for none.
    uint64_t KeptPixels() const;

    // Puts the picture on `node` with its top-left at (x, y), at the opacity. Nothing damages but
    // what moves or fades.
    void Show(Scene& scene, NodeId node, int32_t x, int32_t y, uint8_t opacity);
    // The node stops showing it and the memory goes.
    void Release(Scene& scene, NodeId node);
    // Gives the kept storage back (an output change, no memory for a client). Does nothing while a
    // snapshot is held: the scene may still borrow it.
    void Trim();

private:
    // Release keeps the memory: the next Capture draws a surface of its size over it when it
    // fits, so a transition touches no fresh pages. Scene::Snapshot clears what it draws into.
    std::unique_ptr<Graphics::Surface> m_storage;
    std::unique_ptr<Graphics::Surface> m_surface;
    Graphics::Rectangle m_box{0, 0, 0, 0};
};

} // namespace FeatherOS::Desktop

#endif
