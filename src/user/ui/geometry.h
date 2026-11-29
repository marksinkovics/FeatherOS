#ifndef FEATHEROS_USER_UI_GEOMETRY_H
#define FEATHEROS_USER_UI_GEOMETRY_H

#include "../graphics/dirty_region.h"

#include <stdint.h>

namespace FeatherOS::UI
{

using Graphics::Rectangle;

struct Point
{
    int32_t x;
    int32_t y;
};

struct Size
{
    int32_t width;
    int32_t height;

    bool operator==(const Size&) const = default;
};

struct Insets
{
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

constexpr int32_t Unbounded = -1;

// Sums of 32-bit coordinates are done in 64 bits and saturate on the way back.
constexpr int32_t Saturate(int64_t value)
{
    return value > INT32_MAX ? INT32_MAX
                             : (value < INT32_MIN ? INT32_MIN : static_cast<int32_t>(value));
}

} // namespace FeatherOS::UI

#endif
