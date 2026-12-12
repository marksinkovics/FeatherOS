#include "image.h"

#include "bmp_decode.h"
#include "png_decode.h"

#include <string.h>

namespace FeatherOS::Image
{

namespace
{

Format Sniff(const uint8_t* bytes, size_t count)
{
    if (bytes == nullptr || count == 0)
    {
        return Format::Unknown;
    }
    const size_t compared = count < sizeof(PngSignature) ? count : sizeof(PngSignature);
    if (memcmp(bytes, PngSignature, compared) == 0)
    {
        return Format::Png;
    }
    return count >= 2 && bytes[0] == 'B' && bytes[1] == 'M' ? Format::Bmp : Format::Unknown;
}

} // namespace

DecodeError Probe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info)
{
    Info local;
    Info* target = info != nullptr ? info : &local;
    const Format format = Sniff(bytes, count);
    if (format == Format::Unknown)
    {
        return DecodeError::UnknownFormat;
    }
    if (count > limits.max_input_bytes)
    {
        return DecodeError::TooLarge;
    }
    return format == Format::Png ? PngProbe(bytes, count, limits, target)
                                 : BmpProbe(bytes, count, limits, target);
}

DecodeError Decode(const uint8_t* bytes, size_t count, const Limits& limits, Graphics::Surface* out,
                   Info* info)
{
    Info local;
    Info* target = info != nullptr ? info : &local;
    const Format format = Sniff(bytes, count);
    if (format == Format::Unknown)
    {
        return DecodeError::UnknownFormat;
    }
    if (count > limits.max_input_bytes)
    {
        return DecodeError::TooLarge;
    }
    return format == Format::Png ? PngDecode(bytes, count, limits, out, target)
                                 : BmpDecode(bytes, count, limits, out, target);
}

} // namespace FeatherOS::Image
