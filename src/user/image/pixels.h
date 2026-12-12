#ifndef FEATHEROS_USER_IMAGE_PIXELS_H
#define FEATHEROS_USER_IMAGE_PIXELS_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Image
{

// `value` holds a sample of `depth` bits (1, 2, 4, 8 or 16). Depths below 8 scale to the full range
// (x255, x85, x17) and 16 keeps the high byte.
uint8_t ScaleSample(uint32_t value, uint32_t depth);

// c' = (c * a + 127) / 255 per channel, packed as premultiplied ARGB.
uint32_t PackPremultiplied(uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha);

// A Limits side clamped to 0 .. Graphics::MaximumDimension.
size_t EffectiveMaximum(int32_t limit);

} // namespace FeatherOS::Image

#endif
