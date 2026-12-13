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
using FeatherOS::Image::Format;
using FeatherOS::Image::Info;
using FeatherOS::Image::Limits;
using FeatherOS::Image::Probe;
using FeatherOS::TestSupport::StartCountingAllocations;
using FeatherOS::TestSupport::StopCountingAllocations;

using Bytes = std::vector<uint8_t>;

constexpr uint32_t Sentinel = 0x12345678;

// Files of flat blocks: every block is a DC code of 4 bits, its value, and the one bit end of
// block. With a quantizer of 8 the sample is the DC value plus 128.
struct Spec
{
    uint32_t width = 16;
    uint32_t height = 16;
    std::vector<uint8_t> sampling = {0x11};
    uint32_t restart = 0;
};

void Segment(Bytes& file, uint8_t marker, const Bytes& body)
{
    const size_t length = body.size() + 2;
    file.insert(file.end(),
                {0xFF, marker, static_cast<uint8_t>(length >> 8), static_cast<uint8_t>(length)});
    file.insert(file.end(), body.begin(), body.end());
}

struct BitWriter
{
    Bytes& out;
    uint32_t value = 0;
    uint32_t count = 0;

    void Put(uint32_t bits, uint32_t length)
    {
        for (uint32_t i = length; i-- > 0;)
        {
            value = value << 1 | ((bits >> i) & 1);
            if (++count == 8)
            {
                out.push_back(static_cast<uint8_t>(value));
                if ((value & 0xFF) == 0xFF)
                {
                    out.push_back(0);
                }
                value = 0;
                count = 0;
            }
        }
    }

    void Pad()
    {
        if (count != 0)
        {
            Put(0xFF, 8 - count);
        }
    }
};

Bytes QuantBody(uint8_t head = 0, uint8_t value = 8)
{
    Bytes body = {head};
    body.insert(body.end(), 64, value);
    return body;
}

