#include "builder.h"
#include "user/graphics/allocation_count.h"
#include "user/graphics/surface.h"
#include "user/image/image.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Graphics::PixelFormat;
using FeatherOS::Graphics::Surface;
using FeatherOS::Image::Decode;
using FeatherOS::Image::DecodeError;
using FeatherOS::Image::Info;
using FeatherOS::Image::Limits;
using FeatherOS::Image::Probe;
using FeatherOS::TestSupport::BmpFile;
using FeatherOS::TestSupport::BmpSpec;
using FeatherOS::TestSupport::FixedZlib;
using FeatherOS::TestSupport::ImageReferenceCrc32;
using FeatherOS::TestSupport::StartCountingAllocations;
using FeatherOS::TestSupport::StopCountingAllocations;
using FeatherOS::TestSupport::BitBuilder;
using FeatherOS::TestSupport::Concat;
using FeatherOS::TestSupport::ImageBytes;
using FeatherOS::TestSupport::PngChunk;
using FeatherOS::TestSupport::PngFile;
using FeatherOS::TestSupport::PngHeaderData;
using FeatherOS::TestSupport::PngSignatureBytes;
using FeatherOS::TestSupport::PutBigEndian32;
using FeatherOS::TestSupport::ReferenceAdler32;
using FeatherOS::TestSupport::StoredZlib;
using Bytes = ImageBytes;

constexpr uint32_t Sentinel = 0x12345678;

DecodeError Run(const Bytes& file)
{
    const Bytes exact(file);
    Surface out(2, 2, PixelFormat::PremultipliedArgb);
    out.Fill(Sentinel);
    Info info;
    const DecodeError error = Decode(exact.data(), exact.size(), Limits(), &out, &info);
    if (error != DecodeError::None)
    {
        REQUIRE(out.Width() == 2);
        REQUIRE(out.Height() == 2);
        REQUIRE(out.PixelAt(1, 1) == Sentinel);
    }
    return error;
}

Bytes Raw()
{
    Bytes raw;
    for (int row = 0; row < 2; ++row)
    {
        raw.push_back(0);
        for (int i = 0; i < 9; ++i)
        {
            raw.push_back(static_cast<uint8_t>(row * 9 + i));
        }
    }
    return raw;
}

const Bytes Header = PngHeaderData(3, 2, 8, 2);

Bytes Good()
{
    return PngFile(Header, {}, StoredZlib(Raw()));
}

// IHDR, `middle`, then the IDAT data, then `after`, then IEND.
Bytes Layout(const Bytes& header, const Bytes& middle, const Bytes& idat, const Bytes& after)
{
    return Concat({PngSignatureBytes(), PngChunk("IHDR", header), middle, PngChunk("IDAT", idat),
                   after, PngChunk("IEND", {})});
}

Bytes WithRaw(const Bytes& raw)
{
    return PngFile(Header, {}, StoredZlib(raw));
}

Bytes Zlib(const Bytes& deflate, const Bytes& plain)
{
    Bytes stream = Concat({{0x78, 0x01}, deflate});
    PutBigEndian32(stream, ReferenceAdler32(plain));
    return stream;
}

void SetLength(Bytes& file, size_t chunkAt, uint32_t length)
{
    for (int i = 0; i < 4; ++i)
    {
        file[chunkAt + static_cast<size_t>(i)] = static_cast<uint8_t>(length >> (24 - 8 * i));
    }
}

const size_t IhdrAt = 8;
const size_t IdatAt = 8 + 25;

} // namespace

TEST_CASE("hostile png: the good file decodes", "[image][hostile]")
{
    REQUIRE(Run(Good()) == DecodeError::None);
}

TEST_CASE("hostile png: every proper prefix is Truncated", "[image][hostile]")
{
    const Bytes file = Good();
    REQUIRE(Run(Bytes()) == DecodeError::UnknownFormat);
    for (size_t length = 1; length < file.size(); ++length)
    {
        INFO("prefix " << length);
        REQUIRE(Run(Bytes(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(length))) ==
                DecodeError::Truncated);
    }
}

