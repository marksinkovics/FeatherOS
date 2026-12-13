#ifndef FEATHEROS_USER_IMAGE_IMAGE_H
#define FEATHEROS_USER_IMAGE_IMAGE_H

#include "../graphics/surface.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Image
{

enum class Format : uint8_t
{
    Unknown,
    Png,
    Bmp,
    Jpeg,
};

enum class DecodeError : uint8_t
{
    None,
    UnknownFormat, // not the signature of a PNG, BMP or JPEG
    Truncated,     // the bytes end inside a structure, or IEND is missing
    TooLarge,      // over a Limits field; Info holds the size when it is known
    BadHeader,     // a header field out of its range or an invalid combination
    BadChunk,      // PNG chunk order, repeat, missing chunk, wrong length or a bad type byte
    BadCrc,
    BadZlib,     // zlib header, FDICT, Adler-32, bytes after the zlib stream
    BadDeflate,  // block type 3, bad code lengths, bad symbol, distance too far, LEN != ~NLEN
    BadFilter,   // a PNG filter byte above 4
    DataSize,    // inflate output short of or past the size IHDR implies
    BadPalette,  // missing or wrong palette, an index past the palette's end
    Unsupported, // a valid file of a kind the library does not read
    OutOfMemory,
    BadData,     // JPEG entropy data: a code, coefficient or restart marker that is wrong
    Progressive, // a progressive JPEG
    Arithmetic,  // an arithmetic coded JPEG
};

struct Limits
{
    int32_t max_width = 16384; // Graphics::MaximumDimension
    int32_t max_height = 16384;
    size_t max_output_bytes = size_t{16} << 20; // width * height * 4
    size_t max_input_bytes = size_t{16} << 20;
};

struct Info
{
    Format format = Format::Unknown;
    int32_t width = 0; // 0 until a header has been read
    int32_t height = 0;
    bool alpha = false; // the file can hold alpha below 255
    // The size before any downscaling, turned as `width` and `height` are. Only JPEG sets it.
    int32_t file_width = 0;
    int32_t file_height = 0;
};

// Reads the header only and allocates nothing. TooLarge still fills `info`.
DecodeError Probe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info);

// On None, `out` is a valid PremultipliedArgb surface of info's size. On any error `out` is left
// unchanged.
DecodeError Decode(const uint8_t* bytes, size_t count, const Limits& limits, Graphics::Surface* out,
                   Info* info);

} // namespace FeatherOS::Image

#endif
