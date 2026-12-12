#include "builder.h"
#include "user/graphics/allocation_count.h"
#include "user/graphics/png.h"
#include "user/image/image.h"
#include "user/image/inflate.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdlib>
#include <random>
#include <utility>
#include <vector>

namespace
{

using FeatherOS::Graphics::PixelFormat;
using FeatherOS::Graphics::PngImage;
using FeatherOS::Graphics::PngResult;
using FeatherOS::Graphics::Surface;
using FeatherOS::Graphics::WritePng;
using FeatherOS::Image::Decode;
using FeatherOS::Image::DecodeError;
using FeatherOS::Image::Format;
using FeatherOS::Image::InflateSink;
using FeatherOS::Image::InflateSource;
using FeatherOS::Image::Inflater;
using FeatherOS::Image::Info;
using FeatherOS::Image::Limits;
using FeatherOS::Image::Probe;
using FeatherOS::TestSupport::CollectBytes;
using FeatherOS::TestSupport::Concat;
using FeatherOS::TestSupport::FixedBomb;
using FeatherOS::TestSupport::FixedZlib;
using FeatherOS::TestSupport::ImageBytes;
using FeatherOS::TestSupport::PngChunk;
using FeatherOS::TestSupport::PngFile;
using FeatherOS::TestSupport::PngHeaderData;
using FeatherOS::TestSupport::PngSignatureBytes;
using FeatherOS::TestSupport::StartCountingAllocations;
using FeatherOS::TestSupport::StopCountingAllocations;
using FeatherOS::TestSupport::StoredZlib;
using Bytes = ImageBytes;

constexpr uint32_t Transparent = 0;

struct Result
{
    DecodeError error;
    Surface surface;
    Info info;
};

// The input is copied to an exact-size allocation, so a read past its end is an ASan report.
Result Run(const Bytes& file, const Limits& limits = Limits())
{
    const Bytes exact(file);
    Result result{DecodeError::None, Surface(0, 0), Info()};
    result.error = Decode(exact.data(), exact.size(), limits, &result.surface, &result.info);
    return result;
}

uint32_t Scale(uint32_t value, uint32_t depth)
{
    return depth == 16 ? value >> 8 : value * 255 / ((1U << depth) - 1);
}

uint32_t Pack(uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha)
{
    const auto mul = [&](uint32_t c) { return (c * alpha + 127) / 255; };
    return alpha << 24 | mul(red) << 16 | mul(green) << 8 | mul(blue);
}

struct Spec
{
    uint8_t type = 0;
    uint8_t depth = 8;
    Bytes palette;      // r g b per entry, type 3
    Bytes paletteAlpha; // the tRNS bytes, type 3
    bool hasTransparentSample = false;
    uint32_t transparent[3] = {0, 0, 0};