TEST_CASE("hostile png: signature and chunk framing", "[image][hostile]")
{
    SECTION("not a PNG")
    {
        REQUIRE(Run({'B'}) == DecodeError::UnknownFormat);
        Bytes file = Good();
        file[1] = 'p';
        REQUIRE(Run(file) == DecodeError::UnknownFormat);
    }
    SECTION("chunk lengths past the file or past 2^31 - 1")
    {
        Bytes file = Good();
        SetLength(file, IdatAt, 0x7FFFFFFF);
        REQUIRE(Run(file) == DecodeError::Truncated);
        SetLength(file, IdatAt, 0x80000000U);
        REQUIRE(Run(file) == DecodeError::BadChunk);
        SetLength(file, IdatAt, 0xFFFFFFFFU);
        REQUIRE(Run(file) == DecodeError::BadChunk);
        file = Good();
        SetLength(file, IdatAt, static_cast<uint32_t>(file.size()));
        REQUIRE(Run(file) == DecodeError::Truncated);
    }
    SECTION("a chunk type that is not letters")
    {
        Bytes file = Good();
        file[IdatAt + 4] = '1';
        REQUIRE(Run(file) == DecodeError::BadChunk);
        file = Good();
        file[IhdrAt + 7] = 0;
        REQUIRE(Run(file) == DecodeError::BadChunk);
    }
    SECTION("bad CRCs")
    {
        Bytes file = Good();
        file[IhdrAt + 8 + 13 + 3] ^= 1;
        REQUIRE(Run(file) == DecodeError::BadCrc);
        file = Good();
        file[IdatAt + 8 + 3] ^= 1;
        REQUIRE(Run(file) == DecodeError::BadCrc);
        file = Good();
        file[IhdrAt + 8 + 4] ^= 1;
        REQUIRE(Run(file) == DecodeError::BadCrc);
        const Bytes text = PngChunk("tEXt", {'k', 0, 'v'});
        Bytes before = Concat({PngSignatureBytes(), PngChunk("IHDR", Header), text});
        before[before.size() - 1] ^= 1;
        const Bytes rest = Concat({PngChunk("IDAT", StoredZlib(Raw())), PngChunk("IEND", {})});
        REQUIRE(Run(Concat({before, rest})) == DecodeError::BadCrc);
        const Bytes goodBefore = Concat({PngSignatureBytes(), PngChunk("IHDR", Header)});
        Bytes after = Concat({goodBefore, PngChunk("IDAT", StoredZlib(Raw())), text,
                              PngChunk("IEND", {})});
        after[after.size() - 12 - 1] ^= 1;
        REQUIRE(Run(after) == DecodeError::BadCrc);
    }
}

TEST_CASE("hostile png: chunk order and counts", "[image][hostile]")
{
    const Bytes idat = PngChunk("IDAT", StoredZlib(Raw()));
    const Bytes iend = PngChunk("IEND", {});
    const Bytes ihdr = PngChunk("IHDR", Header);
    const Bytes sig = PngSignatureBytes();
    const Bytes text = PngChunk("tEXt", {'k', 0, 'v'});

    REQUIRE(Run(Concat({sig, ihdr, ihdr, idat, iend})) == DecodeError::BadChunk);
    REQUIRE(Run(Concat({sig, text, ihdr, idat, iend})) == DecodeError::BadChunk);
    REQUIRE(Run(Concat({sig, ihdr, iend})) == DecodeError::BadChunk);
    REQUIRE(Run(Concat({sig, ihdr, text})) == DecodeError::Truncated);
    REQUIRE(Run(Concat({sig, ihdr, idat})) == DecodeError::Truncated);
    REQUIRE(Run(Concat({sig, ihdr, idat, text})) == DecodeError::Truncated);
    REQUIRE(Run(Concat({sig, ihdr, idat, PngChunk("IEND", {1})})) == DecodeError::BadChunk);

    SECTION("IDATs must be consecutive")
    {
        const Bytes whole = StoredZlib(Raw());
        const Bytes head(whole.begin(), whole.begin() + 10);
        const Bytes tail(whole.begin() + 10, whole.end());
        REQUIRE(Run(Concat({sig, ihdr, PngChunk("IDAT", head), PngChunk("IDAT", tail), iend})) ==
                DecodeError::None);
        REQUIRE(Run(Concat({sig, ihdr, PngChunk("IDAT", head), text, PngChunk("IDAT", tail),
                            iend})) == DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, ihdr, idat, text, PngChunk("IDAT", {}), iend})) ==
                DecodeError::BadChunk);
    }
    SECTION("critical chunks")
    {
        REQUIRE(Run(Concat({sig, ihdr, PngChunk("CgBI", {1}), idat, iend})) ==
                DecodeError::Unsupported);
        REQUIRE(Run(Concat({sig, ihdr, idat, PngChunk("CgBI", {1}), iend})) ==
                DecodeError::Unsupported);
        REQUIRE(Run(Concat({sig, ihdr, PngChunk("vpAg", {1}), idat, iend})) == DecodeError::None);
    }
    SECTION("PLTE and tRNS")
    {
        const Bytes plte = PngChunk("PLTE", {1, 2, 3, 4, 5, 6});
        // Types 2 and 6 take a palette and ignore it.
        REQUIRE(Run(Concat({sig, ihdr, plte, idat, iend})) == DecodeError::None);
        REQUIRE(Run(Concat({sig, ihdr, plte, plte, idat, iend})) == DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, ihdr, idat, plte, iend})) == DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, ihdr, PngChunk("tRNS", {0, 1, 0, 2, 0, 3}), plte, idat, iend})) ==
                DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, ihdr, PngChunk("tRNS", {0, 1}), idat, iend})) ==
                DecodeError::BadChunk);
        const Bytes trns = PngChunk("tRNS", {0, 1, 0, 2, 0, 3});
        REQUIRE(Run(Concat({sig, ihdr, trns, idat, iend})) == DecodeError::None);
        REQUIRE(Run(Concat({sig, ihdr, trns, trns, idat, iend})) == DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, ihdr, idat, trns, iend})) == DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, PngChunk("IHDR", PngHeaderData(3, 2, 8, 6)), trns,
                            PngChunk("IDAT", StoredZlib(Bytes(2 * 13, 0))), iend})) ==
                DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, PngChunk("IHDR", PngHeaderData(3, 2, 8, 4)), trns,
                            PngChunk("IDAT", StoredZlib(Bytes(2 * 7, 0))), iend})) ==
                DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, PngChunk("IHDR", PngHeaderData(3, 2, 8, 0)), plte,
                            PngChunk("IDAT", StoredZlib(Bytes(2 * 4, 0))), iend})) ==
                DecodeError::BadChunk);
        REQUIRE(Run(Concat({sig, PngChunk("IHDR", PngHeaderData(3, 2, 8, 0)),
                            PngChunk("tRNS", {0, 1, 2}),
                            PngChunk("IDAT", StoredZlib(Bytes(2 * 4, 0))), iend})) ==
                DecodeError::BadChunk);
    }
}

