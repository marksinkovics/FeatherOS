#ifndef FEATHEROS_USER_IMAGE_PNG_DECODE_H
#define FEATHEROS_USER_IMAGE_PNG_DECODE_H

#include "image.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Image
{

constexpr uint8_t PngSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

// Walks the chunks up to the first IDAT, so `info` includes whether a tRNS chunk exists.
DecodeError PngProbe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info);

DecodeError PngDecode(const uint8_t* bytes, size_t count, const Limits& limits,
                      Graphics::Surface* out, Info* info);

} // namespace FeatherOS::Image

#endif
