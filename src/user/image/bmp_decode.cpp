#include "bmp_decode.h"

#include "pixels.h"
#include "reader.h"

#include <bit>
#include <utility>

namespace FeatherOS::Image
{

namespace
{

constexpr uint32_t FileHeaderSize = 14;
constexpr uint32_t BitFields = 3;

struct Channel
{
    uint32_t mask = 0;
    uint32_t shift = 0;
    uint32_t bits = 0;
};

struct Header
{
    uint32_t width = 0;
    uint32_t height = 0;
    bool topDown = false;
    uint32_t bitCount = 0;
    Channel red;
    Channel green;
    Channel blue;
    Channel alpha;
    uint32_t paletteCount = 0;
    uint32_t palette[256] = {};
    size_t dataOffset = 0;
    size_t stride = 0;
};

uint32_t LittleEndian32(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

uint32_t LittleEndian16(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8);
}

bool ValidHeaderSize(uint32_t size)
{
    return size == 40 || size == 52 || size == 56 || size == 108 || size == 124;
}

// A mask is one run of ones inside the pixel's bits; shifted down, it is 2^k - 1.
bool MakeChannel(uint32_t mask, uint32_t bitCount, bool required, Channel* channel)
{
    if (mask == 0)
    {
        return !required;
    }
    if (bitCount < 32 && (mask >> bitCount) != 0)
    {
        return false;
    }
    const uint32_t shift = static_cast<uint32_t>(std::countr_zero(mask));
    const uint32_t run = mask >> shift;
    if ((run & (run + 1)) != 0)
    {
        return false;
    }
    channel->mask = mask;
    channel->shift = shift;
    channel->bits = static_cast<uint32_t>(std::popcount(mask));
    return true;
}

DecodeError SetMasks(uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha, Header* header)
{
    if (!MakeChannel(red, header->bitCount, true, &header->red) ||
        !MakeChannel(green, header->bitCount, true, &header->green) ||
        !MakeChannel(blue, header->bitCount, true, &header->blue) ||
        !MakeChannel(alpha, header->bitCount, false, &header->alpha) || (red & green) != 0 ||
        (red & blue) != 0 || (green & blue) != 0 || ((red | green | blue) & alpha) != 0)
    {
        return DecodeError::BadHeader;
    }
    return DecodeError::None;
}

// (v * 255 + (2^n - 1) / 2) / (2^n - 1), rounded to nearest.
uint32_t Field(uint32_t pixel, const Channel& channel)
{
    const uint64_t top = (uint64_t{1} << channel.bits) - 1;
    const uint64_t value = (pixel & channel.mask) >> channel.shift;
    return static_cast<uint32_t>((value * 255 + top / 2) / top);
}

DecodeError ReadHeader(const uint8_t* bytes, size_t count, const Limits& limits, Header* header,
                       Info* info)
{
    Reader reader(bytes, count);
    uint32_t fileSize;
    uint32_t reserved;
    uint32_t dataOffset;
    uint32_t headerSize;
    if (!reader.Skip(2) || !reader.U32Le(&fileSize) || !reader.U32Le(&reserved) ||
        !reader.U32Le(&dataOffset) || !reader.U32Le(&headerSize))
    {
        return DecodeError::Truncated;
    }
    if (headerSize == 12 || headerSize == 64)
    {
        return DecodeError::Unsupported;
    }
    if (!ValidHeaderSize(headerSize))
    {
        return DecodeError::BadHeader;
    }
    const uint8_t* dib = reader.Take(headerSize - 4);
    if (dib == nullptr)
    {
        return DecodeError::Truncated;
    }

    const int32_t width = static_cast<int32_t>(LittleEndian32(dib));
    const int32_t height = static_cast<int32_t>(LittleEndian32(dib + 4));
    const uint32_t planes = LittleEndian16(dib + 8);
    const uint32_t bitCount = LittleEndian16(dib + 10);
    const uint32_t compression = LittleEndian32(dib + 12);
    const uint32_t colorsUsed = LittleEndian32(dib + 28);
    if (width <= 0 || height == 0 || height == INT32_MIN || planes != 1)
    {
        return DecodeError::BadHeader;
    }
    if (compression == 1 || compression == 2 || (compression >= 4 && compression <= 6) ||
        bitCount == 0 || bitCount == 2 || bitCount == 64)
    {
        return DecodeError::Unsupported;
    }
    const bool indexed = bitCount == 1 || bitCount == 4 || bitCount == 8;
    const bool wide = bitCount == 16 || bitCount == 32;
    if (!(indexed || wide || bitCount == 24) || (compression == BitFields && !wide) ||
        (compression != 0 && compression != BitFields))
    {
        return DecodeError::BadHeader;
    }

    header->width = static_cast<uint32_t>(width);
    header->topDown = height < 0;
    header->height = static_cast<uint32_t>(height < 0 ? -static_cast<int64_t>(height) : height);
    header->bitCount = bitCount;
    info->format = Format::Bmp;
    info->width = width;
    info->height = static_cast<int32_t>(header->height);
    info->alpha = false;
    if (header->width > EffectiveMaximum(limits.max_width) ||
        header->height > EffectiveMaximum(limits.max_height) ||
        static_cast<uint64_t>(header->width) * header->height * 4 > limits.max_output_bytes)
    {
        return DecodeError::TooLarge;
    }

    if (wide)
    {
        uint32_t masks[4] = {};
        if (compression == BitFields && headerSize == 40)
        {
            const uint8_t* extra = reader.Take(12);
            if (extra == nullptr)
            {
                return DecodeError::Truncated;
            }
            for (size_t i = 0; i < 3; ++i)
            {
                masks[i] = LittleEndian32(extra + 4 * i);
            }
        }
        else if (compression == BitFields)
        {
            for (size_t i = 0; i < (headerSize >= 56 ? 4U : 3U); ++i)
            {
                masks[i] = LittleEndian32(dib + 36 + 4 * i);
            }
        }
        else if (bitCount == 16)
        {
            masks[0] = 0x7C00;
            masks[1] = 0x03E0;
            masks[2] = 0x001F;
        }
        else
        {
            masks[0] = 0x00FF0000;
            masks[1] = 0x0000FF00;
            masks[2] = 0x000000FF;
        }
        const DecodeError error = SetMasks(masks[0], masks[1], masks[2], masks[3], header);
        if (error != DecodeError::None)
        {
            return error;
        }
        info->alpha = masks[3] != 0;
    }
    if (indexed)
    {
        const uint32_t most = 1U << bitCount;
        header->paletteCount = colorsUsed == 0 ? most : colorsUsed;
        if (header->paletteCount > most)
        {
            return DecodeError::BadPalette;
        }
        const uint8_t* entries = reader.Take(size_t{header->paletteCount} * 4);
        if (entries == nullptr)
        {
            return DecodeError::Truncated;
        }
        for (size_t i = 0; i < header->paletteCount; ++i)
        {
            header->palette[i] = 0xFF000000U | (uint32_t{entries[4 * i + 2]} << 16) |
                                 (uint32_t{entries[4 * i + 1]} << 8) | entries[4 * i];
        }
    }

    if (dataOffset < reader.Offset())
    {
        return DecodeError::BadHeader;
    }
    if (dataOffset > count)
    {
        return DecodeError::Truncated;
    }
    header->dataOffset = dataOffset;
    header->stride = static_cast<size_t>(((uint64_t{header->width} * bitCount + 31) / 32) * 4);
    if (header->stride * header->height > count - dataOffset)
    {
        return DecodeError::Truncated;
    }
    return DecodeError::None;
}

DecodeError ConvertRow(const Header& header, const uint8_t* row, uint32_t* out)
{
    for (size_t x = 0; x < header.width; ++x)
    {
        switch (header.bitCount)
        {
        case 1:
        case 4:
        case 8:
        {
            const size_t perByte = 8 / header.bitCount;
            const size_t shift = (perByte - 1 - x % perByte) * header.bitCount;
            const uint32_t index = (row[x / perByte] >> shift) & ((1U << header.bitCount) - 1);
            if (index >= header.paletteCount)
            {
                return DecodeError::BadPalette;
            }
            out[x] = header.palette[index];
            break;
        }
        case 24:
            out[x] = PackPremultiplied(row[3 * x + 2], row[3 * x + 1], row[3 * x], 255);
            break;
        default:
        {
            const uint32_t pixel =
                header.bitCount == 16 ? LittleEndian16(row + 2 * x) : LittleEndian32(row + 4 * x);
            const uint32_t alpha = header.alpha.mask != 0 ? Field(pixel, header.alpha) : 255;
            out[x] = PackPremultiplied(Field(pixel, header.red), Field(pixel, header.green),
                                       Field(pixel, header.blue), alpha);
            break;
        }
        }
    }
    return DecodeError::None;
}

} // namespace

DecodeError BmpProbe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info)
{
    Header header;
    return ReadHeader(bytes, count, limits, &header, info);
}

DecodeError BmpDecode(const uint8_t* bytes, size_t count, const Limits& limits,
                      Graphics::Surface* out, Info* info)
{
    Header header;
    DecodeError error = ReadHeader(bytes, count, limits, &header, info);
    if (error != DecodeError::None)
    {
        return error;
    }
    Graphics::Surface surface(info->width, info->height, Graphics::PixelFormat::PremultipliedArgb);
    if (!surface.Valid())
    {
        return DecodeError::OutOfMemory;
    }
    for (uint32_t y = 0; y < header.height; ++y)
    {
        const uint32_t fileRow = header.topDown ? y : header.height - 1 - y;
        const uint8_t* row = bytes + header.dataOffset + size_t{fileRow} * header.stride;
        error = ConvertRow(header, row, surface.Pixels() + size_t{y} * header.width);
        if (error != DecodeError::None)
        {
            return error;
        }
    }
    *out = std::move(surface);
    return DecodeError::None;
}

} // namespace FeatherOS::Image