Bytes DcBody()
{
    Bytes body = {0x00, 0, 0, 0, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (uint8_t symbol = 0; symbol < 12; ++symbol)
    {
        body.push_back(symbol);
    }
    return body;
}

Bytes AcBody(uint8_t symbol = 0)
{
    return {0x10, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, symbol};
}

int Level(uint32_t component, uint32_t block)
{
    return static_cast<int>((component * 37 + block * 11) % 101) - 50;
}

Bytes Jpeg(const Spec& spec, uint8_t frameMarker = 0xC0)
{
    Bytes file = {0xFF, 0xD8};
    Segment(file, 0xDB, QuantBody());
    const uint8_t count = static_cast<uint8_t>(spec.sampling.size());
    Bytes frame = {8,
                   static_cast<uint8_t>(spec.height >> 8),
                   static_cast<uint8_t>(spec.height),
                   static_cast<uint8_t>(spec.width >> 8),
                   static_cast<uint8_t>(spec.width),
                   count};
    uint32_t hMax = 1;
    uint32_t vMax = 1;
    for (uint8_t i = 0; i < count; ++i)
    {
        frame.insert(frame.end(), {static_cast<uint8_t>(i + 1), spec.sampling[i], 0});
        hMax = std::max<uint32_t>(hMax, spec.sampling[i] >> 4);
        vMax = std::max<uint32_t>(vMax, spec.sampling[i] & 15);
    }
    Segment(file, frameMarker, frame);
    Segment(file, 0xC4, DcBody());
    Segment(file, 0xC4, AcBody());
    if (spec.restart != 0)
    {
        Segment(file, 0xDD,
                {static_cast<uint8_t>(spec.restart >> 8), static_cast<uint8_t>(spec.restart)});
    }
    Bytes scan = {count};
    for (uint8_t i = 0; i < count; ++i)
    {
        scan.insert(scan.end(), {static_cast<uint8_t>(i + 1), 0});
    }
    scan.insert(scan.end(), {0, 63, 0});
    Segment(file, 0xDA, scan);

    const uint32_t across = (spec.width + 8 * hMax - 1) / (8 * hMax);
    const uint32_t down = (spec.height + 8 * vMax - 1) / (8 * vMax);
    BitWriter writer{file};
    int previous[4] = {};
    uint32_t blocks = 0;
    for (uint32_t unit = 0; unit < across * down; ++unit)
    {
        if (spec.restart != 0 && unit != 0 && unit % spec.restart == 0)
        {
            writer.Pad();
            file.insert(file.end(),
                        {0xFF, static_cast<uint8_t>(0xD0 + (unit / spec.restart - 1) % 8)});
            std::fill(previous, previous + 4, 0);
        }
        for (uint8_t i = 0; i < count; ++i)
        {
            const uint32_t each =
                count == 1 ? 1 : (spec.sampling[i] >> 4) * (spec.sampling[i] & 15);
            for (uint32_t b = 0; b < each; ++b)
            {
                const int level = count == 1 ? Level(0, blocks++) : Level(i, 0);
                const int difference = level - previous[i];
                previous[i] = level;
                uint32_t size = 0;
                while ((1 << size) <= (difference < 0 ? -difference : difference))
                {
                    ++size;
                }
                writer.Put(size, 4);
                writer.Put(static_cast<uint32_t>(difference < 0 ? difference - 1 : difference),
                           size);
                writer.Put(0, 1);
            }
        }
    }
    writer.Pad();
    file.insert(file.end(), {0xFF, 0xD9});
    return file;
}

DecodeError Run(const Bytes& file, const Limits& limits = Limits())
{
    const Bytes exact(file);
    Surface out(2, 2, PixelFormat::PremultipliedArgb);
    out.Fill(Sentinel);
    Info info;
    const DecodeError error = Decode(exact.data(), exact.size(), limits, &out, &info);
    if (error != DecodeError::None)
    {
        REQUIRE(out.Width() == 2);
        REQUIRE(out.PixelAt(1, 1) == Sentinel);
    }
    return error;
}

// The offset of the FF of the first `marker`.
size_t Find(const Bytes& file, uint8_t marker)
{
    for (size_t i = 0; i + 1 < file.size(); ++i)
    {
        if (file[i] == 0xFF && file[i + 1] == marker)
        {
            return i;
        }
    }
    FAIL("no marker");
    return 0;
}

Bytes With(Bytes file, size_t offset, uint8_t value)
{
    file.at(offset) = value;
    return file;
}

Bytes Before(Bytes file, uint8_t marker, const Bytes& added)
{
    const size_t at = Find(file, marker);
    file.insert(file.begin() + static_cast<std::ptrdiff_t>(at), added.begin(), added.end());
    return file;
}

Bytes Marked(uint8_t marker, const Bytes& body)
{
    Bytes bytes;
    Segment(bytes, marker, body);
    return bytes;
}

uint32_t Gray(int level)
{
    const uint32_t value = static_cast<uint32_t>(level + 128);
    return 0xFF000000u | value << 16 | value << 8 | value;
}

Spec Colour()
{
    Spec spec;
    spec.width = 40;
    spec.height = 24;
    spec.sampling = {0x22, 0x11, 0x11};
    spec.restart = 2;
    return spec;
}

} // namespace

TEST_CASE("jpeg: flat grey blocks decode exactly", "[image][jpeg]")
{
    Spec spec;
    spec.width = 20;
    spec.height = 9;
    const Bytes file = Jpeg(spec);
    Surface out(0, 0);
    Info info;
    REQUIRE(Decode(file.data(), file.size(), Limits(), &out, &info) == DecodeError::None);
    REQUIRE(info.format == Format::Jpeg);
    REQUIRE_FALSE(info.alpha);
    REQUIRE(out.Width() == 20);
    REQUIRE(out.Height() == 9);
    for (int y = 0; y < 9; ++y)
    {
        for (int x = 0; x < 20; ++x)
        {
            REQUIRE(out.PixelAt(x, y) == Gray(Level(0, static_cast<uint32_t>(y / 8 * 3 + x / 8))));
        }
    }
}

TEST_CASE("jpeg: a picture over the output cap decodes downscaled", "[image][jpeg]")
{
    Spec spec;
    spec.width = 64;
    spec.height = 40;
    const Bytes file = Jpeg(spec);
    for (const int scale : {2, 4, 8})
    {
        Limits limits;
        limits.max_output_bytes = static_cast<size_t>(64 / scale) * (40 / scale) * 4;
        Surface out(0, 0);
        Info info;
        Info probed;
        REQUIRE(Decode(file.data(), file.size(), limits, &out, &info) == DecodeError::None);
        REQUIRE(Probe(file.data(), file.size(), limits, &probed) == DecodeError::None);
        REQUIRE(out.Width() == 64 / scale);
        REQUIRE(out.Height() == 40 / scale);
        REQUIRE(probed.width == info.width);
        REQUIRE(probed.height == info.height);
        REQUIRE(info.file_width == 64);
        REQUIRE(info.file_height == 40);
        for (int y = 0; y < 40 / scale; ++y)
        {
            for (int x = 0; x < 64 / scale; ++x)
            {
                const int block = y * scale / 8 * 8 + x * scale / 8;
                REQUIRE(out.PixelAt(x, y) == Gray(Level(0, static_cast<uint32_t>(block))));
            }
        }
    }
    Limits limits;
    limits.max_output_bytes = 8 * 5 * 4 - 1;
    Info info;
    REQUIRE(Probe(file.data(), file.size(), limits, &info) == DecodeError::TooLarge);
    REQUIRE(info.width == 64);
    REQUIRE(info.height == 40);
    REQUIRE(Run(file, limits) == DecodeError::TooLarge);
}

