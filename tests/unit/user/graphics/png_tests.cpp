#include "user/graphics/allocation_count.h"
#include "user/graphics/inflate.h"
#include "user/graphics/png.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Graphics::ByteSink;
using FeatherOS::Graphics::Crc32;
using FeatherOS::Graphics::MaximumDimension;
using FeatherOS::Graphics::PixelFormat;
using FeatherOS::Graphics::PngImage;
using FeatherOS::Graphics::PngResult;
using FeatherOS::Graphics::PngWriter;
using FeatherOS::Graphics::WritePng;
using FeatherOS::TestSupport::BigEndian32;
using FeatherOS::TestSupport::StartCountingAllocations;
using FeatherOS::TestSupport::StopCountingAllocations;
using FeatherOS::TestSupport::ZlibDecode;
using Bytes = std::vector<uint8_t>;

class Collect final : public ByteSink
{
public:
    bool Write(const uint8_t* data, size_t count) override
    {
        ++writes;
        if (writes > accepted)
        {
            return false;
        }
        bytes.insert(bytes.end(), data, data + count);
        return true;
    }

    Bytes bytes;
    size_t writes = 0;
    size_t accepted = SIZE_MAX;
};

class Count final : public ByteSink
{
public:
    bool Write(const uint8_t*, size_t count) override
    {
        total += count;
        return true;
    }

    size_t total = 0;
};

uint32_t ReferenceCrc32(const uint8_t* bytes, size_t count)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t index = 0; index < count; ++index)
    {
        crc ^= bytes[index];
        for (int bit = 0; bit < 8; ++bit)
        {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1)));
        }
    }
    return ~crc;
}

struct Decoded
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t channels = 0;
    size_t data_chunks = 0;
    Bytes samples;
};

Decoded Decode(const Bytes& png)
{
    const uint8_t signature[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    REQUIRE(png.size() > sizeof(signature));
    REQUIRE(std::memcmp(png.data(), signature, sizeof(signature)) == 0);

    Decoded image;
    Bytes stream;
    std::string order;
    size_t offset = sizeof(signature);
    while (offset < png.size())
    {
        REQUIRE(png.size() - offset >= 12);
        const size_t length = BigEndian32(&png[offset]);
        REQUIRE(png.size() - offset - 12 >= length);
        const std::string type(reinterpret_cast<const char*>(&png[offset + 4]), 4);
        const uint8_t* data = &png[offset + 8];
        REQUIRE(BigEndian32(data + length) == ReferenceCrc32(&png[offset + 4], length + 4));
        if (type == "IHDR")
        {
            REQUIRE(order.empty());
            REQUIRE(length == 13);
            image.width = BigEndian32(data);
            image.height = BigEndian32(data + 4);
            REQUIRE(data[8] == 8);
            REQUIRE((data[9] == 2 || data[9] == 6));
            image.channels = data[9] == 2 ? 3 : 4;
            REQUIRE((data[10] == 0 && data[11] == 0 && data[12] == 0));
            order += 'H';
        }
        else if (type == "IDAT")
        {
            REQUIRE(length <= 65536);
            stream.insert(stream.end(), data, data + length);
            ++image.data_chunks;
            order += 'D';
        }
        else
        {
            REQUIRE(type == "IEND");
            REQUIRE(length == 0);
            order += 'E';
        }
        offset += length + 12;
    }
    REQUIRE(order == "H" + std::string(image.data_chunks, 'D') + "E");
    REQUIRE(stream.size() > 2);
    CHECK(stream[0] == 0x78);
    CHECK(stream[1] == 0x5E);

    Bytes filtered;
    REQUIRE(ZlibDecode(stream, filtered));
    const size_t length = size_t{image.width} * image.channels;
    REQUIRE(filtered.size() == (length + 1) * image.height);
    image.samples.resize(length * image.height);
    for (size_t y = 0; y < image.height; ++y)
    {
        const uint8_t* row = &filtered[y * (length + 1)];
        REQUIRE(row[0] <= 2);
        for (size_t index = 0; index < length; ++index)
        {
            uint8_t predicted = 0;
            if (row[0] == 1 && index >= image.channels)
            {
                predicted = image.samples[y * length + index - image.channels];
            }
            else if (row[0] == 2 && y > 0)
            {
                predicted = image.samples[(y - 1) * length + index];
            }
            image.samples[y * length + index] = static_cast<uint8_t>(row[1 + index] + predicted);
        }
    }
    return image;
}

enum class Alpha
{
    None,
    Zero,
    Opaque,
    Random,
};

std::vector<uint32_t> RandomPixels(int32_t width, int32_t height, Alpha alpha)
{
    std::mt19937 random(static_cast<uint32_t>(width * 31 + height));
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * height);
    for (uint32_t& pixel : pixels)
    {
        pixel = random();
        if (alpha == Alpha::Zero)
        {
            // The colour bits stay, so that they are seen to be dropped.
            pixel &= 0x00FFFFFF;
        }
        else if (alpha == Alpha::Opaque)
        {
            pixel |= 0xFF000000;
        }
        else if (alpha == Alpha::Random)
        {
            const uint32_t value = pixel >> 24;
            uint32_t premultiplied = value << 24;
            for (int shift = 0; shift < 24; shift += 8)
            {
                premultiplied |= ((pixel >> shift & 0xFF) % (value + 1)) << shift;
            }
            pixel = premultiplied;
        }
    }
    return pixels;
}

