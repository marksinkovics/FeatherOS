#include "builder.h"
#include "user/graphics/allocation_count.h"
#include "user/graphics/surface.h"
#include "user/image/image.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

namespace
{

using FeatherOS::Graphics::PixelFormat;
using FeatherOS::Graphics::Surface;
using FeatherOS::Image::Decode;
using FeatherOS::Image::DecodeError;
using FeatherOS::Image::Format;
using FeatherOS::Image::Info;
using FeatherOS::Image::Limits;
using FeatherOS::Image::Probe;
using FeatherOS::TestSupport::BmpFile;
using FeatherOS::TestSupport::BmpSpec;
using FeatherOS::TestSupport::ImageBytes;
using FeatherOS::TestSupport::StartCountingAllocations;
using FeatherOS::TestSupport::StopCountingAllocations;
using Bytes = ImageBytes;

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

constexpr uint32_t Argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b)
{
    return (a << 24) | (r << 16) | (g << 8) | b;
}

Bytes Palette(std::initializer_list<uint32_t> rgb)
{
    Bytes palette;
    for (const uint32_t color : rgb)
    {
        palette.insert(palette.end(), {static_cast<uint8_t>(color), static_cast<uint8_t>(color >> 8),
                                       static_cast<uint8_t>(color >> 16), 0x55});
    }
    return palette;
}

void RequirePixels(const Result& result, int32_t width, int32_t height,
                   const std::vector<uint32_t>& expected)
{
    REQUIRE(result.error == DecodeError::None);
    REQUIRE(result.surface.Valid());
    REQUIRE(result.surface.Width() == width);
    REQUIRE(result.surface.Height() == height);
    REQUIRE(expected.size() == static_cast<size_t>(width) * height);
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            INFO("pixel " << x << "," << y);
            REQUIRE(result.surface.PixelAt(x, y) == expected[static_cast<size_t>(y * width + x)]);
        }
    }
}

} // namespace

TEST_CASE("bmp: 24 bit rows, bottom-up and top-down, with padding", "[image][bmp]")
{
    BmpSpec spec;
    spec.width = 2;
    spec.height = 2;
    // Rows are stored B, G, R and padded to four bytes; the first row in the file is the bottom.
    spec.pixels = {30, 20, 10, 60, 50, 40, 0xAA, 0xAA, 120, 110, 100, 90, 80, 70, 0xAA, 0xAA};
    const std::vector<uint32_t> bottomUp = {Argb(255, 100, 110, 120), Argb(255, 70, 80, 90),
                                            Argb(255, 10, 20, 30), Argb(255, 40, 50, 60)};
    RequirePixels(Run(BmpFile(spec)), 2, 2, bottomUp);

    spec.height = -2;
    const std::vector<uint32_t> topDown = {Argb(255, 10, 20, 30), Argb(255, 40, 50, 60),
                                           Argb(255, 100, 110, 120), Argb(255, 70, 80, 90)};
    RequirePixels(Run(BmpFile(spec)), 2, 2, topDown);
}

TEST_CASE("bmp: ignored fields and a gap before the pixels", "[image][bmp]")
{
    BmpSpec spec;
    spec.width = 1;
    spec.height = 1;
    spec.pixels = {3, 2, 1, 0};
    spec.gap = 7;
    // bfSize and biSizeImage are 0 in every built file.
    const Result result = Run(BmpFile(spec));
    RequirePixels(result, 1, 1, {Argb(255, 1, 2, 3)});
    REQUIRE(result.info.format == Format::Bmp);
    REQUIRE_FALSE(result.info.alpha);
}

TEST_CASE("bmp: indexed images read their palette and every row end", "[image][bmp]")
{
    SECTION("1 bit, width 33 (stride 8, padding in the last byte)")
    {
        BmpSpec spec;
        spec.bits = 1;
        spec.width = 33;
        spec.height = 1;
        spec.palette = Palette({0x112233, 0xAABBCC});
        spec.pixels = {0x80, 0x00, 0x00, 0x00, 0xFF, 0, 0, 0};
        std::vector<uint32_t> expected(33, Argb(255, 0x11, 0x22, 0x33));
        expected[0] = Argb(255, 0xAA, 0xBB, 0xCC);
        expected[32] = Argb(255, 0xAA, 0xBB, 0xCC);
        RequirePixels(Run(BmpFile(spec)), 33, 1, expected);
    }
    SECTION("4 bit, odd width, high nibble first")
    {
        BmpSpec spec;
        spec.bits = 4;
        spec.width = 3;
        spec.height = -1;
        spec.colorsUsed = 3;
        spec.palette = Palette({0x010203, 0x040506, 0x070809});
        spec.pixels = {0x01, 0x20, 0, 0};
        RequirePixels(Run(BmpFile(spec)), 3, 1,
                      {Argb(255, 1, 2, 3), Argb(255, 4, 5, 6), Argb(255, 7, 8, 9)});
    }
    SECTION("8 bit with a short palette")
    {
        BmpSpec spec;
        spec.bits = 8;
        spec.width = 2;
        spec.height = 1;
        spec.colorsUsed = 2;
        spec.palette = Palette({0xFF0000, 0x00FF00});
        spec.pixels = {1, 0, 0, 0};
        RequirePixels(Run(BmpFile(spec)), 2, 1, {Argb(255, 0, 255, 0), Argb(255, 255, 0, 0)});
    }
    SECTION("an unset biClrUsed means every entry of the bit depth")
    {
        BmpSpec spec;
        spec.bits = 1;
        spec.width = 2;
        spec.height = 1;
        spec.palette = Palette({0, 0xFFFFFF});
        spec.pixels = {0x40, 0, 0, 0};
        RequirePixels(Run(BmpFile(spec)), 2, 1, {Argb(255, 0, 0, 0), Argb(255, 255, 255, 255)});
    }
}