namespace
{

void Put(Bytes& out, uint32_t value, uint32_t bytes, bool little)
{
    for (uint32_t i = 0; i < bytes; ++i)
    {
        out.push_back(static_cast<uint8_t>(value >> (8 * (little ? i : bytes - 1 - i))));
    }
}

Bytes Exif(uint32_t orientation, bool little, uint32_t type = 3, uint32_t values = 1)
{
    Bytes body = {'E', 'x', 'i', 'f', 0, 0};
    body.insert(body.end(), 2, little ? 'I' : 'M');
    Put(body, 42, 2, little);
    Put(body, 8, 4, little);
    Put(body, 2, 2, little);
    Put(body, 0x010F, 2, little); // another tag first
    Put(body, 2, 2, little);
    Put(body, 1, 4, little);
    Put(body, 0, 4, little);
    Put(body, 0x0112, 2, little);
    Put(body, type, 2, little);
    Put(body, values, 4, little);
    Put(body, orientation, 2, little);
    Put(body, 0, 2, little);
    Put(body, 0, 4, little);
    return body;
}

Bytes Oriented(const Bytes& file, const Bytes& exif)
{
    return Before(file, 0xDB, Marked(0xE1, exif));
}

} // namespace

TEST_CASE("jpeg: each EXIF orientation turns the pixels", "[image][jpeg]")
{
    Spec spec;
    spec.width = 24;
    spec.height = 16;
    const Bytes plain = Jpeg(spec);
    Surface upright(0, 0);
    Info info;
    REQUIRE(Decode(plain.data(), plain.size(), Limits(), &upright, &info) == DecodeError::None);
    for (uint32_t orientation = 1; orientation <= 8; ++orientation)
    {
        for (const bool little : {false, true})
        {
            const Bytes file = Oriented(plain, Exif(orientation, little));
            Surface out(0, 0);
            Info probed;
            REQUIRE(Decode(file.data(), file.size(), Limits(), &out, &info) == DecodeError::None);
            REQUIRE(Probe(file.data(), file.size(), Limits(), &probed) == DecodeError::None);
            const bool turned = orientation >= 5;
            REQUIRE(out.Width() == (turned ? 16 : 24));
            REQUIRE(out.Height() == (turned ? 24 : 16));
            REQUIRE(probed.width == out.Width());
            REQUIRE(info.file_height == out.Height());
            for (int y = 0; y < 16; ++y)
            {
                for (int x = 0; x < 24; ++x)
                {
                    // Where EXIF says the stored pixel (x, y) is seen.
                    const int seen[8][2] = {{x, y}, {23 - x, y}, {23 - x, 15 - y}, {x, 15 - y},
                                            {y, x}, {15 - y, x}, {15 - y, 23 - x}, {y, 23 - x}};
                    REQUIRE(out.PixelAt(seen[orientation - 1][0], seen[orientation - 1][1]) ==
                            upright.PixelAt(x, y));
                }
            }
        }
    }
}

TEST_CASE("jpeg: a turned picture is downscaled with its file size", "[image][jpeg]")
{
    Spec spec;
    spec.width = 64;
    spec.height = 40;
    const Bytes file = Oriented(Jpeg(spec), Exif(6, true));
    Limits limits;
    limits.max_output_bytes = 32 * 20 * 4;
    Surface out(0, 0);
    Info info;
    REQUIRE(Decode(file.data(), file.size(), limits, &out, &info) == DecodeError::None);
    REQUIRE(out.Width() == 20);
    REQUIRE(out.Height() == 32);
    REQUIRE(info.file_width == 40);
    REQUIRE(info.file_height == 64);
    limits.max_output_bytes = 4;
    REQUIRE(Probe(file.data(), file.size(), limits, &info) == DecodeError::TooLarge);
    REQUIRE(info.width == 40);
    REQUIRE(info.height == 64);
}

