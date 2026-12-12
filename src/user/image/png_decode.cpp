#include "png_decode.h"

#include "../graphics/png.h"
#include "inflate.h"
#include "pixels.h"
#include "reader.h"

#include <new>
#include <string.h>
#include <utility>

namespace FeatherOS::Image
{

namespace
{

constexpr uint32_t Type(char a, char b, char c, char d)
{
    return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) |
           (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8) | static_cast<uint8_t>(d);
}

constexpr uint32_t Ihdr = Type('I', 'H', 'D', 'R');
constexpr uint32_t Plte = Type('P', 'L', 'T', 'E');
constexpr uint32_t Trns = Type('t', 'R', 'N', 'S');
constexpr uint32_t Idat = Type('I', 'D', 'A', 'T');
constexpr uint32_t Iend = Type('I', 'E', 'N', 'D');

constexpr uint32_t MaxChunkLength = 0x7FFFFFFF;
constexpr uint32_t MaxPalette = 256;

enum ColorType : uint8_t
{
    Grey = 0,
    Rgb = 2,
    Palette = 3,
    GreyAlpha = 4,
    Rgba = 6,
};

struct Chunk
{
    uint32_t type = 0;
    uint32_t length = 0;
    const uint8_t* data = nullptr;
};

bool IsLetter(uint8_t byte)
{
    return (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z');
}

// An upper-case first letter marks a critical chunk.
bool IsCritical(uint32_t type)
{
    return ((type >> 24) & 0x20) == 0;
}

DecodeError ReadChunk(Reader* reader, Chunk* chunk)
{
    uint32_t length = 0;
    if (!reader->U32Be(&length))
    {
        return DecodeError::Truncated;
    }
    const uint8_t* type = reader->Take(4);
    if (type == nullptr)
    {
        return DecodeError::Truncated;
    }
    for (int i = 0; i < 4; ++i)
    {
        if (!IsLetter(type[i]))
        {
            return DecodeError::BadChunk;
        }
    }
    if (length > MaxChunkLength)
    {
        return DecodeError::BadChunk;
    }
    const uint8_t* data = reader->Take(length);
    uint32_t stored = 0;
    if (data == nullptr || !reader->U32Be(&stored))
    {
        return DecodeError::Truncated;
    }
    const uint32_t crc = Graphics::Crc32(data, length, Graphics::Crc32(type, 4));
    if (crc != stored)
    {
        return DecodeError::BadCrc;
    }
    chunk->type = Type(static_cast<char>(type[0]), static_cast<char>(type[1]),
                       static_cast<char>(type[2]), static_cast<char>(type[3]));
    chunk->length = length;
    chunk->data = data;
    return DecodeError::None;
}

uint32_t BigEndian32(const uint8_t* bytes)
{
    return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
           (static_cast<uint32_t>(bytes[2]) << 8) | bytes[3];
}

struct Header
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t colorType = 0;
    uint8_t depth = 0;
    uint8_t interlace = 0;
    uint32_t channels = 0;
    uint32_t bitsPerPixel = 0;
    uint64_t rawSize = 0;
    uint32_t paletteCount = 0;
    uint8_t palette[MaxPalette * 3] = {};
    uint32_t alphaCount = 0;
    uint8_t paletteAlpha[MaxPalette] = {};
    bool hasPalette = false;
    bool hasTransparency = false;
    uint16_t transparentSample[3] = {};
};

struct Pass
{
    uint32_t x0;
    uint32_t y0;
    uint32_t dx;
    uint32_t dy;
};

constexpr Pass Adam7[7] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                           {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
constexpr Pass Whole = {0, 0, 1, 1};

uint32_t PassCount(const Header& header)
{
    return header.interlace != 0 ? 7 : 1;
}

const Pass& PassAt(const Header& header, uint32_t index)
{
    return header.interlace != 0 ? Adam7[index] : Whole;
}

// 0 when the pass holds no pixels.
uint32_t PassExtent(uint32_t size, uint32_t origin, uint32_t step)
{
    return size > origin ? (size - origin + step - 1) / step : 0;
}

bool ValidFormat(uint8_t colorType, uint8_t depth, uint32_t* channels)
{
    switch (colorType)
    {
    case Grey:
        *channels = 1;
        return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
    case Rgb:
        *channels = 3;
        return depth == 8 || depth == 16;
    case Palette:
        *channels = 1;
        return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    case GreyAlpha:
        *channels = 2;
        return depth == 8 || depth == 16;
    case Rgba:
        *channels = 4;
        return depth == 8 || depth == 16;
    default:
        return false;
    }
}

DecodeError ReadHeader(const Chunk& chunk, const Limits& limits, Header* header, Info* info)
{
    if (chunk.length != 13)
    {
        return DecodeError::BadChunk;
    }
    const uint32_t width = BigEndian32(chunk.data);
    const uint32_t height = BigEndian32(chunk.data + 4);
    if (width == 0 || height == 0 || width > MaxChunkLength || height > MaxChunkLength)
    {
        return DecodeError::BadHeader;
    }
    header->width = width;
    header->height = height;
    header->depth = chunk.data[8];
    header->colorType = chunk.data[9];
    header->interlace = chunk.data[12];
    if (chunk.data[10] != 0 || chunk.data[11] != 0 || header->interlace > 1 ||
        !ValidFormat(header->colorType, header->depth, &header->channels))
    {
        return DecodeError::BadHeader;
    }
    header->bitsPerPixel = header->channels * header->depth;
    header->rawSize = 0;
    for (uint32_t i = 0; i < PassCount(*header); ++i)
    {
        const Pass& pass = PassAt(*header, i);
        const uint64_t passWidth = PassExtent(width, pass.x0, pass.dx);
        const uint64_t passHeight = PassExtent(height, pass.y0, pass.dy);
        if (passWidth != 0 && passHeight != 0)
        {
            header->rawSize += passHeight * (1 + (passWidth * header->bitsPerPixel + 7) / 8);
        }
    }

    info->format = Format::Png;
    info->width = static_cast<int32_t>(width);
    info->height = static_cast<int32_t>(height);
    info->alpha = header->colorType == GreyAlpha || header->colorType == Rgba;

    const uint64_t maxWidth = EffectiveMaximum(limits.max_width);
    const uint64_t maxHeight = EffectiveMaximum(limits.max_height);
    if (width > maxWidth || height > maxHeight ||
        static_cast<uint64_t>(width) * height * 4 > limits.max_output_bytes)
    {
        return DecodeError::TooLarge;
    }
    return DecodeError::None;
}

DecodeError ReadPalette(const Chunk& chunk, Header* header)
{
    switch (header->colorType)
    {
    case Grey:
    case GreyAlpha:
        return DecodeError::BadChunk;
    default:
        break;
    }
    if (header->hasPalette || header->hasTransparency)
    {
        return DecodeError::BadChunk;
    }
    const uint32_t entries = chunk.length / 3;
    if (chunk.length % 3 != 0 || entries == 0 || entries > MaxPalette)
    {
        return DecodeError::BadPalette;
    }
    if (header->colorType == Palette && entries > (1U << header->depth))
    {
        return DecodeError::BadPalette;
    }
    header->hasPalette = true;
    if (header->colorType == Palette)
    {
        header->paletteCount = entries;
        memcpy(header->palette, chunk.data, chunk.length);
    }
    return DecodeError::None;
}

DecodeError ReadTransparency(const Chunk& chunk, Header* header, Info* info)
{
    if (header->hasTransparency)
    {
        return DecodeError::BadChunk;
    }
    const uint16_t mask =
        header->depth >= 16 ? 0xFFFF : static_cast<uint16_t>((1U << header->depth) - 1);
    switch (header->colorType)
    {
    case Grey:
        if (chunk.length != 2)
        {
            return DecodeError::BadChunk;
        }
        header->transparentSample[0] =
            static_cast<uint16_t>(((chunk.data[0] << 8) | chunk.data[1]) & mask);
        break;
    case Rgb:
        if (chunk.length != 6)
        {
            return DecodeError::BadChunk;
        }
        for (size_t i = 0; i < 3; ++i)
        {
            header->transparentSample[i] =
                static_cast<uint16_t>(((chunk.data[2 * i] << 8) | chunk.data[2 * i + 1]) & mask);
        }
        break;
    case Palette:
        if (!header->hasPalette || chunk.length == 0)
        {
            return DecodeError::BadChunk;
        }
        if (chunk.length > header->paletteCount)
        {
            return DecodeError::BadPalette;
        }
        header->alphaCount = chunk.length;
        memcpy(header->paletteAlpha, chunk.data, chunk.length);
        break;
    default:
        return DecodeError::BadChunk;
    }
    header->hasTransparency = true;
    info->alpha = true;
    return DecodeError::None;
}

// Reads the signature, IHDR and every chunk before the first IDAT, which is left in `idat`.
DecodeError ReadHeaders(Reader* reader, const Limits& limits, Header* header, Info* info,
                        Chunk* idat)
{
    const uint8_t* signature = reader->Take(sizeof(PngSignature));
    if (signature == nullptr)
    {
        return DecodeError::Truncated;
    }
    if (memcmp(signature, PngSignature, sizeof(PngSignature)) != 0)
    {
        return DecodeError::UnknownFormat;
    }
    Chunk chunk;
    DecodeError error = ReadChunk(reader, &chunk);
    if (error != DecodeError::None)
    {
        return error;
    }
    if (chunk.type != Ihdr)
    {
        return DecodeError::BadChunk;
    }
    error = ReadHeader(chunk, limits, header, info);
    if (error != DecodeError::None)
    {
        return error;
    }
    for (;;)
    {
        error = ReadChunk(reader, &chunk);
        if (error != DecodeError::None)
        {
            return error;
        }
        switch (chunk.type)
        {
        case Ihdr:
        case Iend:
            return DecodeError::BadChunk;
        case Plte:
            error = ReadPalette(chunk, header);
            break;
        case Trns:
            error = ReadTransparency(chunk, header, info);
            break;
        case Idat:
            if (header->colorType == Palette && !header->hasPalette)
            {
                return DecodeError::BadPalette;
            }
            *idat = chunk;
            return DecodeError::None;
        default:
            error = IsCritical(chunk.type) ? DecodeError::Unsupported : DecodeError::None;
            break;
        }
        if (error != DecodeError::None)
        {
            return error;
        }
    }
}

// One zlib stream spans the consecutive IDATs; the first other chunk ends it.
class IdatSource final : public InflateSource
{
public:
    IdatSource(Reader* reader, const Chunk& first) : m_reader(reader), m_current(first) {}

    bool Next(const uint8_t** bytes, size_t* count, DecodeError* error) override
    {
        for (;;)
        {
            if (m_current.length != 0)
            {
                *bytes = m_current.data;
                *count = m_current.length;
                m_current.length = 0;
                return true;
            }
            if (m_done)
            {
                *bytes = nullptr;
                *count = 0;
                return true;
            }
            *error = ReadChunk(m_reader, &m_current);
            if (*error != DecodeError::None)
            {
                return false;
            }
            if (m_current.type != Idat)
            {
                m_after = m_current;
                m_current.length = 0;
                m_done = true;
            }
        }
    }

    bool Done() const
    {
        return m_done;
    }
    const Chunk& After() const
    {
        return m_after;
    }

private:
    Reader* m_reader;
    Chunk m_current;
    Chunk m_after;
    bool m_done = false;
};

DecodeError ReadTrailer(Reader* reader, Chunk chunk)
{
    for (;;)
    {
        switch (chunk.type)
        {
        case Iend:
            return chunk.length == 0 ? DecodeError::None : DecodeError::BadChunk;
        case Ihdr:
        case Plte:
        case Trns:
        case Idat:
            return DecodeError::BadChunk;
        default:
            if (IsCritical(chunk.type))
            {
                return DecodeError::Unsupported;
            }
            break;
        }
        const DecodeError error = ReadChunk(reader, &chunk);
        if (error != DecodeError::None)
        {
            return error;
        }
    }
}

uint32_t Sample(const uint8_t* row, uint32_t index, uint32_t depth)
{
    switch (depth)
    {
    case 16:
    {
        const uint8_t* pair = row + static_cast<size_t>(index) * 2;
        return (static_cast<uint32_t>(pair[0]) << 8) | pair[1];
    }
    case 8:
        return row[index];
    default:
    {
        const uint32_t bit = index * depth;
        const uint32_t shift = 8 - depth - (bit & 7);
        return (row[bit >> 3] >> shift) & ((1U << depth) - 1);
    }
    }
}

uint8_t Paeth(uint8_t left, uint8_t up, uint8_t upLeft)
{
    const int p = left + up - upLeft;
    const int pa = p > left ? p - left : left - p;
    const int pb = p > up ? p - up : up - p;
    const int pc = p > upLeft ? p - upLeft : upLeft - p;
    if (pa <= pb && pa <= pc)
    {
        return left;
    }
    return pb <= pc ? up : upLeft;
}

class RowSink final : public InflateSink
{
public:
    RowSink(const Header& header, uint32_t* pixels, uint8_t* rows)
        : m_header(header), m_pixels(pixels), m_current(rows),
          m_step(header.bitsPerPixel >= 8 ? header.bitsPerPixel / 8 : 1)
    {
        m_previous = rows + 1 + 8 * static_cast<size_t>(header.width);
        NextPass();
    }

    bool Put(const uint8_t* bytes, size_t count, DecodeError* error) override
    {
        while (count != 0)
        {
            if (m_finished)
            {
                *error = DecodeError::DataSize;
                return false;
            }
            size_t take = m_stride - m_filled;
            if (take > count)
            {
                take = count;
            }
            memcpy(m_current + m_filled, bytes, take);
            m_filled += take;
            bytes += take;
            count -= take;
            if (m_filled == m_stride)
            {
                if (!Row(error))
                {
                    return false;
                }
                uint8_t* swap = m_current;
                m_current = m_previous;
                m_previous = swap;
                m_filled = 0;
                if (++m_row == m_passHeight)
                {
                    NextPass();
                }
            }
        }
        return true;
    }

private:
    // Empty passes carry no bytes and no filter byte.
    void NextPass()
    {
        const uint32_t count = PassCount(m_header);
        while (++m_pass < count)
        {
            const Pass& pass = PassAt(m_header, m_pass);
            m_passWidth = PassExtent(m_header.width, pass.x0, pass.dx);
            m_passHeight = PassExtent(m_header.height, pass.y0, pass.dy);
            if (m_passWidth != 0 && m_passHeight != 0)
            {
                m_stride = 1 + (static_cast<size_t>(m_passWidth) * m_header.bitsPerPixel + 7) / 8;
                m_row = 0;
                memset(m_previous, 0, m_stride);
                return;
            }
        }
        m_finished = true;
    }

    bool Row(DecodeError* error)
    {
        uint8_t* x = m_current + 1;
        const uint8_t* up = m_previous + 1;
        const size_t length = m_stride - 1;
        const size_t step = m_step;
        switch (m_current[0])
        {
        case 0:
            break;
        case 1:
            for (size_t i = step; i < length; ++i)
            {
                x[i] = static_cast<uint8_t>(x[i] + x[i - step]);
            }
            break;
        case 2:
            for (size_t i = 0; i < length; ++i)
            {
                x[i] = static_cast<uint8_t>(x[i] + up[i]);
            }
            break;
        case 3:
            for (size_t i = 0; i < length; ++i)
            {
                const unsigned left = i >= step ? x[i - step] : 0;
                x[i] = static_cast<uint8_t>(x[i] + ((left + up[i]) >> 1));
            }
            break;
        case 4:
            for (size_t i = 0; i < length; ++i)
            {
                const uint8_t left = i >= step ? x[i - step] : 0;
                const uint8_t upLeft = i >= step ? up[i - step] : 0;
                x[i] = static_cast<uint8_t>(x[i] + Paeth(left, up[i], upLeft));
            }
            break;
        default:
            *error = DecodeError::BadFilter;
            return false;
        }
        const Pass& pass = PassAt(m_header, m_pass);
        const size_t y = pass.y0 + static_cast<size_t>(m_row) * pass.dy;
        return Convert(x, m_pixels + y * m_header.width + pass.x0, pass.dx, error);
    }

    bool Convert(const uint8_t* row, uint32_t* origin, uint32_t pixelStep, DecodeError* error) const
    {
        const Header& h = m_header;
        const uint32_t depth = h.depth;
        for (uint32_t x = 0; x < m_passWidth; ++x)
        {
            uint32_t* out = origin + static_cast<size_t>(x) * pixelStep;
            switch (h.colorType)
            {
            case Grey:
            {
                const uint32_t s = Sample(row, x, depth);
                const uint32_t g = ScaleSample(s, depth);
                const bool clear = h.hasTransparency && s == h.transparentSample[0];
                *out = PackPremultiplied(g, g, g, clear ? 0 : 255);
                break;
            }
            case Rgb:
            {
                const uint32_t r = Sample(row, 3 * x, depth);
                const uint32_t g = Sample(row, 3 * x + 1, depth);
                const uint32_t b = Sample(row, 3 * x + 2, depth);
                const bool clear = h.hasTransparency && r == h.transparentSample[0] &&
                                   g == h.transparentSample[1] && b == h.transparentSample[2];
                *out = PackPremultiplied(ScaleSample(r, depth), ScaleSample(g, depth),
                                         ScaleSample(b, depth), clear ? 0 : 255);
                break;
            }
            case Palette:
            {
                const uint32_t index = Sample(row, x, depth);
                if (index >= h.paletteCount)
                {
                    *error = DecodeError::BadPalette;
                    return false;
                }
                const uint8_t* entry = h.palette + static_cast<size_t>(index) * 3;
                const uint32_t alpha = index < h.alphaCount ? h.paletteAlpha[index] : 255;
                *out = PackPremultiplied(entry[0], entry[1], entry[2], alpha);
                break;
            }
            case GreyAlpha:
            {
                const uint32_t g = ScaleSample(Sample(row, 2 * x, depth), depth);
                *out =
                    PackPremultiplied(g, g, g, ScaleSample(Sample(row, 2 * x + 1, depth), depth));
                break;
            }
            default:
                *out = PackPremultiplied(ScaleSample(Sample(row, 4 * x, depth), depth),
                                         ScaleSample(Sample(row, 4 * x + 1, depth), depth),
                                         ScaleSample(Sample(row, 4 * x + 2, depth), depth),
                                         ScaleSample(Sample(row, 4 * x + 3, depth), depth));
                break;
            }
        }
        return true;
    }

    const Header& m_header;
    uint32_t* m_pixels;
    uint8_t* m_current;
    uint8_t* m_previous;
    size_t m_step;
    size_t m_stride = 0;
    size_t m_filled = 0;
    uint32_t m_pass = UINT32_MAX;
    uint32_t m_passWidth = 0;
    uint32_t m_passHeight = 0;
    uint32_t m_row = 0;
    bool m_finished = false;
};

} // namespace

DecodeError PngProbe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info)
{
    Reader reader(bytes, count);
    Header header;
    Chunk idat;
    return ReadHeaders(&reader, limits, &header, info, &idat);
}