    uint32_t Channels() const
    {
        return type == 2 ? 3 : type == 4 ? 2 : type == 6 ? 4 : 1;
    }
};

uint32_t ExpectedPixel(const Spec& spec, const uint32_t* s)
{
    const uint32_t d = spec.depth;
    switch (spec.type)
    {
    case 0:
    {
        const uint32_t g = Scale(s[0], d);
        const bool clear = spec.hasTransparentSample && s[0] == spec.transparent[0];
        return Pack(g, g, g, clear ? 0 : 255);
    }
    case 2:
    {
        const bool clear = spec.hasTransparentSample && s[0] == spec.transparent[0] &&
                           s[1] == spec.transparent[1] && s[2] == spec.transparent[2];
        return Pack(Scale(s[0], d), Scale(s[1], d), Scale(s[2], d), clear ? 0 : 255);
    }
    case 3:
    {
        const uint8_t* entry = &spec.palette[3 * s[0]];
        const uint32_t alpha = s[0] < spec.paletteAlpha.size() ? spec.paletteAlpha[s[0]] : 255;
        return Pack(entry[0], entry[1], entry[2], alpha);
    }
    case 4:
    {
        const uint32_t g = Scale(s[0], d);
        return Pack(g, g, g, Scale(s[1], d));
    }
    default:
        return Pack(Scale(s[0], d), Scale(s[1], d), Scale(s[2], d), Scale(s[3], d));
    }
}

Bytes PackRow(const std::vector<uint32_t>& samples, uint32_t depth)
{
    Bytes row;
    uint32_t bit = 0;
    for (const uint32_t sample : samples)
    {
        if (depth == 16)
        {
            row.push_back(static_cast<uint8_t>(sample >> 8));
            row.push_back(static_cast<uint8_t>(sample));
            continue;
        }
        if (bit % 8 == 0)
        {
            row.push_back(0);
        }
        row.back() = static_cast<uint8_t>(row.back() | (sample << (8 - depth - bit % 8)));
        bit += depth;
    }
    return row;
}

uint8_t Reference(uint8_t type, int a, int b, int c)
{
    switch (type)
    {
    case 1:
        return static_cast<uint8_t>(a);
    case 2:
        return static_cast<uint8_t>(b);
    case 3:
        return static_cast<uint8_t>((a + b) / 2);
    case 4:
    {
        const int p = a + b - c;
        const int pa = std::abs(p - a);
        const int pb = std::abs(p - b);
        const int pc = std::abs(p - c);
        return static_cast<uint8_t>(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
    }
    default:
        return 0;
    }
}

Bytes FilterRow(uint8_t type, const Bytes& row, const Bytes& previous, size_t step)
{
    Bytes out = {type};
    for (size_t i = 0; i < row.size(); ++i)
    {
        const int a = i >= step ? row[i - step] : 0;
        const int b = previous[i];
        const int c = i >= step ? previous[i - step] : 0;
        out.push_back(static_cast<uint8_t>(row[i] - Reference(type, a, b, c)));
    }
    return out;
}

// filter 5 stands for a seeded mix of 0 to 4 per row.
Bytes BuildFile(const Spec& spec, uint32_t width, uint32_t height, uint32_t seed, int filter,
                std::vector<uint32_t>* expected, bool deflated = false)
{
    std::mt19937 random(seed);
    const uint32_t channels = spec.Channels();
    const uint32_t depth = spec.depth;
    const size_t step = std::max<size_t>(1, channels * depth / 8);
    Bytes raw;
    Bytes previous;
    expected->clear();
    for (uint32_t y = 0; y < height; ++y)
    {
        std::vector<uint32_t> samples(static_cast<size_t>(width) * channels);
        for (uint32_t& sample : samples)
        {
            const uint32_t limit = spec.type == 3 ? static_cast<uint32_t>(spec.palette.size() / 3)
                                                  : 1U << depth;
            sample = random() % limit;
            if (spec.hasTransparentSample && random() % 3 == 0)
            {
                sample = spec.transparent[random() % 3 % channels];
            }
        }
        if (spec.hasTransparentSample && spec.type != 3)
        {
            // Whole matching pixels as well as single matching samples.
            for (uint32_t x = 0; x < width; x += 2)
            {
                for (uint32_t c = 0; c < channels; ++c)
                {
                    samples[x * channels + c] = spec.transparent[c % 3];
                }
            }
        }
        for (uint32_t x = 0; x < width; ++x)
        {
            expected->push_back(ExpectedPixel(spec, &samples[x * channels]));
        }
        const Bytes row = PackRow(samples, depth);
        if (previous.empty())
        {
            previous.assign(row.size(), 0);
        }
        const uint8_t type = filter == 5 ? static_cast<uint8_t>(random() % 5)
                                         : static_cast<uint8_t>(filter);
        const Bytes filtered = FilterRow(type, row, previous, step);
        raw.insert(raw.end(), filtered.begin(), filtered.end());
        previous = row;
    }
    Bytes middle;
    if (spec.type == 3)
    {
        middle = PngChunk("PLTE", spec.palette);
        if (!spec.paletteAlpha.empty())
        {
            middle = Concat({middle, PngChunk("tRNS", spec.paletteAlpha)});
        }
    }
    else if (spec.hasTransparentSample)
    {
        Bytes data;
        for (uint32_t i = 0; i < (spec.type == 0 ? 1U : 3U); ++i)
        {
            data.push_back(static_cast<uint8_t>(spec.transparent[i] >> 8));
            data.push_back(static_cast<uint8_t>(spec.transparent[i]));
        }
        middle = PngChunk("tRNS", data);
    }
    return PngFile(PngHeaderData(width, height, spec.depth, spec.type), middle,
                   deflated ? FixedZlib(raw) : StoredZlib(raw));
}

// The image is cut into the seven passes, each filtered on its own with a seeded mix.
Bytes BuildAdam7(const Spec& spec, uint32_t width, uint32_t height, uint32_t seed,
                 std::vector<uint32_t>* expected)
{
    static const uint32_t Passes[7][4] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                                          {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
    std::mt19937 random(seed);
    const uint32_t channels = spec.Channels();
    const uint32_t depth = spec.depth;
    const size_t step = std::max<size_t>(1, channels * depth / 8);
    const uint32_t limit =
        spec.type == 3 ? static_cast<uint32_t>(spec.palette.size() / 3) : 1U << depth;
    std::vector<std::vector<uint32_t>> samples(static_cast<size_t>(width) * height);
    expected->clear();
    for (std::vector<uint32_t>& pixel : samples)
    {
        for (uint32_t c = 0; c < channels; ++c)
        {
            pixel.push_back(random() % limit);
        }
        expected->push_back(ExpectedPixel(spec, pixel.data()));
    }
    Bytes raw;
    for (const auto& [x0, y0, dx, dy] : Passes)
    {
        Bytes previous;
        for (uint32_t y = y0; y < height && x0 < width; y += dy)
        {
            std::vector<uint32_t> row;
            for (uint32_t x = x0; x < width; x += dx)
            {
                const auto& pixel = samples[static_cast<size_t>(y) * width + x];
                row.insert(row.end(), pixel.begin(), pixel.end());
            }
            const Bytes packed = PackRow(row, depth);
            if (previous.empty())
            {
                previous.assign(packed.size(), 0);
            }
            const Bytes filtered =
                FilterRow(static_cast<uint8_t>(random() % 5), packed, previous, step);
            raw.insert(raw.end(), filtered.begin(), filtered.end());
            previous = packed;
        }
    }
    Bytes middle;
    if (spec.type == 3)
    {
        middle = PngChunk("PLTE", spec.palette);
    }
    return PngFile(PngHeaderData(width, height, spec.depth, spec.type, 1), middle, StoredZlib(raw));
}

void CheckPixels(const Result& result, const std::vector<uint32_t>& expected, uint32_t width,
                 uint32_t height)
{
    REQUIRE(result.error == DecodeError::None);
    REQUIRE(result.surface.Valid());
    REQUIRE(result.surface.Format() == PixelFormat::PremultipliedArgb);
    REQUIRE(result.surface.Width() == static_cast<int32_t>(width));
    REQUIRE(result.surface.Height() == static_cast<int32_t>(height));
    for (uint32_t i = 0; i < expected.size(); ++i)
    {
        const uint32_t got = result.surface.Pixels()[i];
        if (got != expected[i])
        {
            FAIL("pixel " << i << " is " << std::hex << got << ", expected " << expected[i]);
        }
    }
}

const std::pair<uint8_t, uint8_t> Formats[] = {
    {0, 1}, {0, 2}, {0, 4}, {0, 8}, {0, 16}, {2, 8},  {2, 16}, {3, 1},
    {3, 2}, {3, 4}, {3, 8}, {4, 8}, {4, 16}, {6, 8},  {6, 16},
};

Bytes Palette(uint32_t entries, uint32_t seed)
{
    std::mt19937 random(seed);
    Bytes palette;
    for (uint32_t i = 0; i < entries * 3; ++i)
    {
        palette.push_back(static_cast<uint8_t>(random()));
    }
    return palette;
}

} // namespace

TEST_CASE("png: every colour type and depth decodes under every filter", "[image][png]")
{
    for (const auto& [type, depth] : Formats)
    {
        for (const uint32_t width : {1U, 7U, 8U, 33U})
        {
            for (int filter = 0; filter <= 5; ++filter)
            {
                Spec spec;
                spec.type = type;
                spec.depth = depth;
                if (type == 3)
                {
                    spec.palette = Palette(1U << depth > 256 ? 256 : 1U << depth, 5);
                }
                std::vector<uint32_t> expected;
                const Bytes file = BuildFile(spec, width, 4, width * 31 + filter, filter, &expected);
                INFO("type " << int(type) << " depth " << int(depth) << " width " << width
                             << " filter " << filter);
                CheckPixels(Run(file), expected, width, 4);
            }
        }
    }
}

TEST_CASE("png: compressed IDAT data decodes the same", "[image][png]")
{
    Spec spec;
    spec.type = 6;
    spec.depth = 8;
    std::vector<uint32_t> expected;
    const Bytes file = BuildFile(spec, 40, 30, 3, 5, &expected, true);
    CheckPixels(Run(file), expected, 40, 30);
}

TEST_CASE("png: transparency for grey, rgb and palette", "[image][png]")
{
    for (const auto& [type, depth] : Formats)
    {
        if (type != 0 && type != 2 && type != 3)
        {
            continue;
        }
        Spec spec;
        spec.type = type;
        spec.depth = depth;
        const uint32_t maxSample = depth == 16 ? 0xFFFF : (1U << depth) - 1;
        spec.transparent[0] = maxSample;
        spec.transparent[1] = maxSample / 2;
        spec.transparent[2] = 0;
        if (type == 3)
        {
            const uint32_t entries = (1U << depth) > 256 ? 256 : 1U << depth;
            spec.palette = Palette(entries, 11);
            // Shorter than the palette: the entries past it stay opaque.
            spec.paletteAlpha = {0, 128, 1, 254};
            spec.paletteAlpha.resize(std::min<size_t>(entries, spec.paletteAlpha.size()));
        }
        else
        {
            spec.hasTransparentSample = true;
        }
        std::vector<uint32_t> expected;
        const Bytes file = BuildFile(spec, 9, 5, 77, 5, &expected);
        INFO("type " << int(type) << " depth " << int(depth));
        const Result result = Run(file);
        CheckPixels(result, expected, 9, 5);
        REQUIRE(result.info.alpha);
    }
}

TEST_CASE("png: 16 bit samples keep the high byte and compare tRNS whole", "[image][png]")
{
    // Grey 16-bit: 0x00FF -> 0x00, 0x7F80 -> 0x7F, 0x0100 transparent but 0x01FF is not.
    const Bytes raw = {0, 0x00, 0xFF, 0x7F, 0x80, 0x01, 0x00, 0x01, 0xFF};
    const Bytes trns = PngChunk("tRNS", {0x01, 0x00});
    const Result result =
        Run(PngFile(PngHeaderData(4, 1, 16, 0), trns, StoredZlib(raw)));
    REQUIRE(result.error == DecodeError::None);
    REQUIRE(result.surface.PixelAt(0, 0) == 0xFF000000U);
    REQUIRE(result.surface.PixelAt(1, 0) == 0xFF7F7F7FU);
    REQUIRE(result.surface.PixelAt(2, 0) == Transparent);
    REQUIRE(result.surface.PixelAt(3, 0) == 0xFF010101U);
}

TEST_CASE("png: premultiply rounds to nearest", "[image][png]")
{
    // RGBA 8-bit: alpha 128 over 255, 1 and 100; alpha 1 over 255; alpha 0 over 255.
    const Bytes raw = {0, 255, 1, 100, 128, 255, 255, 255, 1, 255, 255, 255, 0};
    const Result result = Run(PngFile(PngHeaderData(3, 1, 8, 6), {}, StoredZlib(raw)));
    REQUIRE(result.error == DecodeError::None);
    REQUIRE(result.surface.PixelAt(0, 0) == (0x80U << 24 | 128U << 16 | 1U << 8 | 50U));
    REQUIRE(result.surface.PixelAt(1, 0) == (0x01U << 24 | 1U << 16 | 1U << 8 | 1U));
    REQUIRE(result.surface.PixelAt(2, 0) == Transparent);
}

TEST_CASE("png: chunk layout variations decode", "[image][png]")
{
    Spec spec;
    spec.type = 2;
    spec.depth = 8;
    std::vector<uint32_t> expected;
    const Bytes plain = BuildFile(spec, 5, 3, 1, 5, &expected);
    REQUIRE(Run(plain).error == DecodeError::None);

    SECTION("IDAT split at every byte, with empty IDATs between")
    {
        Bytes raw;
        {
            // Pull the zlib stream back out of the plain file: its IDAT is the second chunk after
            // IHDR (8 + 25), so read length, skip type.
            const size_t at = 8 + 25;
            const size_t length = static_cast<size_t>(plain[at]) << 24 |
                                  static_cast<size_t>(plain[at + 1]) << 16 |
                                  static_cast<size_t>(plain[at + 2]) << 8 | plain[at + 3];
            raw.assign(plain.begin() + static_cast<std::ptrdiff_t>(at + 8),
                       plain.begin() + static_cast<std::ptrdiff_t>(at + 8 + length));
        }
        Bytes middle;
        for (const uint8_t byte : raw)
        {
            middle = Concat({middle, PngChunk("IDAT", {byte}), PngChunk("IDAT", {})});
        }
        const Bytes file = Concat({PngSignatureBytes(),
                                   PngChunk("IHDR", PngHeaderData(5, 3, 8, 2)), middle,
                                   PngChunk("IEND", {})});
        CheckPixels(Run(file), expected, 5, 3);
    }
    SECTION("ancillary chunks around the critical ones and bytes after IEND")
    {
        const Bytes ancillary = Concat({PngChunk("tEXt", {'a', 0, 'b'}), PngChunk("gAMA", {0, 0, 0, 1}),
                                        PngChunk("vpAg", {1, 2, 3})});
        const Bytes file = Concat({Bytes(plain.begin(), plain.begin() + 33), ancillary,
                                   Bytes(plain.begin() + 33, plain.end()), {9, 9, 9}});
        CheckPixels(Run(file), expected, 5, 3);
    }
}

TEST_CASE("png: Adam7 images decode for every colour type, depth and size", "[image][png][adam7]")
{
    for (const auto& [type, depth] : Formats)
    {
        Spec spec;
        spec.type = type;
        spec.depth = depth;
        if (type == 3)
        {
            spec.palette = Palette(1U << depth > 256 ? 256 : 1U << depth, 9);
        }
        for (uint32_t height = 1; height <= 9; ++height)
        {
            for (uint32_t width = 1; width <= 9; ++width)
            {
                std::vector<uint32_t> expected;
                const Bytes file = BuildAdam7(spec, width, height, width * 17 + height, &expected);
                INFO("type " << int(type) << " depth " << int(depth) << " size " << width << "x"
                             << height);
                CheckPixels(Run(file), expected, width, height);
            }
        }
        std::vector<uint32_t> expected;
        const Bytes file = BuildAdam7(spec, 33, 17, 4, &expected);
        CheckPixels(Run(file), expected, 33, 17);
    }
}

TEST_CASE("png: Adam7 passes with no pixels carry no bytes", "[image][png][adam7]")
{
    // 1x1 grey: only pass 1 has a pixel, so RawSize is 2.
    const Bytes header = PngHeaderData(1, 1, 8, 0, 1);
    const Result good = Run(PngFile(header, {}, StoredZlib({0, 77})));
    REQUIRE(good.error == DecodeError::None);
    REQUIRE(good.surface.Pixels()[0] == Pack(77, 77, 77, 255));
    // A filter byte in the place of an empty pass is data past the declared size.
    REQUIRE(Run(PngFile(header, {}, StoredZlib({0, 77, 0}))).error == DecodeError::DataSize);
    REQUIRE(Run(PngFile(header, {}, StoredZlib({0, 77, 5}))).error == DecodeError::DataSize);
    REQUIRE(Run(PngFile(header, {}, StoredZlib({0}))).error == DecodeError::DataSize);

    // 5x1: passes 1, 2, 4 and 6 hold a pixel at x 0, 4, 2 and 1 and 3; the others are empty.
    const Bytes five = PngFile(PngHeaderData(5, 1, 8, 0, 1), {},
                               StoredZlib({0, 10, 0, 50, 0, 30, 0, 20, 40}));
    const Result wide = Run(five);
    REQUIRE(wide.error == DecodeError::None);
    const uint32_t* pixels = wide.surface.Pixels();
    for (uint32_t x = 0; x < 5; ++x)
    {
        REQUIRE(pixels[x] == Pack((x + 1) * 10, (x + 1) * 10, (x + 1) * 10, 255));
    }
}

TEST_CASE("png: Adam7 errors in later passes leave no surface", "[image][png][adam7]")
{
    Spec spec;
    spec.type = 3;
    spec.depth = 8;
    spec.palette = Palette(4, 2);
    std::vector<uint32_t> expected;
    const Bytes good = BuildAdam7(spec, 9, 9, 3, &expected);
    REQUIRE(Run(good).error == DecodeError::None);
    // Every proper prefix of the file fails and leaves `out` invalid.
    for (size_t length = 0; length < good.size(); ++length)
    {
        const Result result = Run(Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length)));
        REQUIRE(result.error != DecodeError::None);
        REQUIRE_FALSE(result.surface.Valid());
    }
}