TEST_CASE("hostile png: palette images", "[image][hostile]")
{
    const Bytes sig = PngSignatureBytes();
    const Bytes iend = PngChunk("IEND", {});
    const auto indexed = [&](uint8_t depth, const Bytes& middle, const Bytes& raw) {
        return Concat({sig, PngChunk("IHDR", PngHeaderData(2, 1, depth, 3)), middle,
                       PngChunk("IDAT", StoredZlib(raw)), iend});
    };
    const Bytes plte2 = PngChunk("PLTE", {1, 2, 3, 4, 5, 6});
    REQUIRE(Run(indexed(8, plte2, {0, 0, 1})) == DecodeError::None);
    REQUIRE(Run(indexed(8, {}, {0, 0, 1})) == DecodeError::BadPalette);
    REQUIRE(Run(indexed(8, plte2, {0, 0, 2})) == DecodeError::BadPalette);
    REQUIRE(Run(indexed(1, plte2, {0, 0x80})) == DecodeError::None);
    // A 1-bit row of 2 pixels: index 1 in a palette of one entry.
    REQUIRE(Run(indexed(1, PngChunk("PLTE", {1, 2, 3}), {0, 0x80})) == DecodeError::BadPalette);
    REQUIRE(Run(indexed(8, PngChunk("PLTE", {}), {0, 0, 0})) == DecodeError::BadPalette);
    REQUIRE(Run(indexed(8, PngChunk("PLTE", Bytes(3 * 257, 1)), {0, 0, 0})) ==
            DecodeError::BadPalette);
    REQUIRE(Run(indexed(8, PngChunk("PLTE", Bytes(3 * 256, 1)), {0, 0, 255})) ==
            DecodeError::None);
    REQUIRE(Run(indexed(8, PngChunk("PLTE", Bytes(4, 1)), {0, 0, 0})) == DecodeError::BadPalette);
    REQUIRE(Run(indexed(2, PngChunk("PLTE", Bytes(3 * 5, 1)), {0, 0})) ==
            DecodeError::BadPalette);
    REQUIRE(Run(indexed(2, PngChunk("PLTE", Bytes(3 * 4, 1)), {0, 0})) == DecodeError::None);

    const Bytes raw = {0, 0, 1};
    REQUIRE(Run(indexed(8, Concat({plte2, PngChunk("tRNS", {255, 0})}), raw)) ==
            DecodeError::None);
    REQUIRE(Run(indexed(8, Concat({plte2, PngChunk("tRNS", {255, 0, 0})}), raw)) ==
            DecodeError::BadPalette);
    REQUIRE(Run(indexed(8, Concat({plte2, PngChunk("tRNS", {})}), raw)) == DecodeError::BadChunk);
    REQUIRE(Run(indexed(8, Concat({PngChunk("tRNS", {255}), plte2}), raw)) ==
            DecodeError::BadChunk);
}

TEST_CASE("hostile png: header fields", "[image][hostile]")
{
    const auto with = [](const Bytes& header) {
        return Run(Concat({PngSignatureBytes(), PngChunk("IHDR", header),
                           PngChunk("IDAT", StoredZlib(Bytes(20, 0))), PngChunk("IEND", {})}));
    };
    REQUIRE(with(PngHeaderData(3, 2, 8, 2)) == DecodeError::None);
    Bytes shorter = PngHeaderData(3, 2, 8, 2);
    shorter.pop_back();
    REQUIRE(with(shorter) == DecodeError::BadChunk);
    Bytes longer = PngHeaderData(3, 2, 8, 2);
    longer.push_back(0);
    REQUIRE(with(longer) == DecodeError::BadChunk);

    struct Pair
    {
        uint8_t depth;
        uint8_t type;
    };
    for (const Pair pair : {Pair{4, 2}, Pair{16, 3}, Pair{1, 4}, Pair{2, 6}, Pair{8, 1}, Pair{8, 7},
                            Pair{0, 0}, Pair{3, 0}, Pair{8, 5}, Pair{32, 0}})
    {
        INFO(int(pair.depth) << "/" << int(pair.type));
        REQUIRE(with(PngHeaderData(3, 2, pair.depth, pair.type)) == DecodeError::BadHeader);
    }
    REQUIRE(with(PngHeaderData(3, 2, 8, 2, 2)) == DecodeError::BadHeader);
    REQUIRE(with(PngHeaderData(3, 2, 8, 2, 0, 1)) == DecodeError::BadHeader);
    REQUIRE(with(PngHeaderData(3, 2, 8, 2, 0, 0, 1)) == DecodeError::BadHeader);
}

