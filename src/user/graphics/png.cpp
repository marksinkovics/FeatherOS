#include "png.h"

#include <new>
#include <string.h>

namespace FeatherOS::Graphics
{

namespace
{

constexpr size_t ChunkSize = 65536;
constexpr uint8_t Signature[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

enum class Filter : uint8_t
{
    None = 0,
    Sub = 1,
    Up = 2,
};

struct CrcTable
{
    uint32_t entries[256];
};

constexpr CrcTable MakeCrcTable()
{
    CrcTable table{};
    for (uint32_t value = 0; value < 256; ++value)
    {
        uint32_t entry = value;
        for (int bit = 0; bit < 8; ++bit)
        {
            entry = (entry & 1) != 0 ? 0xEDB88320U ^ (entry >> 1) : entry >> 1;
        }
        table.entries[value] = entry;
    }
    return table;
}

constexpr CrcTable Crcs = MakeCrcTable();

void PutBigEndian(uint8_t* bytes, uint32_t value)
{
    bytes[0] = static_cast<uint8_t>(value >> 24);
    bytes[1] = static_cast<uint8_t>(value >> 16);
    bytes[2] = static_cast<uint8_t>(value >> 8);
    bytes[3] = static_cast<uint8_t>(value);
}

bool WriteChunk(ByteSink* sink, const char* type, const uint8_t* data, size_t count)
{
    uint8_t head[8];
    PutBigEndian(head, static_cast<uint32_t>(count));
    memcpy(head + 4, type, 4);
    uint8_t tail[4];
    PutBigEndian(tail, Crc32(data, count, Crc32(head + 4, 4)));
    return sink->Write(head, sizeof(head)) && (count == 0 || sink->Write(data, count)) &&
           sink->Write(tail, sizeof(tail));
}

class ImageData final : public ByteSink
{
public:
    explicit ImageData(ByteSink* sink)
        : m_sink(sink), m_buffer(new (std::nothrow) uint8_t[ChunkSize])
    {
    }
    ~ImageData() override
    {
        delete[] m_buffer;
    }
    ImageData(const ImageData&) = delete;
    ImageData& operator=(const ImageData&) = delete;

    bool Valid() const
    {
        return m_buffer != nullptr;
    }

    bool Write(const uint8_t* bytes, size_t count) override
    {
        while (count > 0)
        {
            const size_t space = ChunkSize - m_used;
            const size_t taken = count < space ? count : space;
            memcpy(m_buffer + m_used, bytes, taken);
            m_used += taken;
            bytes += taken;
            count -= taken;
            if (m_used == ChunkSize && !Flush())
            {
                return false;
            }
        }
        return true;
    }

    bool Flush()
    {
        const size_t used = m_used;
        m_used = 0;
        return used == 0 || WriteChunk(m_sink, "IDAT", m_buffer, used);
    }

private:
    ByteSink* m_sink;
    uint8_t* m_buffer;
    size_t m_used = 0;
};

bool Opaque(const PngImage& image)
{
    if (image.format == PixelFormat::Xrgb)
    {
        return true;
    }
    for (int32_t y = 0; y < image.height; ++y)
    {
        const uint32_t* row = image.pixels + static_cast<size_t>(y) * image.stride;
        for (int32_t x = 0; x < image.width; ++x)
        {
            if (row[x] >> 24 != 0xFF)
            {
                return false;
            }
        }
    }
    return true;
}

uint8_t Straight(uint32_t channel, uint32_t alpha)
{
    if (alpha == 0)
    {
        return 0;
    }
    const uint32_t value = (channel * 255 + alpha / 2) / alpha;
    return static_cast<uint8_t>(value < 255 ? value : 255);
}

uint32_t Magnitude(uint8_t byte)
{
    return byte < 128 ? byte : 256U - byte;
}

} // namespace

struct PngWriter::State
{
    State(const PngImage& source, ByteSink* output, bool opaque)
        : image(source), sink(output), data(output), deflater(&data), channels(opaque ? 3 : 4),
          length(static_cast<size_t>(source.width) * channels),
          current(new (std::nothrow) uint8_t[length + 1]()),
          previous(new (std::nothrow) uint8_t[length + 1]())
    {
    }
    ~State()
    {
        delete[] current;
        delete[] previous;
    }
    State(const State&) = delete;
    State& operator=(const State&) = delete;

    bool Valid() const
    {
        return data.Valid() && deflater.Valid() && current != nullptr && previous != nullptr;
    }

    bool EncodeRow();