TEST_CASE("png: Probe reads an interlaced header", "[image][png][adam7]")
{
    const Bytes file = PngFile(PngHeaderData(5, 3, 8, 6, 1), {}, StoredZlib({}));
    Info info;
    REQUIRE(Probe(file.data(), file.size(), Limits(), &info) == DecodeError::None);
    REQUIRE(info.width == 5);
    REQUIRE(info.height == 3);
    REQUIRE(info.alpha);
}

TEST_CASE("png: WritePng output decodes to the same pixels", "[image][png]")
{
    struct Size
    {
        int32_t width;
        int32_t height;
    };
    for (const Size size : {Size{1, 1}, Size{1, 16384}, Size{16384, 1}, Size{333, 77}})
    {
        for (const PixelFormat format : {PixelFormat::Xrgb, PixelFormat::PremultipliedArgb})
        {
            for (const int mode : {0, 1, 2, 3})
            {
                if (format == PixelFormat::Xrgb && mode != 0)
                {
                    continue;
                }
                std::mt19937 random(static_cast<uint32_t>(size.width * 7 + size.height + mode));
                std::vector<uint32_t> pixels(static_cast<size_t>(size.width) * size.height);
                for (uint32_t& pixel : pixels)
                {
                    if (format == PixelFormat::Xrgb)
                    {
                        pixel = random() & 0xFFFFFF;
                        continue;
                    }
                    const uint32_t alpha = mode == 0   ? 0
                                           : mode == 1 ? 255
                                                       : (mode == 2 ? random() % 256 : 255 - random() % 4);
                    const uint32_t r = alpha == 0 ? 0 : random() % (alpha + 1);
                    const uint32_t g = alpha == 0 ? 0 : random() % (alpha + 1);
                    const uint32_t b = alpha == 0 ? 0 : random() % (alpha + 1);
                    pixel = alpha << 24 | r << 16 | g << 8 | b;
                }
                const PngImage image{pixels.data(), size.width, size.height, size.width, format};
                CollectBytes written;
                REQUIRE(WritePng(image, &written) == PngResult::Ok);
                const Result first = Run(written.bytes);
                REQUIRE(first.error == DecodeError::None);
                REQUIRE(first.surface.Width() == size.width);
                REQUIRE(first.surface.Height() == size.height);

                const bool exact = format == PixelFormat::Xrgb || mode < 2;
                for (size_t i = 0; i < pixels.size(); ++i)
                {
                    const uint32_t want = format == PixelFormat::Xrgb ? pixels[i] | 0xFF000000U
                                                                      : pixels[i];
                    const uint32_t got = first.surface.Pixels()[i];
                    if (exact)
                    {
                        REQUIRE(got == want);
                        continue;
                    }
                    REQUIRE((got >> 24) == (want >> 24));
                    for (int shift = 0; shift <= 16; shift += 8)
                    {
                        const int delta = static_cast<int>((got >> shift) & 0xFF) -
                                          static_cast<int>((want >> shift) & 0xFF);
                        REQUIRE(delta >= -1);
                        REQUIRE(delta <= 1);
                    }
                }

                const PngImage again{first.surface.Pixels(), size.width, size.height, size.width,
                                     PixelFormat::PremultipliedArgb};
                CollectBytes rewritten;
                REQUIRE(WritePng(again, &rewritten) == PngResult::Ok);
                const Result second = Run(rewritten.bytes);
                REQUIRE(second.error == DecodeError::None);
                for (size_t i = 0; i < pixels.size(); ++i)
                {
                    REQUIRE(second.surface.Pixels()[i] == first.surface.Pixels()[i]);
                }
            }
        }
    }
}

