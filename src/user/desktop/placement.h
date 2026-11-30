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

} // namespace FeatherOS::Desktop

#endif