// Noise with stretches copied from a little earlier, ending part way into a pixel, so that the
// encoder meets matches of every length.
std::vector<uint32_t> Patchwork(size_t count)
{
    std::mt19937 random(7);
    std::vector<uint32_t> pixels;
    while (pixels.size() < count)
    {
        for (int fresh = 0; fresh < 3; ++fresh)
        {
            pixels.push_back(random() & 0x00FFFFFF);
        }
        const size_t distance = 1 + random() % pixels.size() % 500;
        for (size_t left = 1 + random() % 90; left > 0; --left)
        {
            pixels.push_back(pixels[pixels.size() - distance]);
        }
        const uint32_t kept = 0xFFFFFFU << 8 * (1 + random() % 3) & 0x00FFFFFF;
        pixels.push_back((pixels[pixels.size() - distance] & kept) | (random() & ~kept & 0xFFFFFF));
    }
    pixels.resize(count);
    return pixels;
}

void CheckImage(const PngImage& image, uint32_t channels)
{
    Collect sink;
    REQUIRE(WritePng(image, &sink) == PngResult::Ok);
    const Decoded decoded = Decode(sink.bytes);
    REQUIRE(decoded.width == static_cast<uint32_t>(image.width));
    REQUIRE(decoded.height == static_cast<uint32_t>(image.height));
    REQUIRE(decoded.channels == channels);

    Bytes expected;
    for (int32_t y = 0; y < image.height; ++y)
    {
        for (int32_t x = 0; x < image.width; ++x)
        {
            const uint32_t pixel = image.pixels[static_cast<size_t>(y) * image.stride + x];
            const uint32_t alpha = pixel >> 24;
            for (int shift = 16; shift >= 0; shift -= 8)
            {
                uint32_t value = pixel >> shift & 0xFF;
                if (channels == 4)
                {
                    value = alpha == 0 ? 0 : (value * 255 + alpha / 2) / alpha;
                }
                expected.push_back(static_cast<uint8_t>(value));
            }
            if (channels == 4)
            {
                expected.push_back(static_cast<uint8_t>(alpha));
            }
        }
    }
    CHECK(decoded.samples == expected);
}

} // namespace

TEST_CASE("png: CRC-32 is PNG's and chains", "[graphics][png]")
{
    const auto* text = reinterpret_cast<const uint8_t*>("123456789");
    CHECK(Crc32(text, 9) == 0xCBF43926U);
    CHECK(Crc32(text + 4, 5, Crc32(text, 4)) == 0xCBF43926U);
}

TEST_CASE("png: random images round-trip", "[graphics][png]")
{
    const int32_t sizes[][2] = {{1, 1}, {1, 16384}, {16384, 1}, {333, 77}};
    for (const auto& size : sizes)
    {
        const int32_t width = size[0];
        const int32_t height = size[1];
        CAPTURE(width, height);
        const struct
        {
            PixelFormat format;
            Alpha alpha;
            uint32_t channels;
        } kinds[] = {{PixelFormat::Xrgb, Alpha::None, 3},
                     {PixelFormat::PremultipliedArgb, Alpha::Zero, 4},
                     {PixelFormat::PremultipliedArgb, Alpha::Opaque, 3},
                     {PixelFormat::PremultipliedArgb, Alpha::Random, 4}};
        for (const auto& kind : kinds)
        {
            CAPTURE(static_cast<int>(kind.alpha));
            const std::vector<uint32_t> pixels = RandomPixels(width, height, kind.alpha);
            CheckImage({pixels.data(), width, height, width, kind.format}, kind.channels);
        }
    }
}

TEST_CASE("png: a gradient with a stride compresses over several chunks", "[graphics][png]")
{
    constexpr int32_t Width = 640;
    constexpr int32_t Height = 480;
    constexpr int32_t Stride = 700;
    std::vector<uint32_t> pixels(size_t{Stride} * Height, 0xDEADBEEF);
    for (int32_t y = 0; y < Height; ++y)
    {
        for (int32_t x = 0; x < Width; ++x)
        {
            pixels[static_cast<size_t>(y) * Stride + x] =
                static_cast<uint32_t>((x & 0xFF) << 16 | (y & 0xFF) << 8 | ((x + y) & 0xFF));
        }
    }
    const PngImage image{pixels.data(), Width, Height, Stride, PixelFormat::Xrgb};
    CheckImage(image, 3);
    Collect sink;
    REQUIRE(WritePng(image, &sink) == PngResult::Ok);
    CHECK(sink.bytes.size() < size_t{Width} * Height * 3 / 8);

    const std::vector<uint32_t> noise = RandomPixels(Width, Height, Alpha::None);
    Collect large;
    REQUIRE(WritePng({noise.data(), Width, Height, Width, PixelFormat::Xrgb}, &large) ==
            PngResult::Ok);
    CHECK(Decode(large.bytes).data_chunks > 1);
}