TEST_CASE("hostile jpeg: bad EXIF leaves the picture as stored", "[image][jpeg][hostile]")
{
    Spec spec;
    spec.width = 24;
    spec.height = 16;
    const Bytes plain = Jpeg(spec);
    const Bytes good = Exif(6, true);
    std::vector<Bytes> bad = {Exif(0, true), Exif(9, false), Exif(6, true, 4), Exif(6, true, 3, 2),
                              Exif(6, false, 3, 0xFFFFFFFF)};
    // Every cut before the end of the orientation's value.
    for (size_t length = 0; length < 6 + 8 + 2 + 12 + 10; ++length)
    {
        bad.emplace_back(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
    }
    bad.push_back(With(good, 6, 'X'));                // byte order
    bad.push_back(With(good, 8, 43));                 // magic
    bad.push_back(With(good, 10, 0xFF));              // directory past the end
    bad.push_back(With(good, 13, 0xFF));              // directory far past the end
    bad.push_back(With(With(good, 14, 0xFF), 28, 0)); // 255 entries, no orientation among them
    for (const Bytes& exif : bad)
    {
        const Bytes file = Oriented(plain, exif);
        Surface out(0, 0);
        Info info;
        CAPTURE(exif.size());
        REQUIRE(Decode(file.data(), file.size(), Limits(), &out, &info) == DecodeError::None);
        REQUIRE(out.Width() == 24);
        REQUIRE(out.Height() == 16);
    }
}

TEST_CASE("hostile jpeg: huge sizes", "[image][jpeg][hostile]")
{
    Spec spec;
    Bytes file = Jpeg(spec);
    const size_t frame = Find(file, 0xC0);
    for (size_t i = frame + 5; i < frame + 9; ++i)
    {
        file[i] = 0xFF;
    }
    StartCountingAllocations();
    REQUIRE(Run(file) == DecodeError::TooLarge);
    REQUIRE(StopCountingAllocations() < 16u << 10);
    // The largest allowed sides fit at 1/8, and the file's data ends at once.
    file[frame + 5] = 0x40;
    file[frame + 6] = 0;
    file[frame + 7] = 0x40;
    file[frame + 8] = 0;
    Info info;
    REQUIRE(Probe(file.data(), file.size(), Limits(), &info) == DecodeError::None);
    REQUIRE(info.width == 2048);
    REQUIRE(Run(file) != DecodeError::None);
    Limits small;
    small.max_input_bytes = file.size() - 1;
    REQUIRE(Run(file, small) == DecodeError::TooLarge);
}

TEST_CASE("hostile jpeg: every proper prefix fails", "[image][jpeg][hostile]")
{
    const Bytes file = Jpeg(Colour());
    REQUIRE(Run(file) == DecodeError::None);
    for (size_t length = 0; length < file.size(); ++length)
    {
        INFO("prefix " << length);
        const DecodeError error =
            Run(Bytes(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(length)));
        REQUIRE(error == (length == 0 ? DecodeError::UnknownFormat : DecodeError::Truncated));
    }
}

TEST_CASE("hostile jpeg: kinds that are not read", "[image][jpeg][hostile]")
{
    Spec spec;
    REQUIRE(Run(Jpeg(spec, 0xC1)) == DecodeError::None);
    REQUIRE(Run(Jpeg(spec, 0xC2)) == DecodeError::Progressive);
    for (const uint8_t marker : {0xC9, 0xCA, 0xCD})
    {
        REQUIRE(Run(Jpeg(spec, marker)) == DecodeError::Arithmetic);
    }
    for (const uint8_t marker : {0xC3, 0xC5, 0xC7})
    {
        REQUIRE(Run(Jpeg(spec, marker)) == DecodeError::Unsupported);
    }
    REQUIRE(Run(Before(Jpeg(spec), 0xDA, Marked(0xCC, {0, 0}))) == DecodeError::Arithmetic);
    const Bytes file = Jpeg(spec);
    const size_t frame = Find(file, 0xC0);
    REQUIRE(Run(With(file, frame + 4, 12)) == DecodeError::Unsupported);
    REQUIRE(Run(With(file, frame + 6, 0)) == DecodeError::Unsupported);
    // One component of a three component frame in the scan.
    const Bytes colour = Jpeg(Colour());
    const size_t scan = Find(colour, 0xDA);
    Bytes one(colour.begin(), colour.begin() + static_cast<std::ptrdiff_t>(scan));
    Segment(one, 0xDA, {1, 1, 0, 0, 63, 0});
    REQUIRE(Run(one) == DecodeError::Unsupported);
}

TEST_CASE("hostile jpeg: bad markers", "[image][jpeg][hostile]")
{
    const Bytes file = Jpeg(Spec());
    for (const uint8_t marker : {0x00, 0x01, 0xD0, 0xD8, 0xD9})
    {
        REQUIRE(Run(Before(file, 0xDB, {0xFF, marker})) == DecodeError::BadChunk);
    }
    REQUIRE(Run(Before(file, 0xDB, {0x12})) == DecodeError::BadChunk);
    REQUIRE(Run(Before(file, 0xDB, {0xFF, 0xE1, 0, 1})) == DecodeError::BadChunk);
    REQUIRE(Run(Before(file, 0xDB, {0xFF, 0xE1, 0xFF, 0xFF})) == DecodeError::Truncated);
    REQUIRE(Run(Before(file, 0xDB, {0xFF, 0xFF, 0xFF})) == DecodeError::None);
    REQUIRE(Run(Before(file, 0xDB, Marked(0xE1, {1, 2, 3}))) == DecodeError::None);
    REQUIRE(Run(Before(file, 0xDA, Marked(0xDC, {0, 16}))) == DecodeError::BadChunk);
    // A second frame, and a scan before any frame.
    REQUIRE(Run(Before(file, 0xDA, Marked(0xC0, {8, 0, 8, 0, 8, 1, 1, 0x11, 0}))) ==
            DecodeError::BadChunk);
    REQUIRE(Run(Before(file, 0xDB, Marked(0xDA, {1, 1, 0, 0, 63, 0}))) == DecodeError::BadChunk);
    REQUIRE(Run(With(file, file.size() - 1, 0xC4)) == DecodeError::BadChunk);
    Bytes trailing = file;
    trailing.push_back(7);
    REQUIRE(Run(trailing) == DecodeError::None);
}

TEST_CASE("hostile jpeg: bad tables", "[image][jpeg][hostile]")
{
    const Bytes file = Jpeg(Spec());
    const auto added = [&file](uint8_t marker, const Bytes& body)
    { return Run(Before(file, 0xDA, Marked(marker, body))); };
    REQUIRE(added(0xDB, QuantBody(4)) == DecodeError::BadHeader);
    REQUIRE(added(0xDB, QuantBody(0x20)) == DecodeError::BadHeader);
    REQUIRE(added(0xDB, QuantBody(0x10)) == DecodeError::BadHeader);
    REQUIRE(added(0xDB, QuantBody(0, 0)) == DecodeError::BadHeader);
    REQUIRE(added(0xDB, {0, 1, 2}) == DecodeError::BadHeader);
    Bytes table = DcBody();
    table[0] = 0x20;
    REQUIRE(added(0xC4, table) == DecodeError::BadHeader);
    table = DcBody();
    table[0] = 0x04;
    REQUIRE(added(0xC4, table) == DecodeError::BadHeader);
    table = DcBody();
    table.back() = 12;
    REQUIRE(added(0xC4, table) == DecodeError::BadHeader);
    table = DcBody();
    table.pop_back();
    REQUIRE(added(0xC4, table) == DecodeError::BadHeader);
    REQUIRE(added(0xC4, AcBody(0x0B)) == DecodeError::BadHeader);
    // Three codes of one bit, and more than 256 symbols.
    REQUIRE(added(0xC4, {0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2}) ==
            DecodeError::BadHeader);
    Bytes many = {0x10, 0, 0, 0, 0, 0, 0, 0, 0, 200, 100, 0, 0, 0, 0, 0, 0};
    many.insert(many.end(), 300, 1);
    REQUIRE(added(0xC4, many) == DecodeError::BadHeader);
    REQUIRE(added(0xDD, {0}) == DecodeError::BadHeader);
    // A scan that names tables, components or a spectrum that are not there.
    const size_t scan = Find(file, 0xDA);
    REQUIRE(Run(With(file, scan + 5, 9)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, scan + 6, 0x10)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, scan + 6, 0x01)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, scan + 6, 0x40)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, scan + 7, 1)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, scan + 8, 62)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, scan + 9, 1)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, scan + 4, 0)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, Find(file, 0xC0) + 12, 1)) == DecodeError::BadHeader);
}