TEST_CASE("hostile png: pixel data", "[image][hostile]")
{
    Bytes raw = Raw();
    raw[0] = 5;
    REQUIRE(Run(WithRaw(raw)) == DecodeError::BadFilter);
    raw = Raw();
    raw[10] = 0xFF;
    REQUIRE(Run(WithRaw(raw)) == DecodeError::BadFilter);

    raw = Raw();
    raw.pop_back();
    REQUIRE(Run(WithRaw(raw)) == DecodeError::DataSize);
    raw = Raw();
    raw.push_back(0);
    REQUIRE(Run(WithRaw(raw)) == DecodeError::DataSize);
    REQUIRE(Run(WithRaw({})) == DecodeError::DataSize);
}

TEST_CASE("hostile png: zlib and deflate errors", "[image][hostile]")
{
    const Bytes raw = Raw();
    const Bytes good = StoredZlib(raw);

    SECTION("zlib header")
    {
        Bytes stream = good;
        stream[0] = 0x78;
        stream[1] = 0xBB;
        REQUIRE(Run(PngFile(Header, {}, stream)) == DecodeError::BadZlib);
        stream = good;
        stream[0] = 0x79;
        REQUIRE(Run(PngFile(Header, {}, stream)) == DecodeError::BadZlib);
    }
    SECTION("Adler-32 and trailing bytes")
    {
        Bytes stream = good;
        stream.back() ^= 1;
        REQUIRE(Run(PngFile(Header, {}, stream)) == DecodeError::BadZlib);
        stream = good;
        stream.push_back(0);
        REQUIRE(Run(PngFile(Header, {}, stream)) == DecodeError::BadZlib);
        REQUIRE(Run(Layout(Header, {}, good, PngChunk("IDAT", {0}))) == DecodeError::BadZlib);
        REQUIRE(Run(Layout(Header, {}, good, PngChunk("IDAT", {}))) == DecodeError::None);
    }
    SECTION("block errors")
    {
        BitBuilder type3;
        type3.Bits(1, 1);
        type3.Bits(3, 2);
        type3.Bits(0, 5);
        REQUIRE(Run(PngFile(Header, {}, Zlib(type3.Finish(), raw))) == DecodeError::BadDeflate);

        Bytes stored = good;
        stored[5] ^= 0xFF;
        REQUIRE(Run(PngFile(Header, {}, stored)) == DecodeError::BadDeflate);

        // A dynamic block whose three code-length codes all have length 1.
        BitBuilder over;
        over.Bits(1, 1);
        over.Bits(2, 2);
        over.Bits(0, 5);
        over.Bits(0, 5);
        over.Bits(0, 4);
        over.Bits(1, 3);
        over.Bits(1, 3);
        over.Bits(1, 3);
        over.Bits(0, 3);
        REQUIRE(Run(PngFile(Header, {}, Zlib(over.Finish(), raw))) == DecodeError::BadDeflate);

        // A match of length 3 at distance 1 before any byte was produced.
        BitBuilder far;
        far.Bits(1, 1);
        far.Bits(1, 2);
        far.Code(1, 7);
        far.Code(0, 5);
        far.Code(0, 7);
        REQUIRE(Run(PngFile(Header, {}, Zlib(far.Finish(), raw))) == DecodeError::BadDeflate);
    }
    SECTION("the stream stops early")
    {
        Bytes stream = good;
        stream.resize(stream.size() - 5);
        REQUIRE(Run(PngFile(Header, {}, stream)) == DecodeError::Truncated);
    }
}

namespace
{

Bytes BmpPixels(size_t count)
{
    Bytes pixels;
    for (size_t i = 0; i < count; ++i)
    {
        pixels.push_back(static_cast<uint8_t>(i * 7 + 1));
    }
    return pixels;
}

BmpSpec GoodSpec()
{
    BmpSpec spec;
    spec.width = 3;
    spec.height = 2;
    spec.pixels = BmpPixels(24);
    return spec;
}

BmpSpec Indexed(uint16_t bits, uint32_t colorsUsed, size_t entries)
{
    BmpSpec spec = GoodSpec();
    spec.bits = bits;
    spec.colorsUsed = colorsUsed;
    spec.palette = Bytes(entries * 4, 0x30);
    spec.pixels = Bytes(8, 0);
    return spec;
}

BmpSpec Masked(uint16_t bits, uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha = 0)
{
    BmpSpec spec = GoodSpec();
    spec.bits = bits;
    spec.compression = 3;
    spec.headerSize = alpha != 0 ? 108 : 40;
    spec.masks[0] = red;
    spec.masks[1] = green;
    spec.masks[2] = blue;
    spec.masks[3] = alpha;
    spec.pixels = Bytes(bits == 16 ? 16 : 24, 0);
    return spec;
}

DecodeError RunBmp(const BmpSpec& spec)
{
    return Run(BmpFile(spec));
}

} // namespace

TEST_CASE("hostile bmp: the good file decodes", "[image][hostile][bmp]")
{
    REQUIRE(RunBmp(GoodSpec()) == DecodeError::None);
    BmpSpec spec = GoodSpec();
    spec.height = -2;
    REQUIRE(RunBmp(spec) == DecodeError::None);
}