    PngImage image;
    ByteSink* sink;
    ImageData data;
    Deflater deflater;
    size_t channels;
    size_t length;
    // Each holds a filter byte and then a row.
    uint8_t* current;
    uint8_t* previous;
    int32_t row = 0;
};

bool PngWriter::State::EncodeRow()
{
    const uint32_t* pixels = image.pixels + static_cast<size_t>(row) * image.stride;
    uint8_t* raw = current + 1;
    for (int32_t x = 0; x < image.width; ++x)
    {
        const uint32_t pixel = pixels[x];
        uint8_t* out = raw + static_cast<size_t>(x) * channels;
        const auto red = static_cast<uint8_t>(pixel >> 16);
        const auto green = static_cast<uint8_t>(pixel >> 8);
        const auto blue = static_cast<uint8_t>(pixel);
        if (channels == 3)
        {
            out[0] = red;
            out[1] = green;
            out[2] = blue;
        }
        else
        {
            const uint32_t alpha = pixel >> 24;
            out[0] = Straight(red, alpha);
            out[1] = Straight(green, alpha);
            out[2] = Straight(blue, alpha);
            out[3] = static_cast<uint8_t>(alpha);
        }
    }

    const uint8_t* above = previous + 1;
    uint32_t none = 0;
    uint32_t sub = 0;
    uint32_t up = 0;
    for (size_t index = 0; index < length; ++index)
    {
        const uint8_t left = index >= channels ? raw[index - channels] : 0;
        none += Magnitude(raw[index]);
        sub += Magnitude(static_cast<uint8_t>(raw[index] - left));
        up += Magnitude(static_cast<uint8_t>(raw[index] - above[index]));
    }
    Filter filter = Filter::None;
    uint32_t best = none;
    if (sub < best)
    {
        filter = Filter::Sub;
        best = sub;
    }
    if (up < best)
    {
        filter = Filter::Up;
    }

    // The row above is not needed after this one, so the filtered bytes take its place.
    uint8_t* filtered = previous + 1;
    for (size_t index = 0; index < length; ++index)
    {
        uint8_t predicted = 0;
        if (filter == Filter::Sub && index >= channels)
        {
            predicted = raw[index - channels];
        }
        else if (filter == Filter::Up)
        {
            predicted = filtered[index];
        }
        filtered[index] = static_cast<uint8_t>(raw[index] - predicted);
    }
    previous[0] = static_cast<uint8_t>(filter);
    const bool fed = deflater.Feed(previous, length + 1);
    uint8_t* scratch = previous;
    previous = current;
    current = scratch;
    ++row;
    return fed;
}

uint32_t Crc32(const uint8_t* bytes, size_t count, uint32_t crc)
{
    crc = ~crc;
    for (size_t index = 0; index < count; ++index)
    {
        crc = Crcs.entries[(crc ^ bytes[index]) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

PngWriter::~PngWriter()
{
    delete m_state;
}

PngResult PngWriter::Begin(const PngImage& image, ByteSink* sink)
{
    delete m_state;
    m_state = nullptr;
    m_result = PngResult::BadImage;
    if (image.pixels == nullptr || image.width < 1 || image.width > MaximumDimension ||
        image.height < 1 || image.height > MaximumDimension || image.stride < image.width ||
        (image.format != PixelFormat::Xrgb && image.format != PixelFormat::PremultipliedArgb))
    {
        return m_result;
    }
    const bool opaque = Opaque(image);
    m_state = new (std::nothrow) State(image, sink, opaque);
    m_result = PngResult::WriteFailed;
    if (m_state == nullptr || !m_state->Valid())
    {
        return m_result;
    }

    uint8_t header[13] = {};
    PutBigEndian(header, static_cast<uint32_t>(image.width));
    PutBigEndian(header + 4, static_cast<uint32_t>(image.height));
    header[8] = 8;
    header[9] = opaque ? 2 : 6;
    if (!sink->Write(Signature, sizeof(Signature)) ||
        !WriteChunk(sink, "IHDR", header, sizeof(header)))
    {
        return m_result;
    }
    m_result = PngResult::More;
    return PngResult::Ok;
}

PngResult PngWriter::Step(int32_t rows)
{
    if (m_result != PngResult::More)
    {
        return m_result;
    }
    State& state = *m_state;
    for (; rows > 0 && state.row < state.image.height; --rows)
    {
        if (!state.EncodeRow())
        {
            m_result = PngResult::WriteFailed;
            return m_result;
        }
    }
    if (state.row < state.image.height)
    {
        return m_result;
    }
    m_result =
        state.deflater.Finish() && state.data.Flush() && WriteChunk(state.sink, "IEND", nullptr, 0)
            ? PngResult::Ok
            : PngResult::WriteFailed;
    return m_result;
}

PngResult WritePng(const PngImage& image, ByteSink* sink)
{
    PngWriter writer;
    PngResult result = writer.Begin(image, sink);
    if (result != PngResult::Ok)
    {
        return result;
    }
    do
    {
        result = writer.Step(image.height);
    } while (result == PngResult::More);
    return result;
}

} // namespace FeatherOS::Graphics