class WholeSource final : public InflateSource
{
public:
    explicit WholeSource(const Bytes& bytes) : m_bytes(bytes) {}

    bool Next(const uint8_t** bytes, size_t* count, DecodeError*) override
    {
        *bytes = m_bytes.data();
        *count = m_done ? 0 : m_bytes.size();
        m_done = true;
        return true;
    }

private:
    const Bytes& m_bytes;
    bool m_done = false;
};

class CountSink final : public InflateSink
{
public:
    bool Put(const uint8_t*, size_t count, DecodeError*) override
    {
        total += count;
        return true;
    }

    uint64_t total = 0;
};

// One dynamic block with no symbols but the end of block; eight of them fill whole bytes.
Bytes EmptyDynamicBlocks()
{
    FeatherOS::TestSupport::BitBuilder bits;
    for (int block = 0; block < 8; ++block)
    {
        bits.Bits(0, 1);
        bits.Bits(2, 2);
        bits.Bits(0, 5); // HLIT: 257 literal codes
        bits.Bits(0, 5); // HDIST: 1 distance code
        bits.Bits(14, 4); // HCLEN: 18 code-length code lengths
        for (int i = 0; i < 18; ++i)
        {
            // Order 16 17 18 0 ... 1: symbol 18 has length 1, symbols 0 and 1 have length 2.
            bits.Bits(i == 2 ? 1 : (i == 3 || i == 17) ? 2 : 0, 3);
        }
        bits.Code(3, 2);       // literal 0: length 1
        bits.Code(0, 1);       // 138 zeros
        bits.Bits(127, 7);
        bits.Code(0, 1);       // 117 zeros: literals 138 to 255
        bits.Bits(106, 7);
        bits.Code(3, 2);       // end of block: length 1
        bits.Code(2, 2);       // the distance code: length 0
        bits.Code(1, 1);       // end of block
    }
    return bits.Finish();
}