TEST_CASE("bmp: 16 and 32 bit pixels", "[image][bmp]")
{
    SECTION("16 bit BI_RGB is 5-5-5 and ignores the top bit")
    {
        BmpSpec spec;
        spec.bits = 16;
        spec.width = 3;
        spec.height = 1;
        spec.pixels = {0x00, 0x7C, 0xFF, 0xFF, 0x00, 0x80, 0, 0};
        RequirePixels(Run(BmpFile(spec)), 3, 1,
                      {Argb(255, 255, 0, 0), Argb(255, 255, 255, 255), Argb(255, 0, 0, 0)});
    }
    SECTION("16 bit 5-6-5 scales each field to nearest")
    {
        BmpSpec spec;
        spec.bits = 16;
        spec.compression = 3;
        spec.width = 2;
        spec.height = 1;
        spec.masks[0] = 0xF800;
        spec.masks[1] = 0x07E0;
        spec.masks[2] = 0x001F;
        spec.pixels = {0x10, 0x84, 0xE0, 0x07};
        RequirePixels(Run(BmpFile(spec)), 2, 1, {Argb(255, 132, 130, 132), Argb(255, 0, 255, 0)});
    }
    SECTION("32 bit BI_RGB is opaque whatever the fourth byte holds")
    {
        BmpSpec spec;
        spec.bits = 32;
        spec.width = 1;
        spec.height = 1;
        spec.pixels = {0x33, 0x22, 0x11, 0x00};
        const Result result = Run(BmpFile(spec));
        RequirePixels(result, 1, 1, {Argb(255, 0x11, 0x22, 0x33)});
        REQUIRE_FALSE(result.info.alpha);
    }
    SECTION("32 bit masks in a 108 byte header, with alpha, are premultiplied")
    {
        BmpSpec spec;
        spec.bits = 32;
        spec.compression = 3;
        spec.headerSize = 108;
        spec.width = 1;
        spec.height = 1;
        spec.masks[0] = 0x00FF0000;
        spec.masks[1] = 0x0000FF00;
        spec.masks[2] = 0x000000FF;
        spec.masks[3] = 0xFF000000;
        spec.pixels = {0x40, 0x80, 0xFF, 0x80};
        const Result result = Run(BmpFile(spec));
        RequirePixels(result, 1, 1, {Argb(128, 128, 64, 32)});
        REQUIRE(result.info.alpha);
    }
    SECTION("32 bit masks after a 40 byte header, and in 52 and 124 byte headers, have no alpha")
    {
        for (const uint32_t size : {40U, 52U, 124U})
        {
            BmpSpec spec;
            spec.bits = 32;
            spec.compression = 3;
            spec.headerSize = size;
            spec.width = 1;
            spec.height = 1;
            spec.masks[0] = 0x000000FF;
            spec.masks[1] = 0x0000FF00;
            spec.masks[2] = 0x00FF0000;
            spec.pixels = {0x01, 0x02, 0x03, 0x00};
            INFO("header " << size);
            RequirePixels(Run(BmpFile(spec)), 1, 1, {Argb(255, 1, 2, 3)});
        }
    }
    SECTION("2-10-10-10 masks")
    {
        BmpSpec spec;
        spec.bits = 32;
        spec.compression = 3;
        spec.headerSize = 108;
        spec.width = 1;
        spec.height = 1;
        spec.masks[0] = 0x3FF00000;
        spec.masks[1] = 0x000FFC00;
        spec.masks[2] = 0x000003FF;
        spec.masks[3] = 0xC0000000;
        spec.pixels = {0x00, 0x00, 0xF8, 0xFF};
        RequirePixels(Run(BmpFile(spec)), 1, 1, {Argb(255, 255, 128, 0)});
    }
}