TEST_CASE("hostile bmp: header fields", "[image][hostile][bmp]")
{
    BmpSpec spec = GoodSpec();
    SECTION("the DIB header size")
    {
        spec.headerSize = 12;
        REQUIRE(RunBmp(spec) == DecodeError::Unsupported);
        spec.headerSize = 64;
        REQUIRE(RunBmp(spec) == DecodeError::Unsupported);
        for (const uint32_t size : {0U, 1U, 41U, 53U, 107U, 125U, 0xFFFFFFFFU})
        {
            spec.headerSize = size;
            INFO("header " << size);
            REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        }
    }
    SECTION("a header past the end of the file")
    {
        const Bytes file = BmpFile(spec);
        for (const size_t length : {size_t{2}, size_t{13}, size_t{17}, size_t{40}, size_t{53}})
        {
            INFO("prefix " << length);
            REQUIRE(Run(Bytes(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(length))) ==
                    DecodeError::Truncated);
        }
    }
    SECTION("planes, width and height")
    {
        spec.planes = 2;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        spec.planes = 0;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        spec = GoodSpec();
        spec.width = 0;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        spec.width = -3;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        spec = GoodSpec();
        spec.height = 0;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        spec.height = INT32_MIN;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
    }
    SECTION("bit counts")
    {
        for (const uint16_t bits : {uint16_t{0}, uint16_t{2}, uint16_t{64}})
        {
            spec.bits = bits;
            INFO("bits " << bits);
            REQUIRE(RunBmp(spec) == DecodeError::Unsupported);
        }
        for (const uint16_t bits : {uint16_t{3}, uint16_t{7}, uint16_t{15}, uint16_t{33}})
        {
            spec.bits = bits;
            INFO("bits " << bits);
            REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        }
    }
    SECTION("compression")
    {
        BmpSpec rle8 = Indexed(8, 2, 2);
        rle8.compression = 1;
        REQUIRE(RunBmp(rle8) == DecodeError::Unsupported);
        BmpSpec rle4 = Indexed(4, 2, 2);
        rle4.compression = 2;
        REQUIRE(RunBmp(rle4) == DecodeError::Unsupported);
        for (const uint32_t compression : {4U, 5U, 6U})
        {
            spec.compression = compression;
            INFO("compression " << compression);
            REQUIRE(RunBmp(spec) == DecodeError::Unsupported);
        }
        for (const uint32_t compression : {7U, 99U, 0xFFFFFFFFU})
        {
            spec.compression = compression;
            INFO("compression " << compression);
            REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        }
        spec.compression = 3;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        BmpSpec indexed = Indexed(8, 2, 2);
        indexed.compression = 3;
        REQUIRE(RunBmp(indexed) == DecodeError::BadHeader);
    }
}

TEST_CASE("hostile bmp: bit masks", "[image][hostile][bmp]")
{
    REQUIRE(RunBmp(Masked(16, 0xF800, 0x07E0, 0x001F)) == DecodeError::None);
    REQUIRE(RunBmp(Masked(32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000)) == DecodeError::None);

    SECTION("overlapping masks")
    {
        REQUIRE(RunBmp(Masked(16, 0xF800, 0x0FE0, 0x001F)) == DecodeError::BadHeader);
        REQUIRE(RunBmp(Masked(32, 0xFF0000, 0xFF00, 0xFF, 0x80000000 | 0xFF)) ==
                DecodeError::BadHeader);
        REQUIRE(RunBmp(Masked(16, 0xF800, 0xF800, 0x001F)) == DecodeError::BadHeader);
    }
    SECTION("a missing colour mask")
    {
        REQUIRE(RunBmp(Masked(16, 0, 0x07E0, 0x001F)) == DecodeError::BadHeader);
        REQUIRE(RunBmp(Masked(16, 0xF800, 0, 0x001F)) == DecodeError::BadHeader);
        REQUIRE(RunBmp(Masked(16, 0xF800, 0x07E0, 0)) == DecodeError::BadHeader);
    }
    SECTION("a mask that is not one run of ones")
    {
        REQUIRE(RunBmp(Masked(16, 0xF0F0, 0x0F00, 0x000F)) == DecodeError::BadHeader);
        REQUIRE(RunBmp(Masked(32, 0xFF0000, 0xFF00, 0x81)) == DecodeError::BadHeader);
    }
    SECTION("a mask above the bit count")
    {
        REQUIRE(RunBmp(Masked(16, 0x1F0000, 0x07E0, 0x001F)) == DecodeError::BadHeader);
        REQUIRE(RunBmp(Masked(16, 0xFFFF0000, 0x07E0, 0x001F)) == DecodeError::BadHeader);
    }
    SECTION("the masks after a 40 byte header run past the file")
    {
        const Bytes file = BmpFile(Masked(16, 0xF800, 0x07E0, 0x001F));
        REQUIRE(Run(Bytes(file.begin(), file.begin() + 14 + 40 + 11)) == DecodeError::Truncated);
    }
}