Bytes Repeated(const Bytes& unit, size_t total)
{
    Bytes all = {0x78, 0x01};
    while (all.size() < total)
    {
        all.insert(all.end(), unit.begin(), unit.end());
    }
    return all;
}

TEST_CASE("png: endless empty blocks cost work in proportion to the input", "[image][png]")
{
    const size_t size = size_t{16} << 20;
    const Bytes dynamic = Repeated(EmptyDynamicBlocks(), size - 128);
    const Bytes stored = Repeated({0, 0, 0, 0xFF, 0xFF}, size - 128);

    // The unit must itself be valid: eight empty blocks, then a last empty fixed block.
    {
        Bytes valid = Repeated(EmptyDynamicBlocks(), 0);
        const Bytes unit = EmptyDynamicBlocks();
        valid.insert(valid.end(), unit.begin(), unit.end());
        valid.insert(valid.end(), {0x03, 0x00, 0, 0, 0, 1});
        WholeSource source(valid);
        CountSink sink;
        Inflater inflater(&source, &sink, 0);
        REQUIRE(inflater.Run() == DecodeError::None);
        REQUIRE(inflater.Produced() == 0);
    }

    for (const Bytes* stream : {&dynamic, &stored})
    {
        WholeSource source(*stream);
        CountSink sink;
        Inflater inflater(&source, &sink, 2);
        const DecodeError error = inflater.Run();
        REQUIRE((error == DecodeError::Truncated || error == DecodeError::DataSize));
        REQUIRE(inflater.Work() <= 400 * stream->size() + 8 * 2 + 4096);

        const Bytes file = PngFile(PngHeaderData(1, 1, 8, 0), {}, *stream);
        const Result result = Run(file);
        REQUIRE((result.error == DecodeError::Truncated || result.error == DecodeError::DataSize));
        REQUIRE_FALSE(result.surface.Valid());
    }
}

