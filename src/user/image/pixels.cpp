#include "pixels.h"

#include "../graphics/surface.h"

namespace FeatherOS::Image
{

uint8_t ScaleSample(uint32_t value, uint32_t depth)
{
    switch (depth)
    {
    case 1:
        return static_cast<uint8_t>((value & 0x1) * 255);
    case 2:
        return static_cast<uint8_t>((value & 0x3) * 85);
    case 4:
        return static_cast<uint8_t>((value & 0xF) * 17);
    case 16:
        return static_cast<uint8_t>((value >> 8) & 0xFF);
    default:
        return static_cast<uint8_t>(value & 0xFF);
    }
}

uint32_t PackPremultiplied(uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha)
{
    if (alpha != 255)
    {
        red = (red * alpha + 127) / 255;
        green = (green * alpha + 127) / 255;
        blue = (blue * alpha + 127) / 255;
    }
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

size_t EffectiveMaximum(int32_t limit)
{
    if (limit < 0)
    {
        return 0;
    }
    return limit < Graphics::MaximumDimension ? static_cast<size_t>(limit)
                                              : static_cast<size_t>(Graphics::MaximumDimension);
}

} // namespace FeatherOS::Image