TEST_CASE("hostile bmp: palettes", "[image][hostile][bmp]")
{
    REQUIRE(RunBmp(Indexed(8, 2, 2)) == DecodeError::None);
    REQUIRE(RunBmp(Indexed(8, 0, 256)) == DecodeError::None);
    REQUIRE(RunBmp(Indexed(1, 0, 2)) == DecodeError::None);

    SECTION("biClrUsed above the bit depth")
    {
        REQUIRE(RunBmp(Indexed(8, 257, 257)) == DecodeError::BadPalette);
        REQUIRE(RunBmp(Indexed(1, 3, 3)) == DecodeError::BadPalette);
        REQUIRE(RunBmp(Indexed(4, 17, 17)) == DecodeError::BadPalette);
        REQUIRE(RunBmp(Indexed(8, 0xFFFFFFFFU, 4)) == DecodeError::BadPalette);
    }
    SECTION("an index past biClrUsed")
    {
        BmpSpec spec = Indexed(8, 2, 2);
        spec.pixels = {0, 1, 2, 0, 0, 0, 0, 0};
        REQUIRE(RunBmp(spec) == DecodeError::BadPalette);
        spec.colorsUsed = 3;
        spec.palette = Bytes(12, 0x30);
        REQUIRE(RunBmp(spec) == DecodeError::None);
    }
    SECTION("an index past the entries of a 1 bit palette that has one entry")
    {
        BmpSpec spec = Indexed(1, 1, 1);
        spec.pixels = {0x40, 0, 0, 0, 0, 0, 0, 0};
        REQUIRE(RunBmp(spec) == DecodeError::BadPalette);
    }
    SECTION("a palette cut short by the end of the file")
    {
        BmpSpec spec = Indexed(8, 256, 3);
        spec.pixels.clear();
        REQUIRE(RunBmp(spec) == DecodeError::Truncated);
    }
    SECTION("a palette that runs past bfOffBits")
    {
        BmpSpec spec = Indexed(8, 4, 4);
        spec.dataOffset = 14 + 40 + 8;
        REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
    }
    SECTION("a bad index in a later row leaves nothing")
    {
        BmpSpec spec = Indexed(8, 2, 2);
        spec.width = 4;
        spec.height = 3;
        spec.pixels = Bytes(12, 0);
        spec.pixels[11] = 9;
        REQUIRE(RunBmp(spec) == DecodeError::BadPalette);
    }
}

TEST_CASE("hostile bmp: pixel offsets and extent", "[image][hostile][bmp]")
{
    BmpSpec spec = GoodSpec();
    SECTION("bfOffBits inside the headers")
    {
        for (const int64_t offset : {int64_t{0}, int64_t{13}, int64_t{14}, int64_t{53}})
        {
            spec.dataOffset = offset;
            INFO("offset " << offset);
            REQUIRE(RunBmp(spec) == DecodeError::BadHeader);
        }
        BmpSpec masked = Masked(16, 0xF800, 0x07E0, 0x001F);
        masked.dataOffset = 14 + 40 + 11;
        REQUIRE(RunBmp(masked) == DecodeError::BadHeader);
    }
    SECTION("bfOffBits past the end of the file")
    {
        const size_t size = BmpFile(spec).size();
        for (const int64_t offset :
             {static_cast<int64_t>(size), static_cast<int64_t>(size) + 1, int64_t{0x7FFFFFFF},
              int64_t{0xFFFFFFFFLL}})
        {
            spec.dataOffset = offset;
            INFO("offset " << offset);
            REQUIRE(RunBmp(spec) == DecodeError::Truncated);
        }
    }
    SECTION("bfOffBits one byte too far for the last row")
    {
        spec.dataOffset = 14 + 40 + 1;
        REQUIRE(RunBmp(spec) == DecodeError::Truncated);
        spec.dataOffset = -1;
        spec.pixels.pop_back();
        REQUIRE(RunBmp(spec) == DecodeError::Truncated);
    }
    SECTION("a height that needs more rows than the file holds")
    {
        spec.height = 3;
        REQUIRE(RunBmp(spec) == DecodeError::Truncated);
        spec.height = -3;
        REQUIRE(RunBmp(spec) == DecodeError::Truncated);
    }
    SECTION("an offset in the middle of the pixels reads from there")
    {
        spec.pixels.insert(spec.pixels.begin(), 4, 0);
        spec.dataOffset = 14 + 40 + 4;
        REQUIRE(RunBmp(spec) == DecodeError::None);
    }
}

TEST_CASE("hostile bmp: every proper prefix fails", "[image][hostile][bmp]")
{
    std::vector<Bytes> files;
    files.push_back(BmpFile(Indexed(4, 5, 5)));
    files.push_back(BmpFile(GoodSpec()));
    files.push_back(BmpFile(Masked(32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000)));
    for (const Bytes& file : files)
    {
        REQUIRE(Run(file) == DecodeError::None);
        REQUIRE(Run(Bytes()) == DecodeError::UnknownFormat);
        REQUIRE(Run({'B'}) == DecodeError::UnknownFormat);
        for (size_t length = 2; length < file.size(); ++length)
        {
            INFO("prefix " << length);
            REQUIRE(Run(Bytes(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(length))) ==
                    DecodeError::Truncated);
        }
    }
}

namespace
{

class Random
{
public:
    explicit Random(uint32_t seed) : m_state(seed) {}