TEST_CASE("png: a large level 0 image stays within the work bound", "[image][png]")
{
    const uint64_t rawSize = uint64_t{2048} * (1 + 2048 * 4);
    const Bytes stream = StoredZlib(Bytes(rawSize, 0));
    WholeSource source(stream);
    CountSink sink;
    Inflater inflater(&source, &sink, rawSize);
    REQUIRE(inflater.Run() == DecodeError::None);
    REQUIRE(sink.total == rawSize);
    REQUIRE(inflater.Work() <= 400 * stream.size() + 8 * rawSize + 4096);
}

TEST_CASE("png: a zip bomb is stopped at the declared size without more memory", "[image][png]")
{
    // 1x1 grey, RawSize 2; the stream claims about 258 MB.
    const Bytes headerData = PngHeaderData(1, 1, 8, 0);
    const Bytes normal = PngFile(headerData, {}, StoredZlib({0, 7}));
    const Bytes bomb = PngFile(headerData, {}, FixedBomb(1000000));
    REQUIRE(bomb.size() < (size_t{4} << 20));

    const auto measure = [](const Bytes& file, DecodeError* error) {
        Surface surface(0, 0);
        Info info;
        StartCountingAllocations();
        *error = Decode(file.data(), file.size(), Limits(), &surface, &info);
        return StopCountingAllocations();
    };
    DecodeError normalError;
    DecodeError bombError;
    const size_t normalAllocated = measure(normal, &normalError);
    const size_t bombAllocated = measure(bomb, &bombError);
    REQUIRE(normalError == DecodeError::None);
    REQUIRE(bombError == DecodeError::DataSize);
    REQUIRE(bombAllocated == normalAllocated);
}

