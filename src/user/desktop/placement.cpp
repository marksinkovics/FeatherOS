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

constexpr uint32_t EdgeLeft = 1;
constexpr uint32_t EdgeTop = 2;
constexpr uint32_t EdgeRight = 4;
constexpr uint32_t EdgeBottom = 8;

struct Axis
{
    int64_t box_position;
    int64_t box_length;
};

Axis PlaceAxis(bool low, bool high, int64_t margin_low, int64_t margin_high, int64_t inset_low,
               int64_t inset_high, int64_t buffer, int64_t output)
{
    if (low && high)
    {
        return {margin_low, NonNegative(output - margin_low - margin_high)};
    }
    const int64_t length = NonNegative(buffer - inset_low - inset_high);
    if (low)
    {
        return {margin_low, length};
    }
    if (high)
    {
        return {output - margin_high - length, length};
    }
    // Floor, not truncation, so a box larger than the output hangs over both sides alike.
    return {(output - length) >> 1, length};
}

int32_t SpanOf(bool low, bool high, int64_t margin_low, int64_t margin_high, int64_t inset_low,
               int64_t inset_high, int64_t output)
{
    if (!low || !high)
    {
        return 0;
    }
    return static_cast<int32_t>(NonNegative(output - margin_low - margin_high) + inset_low +
                                inset_high);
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
    case PopupSide::Right:
        x = anchor_right + MenuGap;
        y = anchor.y;
        // Flips to the left only when that side has room; else the clamp below applies.
        if (x + box_width > int64_t{output.x} + output_width - clamp &&
            int64_t{anchor.x} - box_width - MenuGap >= int64_t{output.x} + clamp)
        {
            x = int64_t{anchor.x} - box_width - MenuGap;
        }
        break;
    case PopupSide::Left:
        x = int64_t{anchor.x} - box_width - MenuGap;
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

LayerPlace PlaceLayer(const LayerRules& rules, int32_t buffer_width, int32_t buffer_height,
                      int32_t output_width, int32_t output_height)
{
    const Sides inset = {static_cast<int32_t>(NonNegative(rules.inset.left)),
                         static_cast<int32_t>(NonNegative(rules.inset.top)),
                         static_cast<int32_t>(NonNegative(rules.inset.right)),
                         static_cast<int32_t>(NonNegative(rules.inset.bottom))};
    const Axis across =
        PlaceAxis((rules.edges & EdgeLeft) != 0, (rules.edges & EdgeRight) != 0, rules.margin.left,
                  rules.margin.right, inset.left, inset.right, buffer_width, output_width);
    const Axis down =
        PlaceAxis((rules.edges & EdgeTop) != 0, (rules.edges & EdgeBottom) != 0, rules.margin.top,
                  rules.margin.bottom, inset.top, inset.bottom, buffer_height, output_height);
    LayerPlace place;
    place.x = Narrow(across.box_position - inset.left);
    place.y = Narrow(down.box_position - inset.top);
    place.box = Graphics::Rectangle{Narrow(across.box_position), Narrow(down.box_position),
                                    Narrow(across.box_length), Narrow(down.box_length)};
    place.input = Graphics::Rectangle{inset.left, inset.top, place.box.width, place.box.height};
    return place;
}

LayerSize SpannedSize(const LayerRules& rules, int32_t output_width, int32_t output_height)
{
    return LayerSize{SpanOf((rules.edges & EdgeLeft) != 0, (rules.edges & EdgeRight) != 0,
                            rules.margin.left, rules.margin.right, NonNegative(rules.inset.left),
                            NonNegative(rules.inset.right), output_width),
                     SpanOf((rules.edges & EdgeTop) != 0, (rules.edges & EdgeBottom) != 0,
                            rules.margin.top, rules.margin.bottom, NonNegative(rules.inset.top),
                            NonNegative(rules.inset.bottom), output_height)};
}

Sides ReservedBy(uint32_t edges, uint32_t exclusive)
{
    Sides sides = {0, 0, 0, 0};
    const auto size = static_cast<int32_t>(exclusive);
    const bool left = (edges & EdgeLeft) != 0;
    const bool top = (edges & EdgeTop) != 0;
    const bool right = (edges & EdgeRight) != 0;
    const bool bottom = (edges & EdgeBottom) != 0;
    const int count = int{left} + int{top} + int{right} + int{bottom};
    if (exclusive == 0 || (count != 1 && count != 3))
    {
        return sides;
    }
    // Three edges: the one whose opposite is not named is the reserved one.
    if (count == 1 ? left : (!right))
    {
        sides.left = size;
    }
    else if (count == 1 ? top : (!bottom))
    {
        sides.top = size;
    }
    else if (count == 1 ? right : (!left))
    {
        sides.right = size;
    }
    else
    {
        sides.bottom = size;
    }
    return sides;
}

} // namespace FeatherOS::Desktop