TEST_CASE("hostile jpeg: bad frames", "[image][jpeg][hostile]")
{
    const Bytes file = Jpeg(Spec());
    const size_t frame = Find(file, 0xC0);
    REQUIRE(Run(With(file, frame + 8, 0)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, frame + 9, 0)) == DecodeError::BadHeader);
    REQUIRE(Run(With(file, frame + 9, 3)) == DecodeError::BadHeader);
    for (const uint8_t sampling : {0x01, 0x10, 0x51, 0x15})
    {
        REQUIRE(Run(With(file, frame + 11, sampling)) == DecodeError::BadHeader);
    }
    REQUIRE(Run(With(file, frame + 12, 4)) == DecodeError::BadHeader);
    Spec spec = Colour();
    spec.sampling = {0x44, 0x11, 0x11};
    REQUIRE(Run(Jpeg(spec)) == DecodeError::BadHeader);
    spec.sampling = {0x31, 0x21, 0x11};
    REQUIRE(Run(Jpeg(spec)) == DecodeError::Unsupported);
    const Bytes colour = Jpeg(Colour());
    REQUIRE(Run(With(colour, Find(colour, 0xC0) + 13, 1)) == DecodeError::BadHeader);
    spec.sampling = {0x11, 0x11};
    REQUIRE(Run(Jpeg(spec)) == DecodeError::Unsupported);
}