    uint32_t Next(uint32_t bound)
    {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 17;
        m_state ^= m_state << 5;
        return m_state % bound;
    }

private:
    uint32_t m_state;
};

Bytes DynamicPng()
{
    Bytes raw;
    for (uint32_t y = 0; y < 10; ++y)
    {
        raw.push_back(0);
        for (uint32_t x = 0; x < 24; ++x)
        {
            raw.push_back(static_cast<uint8_t>((x * 5) % 7 * 30));
            raw.push_back(static_cast<uint8_t>((y * 3) % 5 * 40));
            raw.push_back((x + y) % 9 == 0 ? 200 : 10);
        }
    }
    // zlib level 9 of `raw`: one dynamic block.
    const Bytes zlib = {
        0x78, 0xDA, 0x7D, 0xD0, 0x31, 0x11, 0x83, 0x31, 0x0C, 0x83, 0x51, 0xCD, 0x02, 0x91, 0xD9,
        0x20, 0x02, 0x22, 0x73, 0x90, 0x18, 0x49, 0x66, 0x83, 0x08, 0x08, 0xC1, 0x6A, 0x1B, 0x2F,
        0xBD, 0xFC, 0x6E, 0xD7, 0x77, 0x3A, 0x0D, 0x1F, 0x00, 0x2D, 0x70, 0x82, 0x0D, 0xDC, 0xA0,
        0x83, 0x1D, 0x04, 0x78, 0x50, 0x15, 0xE6, 0x52, 0x17, 0x02, 0xCE, 0xE5, 0x9C, 0xCE, 0xE6,
        0xDC, 0x4E, 0x77, 0x76, 0xE7, 0x41, 0x55, 0x98, 0x4B, 0x3D, 0x11, 0x30, 0x2E, 0xE3, 0x34,
        0x36, 0xE3, 0x36, 0xBA, 0xB1, 0x1B, 0x61, 0xAA, 0x30, 0x97, 0xAA, 0xF0, 0x7D, 0x14, 0x5C,
        0xC1, 0x19, 0x6C, 0xC1, 0x1D, 0xF4, 0x60, 0x0F, 0x55, 0xC8, 0x83, 0xAA, 0xF0, 0xB3, 0x04,
        0x06, 0xD7, 0xE0, 0x1C, 0x6C, 0x83, 0x7B, 0xD0, 0x87, 0xFA, 0xE0, 0x03, 0x79, 0x50, 0x15,
        0xE6, 0x52, 0xF8, 0x9F, 0xF0, 0x2B, 0xB6, 0x2A, 0xCC, 0xA5, 0xAE, 0xD8, 0xAA, 0xBA, 0x66,
        0x6C, 0x55, 0x98, 0x4B, 0x5D, 0xB1, 0xEB, 0x84, 0x07, 0x55, 0x61, 0x2E, 0x75, 0xC5, 0xFE,
        0x99, 0xB0, 0x85, 0x2A, 0xCC, 0xA5, 0xAE, 0xD8, 0xFF, 0x12, 0x56, 0x98, 0x4B, 0x5D, 0xF8,
        0x02, 0x61, 0x3F, 0xBB, 0x9F};
    return PngFile(PngHeaderData(24, 10, 8, 2), PngChunk("tEXt", {'k', 0, 'v'}), zlib);
}

Bytes AdamPng()
{
    Bytes raw;
    const uint32_t widths[7] = {1, 0, 0, 1, 2, 2, 4};
    const uint32_t heights[7] = {1, 0, 0, 1, 1, 2, 2};
    for (int pass = 0; pass < 7; ++pass)
    {
        for (uint32_t row = 0; row < heights[pass]; ++row)
        {
            raw.push_back(static_cast<uint8_t>(row & 1));
            for (uint32_t i = 0; i < widths[pass] * 4; ++i)
            {
                raw.push_back(static_cast<uint8_t>(i * 31 + pass));
            }
        }
    }
    return PngFile(PngHeaderData(4, 4, 8, 6, 1), {}, FixedZlib(raw));
}

Bytes PalettePng()
{
    const Bytes plte = PngChunk("PLTE", {10, 20, 30, 40, 50, 60, 70, 80, 90, 1, 2, 3});
    const Bytes trns = PngChunk("tRNS", {0, 128});
    return PngFile(PngHeaderData(5, 3, 2, 3), Concat({plte, trns}),
                   StoredZlib({0, 0x1B, 0x00, 0, 0x27, 0x40, 0, 0xE4, 0x80}));
}

std::vector<Bytes> FuzzSeeds()
{
    std::vector<Bytes> seeds;
    seeds.push_back(Good());
    seeds.push_back(DynamicPng());
    seeds.push_back(AdamPng());
    seeds.push_back(PalettePng());
    seeds.push_back(BmpFile(GoodSpec()));
    seeds.push_back(BmpFile(Indexed(4, 5, 5)));
    seeds.push_back(BmpFile(Indexed(1, 2, 2)));
    seeds.push_back(BmpFile(Masked(16, 0xF800, 0x07E0, 0x001F)));
    seeds.push_back(BmpFile(Masked(32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000)));
    BmpSpec topDown = GoodSpec();
    topDown.height = -2;
    topDown.gap = 3;
    seeds.push_back(BmpFile(topDown));
    return seeds;
}

std::vector<size_t> ChunkOffsets(const Bytes& file)
{
    std::vector<size_t> offsets;
    size_t at = 8;
    while (file.size() >= 12 && at <= file.size() - 12)
    {
        const size_t length = (size_t{file[at]} << 24) | (size_t{file[at + 1]} << 16) |
                              (size_t{file[at + 2]} << 8) | file[at + 3];
        if (length > file.size() - at - 12)
        {
            break;
        }
        offsets.push_back(at);
        at += 12 + length;
    }
    return offsets;
}

void FixCrcs(Bytes& file)
{
    for (const size_t at : ChunkOffsets(file))
    {
        const size_t length = (size_t{file[at]} << 24) | (size_t{file[at + 1]} << 16) |
                              (size_t{file[at + 2]} << 8) | file[at + 3];
        const Bytes body(file.begin() + static_cast<std::ptrdiff_t>(at + 4),
                         file.begin() + static_cast<std::ptrdiff_t>(at + 8 + length));
        const uint32_t crc = ImageReferenceCrc32(body);
        for (int i = 0; i < 4; ++i)
        {
            file[at + 8 + length + static_cast<size_t>(i)] =
                static_cast<uint8_t>(crc >> (24 - 8 * i));
        }
    }
}

void Mutate(Bytes& file, Random& random, bool png)
{
    const uint32_t interesting[] = {0,      1,      2,      0xFF,       0x100,      0x7FFF,
                                    0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFFU,
                                    16384,  16385,  2048,    2049};
    const uint32_t steps = 1 + random.Next(3);
    for (uint32_t step = 0; step < steps && !file.empty(); ++step)
    {
        // A BMP's interesting bytes are its first 140; a PNG's are spread over the chunks.
        const size_t span = png ? file.size() : std::min<size_t>(file.size(), 140);
        switch (random.Next(8))
        {
        case 0:
        case 1:
            file[random.Next(static_cast<uint32_t>(span))] = static_cast<uint8_t>(random.Next(256));
            break;
        case 2:
        {
            const size_t at = random.Next(static_cast<uint32_t>(span));
            const uint32_t value = interesting[random.Next(16)];
            const bool big = png && random.Next(2) == 0;
            for (size_t i = 0; i < 4 && at + i < file.size(); ++i)
            {
                file[at + i] = static_cast<uint8_t>(value >> (big ? 24 - 8 * i : 8 * i));
            }
            break;
        }
        case 3:
            file.resize(random.Next(static_cast<uint32_t>(file.size())));
            break;
        case 4:
        {
            const size_t at = random.Next(static_cast<uint32_t>(span));
            const size_t count = std::min<size_t>(1 + random.Next(16), file.size() - at);
            file.erase(file.begin() + static_cast<std::ptrdiff_t>(at),
                       file.begin() + static_cast<std::ptrdiff_t>(at + count));
            break;
        }
        case 5:
        {
            const size_t at = random.Next(static_cast<uint32_t>(span));
            const size_t count = std::min<size_t>(1 + random.Next(16), file.size() - at);
            const Bytes copy(file.begin() + static_cast<std::ptrdiff_t>(at),
                             file.begin() + static_cast<std::ptrdiff_t>(at + count));
            file.insert(file.begin() + static_cast<std::ptrdiff_t>(at), copy.begin(), copy.end());
            break;
        }
        default:
        {
            const std::vector<size_t> chunks = png ? ChunkOffsets(file) : std::vector<size_t>();
            if (chunks.empty())
            {
                file[random.Next(static_cast<uint32_t>(span))] ^= 1U << random.Next(8);
                break;
            }
            const size_t at = chunks[random.Next(static_cast<uint32_t>(chunks.size()))];
            const size_t length = (size_t{file[at]} << 24) | (size_t{file[at + 1]} << 16) |
                                  (size_t{file[at + 2]} << 8) | file[at + 3];
            const auto first = file.begin() + static_cast<std::ptrdiff_t>(at);
            const auto last = first + static_cast<std::ptrdiff_t>(12 + length);
            if (random.Next(2) == 0)
            {
                const Bytes copy(first, last);
                file.insert(first, copy.begin(), copy.end());
            }
            else
            {
                file.erase(first, last);
            }
            break;
        }
        }
    }
}

} // namespace

