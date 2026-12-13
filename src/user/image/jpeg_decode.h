#ifndef FEATHEROS_USER_IMAGE_JPEG_DECODE_H
#define FEATHEROS_USER_IMAGE_JPEG_DECODE_H

#include "image.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Image
{

constexpr uint8_t JpegSignature[2] = {0xFF, 0xD8};

// Sequential Huffman JPEG of 8 bits (SOF0 and SOF1), one scan, grey or three components. A picture
// over Limits::max_output_bytes is decoded at 1/2, 1/4 or 1/8 size; `info` holds the decoded size,
// or the file's size when even 1/8 is too large. The EXIF orientation is applied to the pixels and
// to the sizes.
DecodeError JpegProbe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info);

DecodeError JpegDecode(const uint8_t* bytes, size_t count, const Limits& limits,
                       Graphics::Surface* out, Info* info);

} // namespace FeatherOS::Image

#endif
