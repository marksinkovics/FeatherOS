#ifndef FEATHEROS_USER_DESKTOP_PLACEMENT_H
#define FEATHEROS_USER_DESKTOP_PLACEMENT_H

#include "user/graphics/dirty_region.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// The values are PlacePopup::side on the wire.
enum class PopupSide : uint32_t
{
    Below = 1,      // 3 px under the anchor, its left edge at the anchor's
    BelowRight = 2, // 3 px under the anchor, its right edge at the anchor's
    Corner = 3,     // at the anchor's top-left corner (a context menu)
    Above = 4,      // a tooltip: centred, 6 px above, below when there is no room
    Right = 5,      // 3 px right of the anchor, its top at the anchor's (a dock at the left)
    Left = 6,       // 3 px left of the anchor, its top at the anchor's (a dock at the right)
};

// The shadow around a popup: part of its buffer, not of the box that is placed.
struct PopupMargin
{
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

struct PopupPosition
{
    int32_t x;
    int32_t y;
};

// D14, M41 1.8.1. The top-left of a popup's buffer, with all arithmetic in 64 bits: the box is the
// buffer less its margins (a margin below 0 counts as 0, margins beyond the buffer leave a box of
// 0), the anchor's negative size counts as 0. The box goes to the side's place and is then clamped
// inside the output (6 px, tooltips 4): first its far edge, then its near edge, so a box larger
// than the output has its top-left corner inside and the rest outside. It never flips, but for a
// tooltip with no room above. The result is cut to the int32_t range.
PopupPosition PlacePopup(const Graphics::Rectangle& anchor, int32_t buffer_width,
                         int32_t buffer_height, const PopupMargin& margin,
                         const Graphics::Rectangle& output, PopupSide side);

// The four sides of a box: a layer's margins, its shadow, and what it reserves.
using Sides = PopupMargin;

// What SetLayer says about where a layer goes (M42 1.3). `edges` is the wire's: 1 left, 2 top,
// 4 right, 8 bottom. The inset is the shadow's part of the buffer, the box is the rest.
struct LayerRules
{
    uint32_t edges;
    Sides margin;
    Sides inset;
};

struct LayerPlace
{
    // The buffer's top-left in the output.
    int32_t x;
    int32_t y;
    // The box in the output, and in the buffer's own coordinates (what takes input).
    Graphics::Rectangle box;
    Graphics::Rectangle input;
};

// With all arithmetic in 64 bits. Both edges of an axis: the box is the output less the margins
// (never negative); one edge: the box's side is that margin from the output's; none: centred
// (rounded down). A margin may be negative, which puts the box beyond the output (the dock's
// slide). On an axis the buffer spans, its size beyond the box is the program's.
LayerPlace PlaceLayer(const LayerRules& rules, int32_t buffer_width, int32_t buffer_height,
                      int32_t output_width, int32_t output_height);

struct LayerSize
{
    int32_t width;
    int32_t height;
};

// The buffer a layer wants on an axis it spans (the output less the margins, plus the insets), the
// Configure's size; 0 on an axis it does not span.
LayerSize SpannedSize(const LayerRules& rules, int32_t output_width, int32_t output_height);

// What a layer takes from the work area: `exclusive` pixels on its one edge, or the odd edge of
// three (a bar spans left, top and right and reserves the top). Nothing for any other set of edges.
Sides ReservedBy(uint32_t edges, uint32_t exclusive);

} // namespace FeatherOS::Desktop

#endif
