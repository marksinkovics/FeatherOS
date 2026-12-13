#include "jpeg_decode.h"

#include "pixels.h"
#include "reader.h"

#include <stddef.h>
#include <string.h>

#include <new>
#include <utility>

namespace FeatherOS::Image
{

namespace
{

constexpr uint32_t BlockSide = 8;
constexpr uint32_t MaximumComponents = 3;
constexpr uint32_t MaximumBlocksPerUnit = 10;
constexpr uint32_t MaximumDcSize = 11;
constexpr uint32_t MaximumAcSize = 10;
constexpr int32_t CoefficientLimit = 32767;

// Zigzag position to row * 8 + column.
constexpr uint8_t ZigZag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

// round(4096 * cos(k * pi / 16)).
constexpr int32_t Cosine[32] = {4096,  4017,  3784,  3406,  2896,  2276,  1567,  799,
                                0,     -799,  -1567, -2276, -2896, -3406, -3784, -4017,
                                -4096, -4017, -3784, -3406, -2896, -2276, -1567, -799,
                                0,     799,   1567,  2276,  2896,  3406,  3784,  4017};

struct Huffman
{
    bool defined = false;
    uint16_t counts[17] = {};
    uint8_t symbols[256] = {};
};

struct Component
{
    uint8_t id = 0;
    uint32_t h = 0;
    uint32_t v = 0;
    uint32_t quant = 0;
    const Huffman* dc = nullptr;
    const Huffman* ac = nullptr;
    int32_t prediction = 0;
    uint8_t* plane = nullptr;
    size_t stride = 0;
};

struct State
{
    uint16_t quant[4][64] = {}; // in zigzag order
    bool hasQuant[4] = {};
    Huffman dc[4];
    Huffman ac[4];
    Component components[MaximumComponents];
    uint32_t componentCount = 0; // 0 until a frame header has been read
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t hMax = 1;
    uint32_t vMax = 1;
    uint32_t restartInterval = 0;
    bool jfif = false;
    int32_t adobeTransform = -1;
    uint32_t size = BlockSide; // output samples per block side: 8, 4, 2 or 1
    uint32_t outputWidth = 0;
    uint32_t outputHeight = 0;
    bool rgb = false;
    uint32_t orientation = 1; // EXIF tag 274, always 1 to 8
    bool hasOrientation = false;
};

bool U16Be(Reader& reader, uint32_t* value)
{
    uint8_t high = 0;
    uint8_t low = 0;
    if (!reader.Need(2) || !reader.U8(&high) || !reader.U8(&low))
    {
        return false;
    }
    *value = static_cast<uint32_t>(high) << 8 | low;
    return true;
}

DecodeError ReadQuantTables(Reader& segment, State& state)
{
    while (segment.Left() > 0)
    {
        uint8_t head = 0;
        segment.U8(&head);
        const uint32_t precision = head >> 4;
        const uint32_t index = head & 15;
        if (precision > 1 || index > 3 || !segment.Need(size_t{64} * (precision + 1)))
        {
            return DecodeError::BadHeader;
        }
        for (uint32_t i = 0; i < 64; ++i)
        {
            uint32_t value = 0;
            if (precision == 0)
            {
                uint8_t byte = 0;
                segment.U8(&byte);
                value = byte;
            }
            else
            {
                U16Be(segment, &value);
            }
            if (value == 0)
            {
                return DecodeError::BadHeader;
            }
            state.quant[index][i] = static_cast<uint16_t>(value);
        }
        state.hasQuant[index] = true;
    }
    return DecodeError::None;
}

DecodeError ReadHuffmanTables(Reader& segment, State& state)
{
    while (segment.Left() > 0)
    {
        uint8_t head = 0;
        segment.U8(&head);
        const uint32_t kind = head >> 4;
        const uint32_t index = head & 15;
        const uint8_t* counts = segment.Take(16);
        if (kind > 1 || index > 3 || counts == nullptr)
        {
            return DecodeError::BadHeader;
        }
        Huffman& table = kind == 0 ? state.dc[index] : state.ac[index];
        uint32_t total = 0;
        uint32_t code = 0;
        for (uint32_t length = 1; length <= 16; ++length)
        {
            const uint32_t count = counts[length - 1];
            table.counts[length] = static_cast<uint16_t>(count);
            total += count;
            code += count;
            if (code > (1u << length))
            {
                return DecodeError::BadHeader;
            }
            code <<= 1;
        }
        const uint8_t* symbols = total <= 256 ? segment.Take(total) : nullptr;
        if (symbols == nullptr)
        {
            return DecodeError::BadHeader;
        }
        for (uint32_t i = 0; i < total; ++i)
        {
            const uint8_t symbol = symbols[i];
            if (kind == 0 ? symbol > MaximumDcSize : (symbol & 15) > MaximumAcSize)
            {
                return DecodeError::BadHeader;
            }
            table.symbols[i] = symbol;
        }
        table.defined = true;
    }
    return DecodeError::None;
}

DecodeError ReadFrame(Reader& segment, State& state)
{
    uint8_t precision = 0;
    uint32_t height = 0;
    uint32_t width = 0;
    uint8_t count = 0;
    if (!segment.U8(&precision) || !U16Be(segment, &height) || !U16Be(segment, &width) ||
        !segment.U8(&count))
    {
        return DecodeError::BadHeader;
    }
    if (precision != 8)
    {
        return DecodeError::Unsupported;
    }
    // A height of 0 is given later by a DNL marker.
    if (height == 0)
    {
        return DecodeError::Unsupported;
    }
    if (width == 0 || count == 0 || segment.Left() != size_t{3} * count)
    {
        return DecodeError::BadHeader;
    }
    if (count != 1 && count != MaximumComponents)
    {
        return DecodeError::Unsupported;
    }
    uint32_t blocks = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        Component& component = state.components[i];
        uint8_t sampling = 0;
        uint8_t quant = 0;
        segment.U8(&component.id);
        segment.U8(&sampling);
        segment.U8(&quant);
        component.h = sampling >> 4;
        component.v = sampling & 15;
        component.quant = quant;
        if (component.h < 1 || component.h > 4 || component.v < 1 || component.v > 4 || quant > 3)
        {
            return DecodeError::BadHeader;
        }
        for (uint32_t other = 0; other < i; ++other)
        {
            if (state.components[other].id == component.id)
            {
                return DecodeError::BadHeader;
            }
        }
        // A scan of one component is not interleaved: its unit is one block.
        if (count == 1)
        {
            component.h = 1;
            component.v = 1;
        }
        blocks += component.h * component.v;
        state.hMax = component.h > state.hMax ? component.h : state.hMax;
        state.vMax = component.v > state.vMax ? component.v : state.vMax;
    }
    if (blocks > MaximumBlocksPerUnit)
    {
        return DecodeError::BadHeader;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        if (state.hMax % state.components[i].h != 0 || state.vMax % state.components[i].v != 0)
        {
            return DecodeError::Unsupported;
        }
    }
    state.width = width;
    state.height = height;
    state.componentCount = count;
    return DecodeError::None;
}

uint32_t Scaled(uint32_t side, uint32_t size)
{
    return (side * size + BlockSide - 1) / BlockSide;
}

bool Transposed(uint32_t orientation)
{
    return orientation >= 5;
}

bool TiffU16(Reader& reader, bool little, uint32_t* value)
{
    const uint8_t* bytes = reader.Take(2);
    if (bytes == nullptr)
    {
        return false;
    }
    *value = little ? uint32_t{bytes[0]} | uint32_t{bytes[1]} << 8
                    : uint32_t{bytes[0]} << 8 | uint32_t{bytes[1]};
    return true;
}

bool TiffU32(Reader& reader, bool little, uint32_t* value)
{
    return little ? reader.U32Le(value) : reader.U32Be(value);
}

// The orientation tag of IFD0 in an APP1 body, or 0. Anything malformed only loses the tag: the
// picture itself does not depend on it.
uint32_t ExifOrientation(const uint8_t* body, size_t count)
{
    constexpr uint8_t Exif[6] = {'E', 'x', 'i', 'f', 0, 0};
    if (count < sizeof(Exif) + 8 || memcmp(body, Exif, sizeof(Exif)) != 0)
    {
        return 0;
    }
    const uint8_t* tiff = body + sizeof(Exif);
    const size_t length = count - sizeof(Exif);
    const bool little = tiff[0] == 'I' && tiff[1] == 'I';
    if (!little && !(tiff[0] == 'M' && tiff[1] == 'M'))
    {
        return 0;
    }
    Reader header(tiff + 2, length - 2);
    uint32_t magic = 0;
    uint32_t offset = 0;
    if (!TiffU16(header, little, &magic) || magic != 42 || !TiffU32(header, little, &offset) ||
        offset >= length)
    {
        return 0;
    }
    Reader directory(tiff + offset, length - offset);
    uint32_t entries = 0;
    if (!TiffU16(directory, little, &entries))
    {
        return 0;
    }
    for (uint32_t i = 0; i < entries; ++i)
    {
        uint32_t tag = 0;
        uint32_t type = 0;
        uint32_t values = 0;
        uint32_t value = 0;
        if (!TiffU16(directory, little, &tag) || !TiffU16(directory, little, &type) ||
            !TiffU32(directory, little, &values))
        {
            return 0;
        }
        const uint8_t* field = directory.Take(4);
        if (field == nullptr)
        {
            return 0;
        }
        if (tag == 0x0112)
        {
            Reader inside(field, 4);
            constexpr uint32_t Short = 3;
            if (type != Short || values != 1 || !TiffU16(inside, little, &value) || value < 1 ||
                value > 8)
            {
                return 0;
            }
            return value;
        }
    }
    return 0;
}

// Where the decoded sample (x, y) lands: origin + x * across + y * down.
struct Placement
{
    ptrdiff_t origin;
    ptrdiff_t across;
    ptrdiff_t down;
};

Placement PlacementOf(uint32_t orientation, ptrdiff_t width, ptrdiff_t height)
{
    switch (orientation)
    {
    case 2:
        return {width - 1, -1, width};
    case 3:
        return {height * width - 1, -1, -width};
    case 4:
        return {(height - 1) * width, 1, -width};
    case 5:
        return {0, height, 1};
    case 6:
        return {height - 1, height, -1};
    case 7:
        return {width * height - 1, -height, -1};
    case 8:
        return {(width - 1) * height, -height, 1};
    default:
        return {0, 1, width};
    }
}

void ReportSize(const State& state, uint32_t width, uint32_t height, Info* info)
{
    const bool turned = Transposed(state.orientation);
    info->width = static_cast<int32_t>(turned ? height : width);
    info->height = static_cast<int32_t>(turned ? width : height);
}

DecodeError ChooseSize(State& state, const Limits& limits, Info* info)
{
    info->format = Format::Jpeg;
    ReportSize(state, state.width, state.height, info);
    info->file_width = info->width;
    info->file_height = info->height;
    info->alpha = false;
    if (state.width > EffectiveMaximum(limits.max_width) ||
        state.height > EffectiveMaximum(limits.max_height))
    {
        return DecodeError::TooLarge;
    }
    for (uint32_t size = BlockSide; size > 0; size /= 2)
    {
        const uint32_t width = Scaled(state.width, size);
        const uint32_t height = Scaled(state.height, size);
        if (uint64_t{width} * height * 4 <= limits.max_output_bytes)
        {
            state.size = size;
            state.outputWidth = width;
            state.outputHeight = height;
            ReportSize(state, width, height, info);
            return DecodeError::None;
        }
    }
    return DecodeError::TooLarge;
}

DecodeError ReadScanHeader(Reader& segment, State& state)
{
    uint8_t count = 0;
    if (!segment.U8(&count) || count == 0 || count > 4 || segment.Left() != 2u * count + 3)
    {
        return DecodeError::BadHeader;
    }
    if (count < state.componentCount)
    {
        return DecodeError::Unsupported;
    }
    if (count != state.componentCount)
    {
        return DecodeError::BadHeader;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        Component& component = state.components[i];
        uint8_t id = 0;
        uint8_t tables = 0;
        segment.U8(&id);
        segment.U8(&tables);
        const uint32_t dc = tables >> 4;
        const uint32_t ac = tables & 15;
        if (id != component.id || dc > 3 || ac > 3 || !state.dc[dc].defined ||
            !state.ac[ac].defined || !state.hasQuant[component.quant])
        {
            return DecodeError::BadHeader;
        }
        component.dc = &state.dc[dc];
        component.ac = &state.ac[ac];
    }
    uint8_t first = 0;
    uint8_t last = 0;
    uint8_t approximation = 0;
    segment.U8(&first);
    segment.U8(&last);
    segment.U8(&approximation);
    if (first != 0 || last != 63 || approximation != 0)
    {
        return DecodeError::BadHeader;
    }
    return DecodeError::None;
}

// Walks the marker segments from SOI. With `frameOnly` it stops after the frame header, else after
// the scan header, with `reader` at the entropy data.
DecodeError ReadHeaders(Reader& reader, State& state, const Limits& limits, bool frameOnly,
                        Info* info)
{
    uint8_t first = 0;
    uint8_t second = 0;
    if (!reader.U8(&first) || !reader.U8(&second))
    {
        return DecodeError::Truncated;
    }
    if (first != JpegSignature[0] || second != JpegSignature[1])
    {
        return DecodeError::UnknownFormat;
    }
    info->format = Format::Jpeg;
    while (true)
    {
        uint8_t byte = 0;
        if (!reader.U8(&byte))
        {
            return DecodeError::Truncated;
        }
        if (byte != 0xFF)
        {
            return DecodeError::BadChunk;
        }
        uint8_t marker = 0xFF;
        while (marker == 0xFF)
        {
            if (!reader.U8(&marker))
            {
                return DecodeError::Truncated;
            }
        }
        // Stuffed zero, TEM, RSTn, SOI and EOI have no place before the scan.
        if (marker < 0xC0 || (marker >= 0xD0 && marker <= 0xD9))
        {
            return DecodeError::BadChunk;
        }
        uint32_t length = 0;
        if (!U16Be(reader, &length))
        {
            return DecodeError::Truncated;
        }
        if (length < 2)
        {
            return DecodeError::BadChunk;
        }
        const uint8_t* body = reader.Take(length - 2);
        if (body == nullptr)
        {
            return DecodeError::Truncated;
        }
        Reader segment(body, length - 2);
        DecodeError error = DecodeError::None;
        switch (marker)
        {
        case 0xC0:
        case 0xC1:
            if (state.componentCount != 0)
            {
                return DecodeError::BadChunk;
            }
            error = ReadFrame(segment, state);
            if (error == DecodeError::None)
            {
                error = ChooseSize(state, limits, info);
            }
            if (error != DecodeError::None || frameOnly)
            {
                return error;
            }
            break;
        case 0xC2:
            return DecodeError::Progressive;
        case 0xC4:
            error = ReadHuffmanTables(segment, state);
            break;
        case 0xC9:
        case 0xCA:
        case 0xCB:
        case 0xCC: // DAC
        case 0xCD:
        case 0xCE:
        case 0xCF:
            return DecodeError::Arithmetic;
        case 0xC3:
        case 0xC5:
        case 0xC6:
        case 0xC7:
        case 0xC8:
            return DecodeError::Unsupported;
        case 0xDB:
            error = ReadQuantTables(segment, state);
            break;
        case 0xDD:
            if (segment.Left() != 2 || !U16Be(segment, &state.restartInterval))
            {
                return DecodeError::BadHeader;
            }
            break;
        case 0xDA:
            if (state.componentCount == 0)
            {
                return DecodeError::BadChunk;
            }
            return ReadScanHeader(segment, state);
        case 0xE0:
            state.jfif = state.jfif || (length >= 7 && body[0] == 'J' && body[1] == 'F' &&
                                        body[2] == 'I' && body[3] == 'F' && body[4] == 0);
            break;
        case 0xE1:
            // Only ahead of the frame header, where the format puts it: the size is reported there.
            if (state.componentCount == 0 && !state.hasOrientation)
            {
                const uint32_t orientation = ExifOrientation(body, length - 2);
                if (orientation != 0)
                {
                    state.orientation = orientation;
                    state.hasOrientation = true;
                }
            }
            break;
        case 0xEE:
            if (length >= 14 && body[0] == 'A' && body[1] == 'd' && body[2] == 'o' &&
                body[3] == 'b' && body[4] == 'e')
            {
                state.adobeTransform = body[11];
            }
            break;
        default:
            // The other APPn, COM and reserved segments carry nothing the pixels need.
            if (!((marker >= 0xE0 && marker <= 0xEF) || marker == 0xFE))
            {
                return DecodeError::BadChunk;
            }
            break;
        }
        if (error != DecodeError::None)
        {
            return error;
        }
    }
}

// The bits of the entropy data. It never reads past a marker; the first failure is kept.
class Bits
{
public:
    Bits(const uint8_t* bytes, size_t count) : m_bytes(bytes), m_count(count) {}