TEST_CASE("png: header sizes are checked against the limits before any allocation", "[image][png]")
{
    struct Case
    {
        uint32_t width;
        uint32_t height;
        DecodeError error;
    };
    const Case cases[] = {
        {16385, 1, DecodeError::TooLarge},
        {1, 16385, DecodeError::TooLarge},
        {2049, 2048, DecodeError::TooLarge},
        {0, 1, DecodeError::BadHeader},
        {1, 0, DecodeError::BadHeader},
        {0x7FFFFFFF, 0x7FFFFFFF, DecodeError::TooLarge},
        {0x80000000U, 1, DecodeError::BadHeader},
    };
    for (const Case& c : cases)
    {
        // A header, then data that would be read if the sizes were accepted.
        const Bytes file = PngFile(PngHeaderData(c.width, c.height, 8, 6), {}, StoredZlib({0}));
        Surface surface(0, 0);
        Info info;
        StartCountingAllocations();
        const DecodeError error = Decode(file.data(), file.size(), Limits(), &surface, &info);
        const size_t allocated = StopCountingAllocations();
        INFO(c.width << "x" << c.height);
        REQUIRE(error == c.error);
        REQUIRE(allocated == 0);
        REQUIRE_FALSE(surface.Valid());
        if (c.error == DecodeError::TooLarge)
        {
            REQUIRE(info.width == static_cast<int32_t>(c.width));
            REQUIRE(info.height == static_cast<int32_t>(c.height));
        }
        else
        {
            REQUIRE(info.width == 0);
        }
    }

    SECTION("exactly 16 MiB of output is accepted")
    {
        const Bytes raw(size_t{2048} * (1 + 2048), 0);
        const Bytes file = PngFile(PngHeaderData(2048, 2048, 8, 0), {}, FixedZlib(raw));
        const Result result = Run(file);
        REQUIRE(result.error == DecodeError::None);
        REQUIRE(result.surface.Width() == 2048);
    }
    SECTION("the input size cap")
    {
        const Bytes file = PngFile(PngHeaderData(1, 1, 8, 0), {}, StoredZlib({0, 0}));
        Limits limits;
        limits.max_input_bytes = file.size();
        REQUIRE(Run(file, limits).error == DecodeError::None);
        limits.max_input_bytes = file.size() - 1;
        const Result over = Run(file, limits);
        REQUIRE(over.error == DecodeError::TooLarge);
    }
    SECTION("the width, height and output limits are read from Limits")
    {
        const Bytes file = PngFile(PngHeaderData(10, 4, 8, 0), {}, StoredZlib(Bytes(4 * 11, 0)));
        Limits limits;
        limits.max_width = 9;
        REQUIRE(Run(file, limits).error == DecodeError::TooLarge);
        limits = Limits();
        limits.max_height = 3;
        REQUIRE(Run(file, limits).error == DecodeError::TooLarge);
        limits = Limits();
        limits.max_output_bytes = 159;
        REQUIRE(Run(file, limits).error == DecodeError::TooLarge);
        limits.max_output_bytes = 160;
        REQUIRE(Run(file, limits).error == DecodeError::None);
    }
}