TEST_CASE("png: matches of every length decode", "[graphics][png]")
{
    const std::vector<uint32_t> pixels = Patchwork(size_t{2000} * 100);
    CheckImage({pixels.data(), 2000, 100, 2000, PixelFormat::Xrgb}, 3);
}

TEST_CASE("png: steps give the bytes of one call", "[graphics][png]")
{
    const std::vector<uint32_t> pixels = RandomPixels(37, 200, Alpha::Random);
    const PngImage image{pixels.data(), 37, 200, 37, PixelFormat::PremultipliedArgb};
    Collect whole;
    REQUIRE(WritePng(image, &whole) == PngResult::Ok);

    Collect stepped;
    PngWriter writer;
    CHECK(writer.Step(1) == PngResult::BadImage);
    REQUIRE(writer.Begin(image, &stepped) == PngResult::Ok);
    CHECK(writer.Step(0) == PngResult::More);
    CHECK(writer.Step(64) == PngResult::More);
    CHECK(writer.Step(64) == PngResult::More);
    CHECK(writer.Step(64) == PngResult::More);
    CHECK(writer.Step(8) == PngResult::Ok);
    CHECK(stepped.bytes == whole.bytes);
    CHECK(writer.Step(1) == PngResult::Ok);
    CHECK(stepped.bytes == whole.bytes);
}

TEST_CASE("png: a bad image writes nothing", "[graphics][png]")
{
    const uint32_t pixel = 0;
    const PngImage bad[] = {
        {nullptr, 1, 1, 1, PixelFormat::Xrgb},
        {&pixel, 0, 1, 1, PixelFormat::Xrgb},
        {&pixel, 1, 0, 1, PixelFormat::Xrgb},
        {&pixel, MaximumDimension + 1, 1, MaximumDimension + 1, PixelFormat::Xrgb},
        {&pixel, 1, MaximumDimension + 1, 1, PixelFormat::Xrgb},
        {&pixel, 2, 1, 1, PixelFormat::Xrgb},
        {&pixel, 1, 1, 1, static_cast<PixelFormat>(2)},
    };
    for (const PngImage& image : bad)
    {
        Collect sink;
        CHECK(WritePng(image, &sink) == PngResult::BadImage);
        CHECK(sink.writes == 0);
    }
}

TEST_CASE("png: nothing more is written after the sink fails", "[graphics][png]")
{
    const std::vector<uint32_t> pixels = RandomPixels(200, 200, Alpha::None);
    const PngImage image{pixels.data(), 200, 200, 200, PixelFormat::Xrgb};
    Collect whole;
    REQUIRE(WritePng(image, &whole) == PngResult::Ok);
    for (size_t accepted = 0; accepted < whole.writes; ++accepted)
    {
        CAPTURE(accepted);
        Collect sink;
        sink.accepted = accepted;
        CHECK(WritePng(image, &sink) == PngResult::WriteFailed);
        CHECK(sink.writes == accepted + 1);
    }
}

TEST_CASE("png: memory does not grow with the height", "[graphics][png]")
{
    const std::vector<uint32_t> pixels = RandomPixels(16384, 4, Alpha::None);
    CheckImage({pixels.data(), 16384, 4, 16384, PixelFormat::Xrgb}, 3);
    const std::vector<uint32_t> widest = RandomPixels(16384, 4, Alpha::Random);
    CheckImage({widest.data(), 16384, 4, 16384, PixelFormat::PremultipliedArgb}, 4);

    const std::vector<uint32_t> tall = RandomPixels(64, 4096, Alpha::None);
    size_t allocated[2] = {};
    const int32_t heights[2] = {64, 4096};
    for (int run = 0; run < 2; ++run)
    {
        Count sink;
        StartCountingAllocations();
        const PngResult result =
            WritePng({tall.data(), 64, heights[run], 64, PixelFormat::Xrgb}, &sink);
        allocated[run] = StopCountingAllocations();
        CHECK(result == PngResult::Ok);
        CHECK(sink.total > 0);
    }
    CHECK(allocated[0] == allocated[1]);
    // Window and tables, the chunk buffer, two rows and the state around them.
    CHECK(allocated[0] > 384U * 1024);
    CHECK(allocated[0] < 400U * 1024);
}