TEST_CASE("hostile jpeg: restart markers and entropy data", "[image][jpeg][hostile]")
{
    Spec spec;
    spec.width = 40;
    spec.restart = 1;
    const Bytes file = Jpeg(spec);
    REQUIRE(Run(file) == DecodeError::None);
    const size_t first = Find(file, 0xD0);
    REQUIRE(Run(With(file, first + 1, 0xD1)) == DecodeError::BadData);
    REQUIRE(Run(With(file, first + 1, 0xD9)) == DecodeError::BadData);
    REQUIRE(Run(With(file, first, 0x00)) == DecodeError::BadData);
    Bytes missing = file;
    missing.erase(missing.begin() + static_cast<std::ptrdiff_t>(first),
                  missing.begin() + static_cast<std::ptrdiff_t>(first) + 2);
    REQUIRE(Run(missing) != DecodeError::None);
    Bytes extra = file;
    extra.insert(extra.begin() + static_cast<std::ptrdiff_t>(first), 0x00);
    REQUIRE(Run(extra) == DecodeError::BadData);
    // A marker where bits are needed, and a code the table does not hold.
    const size_t data = Find(file, 0xDA) + 10;
    Bytes early(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(data));
    early.insert(early.end(), {0xFF, 0xD9});
    REQUIRE(Run(early) == DecodeError::BadData);
    Bytes unknown(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(data));
    unknown.insert(unknown.end(), {0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0xD9});
    REQUIRE(Run(unknown) == DecodeError::BadData);
    // Zero runs that leave the block: a table whose only symbol skips 16 places.
    REQUIRE(Run(Before(file, 0xDA, Marked(0xC4, AcBody(0xF0)))) == DecodeError::BadData);
    REQUIRE(Run(Before(file, 0xDA, Marked(0xC4, AcBody(0x10)))) == DecodeError::BadData);
}

TEST_CASE("hostile jpeg: seeded mutation fuzz", "[image][jpeg][hostile][fuzz]")
{
    Spec grey;
    grey.width = 33;
    grey.restart = 3;
    const std::vector<Bytes> seeds = {Jpeg(grey), Jpeg(Colour())};
    uint32_t state = 20261212;
    const auto next = [&state](uint32_t bound)
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state % bound;
    };
    Limits limits;
    limits.max_output_bytes = size_t{1} << 20;
    for (uint32_t round = 0; round < 20000; ++round)
    {
        Bytes file = seeds[round % seeds.size()];
        const uint32_t edits = 1 + next(4);
        for (uint32_t i = 0; i < edits; ++i)
        {
            const size_t at = 2 + next(static_cast<uint32_t>(file.size() - 2));
            file[at] = next(2) == 0 ? static_cast<uint8_t>(next(256))
                                    : static_cast<uint8_t>(file[at] ^ (1u << next(8)));
        }
        INFO("round " << round);
        Surface out(0, 0);
        Info info;
        StartCountingAllocations();
        const DecodeError error = Decode(file.data(), file.size(), limits, &out, &info);
        // One row of units of the widest frame, and the fixed tables.
        REQUIRE(StopCountingAllocations() <= size_t{4} << 20);
        if (error == DecodeError::None)
        {
            REQUIRE(out.Width() == info.width);
            REQUIRE(out.Height() == info.height);
        }
    }
}
