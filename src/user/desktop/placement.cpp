#include "user/desktop/placement.h"

namespace FeatherOS::Desktop
{

namespace
{

constexpr int64_t MenuGap = 3;
constexpr int64_t MenuClamp = 6;
constexpr int64_t TipGap = 6;
constexpr int64_t TipClamp = 4;

int64_t NonNegative(int64_t value)
{
    return value < 0 ? 0 : value;
}

// A box edge at `position`, `size` long, kept `margin` inside [low, low + extent]. The far edge is
// applied first and the near one wins.
int64_t Clamp(int64_t position, int64_t size, int64_t low, int64_t extent, int64_t margin)
{
    int64_t result = position;
    const int64_t far_limit = low + extent - size - margin;
    if (result > far_limit)
    {
        result = far_limit;
    }
    if (result < low + margin)
    {
        result = low + margin;
    }
    return result;
}

int32_t Narrow(int64_t value)
{
    return static_cast<int32_t>(value < INT32_MIN ? INT32_MIN
                                                  : (value > INT32_MAX ? INT32_MAX : value));
}

} // namespace

PopupPosition PlacePopup(const Graphics::Rectangle& anchor, int32_t buffer_width,
                         int32_t buffer_height, const PopupMargin& margin,
                         const Graphics::Rectangle& output, PopupSide side)
{
    const int64_t left = NonNegative(margin.left);
    const int64_t top = NonNegative(margin.top);
    const int64_t right = NonNegative(margin.right);
    const int64_t bottom = NonNegative(margin.bottom);
    const int64_t box_width = NonNegative(int64_t{buffer_width} - left - right);
    const int64_t box_height = NonNegative(int64_t{buffer_height} - top - bottom);

    const int64_t anchor_width = NonNegative(anchor.width);
    const int64_t anchor_height = NonNegative(anchor.height);
    const int64_t anchor_right = int64_t{anchor.x} + anchor_width;
    const int64_t anchor_bottom = int64_t{anchor.y} + anchor_height;
    const int64_t output_width = NonNegative(output.width);
    const int64_t output_height = NonNegative(output.height);

    int64_t x = anchor.x;
    int64_t y = anchor_bottom + MenuGap;
    int64_t clamp = MenuClamp;
    switch (side)
    {
    case PopupSide::Below:
        break;
    case PopupSide::BelowRight:
        x = anchor_right - box_width;
        break;
    case PopupSide::Corner:
        y = anchor.y;
        break;
    case PopupSide::Above:
        clamp = TipClamp;
        // Floor, not truncation, so a box wider than the anchor is centred the same on both sides.
        x = anchor.x + ((anchor_width - box_width) >> 1);
        y = int64_t{anchor.y} - box_height - TipGap;
        if (y < int64_t{output.y} + TipClamp)
        {
            y = anchor_bottom + TipGap;
        }
        break;
    }
    x = Clamp(x, box_width, output.x, output_width, clamp);
    y = Clamp(y, box_height, output.y, output_height, clamp);
    return PopupPosition{Narrow(x - left), Narrow(y - top)};
}

} // namespace FeatherOS::Desktop
