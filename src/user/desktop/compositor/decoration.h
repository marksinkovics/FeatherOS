#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_DECORATION_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_DECORATION_H

#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/geometry.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/glyph_ids.h"
#include "user/ui/tokens.h"

#include <stdint.h>

#include <string>

// The window's decorations as painted scene nodes (design M40 1.2, D3, D4): a shadow, a frame (the
// border, the title bar with its buttons and title, and the content area where the client's
// buffer does not reach) and the client's content. A window costs no pixels of its own: the
// painters draw straight into the target, clipped by the scene.
//
// Every number is the prototype's CSS (`.win`, `.tb`, `.wbtn`, `.hd`) as design 1.2 reads it, and
// every pixel path is integer.
namespace FeatherOS::Desktop
{

// Everything the painters draw from.
struct FrameLook
{
    // The frame's size: the content plus the border and the title bar.
    Wm::Size frame{0, 0};
    // The part of the content rectangle the client's buffer covers, from its top-left; what it
    // does not cover the frame fills with `surface`. A buffer larger than the content is cut.
    Wm::Size buffer{0, 0};
    // Up to the wire's 127 bytes of anything; drawn one code point per glyph.
    std::string title;
    // The window menu button's picture: the app's glyph.
    UI::GlyphId glyph = UI::GlyphId::Shapes;
    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    // The border must be StyleOf(theme, layout).border.
    Wm::FrameStyle style;
    bool focused = false;
    // A window in a zone is square; in Max its button shows Restore.
    Wm::Zone zone = Wm::Zone::None;
    // Only a button changes its look. A press looks as a hover does: the prototype has no
    // `:active` rule for `.wbtn`.
    Wm::Part hovered = Wm::Part::None;
    Wm::Part pressed = Wm::Part::None;

    // The size, the title and everything that changes a pixel.
    bool SameAs(const FrameLook& other) const;
};

// 1 design px, ContrastBorderWidth in the high-contrast themes; `scale` is the interface scale.
Wm::FrameStyle StyleOf(const UI::Theme& theme, Wm::ButtonLayout layout, int32_t scale = 1000);
// The glyph of the app with this app_id (the nine of UI::AppId by the prototype's names); any
// other gets Shapes.
UI::GlyphId GlyphForApp(const char* app_id);
// The tile of the app with this app_id; any other gets the shapes tile of `elements`.
UI::AppTile TileForApp(const char* app_id, const UI::Theme& theme);

// The outer radius: RadiusMedium, 0 in a zone, cut to half the smaller side.
int32_t OuterRadius(const FrameLook& look);
// The outer radius less the border; also what the content's bottom corners are cut to.
int32_t InnerRadius(const FrameLook& look);
// What the content node's bottom radius is: the inner radius, at most half the content's width
// and at most its height.
int32_t ContentRadius(const FrameLook& look);

// `Mix(a, b, p)` of the design: (a * p + b * (100 - p) + 50) / 100 for each channel, opaque.
Graphics::Color Mix(Graphics::Color a, Graphics::Color b, uint32_t percent);
Graphics::Color BorderColor(const FrameLook& look);

// All in the frame's coordinates (origin at its top-left), except where said.
//
// The frame node: the frame less the content, plus the content's two bottom corner squares and
// the content area the buffer leaves bare.
Graphics::Region FrameShape(const FrameLook& look);
// The shape less the four outer corner squares, which the painter leaves partly transparent.
Graphics::Region FrameOpaque(const FrameLook& look);
bool HasShadow(const FrameLook& look);
// Where the shadow node is: the bounds of its shadows (focused: both).
Graphics::Rectangle ShadowRectangle(const FrameLook& look);
// In the shadow node's coordinates: its rectangle less the frame, plus the frame's outer corner
// squares.
Graphics::Region ShadowShape(const FrameLook& look);

class FramePainter : public NodePainter
{
public:
    explicit FramePainter(const FrameLook& look);
    void Paint(Graphics::Canvas& canvas) const override;

private:
    const FrameLook& m_look;
};

class ShadowPainter : public NodePainter
{
public:
    explicit ShadowPainter(const FrameLook& look);
    void Paint(Graphics::Canvas& canvas) const override;

private:
    const FrameLook& m_look;
};

// A window's three nodes in the scene, which a caller creates in the layer it wants and raises
// together (shadow, frame, content).
struct DecorationNodes
{
    NodeId shadow = 0;
    NodeId frame = 0;
    NodeId content = 0;
};

// Holds the look and the painters the scene borrows, so it must outlive the nodes' use of them
// and must not move.
class WindowDecoration
{
public:
    WindowDecoration();
    WindowDecoration(const WindowDecoration&) = delete;
    WindowDecoration& operator=(const WindowDecoration&) = delete;

    const FrameLook& Look() const;
    // Applies the look to the nodes with the frame's top-left at (x, y): painters, shapes, opaque
    // areas, positions, the content's source window and radius. A look that differs from the
    // last applied one damages the painted nodes whole. `content` (borrowed, null for none) is
    // the client's buffer; its size must be look.buffer's. An empty frame hides all three.
    void Apply(Scene& scene, const DecorationNodes& nodes, int32_t x, int32_t y,
               const FrameLook& look, const Graphics::Surface* content);
    // To the top of the layer, in the order that keeps the shadow below the frame below the
    // content.
    static void Raise(Scene& scene, const DecorationNodes& nodes);

private:
    FrameLook m_look;
    FramePainter m_frame;
    ShadowPainter m_shadow;
    bool m_applied = false;
};

} // namespace FeatherOS::Desktop

#endif