DecodeError PngDecode(const uint8_t* bytes, size_t count, const Limits& limits,
                      Graphics::Surface* out, Info* info)
{
    Reader reader(bytes, count);
    Header header;
    Chunk idat;
    DecodeError error = ReadHeaders(&reader, limits, &header, info, &idat);
    if (error != DecodeError::None)
    {
        return error;
    }
    Graphics::Surface surface(info->width, info->height, Graphics::PixelFormat::PremultipliedArgb);
    // Sized by the limits, not the file, so the working memory does not depend on the image.
    const size_t maxWidth = EffectiveMaximum(limits.max_width);
    uint8_t* rows = new (std::nothrow) uint8_t[2 * (1 + 8 * maxWidth)];
    if (!surface.Valid() || rows == nullptr)
    {
        delete[] rows;
        return DecodeError::OutOfMemory;
    }

    IdatSource source(&reader, idat);
    RowSink sink(header, surface.Pixels(), rows);
    {
        Inflater inflater(&source, &sink, header.rawSize);
        error = inflater.Run();
    }
    delete[] rows;
    if (error == DecodeError::Truncated && source.Done() &&
        ReadTrailer(&reader, source.After()) == DecodeError::BadChunk)
    {
        // The stream stopped at a foreign chunk and IDAT data follows it.
        return DecodeError::BadChunk;
    }
    if (error != DecodeError::None)
    {
        return error;
    }
    error = ReadTrailer(&reader, source.After());
    if (error != DecodeError::None)
    {
        return error;
    }
    *out = std::move(surface);
    return DecodeError::None;
}

} // namespace FeatherOS::Image