    uint32_t Bit()
    {
        if (m_left == 0 && !Fill())
        {
            return 0;
        }
        --m_left;
        return (m_current >> m_left) & 1;
    }

    uint32_t Take(uint32_t count)
    {
        uint32_t value = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            value = value << 1 | Bit();
        }
        return value;
    }

    // The marker that follows the padding of the last byte read.
    DecodeError Marker(uint8_t* marker)
    {
        m_left = 0;
        if (m_offset >= m_count)
        {
            return DecodeError::Truncated;
        }
        if (m_bytes[m_offset] != 0xFF)
        {
            return DecodeError::BadData;
        }
        while (m_offset < m_count && m_bytes[m_offset] == 0xFF)
        {
            ++m_offset;
        }
        if (m_offset >= m_count)
        {
            return DecodeError::Truncated;
        }
        *marker = m_bytes[m_offset++];
        return DecodeError::None;
    }

    DecodeError Error() const
    {
        return m_error;
    }

private:
    bool Fill()
    {
        if (m_error != DecodeError::None)
        {
            return false;
        }
        if (m_offset >= m_count)
        {
            m_error = DecodeError::Truncated;
            return false;
        }
        const uint8_t byte = m_bytes[m_offset];
        if (byte == 0xFF)
        {
            if (m_count - m_offset < 2)
            {
                m_error = DecodeError::Truncated;
                return false;
            }
            if (m_bytes[m_offset + 1] != 0)
            {
                m_error = DecodeError::BadData;
                return false;
            }
            m_offset += 2;
        }
        else
        {
            ++m_offset;
        }
        m_current = byte;
        m_left = 8;
        return true;
    }

