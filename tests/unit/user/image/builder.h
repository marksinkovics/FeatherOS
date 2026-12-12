#ifndef FEATHEROS_TESTS_USER_IMAGE_BUILDER_H
#define FEATHEROS_TESTS_USER_IMAGE_BUILDER_H

#include "user/graphics/deflate.h"
#include "user/graphics/inflate.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace FeatherOS::TestSupport
{

using ImageBytes = std::vector<uint8_t>;

inline void PutBigEndian32(ImageBytes& bytes, uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
}

inline ImageBytes Concat(std::initializer_list<ImageBytes> parts)
{
    ImageBytes all;
    for (const ImageBytes& part : parts)
    {
        all.insert(all.end(), part.begin(), part.end());
    }
    return all;
}

inline uint32_t ImageReferenceCrc32(const ImageBytes& bytes)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (const uint8_t byte : bytes)
    {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
        {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1)));
        }
    }
    return ~crc;
}

inline ImageBytes PngSignatureBytes()
{
    return {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
}

// A chunk with the right length and CRC; hostile tests edit the bytes afterwards.
inline ImageBytes PngChunk(const std::string& type, const ImageBytes& data)
{
    ImageBytes chunk;
    PutBigEndian32(chunk, static_cast<uint32_t>(data.size()));
    const ImageBytes body = Concat({ImageBytes(type.begin(), type.end()), data});
    chunk.insert(chunk.end(), body.begin(), body.end());
    PutBigEndian32(chunk, ImageReferenceCrc32(body));
    return chunk;
}

inline ImageBytes PngHeaderData(uint32_t width, uint32_t height, uint8_t depth, uint8_t colorType,
                                uint8_t interlace = 0, uint8_t compression = 0,
                                uint8_t filter = 0)
{
    ImageBytes data;
    PutBigEndian32(data, width);
    PutBigEndian32(data, height);
    data.insert(data.end(), {depth, colorType, compression, filter, interlace});
    return data;
}

inline ImageBytes StoredZlib(const ImageBytes& raw)
{
    ImageBytes stream = {0x78, 0x01};
    size_t offset = 0;
    do
    {
        const size_t length = std::min<size_t>(raw.size() - offset, 65535);
        const bool last = offset + length == raw.size();
        stream.push_back(last ? 1 : 0);
        stream.push_back(static_cast<uint8_t>(length));
        stream.push_back(static_cast<uint8_t>(length >> 8));
        stream.push_back(static_cast<uint8_t>(~length));
        stream.push_back(static_cast<uint8_t>(~length >> 8));
        stream.insert(stream.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                      raw.begin() + static_cast<std::ptrdiff_t>(offset + length));
        offset += length;
    } while (offset < raw.size());
    PutBigEndian32(stream, ReferenceAdler32(raw));
    return stream;
}

inline void PutLittleEndian(ImageBytes& bytes, uint32_t value, int count)
{
    for (int i = 0; i < count; ++i)
    {
        bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
}

// Every field is written as given, so hostile tests set the one they break. `masks` are written
// inside a header of 52 bytes or more, and after a 40-byte one when `compression` is 3.
struct BmpSpec
{
    int32_t width = 1;
    int32_t height = 1;
    uint16_t planes = 1;
    uint16_t bits = 24;
    uint32_t compression = 0;
    uint32_t headerSize = 40;
    uint32_t colorsUsed = 0;
    uint32_t masks[4] = {};
    ImageBytes palette; // B, G, R and one unused byte per entry
    size_t gap = 0;
    ImageBytes pixels;
    int64_t dataOffset = -1; // -1: right after the palette and the gap
};

inline ImageBytes BmpFile(const BmpSpec& spec)
{
    ImageBytes dib;
    PutLittleEndian(dib, spec.headerSize, 4);
    PutLittleEndian(dib, static_cast<uint32_t>(spec.width), 4);
    PutLittleEndian(dib, static_cast<uint32_t>(spec.height), 4);
    PutLittleEndian(dib, spec.planes, 2);
    PutLittleEndian(dib, spec.bits, 2);
    PutLittleEndian(dib, spec.compression, 4);
    PutLittleEndian(dib, 0, 4);
    PutLittleEndian(dib, 2835, 4);
    PutLittleEndian(dib, 2835, 4);
    PutLittleEndian(dib, spec.colorsUsed, 4);
    PutLittleEndian(dib, 0, 4);
    for (uint32_t i = 0; i < 4 && spec.headerSize >= 52 && dib.size() + 4 <= spec.headerSize; ++i)
    {
        PutLittleEndian(dib, spec.masks[i], 4);
    }
    if (spec.headerSize <= 4096)
    {
        dib.resize(std::max<size_t>(dib.size(), spec.headerSize), 0);
    }
    if (spec.headerSize == 40 && spec.compression == 3)
    {
        for (int i = 0; i < 3; ++i)
        {
            PutLittleEndian(dib, spec.masks[i], 4);
        }
    }
    ImageBytes body = Concat({dib, spec.palette, ImageBytes(spec.gap, 0xEE)});
    const uint32_t offset = spec.dataOffset >= 0 ? static_cast<uint32_t>(spec.dataOffset)
                                                 : static_cast<uint32_t>(14 + body.size());
    ImageBytes file = {'B', 'M'};
    PutLittleEndian(file, 0, 4); // bfSize is ignored, and often wrong
    PutLittleEndian(file, 0, 4);
    PutLittleEndian(file, offset, 4);
    return Concat({file, body, spec.pixels});
}

class CollectBytes final : public Graphics::ByteSink
{
public:
    bool Write(const uint8_t* data, size_t count) override
    {
        bytes.insert(bytes.end(), data, data + count);
        return true;
    }

    ImageBytes bytes;
};

inline ImageBytes FixedZlib(const ImageBytes& raw)
{
    CollectBytes sink;
    Graphics::Deflater deflater(&sink);
    deflater.Feed(raw.data(), raw.size());
    deflater.Finish();
    return sink.bytes;
}

// The whole file: signature, IHDR, `middle` chunks (already framed), IDAT with `zlib`, IEND.
inline ImageBytes PngFile(const ImageBytes& header, const ImageBytes& middle, const ImageBytes& zlib)
{
    return Concat({PngSignatureBytes(), PngChunk("IHDR", header), middle, PngChunk("IDAT", zlib),
                   PngChunk("IEND", {})});
}

// Writes the bits of a deflate stream, least significant first; Huffman codes go in
// most significant bit first.
class BitBuilder
{
public:
    void Bits(uint32_t value, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            Bit((value >> i) & 1);
        }
    }
    void Code(uint32_t value, int count)
    {
        for (int i = count - 1; i >= 0; --i)
        {
            Bit((value >> i) & 1);
        }
    }
    ImageBytes Finish()
    {
        return bytes;
    }

    ImageBytes bytes;

private:
    void Bit(uint32_t bit)
    {
        if (used == 0)
        {
            bytes.push_back(0);
        }
        bytes.back() = static_cast<uint8_t>(bytes.back() | (bit << used));
        used = (used + 1) & 7;
    }

    int used = 0;
};

// One fixed block: a literal 0, then `matches` copies of 258 bytes at distance 1. The stream's
// claimed output is 1 + 258 * matches bytes; its Adler-32 is wrong on purpose (unreachable).
inline ImageBytes FixedBomb(uint32_t matches)
{
    BitBuilder bits;
    bits.Bits(1, 1);
    bits.Bits(1, 2);
    bits.Code(0x30, 8);
    for (uint32_t i = 0; i < matches; ++i)
    {
        bits.Code(0xC0 + 5, 8);
        bits.Code(0, 5);
    }
    bits.Code(0, 7);
    return Concat({{0x78, 0x01}, bits.Finish(), {0, 0, 0, 0}});
}

} // namespace FeatherOS::TestSupport

#endif