TEST_CASE("hostile: seeded mutation fuzz of PNG and BMP files", "[image][hostile][fuzz]")
{
    const std::vector<Bytes> seeds = FuzzSeeds();
    for (const Bytes& seed : seeds)
    {
        REQUIRE(Run(seed) == DecodeError::None);
    }
    Random random(20261211);
    uint32_t decoded = 0;
    for (uint32_t round = 0; round < 20000; ++round)
    {
        const size_t which = round % seeds.size();
        const bool png = which < 4;
        Bytes file = seeds[which];
        Mutate(file, random, png);
        if (png && (round & 1) == 0)
        {
            FixCrcs(file);
        }
        INFO("round " << round << " seed " << which);

        const Bytes exact(file);
        Surface out(2, 2, PixelFormat::PremultipliedArgb);
        out.Fill(Sentinel);
        Info info;
        StartCountingAllocations();
        const DecodeError error = Decode(exact.data(), exact.size(), Limits(), &out, &info);
        const size_t allocated = StopCountingAllocations();
        REQUIRE(allocated <= size_t{400} << 10);
        if (error == DecodeError::None)
        {
            ++decoded;
            REQUIRE(out.Valid());
            REQUIRE(out.Width() == info.width);
            REQUIRE(out.Height() == info.height);
            Info probed;
            REQUIRE(Probe(exact.data(), exact.size(), Limits(), &probed) == DecodeError::None);
            REQUIRE(probed.width == info.width);
            REQUIRE(probed.height == info.height);
        }
        else
        {
            REQUIRE(out.Width() == 2);
            REQUIRE(out.PixelAt(1, 1) == Sentinel);
        }
        Surface again(0, 0);
        Info infoAgain;
        REQUIRE(Decode(exact.data(), exact.size(), Limits(), &again, &infoAgain) == error);
    }
    // Some mutations are harmless, so some files still decode; the rest are errors.
    REQUIRE(decoded > 100);
    REQUIRE(decoded < 19000);
}