    const uint8_t* m_bytes;
    size_t m_count;
    size_t m_offset = 0;
    uint32_t m_current = 0;
    uint32_t m_left = 0;
    DecodeError m_error = DecodeError::None;
};

// -1 for a code the table does not hold.
int32_t Symbol(Bits& bits, const Huffman& table)
{
    uint32_t code = 0;
    uint32_t first = 0;
    uint32_t index = 0;
    for (uint32_t length = 1; length <= 16; ++length)
    {
        code |= bits.Bit();
        const uint32_t count = table.counts[length];
        if (code - first < count)
        {
            return table.symbols[index + code - first];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

int32_t Extend(uint32_t value, uint32_t size)
{
    if (size == 0)
    {
        return 0;
    }
    const int32_t number = static_cast<int32_t>(value);
    return value < (1u << (size - 1)) ? number - static_cast<int32_t>((1u << size) - 1) : number;
}

int32_t Dequantize(int32_t value, uint32_t quant)
{
    const int64_t product = int64_t{value} * quant;
    if (product > CoefficientLimit)
    {
        return CoefficientLimit;
    }
    return product < -CoefficientLimit ? -CoefficientLimit : static_cast<int32_t>(product);
}

DecodeError ReadBlock(Bits& bits, Component& component, const uint16_t* quant, int32_t* block)
{
    for (uint32_t i = 0; i < 64; ++i)
    {
        block[i] = 0;
    }
    const int32_t dcSize = Symbol(bits, *component.dc);
    if (dcSize < 0)
    {
        return bits.Error() != DecodeError::None ? bits.Error() : DecodeError::BadData;
    }
    component.prediction += Extend(bits.Take(static_cast<uint32_t>(dcSize)), dcSize);
    if (component.prediction > CoefficientLimit || component.prediction < -CoefficientLimit)
    {
        return DecodeError::BadData;
    }
    block[0] = Dequantize(component.prediction, quant[0]);
    uint32_t k = 1;
    while (k < 64)
    {
        const int32_t symbol = Symbol(bits, *component.ac);
        if (symbol < 0)
        {
            return bits.Error() != DecodeError::None ? bits.Error() : DecodeError::BadData;
        }
        const uint32_t run = static_cast<uint32_t>(symbol) >> 4;
        const uint32_t size = static_cast<uint32_t>(symbol) & 15;
        if (size == 0)
        {
            if (run == 0)
            {
                break;
            }
            if (run != 15 || k + 16 > 64)
            {
                return DecodeError::BadData;
            }
            k += 16;
            continue;
        }
        k += run;
        if (k > 63)
        {
            return DecodeError::BadData;
        }
        block[ZigZag[k]] = Dequantize(Extend(bits.Take(size), size), quant[k]);
        ++k;
    }
    return bits.Error();
}

// An N-point inverse DCT of the N x N lowest frequencies, which scales the block by N / 8.
void InverseTransform(const int32_t* block, uint32_t size, uint8_t* out, size_t stride)
{
    int32_t basis[BlockSide][BlockSide];
    const uint32_t step = BlockSide / size;
    for (uint32_t x = 0; x < size; ++x)
    {
        basis[x][0] = Cosine[4];
        for (uint32_t u = 1; u < size; ++u)
        {
            basis[x][u] = Cosine[((2 * x + 1) * u * step) & 31];
        }
    }
    int64_t columns[BlockSide][BlockSide];
    for (uint32_t u = 0; u < size; ++u)
    {
        for (uint32_t y = 0; y < size; ++y)
        {
            int64_t sum = 0;
            for (uint32_t v = 0; v < size; ++v)
            {
                sum += int64_t{basis[y][v]} * block[v * BlockSide + u];
            }
            columns[y][u] = sum;
        }
    }
    for (uint32_t y = 0; y < size; ++y)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            int64_t sum = int64_t{1} << 25;
            for (uint32_t u = 0; u < size; ++u)
            {
                sum += basis[x][u] * columns[y][u];
            }
            const int64_t value = (sum >> 26) + 128;
            out[y * stride + x] = static_cast<uint8_t>(value < 0 ? 0 : value > 255 ? 255 : value);
        }
    }
}

uint32_t Clamp8(int32_t value)
{
    return static_cast<uint32_t>(value < 0 ? 0 : value > 255 ? 255 : value);
}

// One row of units from the component planes to the surface's rows.
void Convert(const State& state, uint32_t top, Graphics::Surface& surface)
{
    const uint32_t unitHeight = state.vMax * state.size;
    const Placement place = PlacementOf(state.orientation, state.outputWidth, state.outputHeight);
    for (uint32_t line = 0; line < unitHeight && top + line < state.outputHeight; ++line)
    {
        uint32_t* out = surface.Pixels() + place.origin + ptrdiff_t{top + line} * place.down;
        const uint8_t* rows[MaximumComponents] = {};
        uint32_t across[MaximumComponents] = {};
        for (uint32_t i = 0; i < state.componentCount; ++i)
        {
            const Component& component = state.components[i];
            rows[i] = component.plane + (line * component.v / state.vMax) * component.stride;
            across[i] = component.h;
        }
        for (uint32_t x = 0; x < state.outputWidth; ++x)
        {
            const int32_t first = rows[0][x * across[0] / state.hMax];
            uint32_t red = static_cast<uint32_t>(first);
            uint32_t green = red;
            uint32_t blue = red;
            if (state.componentCount == MaximumComponents)
            {
                const int32_t second = rows[1][x * across[1] / state.hMax];
                const int32_t third = rows[2][x * across[2] / state.hMax];
                if (state.rgb)
                {
                    green = static_cast<uint32_t>(second);
                    blue = static_cast<uint32_t>(third);
                }
                else
                {
                    const int32_t cb = second - 128;
                    const int32_t cr = third - 128;
                    red = Clamp8(first + ((91881 * cr + 32768) >> 16));
                    green = Clamp8(first + ((-22554 * cb - 46802 * cr + 32768) >> 16));
                    blue = Clamp8(first + ((116130 * cb + 32768) >> 16));
                }
            }
            out[ptrdiff_t{x} * place.across] = 0xFF000000u | red << 16 | green << 8 | blue;
        }
    }
}

DecodeError ReadScan(Bits& bits, State& state, Graphics::Surface& surface)
{
    const uint32_t unitWidth = state.hMax * BlockSide;
    const uint32_t unitHeight = state.vMax * BlockSide;
    const uint32_t across = (state.width + unitWidth - 1) / unitWidth;
    const uint32_t down = (state.height + unitHeight - 1) / unitHeight;
    int32_t block[64];
    uint64_t unit = 0;
    uint32_t restart = 0;
    for (uint32_t row = 0; row < down; ++row)
    {
        for (uint32_t column = 0; column < across; ++column, ++unit)
        {
            if (state.restartInterval != 0 && unit != 0 && unit % state.restartInterval == 0)
            {
                uint8_t marker = 0;
                const DecodeError error = bits.Marker(&marker);
                if (error != DecodeError::None)
                {
                    return error;
                }
                if (marker != 0xD0 + (restart++ & 7))
                {
                    return DecodeError::BadData;
                }
                for (Component& component : state.components)
                {
                    component.prediction = 0;
                }
            }
            for (uint32_t i = 0; i < state.componentCount; ++i)
            {
                Component& component = state.components[i];
                for (uint32_t y = 0; y < component.v; ++y)
                {
                    for (uint32_t x = 0; x < component.h; ++x)
                    {
                        const DecodeError error =
                            ReadBlock(bits, component, state.quant[component.quant], block);
                        if (error != DecodeError::None)
                        {
                            return error;
                        }
                        InverseTransform(block, state.size,
                                         component.plane +
                                             size_t{y} * state.size * component.stride +
                                             (size_t{column} * component.h + x) * state.size,
                                         component.stride);
                    }
                }
            }
        }
        Convert(state, row * state.vMax * state.size, surface);
    }
    uint8_t marker = 0;
    const DecodeError error = bits.Marker(&marker);
    if (error != DecodeError::None)
    {
        return error;
    }
    // Bytes after EOI are ignored.
    return marker == 0xD9 ? DecodeError::None : DecodeError::BadChunk;
}

DecodeError Decode(Reader& reader, const uint8_t* bytes, size_t count, const Limits& limits,
                   State& state, Graphics::Surface* out, Info* info)
{
    DecodeError error = ReadHeaders(reader, state, limits, false, info);
    if (error != DecodeError::None)
    {
        return error;
    }
    const Component* parts = state.components;
    state.rgb = state.componentCount == MaximumComponents &&
                (state.adobeTransform == 0 ||
                 (state.adobeTransform < 0 && !state.jfif && parts[0].id == 'R' &&
                  parts[1].id == 'G' && parts[2].id == 'B'));
    if (state.adobeTransform == 2)
    {
        return DecodeError::Unsupported;
    }

    // One row of units for every component; the frame's width, checked above, bounds it.
    const uint32_t unitWidth = state.hMax * BlockSide;
    const size_t across = (state.width + unitWidth - 1) / unitWidth;
    size_t total = 0;
    for (uint32_t i = 0; i < state.componentCount; ++i)
    {
        Component& component = state.components[i];
        component.stride = across * component.h * state.size;
        total += component.stride * component.v * state.size;
    }
    uint8_t* planes = new (std::nothrow) uint8_t[total];
    Graphics::Surface surface(info->width, info->height, Graphics::PixelFormat::PremultipliedArgb);
    if (planes == nullptr || !surface.Valid())
    {
        delete[] planes;
        return DecodeError::OutOfMemory;
    }
    size_t offset = 0;
    for (uint32_t i = 0; i < state.componentCount; ++i)
    {
        Component& component = state.components[i];
        component.plane = planes + offset;
        offset += component.stride * component.v * state.size;
    }
    Bits bits(bytes + reader.Offset(), count - reader.Offset());
    error = ReadScan(bits, state, surface);
    delete[] planes;
    if (error == DecodeError::None)
    {
        *out = std::move(surface);
    }
    return error;
}

} // namespace

DecodeError JpegProbe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info)
{
    State* state = new (std::nothrow) State;
    if (state == nullptr)
    {
        return DecodeError::OutOfMemory;
    }
    Reader reader(bytes, count);
    const DecodeError error = ReadHeaders(reader, *state, limits, true, info);
    delete state;
    return error;
}

DecodeError JpegDecode(const uint8_t* bytes, size_t count, const Limits& limits,
                       Graphics::Surface* out, Info* info)
{
    State* state = new (std::nothrow) State;
    if (state == nullptr)
    {
        return DecodeError::OutOfMemory;
    }
    Reader reader(bytes, count);
    const DecodeError error = Decode(reader, bytes, count, limits, *state, out, info);
    delete state;
    return error;
}

} // namespace FeatherOS::Image
