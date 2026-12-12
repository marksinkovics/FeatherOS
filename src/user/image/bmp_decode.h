#ifndef FEATHEROS_USER_IMAGE_BMP_DECODE_H
#define FEATHEROS_USER_IMAGE_BMP_DECODE_H

#include "image.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Image
{

// Validates the headers, masks, palette and the pixel data's extent, so a Probe error is the one
// BmpDecode would give. It allocates nothing.
DecodeError BmpProbe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info);

DecodeError BmpDecode(const uint8_t* bytes, size_t count, const Limits& limits,
                      Graphics::Surface* out, Info* info);

} // namespace FeatherOS::Image

#endif