TEST_CASE("png: working memory does not depend on the image", "[image][png]")
{
    const auto allocated = [](uint32_t side) {
        const Bytes raw(size_t{side} * (1 + side * 8), 0);
        const Bytes file = PngFile(PngHeaderData(side, side, 16, 6), {}, FixedZlib(raw));
        Surface surface(0, 0);
        Info info;
        StartCountingAllocations();
        const DecodeError error = Decode(file.data(), file.size(), Limits(), &surface, &info);
        const size_t bytes = StopCountingAllocations();
        REQUIRE(error == DecodeError::None);
        REQUIRE(surface.Width() == static_cast<int32_t>(side));
        return bytes;
    };
    const size_t small = allocated(64);
    const size_t large = allocated(2048);
    REQUIRE(small == large);
    REQUIRE(large <= size_t{400} << 10);
}

TEST_CASE("png: Probe reads the same Info as Decode and allocates nothing", "[image][png]")
{
    std::vector<Bytes> files;
    for (const auto& [type, depth] : Formats)
    {
        Spec spec;
        spec.type = type;
        spec.depth = depth;
        if (type == 3)
        {
            spec.palette = Palette(1U << depth > 256 ? 256 : 1U << depth, 2);
            spec.paletteAlpha = {9};
        }
        std::vector<uint32_t> expected;
        files.push_back(BuildFile(spec, 5, 3, 4, 5, &expected));
        if (type == 0 || type == 2)
        {
            spec.hasTransparentSample = true;
            files.push_back(BuildFile(spec, 5, 3, 4, 5, &expected));
        }
    }
    for (const Bytes& file : files)
    {
        Info probed;
        StartCountingAllocations();
        const DecodeError probeError = Probe(file.data(), file.size(), Limits(), &probed);
        const size_t allocated = StopCountingAllocations();
        const Result decoded = Run(file);
        REQUIRE(probeError == DecodeError::None);
        REQUIRE(allocated == 0);
        REQUIRE(decoded.error == DecodeError::None);
        REQUIRE(probed.format == Format::Png);
        REQUIRE(probed.format == decoded.info.format);
        REQUIRE(probed.width == decoded.info.width);
        REQUIRE(probed.height == decoded.info.height);
        REQUIRE(probed.alpha == decoded.info.alpha);
    }

    const Bytes tooLarge = PngFile(PngHeaderData(2049, 2048, 8, 6), {}, StoredZlib({0}));
    Info info;
    REQUIRE(Probe(tooLarge.data(), tooLarge.size(), Limits(), &info) == DecodeError::TooLarge);
    REQUIRE(info.width == 2049);
    REQUIRE(info.height == 2048);
    REQUIRE(Probe(nullptr, 0, Limits(), &info) == DecodeError::UnknownFormat);
}