TEST_CASE("bmp: sniffing and Probe", "[image][bmp]")
{
    Surface surface(0, 0);
    Info info;
    const uint8_t b[] = {'B'};
    REQUIRE(Decode(b, 1, Limits(), &surface, &info) == DecodeError::UnknownFormat);
    const uint8_t bm[] = {'B', 'M'};
    REQUIRE(Decode(bm, 2, Limits(), &surface, &info) == DecodeError::Truncated);

    BmpSpec spec;
    spec.bits = 32;
    spec.compression = 3;
    spec.headerSize = 108;
    spec.width = 5;
    spec.height = -3;
    spec.masks[0] = 0xFF0000;
    spec.masks[1] = 0xFF00;
    spec.masks[2] = 0xFF;
    spec.masks[3] = 0xFF000000;
    spec.pixels = Bytes(5 * 4 * 3, 0x20);
    const Bytes file = BmpFile(spec);
    Info probed;
    StartCountingAllocations();
    const DecodeError probeError = Probe(file.data(), file.size(), Limits(), &probed);
    const size_t allocated = StopCountingAllocations();
    const Result decoded = Run(file);
    REQUIRE(probeError == DecodeError::None);
    REQUIRE(allocated == 0);
    REQUIRE(decoded.error == DecodeError::None);
    REQUIRE(probed.format == Format::Bmp);
    REQUIRE(probed.width == 5);
    REQUIRE(probed.height == 3);
    REQUIRE(probed.alpha);
    REQUIRE(probed.width == decoded.info.width);
    REQUIRE(probed.height == decoded.info.height);
    REQUIRE(probed.alpha == decoded.info.alpha);
}

TEST_CASE("bmp: header sizes are checked against the limits before any allocation", "[image][bmp]")
{
    struct Case
    {
        int32_t width;
        int32_t height;
        DecodeError error;
    };
    const Case cases[] = {
        {16385, 1, DecodeError::TooLarge},
        {1, 16385, DecodeError::TooLarge},
        {1, -16385, DecodeError::TooLarge},
        {2049, 2048, DecodeError::TooLarge},
        {0, 1, DecodeError::BadHeader},
        {1, 0, DecodeError::BadHeader},
        {-4, 1, DecodeError::BadHeader},
        {0x7FFFFFFF, 0x7FFFFFFF, DecodeError::TooLarge},
        {1, INT32_MIN, DecodeError::BadHeader},
    };
    for (const Case& c : cases)
    {
        BmpSpec spec;
        spec.width = c.width;
        spec.height = c.height;
        spec.pixels = {1, 2, 3, 0};
        const Bytes file = BmpFile(spec);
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
            REQUIRE(info.width == c.width);
            REQUIRE(info.height == (c.height < 0 ? -c.height : c.height));
        }
    }

    SECTION("exactly 16 MiB of output is accepted")
    {
        BmpSpec spec;
        spec.bits = 8;
        spec.width = 2048;
        spec.height = 2048;
        spec.colorsUsed = 1;
        spec.palette = Palette({0x808080});
        spec.pixels = Bytes(size_t{2048} * 2048, 0);
        const Result result = Run(BmpFile(spec));
        REQUIRE(result.error == DecodeError::None);
        REQUIRE(result.surface.Width() == 2048);
        REQUIRE(result.surface.PixelAt(2047, 2047) == Argb(255, 0x80, 0x80, 0x80));
    }
    SECTION("the input size cap")
    {
        BmpSpec spec;
        spec.pixels = {1, 2, 3, 0};
        const Bytes file = BmpFile(spec);
        Limits limits;
        limits.max_input_bytes = file.size();
        REQUIRE(Run(file, limits).error == DecodeError::None);
        limits.max_input_bytes = file.size() - 1;
        REQUIRE(Run(file, limits).error == DecodeError::TooLarge);
    }
    SECTION("the width, height and output limits are read from Limits")
    {
        BmpSpec spec;
        spec.width = 10;
        spec.height = 4;
        spec.pixels = Bytes(4 * 32, 0);
        const Bytes file = BmpFile(spec);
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

TEST_CASE("bmp: decoding allocates nothing besides the surface", "[image][bmp]")
{
    BmpSpec spec;
    spec.bits = 8;
    spec.width = 300;
    spec.height = 200;
    spec.palette = Palette({0x010101});
    spec.colorsUsed = 1;
    spec.pixels = Bytes(300 * 200, 0);
    const Bytes file = BmpFile(spec);
    Surface surface(0, 0);
    Info info;
    StartCountingAllocations();
    const DecodeError error = Decode(file.data(), file.size(), Limits(), &surface, &info);
    const size_t allocated = StopCountingAllocations();
    REQUIRE(error == DecodeError::None);
    REQUIRE(allocated <= size_t{400} << 10);
}
