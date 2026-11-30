#include <catch2/catch_test_macros.hpp>

#include "user/boot_picture/frame_file.h"
#include "user/graphics/blend.h"
#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/outline_renderer.h"
#include "user/graphics/outlines.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace Picture = FeatherOS::BootPicture;
namespace Graphics = FeatherOS::Graphics;
using Picture::FileStatus;
using Picture::FileView;
using Picture::RowReader;
using Picture::Run;
using Picture::RunKind;

namespace
{

using Bytes = std::vector<uint8_t>;

// The layout, spelled out here and not taken from the library, so that a wrong constant in the
// library is a failing test.
constexpr size_t SampleTotal = 116;
constexpr size_t FrameTotal = 106;
constexpr size_t MaskTotal = 55;
constexpr size_t SamplesAt = 64;
constexpr size_t FramesAt = SamplesAt + SampleTotal * 4;
constexpr size_t MasksAt = FramesAt + FrameTotal * 16;
constexpr size_t DataAt = MasksAt + MaskTotal * 12;
constexpr size_t Limit = 256 * 1024;

uint32_t Get16(const Bytes& b, size_t at)
{
    return static_cast<uint32_t>(b[at] | (b[at + 1] << 8));
}

uint32_t Get32(const Bytes& b, size_t at)
{
    return Get16(b, at) | (Get16(b, at + 2) << 16);
}

int Get16Signed(const Bytes& b, size_t at)
{
    return static_cast<int16_t>(Get16(b, at));
}

void Put16(Bytes& b, size_t at, uint32_t value)
{
    b[at] = static_cast<uint8_t>(value);
    b[at + 1] = static_cast<uint8_t>(value >> 8);
}

void Put32(Bytes& b, size_t at, uint32_t value)
{
    Put16(b, at, value & 0xFFFF);
    Put16(b, at + 2, value >> 16);
}

// FNV-1a, 64 bit, of bytes 16 to the end.
uint64_t Fnv(const Bytes& b)
{
    uint64_t hash = 0xCBF29CE484222325ULL;
    for (size_t index = 16; index < b.size(); ++index)
    {
        hash = (hash ^ b[index]) * 0x100000001B3ULL;
    }
    return hash;
}

void Seal(Bytes& b)
{
    const uint64_t hash = Fnv(b);
    Put32(b, 8, static_cast<uint32_t>(hash));
    Put32(b, 12, static_cast<uint32_t>(hash >> 32));
}

Bytes ReadFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    return Bytes(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

const Bytes& Committed()
{
    static const Bytes bytes = ReadFile(FEATHEROS_BOOT_FILE);
    return bytes;
}

// The file in a buffer of exactly its size, one byte into an allocation, so that a read past
// either end is the sanitizer's and every multi-byte field is misaligned.
class Placed
{
public:
    explicit Placed(const Bytes& bytes) : m_storage(new uint8_t[bytes.size() + 1]), m_size(bytes.size())
    {
        if (!bytes.empty())
        {
            std::memcpy(m_storage.get() + 1, bytes.data(), bytes.size());
        }
    }
    const uint8_t* Data() const
    {
        return m_storage.get() + 1;
    }
    size_t Size() const
    {
        return m_size;
    }

private:
    std::unique_ptr<uint8_t[]> m_storage;
    size_t m_size;
};

// A view the caller asks for borrows the bytes, so they live until the next call.
FileStatus Parse(const Bytes& bytes, FileView* view = nullptr)
{
    static std::unique_ptr<Placed> kept;
    if (view == nullptr)
    {
        const Placed placed(bytes);
        FileView local;
        return FileView::Parse(placed.Data(), placed.Size(), &local);
    }
    kept = std::make_unique<Placed>(bytes);
    return FileView::Parse(kept->Data(), kept->Size(), view);
}

struct FrameParts
{
    int x;
    int y;
    int width;
    int height;
    Bytes rows;
};

struct MaskParts
{
    int x;
    int y;
    int width;
    int height;
    Bytes data;
};

// The committed file taken apart, so a test can change one part and have a file that is
// consistent in everything else: tiled blocks, the right size and a right checksum.
struct Parts
{
    Bytes samples;
    std::vector<FrameParts> frames;
    std::vector<MaskParts> masks;
};

Parts Split(const Bytes& file)
{
    Parts parts;
    parts.samples.assign(file.begin() + SamplesAt, file.begin() + FramesAt);
    for (size_t index = 0; index < FrameTotal; ++index)
    {
        const size_t at = FramesAt + index * 16;
        const size_t offset = Get32(file, at + 8);
        parts.frames.push_back({Get16Signed(file, at), Get16Signed(file, at + 2),
                                static_cast<int>(Get16(file, at + 4)),
                                static_cast<int>(Get16(file, at + 6)),
                                Bytes(file.begin() + offset,
                                      file.begin() + offset + Get32(file, at + 12))});
    }
    for (size_t index = 0; index < MaskTotal; ++index)
    {
        const size_t at = MasksAt + index * 12;
        const size_t offset = Get32(file, at + 8);
        const size_t size = Get16(file, at + 4) * Get16(file, at + 6);
        parts.masks.push_back({Get16Signed(file, at), Get16Signed(file, at + 2),
                               static_cast<int>(Get16(file, at + 4)),
                               static_cast<int>(Get16(file, at + 6)),
                               Bytes(file.begin() + offset, file.begin() + offset + size)});
    }
    return parts;
}

Bytes Join(const Parts& parts)
{
    Bytes out(DataAt, 0);
    out[0] = 'F';
    out[1] = 'F';
    out[2] = 'B';
    out[3] = 'P';
    Put16(out, 4, 1);
    Put16(out, 6, 64);
    Put16(out, 20, 20);
    Put16(out, 22, 104);
    Put32(out, 24, SampleTotal);
    Put32(out, 28, FrameTotal);
    Put32(out, 32, MaskTotal);
    Put32(out, 36, SamplesAt);
    Put32(out, 40, FramesAt);
    Put32(out, 44, MasksAt);
    Put32(out, 48, DataAt);
    std::copy(parts.samples.begin(), parts.samples.end(), out.begin() + SamplesAt);
    for (size_t index = 0; index < parts.frames.size(); ++index)
    {
        const FrameParts& frame = parts.frames[index];
        const size_t at = FramesAt + index * 16;
        Put16(out, at, static_cast<uint32_t>(frame.x));
        Put16(out, at + 2, static_cast<uint32_t>(frame.y));
        Put16(out, at + 4, static_cast<uint32_t>(frame.width));
        Put16(out, at + 6, static_cast<uint32_t>(frame.height));
        Put32(out, at + 8, static_cast<uint32_t>(out.size()));
        Put32(out, at + 12, static_cast<uint32_t>(frame.rows.size()));
        out.insert(out.end(), frame.rows.begin(), frame.rows.end());
    }
    for (size_t index = 0; index < parts.masks.size(); ++index)
    {
        const MaskParts& mask = parts.masks[index];
        const size_t at = MasksAt + index * 12;
        Put16(out, at, static_cast<uint32_t>(mask.x));
        Put16(out, at + 2, static_cast<uint32_t>(mask.y));
        Put16(out, at + 4, static_cast<uint32_t>(mask.width));
        Put16(out, at + 6, static_cast<uint32_t>(mask.height));
        Put32(out, at + 8, static_cast<uint32_t>(out.size()));
        out.insert(out.end(), mask.data.begin(), mask.data.end());
    }
    Put32(out, 16, static_cast<uint32_t>(out.size()));
    Seal(out);
    return out;
}

// `height` rows of Skip runs over `width`.
Bytes SkipRows(int width, int height)
{
    Bytes rows;
    for (int row = 0; row < height; ++row)
    {
        for (int left = width; left > 0;)
        {
            const int length = std::min(left, 64);
            rows.push_back(static_cast<uint8_t>(length - 1));
            left -= length;
        }
    }
    return rows;
}

FileStatus ParseWith(const std::function<void(Parts&)>& edit)
{
    Parts parts = Split(Committed());
    edit(parts);
    return Parse(Join(parts));
}

FileStatus ParseRaw(const std::function<void(Bytes&)>& edit, bool seal = true)
{
    Bytes bytes = Committed();
    edit(bytes);
    if (seal)
    {
        Seal(bytes);
    }
    return Parse(bytes);
}

// Everything the view hands out, read to the end; the sum keeps the reads alive.
uint64_t ReadAll(const FileView& view)
{
    uint64_t sum = 0;
    for (uint32_t index = 0; index < Picture::SampleCount; ++index)
    {
        const Picture::Sample sample = view.SampleAt(index);
        sum += sample.frame + sample.opacity + sample.wordmark + sample.shadow;
        Picture::Mask shadow{};
        if (view.ShadowOf(index, &shadow))
        {
            sum += shadow.data[static_cast<size_t>(shadow.width) * shadow.height - 1];
        }
    }
    for (uint32_t index = 0; index < Picture::FrameCount; ++index)
    {
        const Picture::Frame frame = view.FrameAt(index);
        size_t position = 0;
        for (uint32_t row = 0; row < frame.height; ++row)
        {
            RowReader reader(frame.data + position, frame.length - position, frame.width);
            Run run;
            while (reader.Next(&run))
            {
                sum += run.length;
                if (run.kind == RunKind::Mixed)
                {
                    sum += run.pairs[0] + run.pairs[2 * run.length - 1];
                }
            }
            position += reader.Used();
        }
    }
    for (uint32_t index = 0; index < Picture::MaskCount; ++index)
    {
        const Picture::Mask mask = view.MaskAt(index);
        sum += mask.data[0] + mask.data[static_cast<size_t>(mask.width) * mask.height - 1];
    }
    return sum;
}

} // namespace

TEST_CASE("frame file: the committed file parses and holds the design's tables",
          "[bootpicture][framefile]")
{
    const Bytes& bytes = Committed();
    CHECK(bytes.size() <= Limit);
    FileView view;
    REQUIRE(Parse(bytes, &view) == FileStatus::Ok);
    CHECK(view.Valid());
    CHECK(Picture::DataOffset == DataAt);
    CHECK(Picture::MasksOffset == MasksAt);
    CHECK(Picture::FramesOffset == FramesAt);
    CHECK(Picture::MaximumFileSize == Limit);
    CHECK(Picture::SampleCount == SampleTotal);
    CHECK(Picture::FrameCount == FrameTotal);
    CHECK(Picture::MaskCount == MaskTotal);

    // Frames are drawn from sample 105 on at rest, and the first ones are above the box.
    CHECK(view.SampleAt(0).frame == 0);
    CHECK(view.SampleAt(105).frame == 105);
    CHECK(view.SampleAt(115).frame == 105);
    CHECK(view.SampleAt(0).opacity == 0);
    CHECK(view.SampleAt(115).opacity == 255);
    CHECK(view.SampleAt(115).wordmark == 255);
    CHECK(view.FrameAt(0).x < 0);
    CHECK(view.FrameAt(0).y < 0);
    CHECK(view.SampleAt(57).shadow == Picture::NoShadow);
    CHECK(view.SampleAt(58).shadow == Picture::FirstShadowMask);
    CHECK(view.SampleAt(115).shadow == MaskTotal - 1);
    CHECK(ReadAll(view) != 0);
}

TEST_CASE("frame file: the file may start at any address", "[bootpicture][framefile]")
{
    const Bytes& bytes = Committed();
    Bytes padded(bytes.size() + 8);
    for (size_t shift = 0; shift < 8; ++shift)
    {
        std::copy(bytes.begin(), bytes.end(), padded.begin() + shift);
        FileView view;
        REQUIRE(FileView::Parse(padded.data() + shift, bytes.size(), &view) == FileStatus::Ok);
        CHECK(view.FrameAt(7).data == padded.data() + shift + Get32(bytes, FramesAt + 7 * 16 + 8));
    }
}

TEST_CASE("frame file: the samples table is boot_samples.txt", "[bootpicture][framefile]")
{
    std::ifstream samples(FEATHEROS_BOOT_SAMPLES);
    REQUIRE(samples.good());
    FileView view;
    REQUIRE(Parse(Committed(), &view) == FileStatus::Ok);
    std::string line;
    uint32_t count = 0;
    uint32_t first_shadow = 0;
    while (std::getline(samples, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::istringstream fields(line);
        int64_t index, ms, x, y, angle, fade, shadow_opacity, shadow_scale, wordmark;
        REQUIRE(bool(fields >> index >> ms >> x >> y >> angle >> fade >> shadow_opacity >>
                     shadow_scale >> wordmark));
        REQUIRE(index == count);
        const Picture::Sample sample = view.SampleAt(count);
        CHECK(sample.frame == std::min<uint32_t>(count, 105));
        CHECK(sample.opacity == fade);
        CHECK(sample.wordmark == wordmark);
        if (shadow_opacity == 0)
        {
            CHECK(sample.shadow == Picture::NoShadow);
            ++first_shadow;
        }
        else
        {
            CHECK(sample.shadow == 7 + std::min<uint32_t>(count, 105) - first_shadow);
        }
        ++count;
    }
    CHECK(count == SampleTotal);
}

#ifdef FEATHEROS_BOOT_OUTLINES

namespace
{

constexpr int ViewWidth = 320;
constexpr int ViewHeight = 288;
constexpr int CornerX = 128;
constexpr int CornerY = 160;

std::string Name(const char* prefix, int index, int digits)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%s%0*d", prefix, digits, index);
    return text;
}

Graphics::Mask Render(const Graphics::Outlines& outlines, const std::string& name)
{
    const int32_t index = outlines.Find(name.c_str());
    REQUIRE(index >= 0);
    const Graphics::OutlineSize box = outlines.ViewBox(index);
    REQUIRE(box.width == ViewWidth);
    REQUIRE(box.height == ViewHeight);
    return Graphics::RenderOutlineMask(outlines, index, ViewWidth, ViewHeight);
}

} // namespace

TEST_CASE("frame file: frames equal their outlines re-rendered", "[bootpicture][framefile]")
{
    Graphics::Outlines outlines;
    REQUIRE(outlines.Load(FEATHEROS_BOOT_OUTLINES) == Graphics::OutlineStatus::Ok);
    FileView view;
    REQUIRE(Parse(Committed(), &view) == FileStatus::Ok);
    uint32_t partly = 0;
    for (uint32_t frame = 0; frame < Picture::FrameCount; ++frame)
    {
        const Graphics::Mask vane = Render(outlines, Name("vane.", frame, 3));
        const Graphics::Mask barb = Render(outlines, Name("barb.", frame, 3));
        const Graphics::Mask shaft = Render(outlines, Name("shaft.", frame, 3));
        const Picture::Frame stored = view.FrameAt(frame);
        // The decoded planes over the whole view box: nothing outside the frame is drawn.
        std::vector<uint8_t> got_vane(static_cast<size_t>(ViewWidth) * ViewHeight, 0);
        std::vector<uint8_t> got_shaft(got_vane.size(), 0);
        size_t position = 0;
        for (uint32_t row = 0; row < stored.height; ++row)
        {
            RowReader reader(stored.data + position, stored.length - position, stored.width);
            Run run;
            while (reader.Next(&run))
            {
                for (uint32_t i = 0; i < run.length; ++i)
                {
                    const size_t at =
                        static_cast<size_t>(CornerY + stored.y + static_cast<int32_t>(row)) *
                            ViewWidth +
                        static_cast<size_t>(CornerX + stored.x + static_cast<int32_t>(run.x + i));
                    switch (run.kind)
                    {
                    case RunKind::Skip:
                        break;
                    case RunKind::Vane:
                        got_vane[at] = 255;
                        break;
                    case RunKind::Shaft:
                        got_shaft[at] = 255;
                        break;
                    case RunKind::Mixed:
                        got_vane[at] = run.pairs[2 * i];
                        got_shaft[at] = run.pairs[2 * i + 1];
                        ++partly;
                        break;
                    }
                }
            }
            REQUIRE(reader.Done());
            position += reader.Used();
        }
        REQUIRE(position == stored.length);
        for (int y = 0; y < ViewHeight; ++y)
        {
            for (int x = 0; x < ViewWidth; ++x)
            {
                const size_t at = static_cast<size_t>(y) * ViewWidth + x;
                const uint32_t want_shaft = shaft.CoverageAt(x, y);
                // Where the shaft is whole, the vane under it does not show and is stored as 0.
                const uint32_t want_vane =
                    want_shaft == 255
                        ? 0
                        : Graphics::Div255(vane.CoverageAt(x, y) * (255U - barb.CoverageAt(x, y)));
                if (got_vane[at] != want_vane || got_shaft[at] != want_shaft)
                {
                    FAIL("frame " << frame << " at " << x << "," << y << ": vane "
                                  << int(got_vane[at]) << " shaft " << int(got_shaft[at])
                                  << " want " << want_vane << " " << want_shaft);
                }
            }
        }
    }
    CHECK(partly > 0);
}

TEST_CASE("frame file: shadows, text lines and the track's ends are what they are drawn from",
          "[bootpicture][framefile]")
{
    Graphics::Outlines outlines;
    REQUIRE(outlines.Load(FEATHEROS_BOOT_OUTLINES) == Graphics::OutlineStatus::Ok);
    FileView view;
    REQUIRE(Parse(Committed(), &view) == FileStatus::Ok);

    std::ifstream samples(FEATHEROS_BOOT_SAMPLES);
    std::string line;
    std::vector<uint32_t> shadow_opacity;
    while (std::getline(samples, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::istringstream fields(line);
        int64_t skip;
        uint32_t opacity = 0;
        fields >> skip >> skip >> skip >> skip >> skip >> skip >> opacity;
        shadow_opacity.push_back(opacity);
    }
    const uint32_t first = static_cast<uint32_t>(
        std::find_if(shadow_opacity.begin(), shadow_opacity.end(), [](uint32_t v) { return v != 0; }) -
        shadow_opacity.begin());
    for (uint32_t shadow = 0; shadow < Picture::ShadowCount; ++shadow)
    {
        const Graphics::Mask drawing = Render(outlines, Name("shadow.", shadow, 2));
        const Picture::Mask stored = view.MaskAt(Picture::FirstShadowMask + shadow);
        uint32_t differing = 0;
        REQUIRE(stored.width == 22);
        REQUIRE(stored.height == 5);
        REQUIRE(stored.x == 1);
        REQUIRE(stored.y == 95);
        const uint32_t alpha =
            static_cast<uint32_t>((uint64_t{shadow_opacity[first + shadow]} * 255 + 32768) >> 16);
        for (int y = 0; y < ViewHeight; ++y)
        {
            for (int x = 0; x < ViewWidth; ++x)
            {
                const int wx = x - CornerX - stored.x;
                const int wy = y - CornerY - stored.y;
                const bool inside = wx >= 0 && wx < 22 && wy >= 0 && wy < 5;
                const uint32_t want =
                    inside ? Graphics::Div255(drawing.CoverageAt(x, y) * alpha) : 0;
                const uint32_t got = inside ? stored.data[wy * 22 + wx] : 0;
                if (got != want || (!inside && drawing.CoverageAt(x, y) != 0))
                {
                    ++differing;
                }
            }
        }
        REQUIRE(differing == 0);
    }
    // The last shadow is the animation's end: 40% black.
    CHECK(view.MaskAt(MaskTotal - 1).data[2 * 22 + 11] == 102);

    const char* const texts[5] = {"FeatherOS", "Starting processors", "Mounting the system disk",
                                  "Starting services", "Starting the desktop"};
    Graphics::Font fonts[2];
    REQUIRE(fonts[0].Load(FEATHEROS_FONT_DIRECTORY "/sans-32.ffnt") == FeatherOS::Text::FontStatus::Ok);
    REQUIRE(fonts[1].Load(FEATHEROS_FONT_DIRECTORY "/sans-16.ffnt") == FeatherOS::Text::FontStatus::Ok);
    for (uint32_t index = 0; index < 5; ++index)
    {
        const Graphics::Font& font = fonts[index == 0 ? 0 : 1];
        const Picture::Mask stored = view.MaskAt(index);
        REQUIRE(stored.x == 0);
        REQUIRE(stored.y == 0);
        REQUIRE(static_cast<int32_t>(stored.width) == font.MeasureText(texts[index]));
        REQUIRE(static_cast<int32_t>(stored.height) == font.LineHeight());
        Graphics::Surface surface(static_cast<int32_t>(stored.width),
                                  static_cast<int32_t>(stored.height),
                                  Graphics::PixelFormat::PremultipliedArgb);
        surface.Fill(0);
        Graphics::Canvas canvas(surface);
        canvas.DrawText(font, 0, 0, texts[index], 0xFFFFFFFFU);
        uint64_t ink = 0;
        for (uint32_t y = 0; y < stored.height; ++y)
        {
            for (uint32_t x = 0; x < stored.width; ++x)
            {
                const uint32_t want = surface.PixelAt(static_cast<int32_t>(x), static_cast<int32_t>(y)) >> 24;
                REQUIRE(stored.data[y * stored.width + x] == want);
                ink += want;
            }
        }
        CHECK(ink > 0);
    }

    // The ends of a 3 px pill (radius 1.5): the right end mirrors the left.
    const Picture::Mask left = view.MaskAt(Picture::LeftCapMask);
    const Picture::Mask right = view.MaskAt(Picture::RightCapMask);
    REQUIRE(left.width == 2);
    REQUIRE(left.height == 3);
    for (uint32_t y = 0; y < 3; ++y)
    {
        CHECK(left.data[y * 2] == right.data[y * 2 + 1]);
        CHECK(left.data[y * 2 + 1] == right.data[y * 2]);
        CHECK(left.data[y * 2] == left.data[(2 - y) * 2]);
    }
    CHECK(left.data[1 * 2 + 1] == 255);
    const uint8_t pinned[6] = {135, 251, 247, 255, 135, 251};
    CHECK(std::equal(pinned, pinned + 6, left.data));
}

#endif

TEST_CASE("frame file: a file that is too short or too long is refused by size",
          "[bootpicture][framefile]")
{
    CHECK(Parse(Bytes()) == FileStatus::Short);
    CHECK(Parse(Bytes(63, 0)) == FileStatus::Short);
    FileView view;
    CHECK(FileView::Parse(nullptr, 0, &view) == FileStatus::Short);
    CHECK(FileView::Parse(nullptr, 100, &view) == FileStatus::Short);
    CHECK_FALSE(view.Valid());
    CHECK(Parse(Bytes(Limit + 1, 0)) == FileStatus::Size);
    CHECK(Parse(Bytes(Limit + 100000, 0)) == FileStatus::Size);
    Bytes truncated = Committed();
    truncated.resize(truncated.size() - 1);
    CHECK(Parse(truncated) == FileStatus::Length);
}

TEST_CASE("frame file: magic, version and header fields", "[bootpicture][framefile]")
{
    CHECK(ParseRaw([](Bytes& b) { b[0] = 'X'; }) == FileStatus::Magic);
    CHECK(ParseRaw([](Bytes& b) { b[3] = 'Q'; }) == FileStatus::Magic);
    CHECK(ParseRaw([](Bytes& b) { Put16(b, 4, 0); }) == FileStatus::Version);
    CHECK(ParseRaw([](Bytes& b) { Put16(b, 4, 2); }) == FileStatus::Version);
    CHECK(ParseRaw([](Bytes& b) { Put16(b, 6, 65); }) == FileStatus::Header);
    CHECK(ParseRaw([](Bytes& b) { Put16(b, 6, 0); }) == FileStatus::Header);
    CHECK(ParseRaw([](Bytes& b) { Put16(b, 20, 21); }) == FileStatus::Header);
    CHECK(ParseRaw([](Bytes& b) { Put16(b, 22, 105); }) == FileStatus::Header);
}

TEST_CASE("frame file: the stored size must be the size given", "[bootpicture][framefile]")
{
    const uint32_t size = Get32(Committed(), 16);
    CHECK(ParseRaw([&](Bytes& b) { Put32(b, 16, size + 1); }) == FileStatus::Length);
    CHECK(ParseRaw([&](Bytes& b) { Put32(b, 16, size - 1); }) == FileStatus::Length);
    CHECK(ParseRaw([&](Bytes& b) { Put32(b, 16, 0); }) == FileStatus::Length);
    CHECK(ParseRaw([&](Bytes& b) { Put32(b, 16, 0xFFFFFFFF); }) == FileStatus::Length);
}

TEST_CASE("frame file: a changed byte is a checksum failure", "[bootpicture][framefile]")
{
    CHECK(ParseRaw([](Bytes& b) { b[Committed().size() - 1] ^= 1; }, false) == FileStatus::Checksum);
    CHECK(ParseRaw([](Bytes& b) { b[DataAt + 5] ^= 0x80; }, false) == FileStatus::Checksum);
    CHECK(ParseRaw([](Bytes& b) { b[SamplesAt] ^= 1; }, false) == FileStatus::Checksum);
    CHECK(ParseRaw([](Bytes& b) { b[16] ^= 1; }, false) == FileStatus::Length);
    CHECK(ParseRaw([](Bytes& b) { b[8] ^= 1; }, false) == FileStatus::Checksum);
    CHECK(ParseRaw([](Bytes& b) { b[15] ^= 0x80; }, false) == FileStatus::Checksum);
    CHECK(ParseRaw([](Bytes&) {}, false) == FileStatus::Ok);
}

TEST_CASE("frame file: the counts are the design's", "[bootpicture][framefile]")
{
    for (const size_t field : {size_t{24}, size_t{28}, size_t{32}})
    {
        const uint32_t count = Get32(Committed(), field);
        for (const uint32_t wrong : {count - 1, count + 1, 0U, 0xFFFFFFFFU, 0x80000000U})
        {
            CAPTURE(field, wrong);
            CHECK(ParseRaw([&](Bytes& b) { Put32(b, field, wrong); }) == FileStatus::Counts);
        }
    }
}

TEST_CASE("frame file: the table and data offsets are fixed", "[bootpicture][framefile]")
{
    for (const size_t field : {size_t{36}, size_t{40}, size_t{44}, size_t{48}})
    {
        const uint32_t offset = Get32(Committed(), field);
        for (const uint32_t wrong : {offset - 4, offset + 4, 0U, 0xFFFFFFFFU, 16U})
        {
            CAPTURE(field, wrong);
            CHECK(ParseRaw([&](Bytes& b) { Put32(b, field, wrong); }) == FileStatus::Layout);
        }
    }
}

TEST_CASE("frame file: the reserved bytes are zero", "[bootpicture][framefile]")
{
    for (const size_t at : {size_t{52}, size_t{57}, size_t{63}})
    {
        CAPTURE(at);
        CHECK(ParseRaw([&](Bytes& b) { b[at] = 1; }) == FileStatus::Reserved);
    }
}

TEST_CASE("frame file: a sample names a frame and a shadow that exist", "[bootpicture][framefile]")
{
    const auto edit = [](size_t sample, size_t field, uint8_t value) {
        return ParseWith([&](Parts& p) { p.samples[sample * 4 + field] = value; });
    };
    CHECK(edit(0, 0, 105) == FileStatus::Ok);
    CHECK(edit(0, 0, 106) == FileStatus::Sample);
    CHECK(edit(0, 0, 255) == FileStatus::Sample);
    CHECK(edit(115, 0, 200) == FileStatus::Sample);
    CHECK(edit(3, 3, 7) == FileStatus::Ok);
    CHECK(edit(3, 3, 54) == FileStatus::Ok);
    CHECK(edit(3, 3, 255) == FileStatus::Ok);
    CHECK(edit(3, 3, 6) == FileStatus::Sample);
    CHECK(edit(3, 3, 0) == FileStatus::Sample);
    CHECK(edit(3, 3, 55) == FileStatus::Sample);
    CHECK(edit(3, 3, 254) == FileStatus::Sample);
    CHECK(edit(3, 1, 7) == FileStatus::Ok);
    CHECK(edit(3, 2, 7) == FileStatus::Ok);
}

TEST_CASE("frame file: a frame's size and place stay inside the box", "[bootpicture][framefile]")
{
    const auto frame = [](int x, int y, int w, int h) {
        return ParseWith([&](Parts& p) {
            p.frames[3] = {x, y, w, h, SkipRows(w, h)};
        });
    };
    CHECK(frame(-128, -160, 160, 160) == FileStatus::Ok);
    CHECK(frame(32, -42, 160, 160) == FileStatus::Ok);
    CHECK(frame(0, 117, 1, 1) == FileStatus::Ok);
    CHECK(frame(0, 0, 1, 1) == FileStatus::Ok);
    CHECK(frame(-128, 0, 1, 1) == FileStatus::Ok);
    CHECK(frame(0, 0, 0, 5) == FileStatus::Frame);
    CHECK(frame(0, 0, 5, 0) == FileStatus::Frame);
    CHECK(frame(0, 0, 161, 5) == FileStatus::Frame);
    CHECK(frame(0, 0, 5, 161) == FileStatus::Frame);
    CHECK(frame(-129, 0, 5, 5) == FileStatus::Frame);
    CHECK(frame(33, 0, 160, 5) == FileStatus::Frame);
    CHECK(frame(0, -161, 5, 5) == FileStatus::Frame);
    CHECK(frame(0, -41, 5, 160) == FileStatus::Frame);
    // The bottom may not pass the wordmark's row, 118 below the box's top.
    CHECK(frame(0, 118, 1, 1) == FileStatus::Frame);
    CHECK(frame(0, 114, 5, 5) == FileStatus::Frame);
    CHECK(frame(0, 100, 5, 19) == FileStatus::Frame);
    CHECK(frame(0, 100, 5, 18) == FileStatus::Ok);
    CHECK(frame(-32768, 0, 5, 5) == FileStatus::Frame);
    CHECK(frame(32767, 0, 160, 5) == FileStatus::Frame);
    CHECK(frame(0, 32767, 5, 160) == FileStatus::Frame);
    CHECK(frame(0, -32768, 5, 5) == FileStatus::Frame);
    // A size the record can hold but not a frame: 65535.
    CHECK(ParseWith([](Parts& p) { p.frames[3].width = 65535; }) == FileStatus::Frame);
    CHECK(ParseWith([](Parts& p) { p.frames[3].height = 65535; }) == FileStatus::Frame);
}

TEST_CASE("frame file: each mask has the place and size of its part", "[bootpicture][framefile]")
{
    const auto mask = [](size_t index, int x, int y, int w, int h) {
        return ParseWith([&](Parts& p) {
            p.masks[index] = {x, y, w, h, Bytes(static_cast<size_t>(w) * h, 7)};
        });
    };
    // The wordmark: at (0, 0), 32 high, 1 to 512 wide.
    CHECK(mask(0, 0, 0, 512, 32) == FileStatus::Ok);
    CHECK(mask(0, 0, 0, 1, 32) == FileStatus::Ok);
    CHECK(mask(0, 0, 0, 0, 32) == FileStatus::Mask);
    CHECK(mask(0, 0, 0, 513, 32) == FileStatus::Mask);
    CHECK(mask(0, 0, 0, 100, 31) == FileStatus::Mask);
    CHECK(mask(0, 0, 0, 100, 33) == FileStatus::Mask);
    CHECK(mask(0, 0, 0, 100, 64) == FileStatus::Mask);
    CHECK(mask(0, 0, 0, 100, 0) == FileStatus::Mask);
    CHECK(mask(0, 1, 0, 100, 32) == FileStatus::Mask);
    CHECK(mask(0, -1, 0, 100, 32) == FileStatus::Mask);
    CHECK(mask(0, 0, 1, 100, 32) == FileStatus::Mask);
    CHECK(mask(0, 0, -1, 100, 32) == FileStatus::Mask);
    CHECK(mask(0, 512, -512, 100, 32) == FileStatus::Mask);
    // The stage lines: at (0, 0), 16 high.
    for (size_t index = 1; index <= 4; ++index)
    {
        CAPTURE(index);
        CHECK(mask(index, 0, 0, 200, 16) == FileStatus::Ok);
        CHECK(mask(index, 0, 0, 512, 16) == FileStatus::Ok);
        CHECK(mask(index, 0, 0, 200, 32) == FileStatus::Mask);
        CHECK(mask(index, 0, 0, 200, 15) == FileStatus::Mask);
        CHECK(mask(index, 0, 0, 513, 16) == FileStatus::Mask);
        CHECK(mask(index, 0, 0, 0, 16) == FileStatus::Mask);
        CHECK(mask(index, 1, 0, 200, 16) == FileStatus::Mask);
        CHECK(mask(index, 0, 1, 200, 16) == FileStatus::Mask);
        CHECK(mask(index, 0, 0, 200, 64) == FileStatus::Mask);
    }
    // The track's ends: 2 x 3 at (0, 0).
    for (size_t index = 5; index <= 6; ++index)
    {
        CAPTURE(index);
        CHECK(mask(index, 0, 0, 2, 3) == FileStatus::Ok);
        CHECK(mask(index, 0, 0, 3, 3) == FileStatus::Mask);
        CHECK(mask(index, 0, 0, 2, 4) == FileStatus::Mask);
        CHECK(mask(index, 0, 0, 1, 3) == FileStatus::Mask);
        CHECK(mask(index, 1, 0, 2, 3) == FileStatus::Mask);
        CHECK(mask(index, 0, 1, 2, 3) == FileStatus::Mask);
    }
    // A shadow: exactly 22 x 5 at (1, 95).
    for (const size_t index : {size_t{7}, size_t{30}, size_t{54}})
    {
        CAPTURE(index);
        CHECK(mask(index, 1, 95, 22, 5) == FileStatus::Ok);
        CHECK(mask(index, 0, 95, 22, 5) == FileStatus::Mask);
        CHECK(mask(index, 1, 96, 22, 5) == FileStatus::Mask);
        CHECK(mask(index, 1, 95, 23, 5) == FileStatus::Mask);
        CHECK(mask(index, 1, 95, 21, 5) == FileStatus::Mask);
        CHECK(mask(index, 1, 95, 22, 6) == FileStatus::Mask);
        CHECK(mask(index, 1, 95, 22, 4) == FileStatus::Mask);
        CHECK(mask(index, 512, 512, 512, 64) == FileStatus::Mask);
        CHECK(mask(index, -512, 512, 22, 5) == FileStatus::Mask);
        CHECK(mask(index, 1, 95, 0, 5) == FileStatus::Mask);
    }
    CHECK(ParseWith([](Parts& p) { p.masks[0].width = 65535; }) == FileStatus::Mask);
    CHECK(ParseWith([](Parts& p) { p.masks[54].height = 65535; }) == FileStatus::Mask);
}

TEST_CASE("frame file: the column's offsets are the design's", "[bootpicture][framefile]")
{
    // docs/design/M38.md 1.1: feather 104, gap 14, wordmark 32, track 3, stage 16.
    CHECK(Picture::BoxSize == 104);
    CHECK(Picture::WordmarkTop == 118);
    CHECK(Picture::TrackTop == 164);
    CHECK(Picture::StageTop == 181);
    CHECK(Picture::WordmarkLine == 32);
    CHECK(Picture::StageLine == 16);
    CHECK(Picture::FrameBottom == Picture::WordmarkTop);
    // Every frame of the committed file ends above the wordmark, and every shadow too.
    FileView view;
    REQUIRE(Parse(Committed(), &view) == FileStatus::Ok);
    int32_t lowest = -1000;
    for (uint32_t index = 0; index < Picture::FrameCount; ++index)
    {
        const Picture::Frame frame = view.FrameAt(index);
        lowest = std::max(lowest, frame.y + static_cast<int32_t>(frame.height));
    }
    CHECK(lowest <= 118);
    CHECK(lowest >= 90);
}

TEST_CASE("frame file: a whole shaft paints the same whatever its vane is",
          "[bootpicture][framefile]")
{
    // A Mixed pair (vane, 255) is as good as a Shaft run: painting the vane and then the shaft
    // with MixPixel gives the shaft's colour exactly, over any background.
    for (const uint32_t background : {0x10151FU, 0x000000U, 0xFFFFFFU, 0x7F3C99U})
    {
        for (const uint32_t shaft : {0xF0A840U, 0x000001U, 0xFFFFFFU})
        {
            for (uint32_t vane = 0; vane < 256; ++vane)
            {
                const uint32_t under = Graphics::MixPixel(background, 0xF4EFE2U, vane);
                REQUIRE(Graphics::MixPixel(under, shaft, 255) == shaft);
            }
        }
    }
    // And Parse takes such a pair.
    CHECK(ParseWith([](Parts& p) {
              p.frames[4] = {0, 0, 2, 1, Bytes{0xC1, 0, 255, 255, 255}};
          }) == FileStatus::Ok);
}

TEST_CASE("frame file: the blocks tile the data exactly", "[bootpicture][framefile]")
{
    // A mask with fewer or more bytes than its size says moves every later block.
    CHECK(ParseWith([](Parts& p) { p.masks[10].data.pop_back(); }) == FileStatus::Layout);
    CHECK(ParseWith([](Parts& p) { p.masks[10].data.push_back(0); }) == FileStatus::Layout);
    CHECK(ParseWith([](Parts& p) { p.masks.back().data.pop_back(); }) == FileStatus::Offset);
    // Bytes after the last block.
    Bytes trailing = Join(Split(Committed()));
    trailing.push_back(0);
    Put32(trailing, 16, static_cast<uint32_t>(trailing.size()));
    Seal(trailing);
    CHECK(Parse(trailing) == FileStatus::Layout);
    // A gap, an overlap, and a block inside the header or the tables.
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 8, DataAt + 1); }) == FileStatus::Layout);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 8, DataAt - 1); }) == FileStatus::Layout);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 8, 0); }) == FileStatus::Layout);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 8, 60); }) == FileStatus::Layout);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 8, FramesAt); }) == FileStatus::Layout);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 16 + 8, Get32(b, FramesAt + 8)); }) ==
          FileStatus::Layout);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, MasksAt + 12 + 8, Get32(b, MasksAt + 8)); }) ==
          FileStatus::Layout);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, MasksAt + 8, Get32(b, FramesAt + 8)); }) ==
          FileStatus::Layout);
    // A length that does not end where its rows do.
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 12, Get32(b, FramesAt + 12) - 1); }) ==
          FileStatus::Rows);
    CHECK(ParseRaw([](Bytes& b) { Put32(b, FramesAt + 12, Get32(b, FramesAt + 12) + 1); }) ==
          FileStatus::Rows);
}

TEST_CASE("frame file: a block that leaves the file is an offset error, also past 32 bits",
          "[bootpicture][framefile]")
{
    const uint32_t first = static_cast<uint32_t>(DataAt);
    CHECK(ParseRaw([&](Bytes& b) {
              Put32(b, FramesAt + 5 * 16 + 8, 0xFFFFFFF8U);
              Put32(b, FramesAt + 5 * 16 + 12, 0x10);
          }) == FileStatus::Offset);
    CHECK(ParseRaw([&](Bytes& b) {
              Put32(b, FramesAt + 8, first);
              Put32(b, FramesAt + 12, 0xFFFFFFFFU);
          }) == FileStatus::Offset);
    CHECK(ParseRaw([&](Bytes& b) {
              Put32(b, FramesAt + 12, static_cast<uint32_t>(Committed().size()));
          }) == FileStatus::Offset);
    CHECK(ParseRaw([&](Bytes& b) { Put32(b, FramesAt + 8, 0xFFFFFFFFU); }) == FileStatus::Offset);
    CHECK(ParseRaw([&](Bytes& b) { Put32(b, MasksAt + 8, 0xFFFFFFFFU); }) == FileStatus::Offset);
    CHECK(ParseRaw([&](Bytes& b) { Put32(b, MasksAt + 30 * 12 + 8, 0xFFFFFFF0U); }) ==
          FileStatus::Offset);
    CHECK(ParseRaw([&](Bytes& b) {
              Put32(b, FramesAt + 105 * 16 + 8, static_cast<uint32_t>(b.size()) - 4);
              Put32(b, FramesAt + 105 * 16 + 12, 8);
          }) == FileStatus::Offset);
}

TEST_CASE("frame file: every row's runs fill the width exactly", "[bootpicture][framefile]")
{
    const auto rows = [](int width, int height, const Bytes& data) {
        return ParseWith([&](Parts& p) { p.frames[4] = {0, -160, width, height, data}; });
    };
    CHECK(rows(4, 1, {0x03}) == FileStatus::Ok);
    CHECK(rows(4, 1, {0x01, 0x01}) == FileStatus::Ok);
    CHECK(rows(2, 1, {0xC1, 1, 2, 3, 4}) == FileStatus::Ok);
    CHECK(rows(64, 1, {0x3F}) == FileStatus::Ok);
    CHECK(rows(65, 1, {0x3F, 0x00}) == FileStatus::Ok);
    // A run past the width.
    CHECK(rows(4, 1, {0x04}) == FileStatus::Rows);
    CHECK(rows(4, 1, {0x01, 0x02}) == FileStatus::Rows);
    CHECK(rows(3, 2, {0x05, 0x05}) == FileStatus::Rows);
    // A row that is short: it would take the next row's bytes, and the last has none.
    CHECK(rows(4, 1, {0x02}) == FileStatus::Rows);
    CHECK(rows(4, 2, {0x02, 0x03}) == FileStatus::Rows);
    // A mixed run without its pairs, or with some.
    CHECK(rows(2, 1, {0xC1, 1, 2, 3}) == FileStatus::Rows);
    CHECK(rows(2, 1, {0xC1}) == FileStatus::Rows);
    CHECK(rows(1, 1, {0xC0, 9}) == FileStatus::Rows);
    CHECK(rows(1, 1, {0xC0, 9, 9, 9}) == FileStatus::Rows);
    // A frame that ends early or late.
    CHECK(rows(4, 2, {0x03}) == FileStatus::Rows);
    CHECK(rows(4, 1, {0x03, 0x03}) == FileStatus::Rows);
    CHECK(rows(4, 1, {0x03, 0x00}) == FileStatus::Rows);
    CHECK(rows(4, 1, {}) == FileStatus::Rows);
    CHECK(rows(4, 160, SkipRows(4, 159)) == FileStatus::Rows);
    CHECK(rows(4, 159, SkipRows(4, 160)) == FileStatus::Rows);
    CHECK(rows(4, 160, SkipRows(4, 160)) == FileStatus::Ok);
}

TEST_CASE("frame file: a refused file leaves the view invalid", "[bootpicture][framefile]")
{
    FileView view;
    REQUIRE(Parse(Committed(), &view) == FileStatus::Ok);
    REQUIRE(view.Valid());
    Bytes damaged = Committed();
    damaged[0] = 0;
    CHECK(Parse(damaged, &view) == FileStatus::Magic);
    CHECK_FALSE(view.Valid());
    CHECK(view.FrameAt(0).data == nullptr);
    CHECK(view.FrameAt(0).width == 0);
    CHECK(view.MaskAt(0).data == nullptr);
    CHECK(view.SampleAt(0).shadow == Picture::NoShadow);
    Picture::Mask mask{};
    CHECK_FALSE(view.ShadowOf(0, &mask));
}

TEST_CASE("frame file: an index out of range gives nothing", "[bootpicture][framefile]")
{
    FileView view;
    REQUIRE(Parse(Committed(), &view) == FileStatus::Ok);
    CHECK(view.FrameAt(106).data == nullptr);
    CHECK(view.FrameAt(0xFFFFFFFF).data == nullptr);
    CHECK(view.MaskAt(55).data == nullptr);
    CHECK(view.MaskAt(0xFFFFFFFF).width == 0);
    CHECK(view.SampleAt(116).opacity == 0);
    Picture::Mask mask{};
    CHECK_FALSE(view.ShadowOf(116, &mask));
    CHECK_FALSE(view.ShadowOf(10, &mask));
    CHECK(view.ShadowOf(60, &mask));
    CHECK(mask.width == 22);
}

TEST_CASE("frame file: a RowReader keeps to its bytes and its width", "[bootpicture][framefile]")
{
    Run run;
    {
        const uint8_t data[] = {0x01, 0x82, 0xC1, 10, 20, 30, 40};
        RowReader reader(data, sizeof(data), 7);
        REQUIRE(reader.Next(&run));
        CHECK(run.kind == RunKind::Skip);
        CHECK(run.x == 0);
        CHECK(run.length == 2);
        CHECK(run.pairs == nullptr);
        REQUIRE(reader.Next(&run));
        CHECK(run.kind == RunKind::Shaft);
        CHECK(run.x == 2);
        CHECK(run.length == 3);
        REQUIRE(reader.Next(&run));
        CHECK(run.kind == RunKind::Mixed);
        CHECK(run.x == 5);
        CHECK(run.length == 2);
        CHECK(run.pairs == data + 3);
        CHECK(run.pairs[3] == 40);
        CHECK_FALSE(reader.Next(&run));
        CHECK(reader.Done());
        CHECK_FALSE(reader.Failed());
        CHECK(reader.Used() == sizeof(data));
    }
    {
        // The run is longer than what is left of the row.
        const uint8_t data[] = {0x05};
        RowReader reader(data, sizeof(data), 3);
        CHECK_FALSE(reader.Next(&run));
        CHECK(reader.Failed());
        CHECK_FALSE(reader.Done());
        CHECK_FALSE(reader.Next(&run));
    }
    {
        // The run's payload is longer than what is left of the bytes.
        const uint8_t data[] = {0xC1, 1, 2, 3};
        RowReader reader(data, sizeof(data), 2);
        CHECK_FALSE(reader.Next(&run));
        CHECK(reader.Failed());
    }
    {
        // No byte at all for an unfinished row.
        RowReader reader(nullptr, 0, 3);
        CHECK_FALSE(reader.Next(&run));
        CHECK(reader.Failed());
    }
    {
        // A row of width 0 is done before it starts, and reads nothing.
        RowReader reader(nullptr, 0, 0);
        CHECK_FALSE(reader.Next(&run));
        CHECK(reader.Done());
        CHECK(reader.Used() == 0);
    }
    {
        // Where the row ends the next row's bytes begin: the reader does not touch them.
        const uint8_t data[] = {0x01, 0x7F, 0x7F};
        RowReader reader(data, sizeof(data), 2);
        REQUIRE(reader.Next(&run));
        CHECK_FALSE(reader.Next(&run));
        CHECK(reader.Done());
        CHECK(reader.Used() == 1);
    }
}

namespace
{

uint32_t NextRandom(uint64_t& state)
{
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<uint32_t>(state >> 33);
}

} // namespace

TEST_CASE("frame file: a RowReader on random bytes stays in bounds", "[bootpicture][framefile]")
{
    uint64_t state = 12345;
    uint64_t finished = 0;
    for (int round = 0; round < 20000; ++round)
    {
        const size_t size = NextRandom(state) % 300;
        const uint32_t width = NextRandom(state) % 200;
        // Exactly `size` bytes on the heap, so a read past them is the sanitizer's.
        std::unique_ptr<uint8_t[]> data(new uint8_t[size + 1]);
        for (size_t i = 0; i < size; ++i)
        {
            // Half the bytes are small, so that runs are short and rows complete.
            const uint32_t value = NextRandom(state);
            data[i + 1] = static_cast<uint8_t>((value & 1) != 0 ? value >> 8 : (value >> 8) & 0x07);
        }
        RowReader reader(data.get() + 1, size, width);
        Run run;
        uint32_t next = 0;
        while (reader.Next(&run))
        {
            REQUIRE(run.x == next);
            REQUIRE(run.length >= 1);
            REQUIRE(run.length <= 64);
            REQUIRE(run.length <= width - next);
            REQUIRE((run.kind == RunKind::Mixed) == (run.pairs != nullptr));
            if (run.kind == RunKind::Mixed)
            {
                REQUIRE(run.pairs >= data.get() + 1);
                REQUIRE(run.pairs + 2 * run.length <= data.get() + 1 + size);
            }
            next += run.length;
            REQUIRE(reader.Used() <= size);
        }
        REQUIRE(reader.Failed() != reader.Done());
        REQUIRE(reader.Done() == (next == width));
        REQUIRE(reader.Used() <= size);
        finished += reader.Done() ? 1 : 0;
    }
    CHECK(finished > 1000);
}

namespace
{

void Flip(Bytes& bytes, uint64_t& state, bool tables_first)
{
    const uint32_t flips = 1 + NextRandom(state) % 4;
    for (uint32_t i = 0; i < flips; ++i)
    {
        const bool head = tables_first && (NextRandom(state) & 1) != 0;
        const size_t range = head ? DataAt : bytes.size();
        const size_t at = NextRandom(state) % range;
        const uint32_t how = NextRandom(state) % 3;
        if (how == 0)
        {
            bytes[at] ^= static_cast<uint8_t>(1U << (NextRandom(state) % 8));
        }
        else if (how == 1)
        {
            bytes[at] = static_cast<uint8_t>(NextRandom(state));
        }
        else
        {
            bytes[at] = (NextRandom(state) & 1) != 0 ? 0xFF : 0x00;
        }
    }
}

} // namespace

TEST_CASE("frame file: files with flipped bytes are refused", "[bootpicture][framefile]")
{
    uint64_t state = 987654321;
    for (int round = 0; round < 5000; ++round)
    {
        Bytes bytes = Committed();
        Flip(bytes, state, true);
        FileView view;
        const FileStatus status = Parse(bytes, &view);
        if (status == FileStatus::Ok)
        {
            // A flip that left the file as it was, or in the checksum's own bytes undone.
            REQUIRE(bytes == Committed());
        }
    }
}

TEST_CASE("frame file: files with a corrected checksum are refused or read safely",
          "[bootpicture][framefile]")
{
    uint64_t state = 424242;
    uint32_t accepted = 0;
    uint32_t refused = 0;
    for (int round = 0; round < 2000; ++round)
    {
        Bytes bytes = Committed();
        Flip(bytes, state, true);
        Seal(bytes);
        const Placed placed(bytes);
        FileView view;
        const FileStatus status = FileView::Parse(placed.Data(), placed.Size(), &view);
        if (status == FileStatus::Ok)
        {
            ++accepted;
            CHECK(ReadAll(view) != 0);
        }
        else
        {
            ++refused;
        }
    }
    // The flips in the data are mostly harmless and those in the tables mostly not.
    CHECK(accepted > 100);
    CHECK(refused > 100);
}

namespace
{

Bytes RandomRows(uint64_t& state, int width, int height)
{
    Bytes rows;
    for (int row = 0; row < height; ++row)
    {
        for (int left = width; left > 0;)
        {
            const uint32_t length = 1 + NextRandom(state) % static_cast<uint32_t>(std::min(left, 64));
            const uint32_t kind = NextRandom(state) % 8 == 0 ? 3 : NextRandom(state) % 3;
            rows.push_back(static_cast<uint8_t>((kind << 6) | (length - 1)));
            for (uint32_t i = 0; kind == 3 && i < 2 * length; ++i)
            {
                rows.push_back(static_cast<uint8_t>(NextRandom(state)));
            }
            left -= static_cast<int>(length);
        }
    }
    return rows;
}

} // namespace

TEST_CASE("frame file: tables rebuilt with random values are refused or read safely",
          "[bootpicture][framefile]")
{
    uint64_t state = 5150;
    const Parts base = Split(Committed());
    uint32_t accepted = 0;
    constexpr int Rounds = 800;
    for (int round = 0; round < Rounds; ++round)
    {
        Parts parts = base;
        FrameParts& frame = parts.frames[NextRandom(state) % FrameTotal];
        if (round % 2 == 0)
        {
            // A frame of any valid size and place, with rows of its own: the file is good.
            frame.width = 1 + static_cast<int>(NextRandom(state) % 160);
            frame.height = 1 + static_cast<int>(NextRandom(state) % 160);
            frame.x = -128 + static_cast<int>(NextRandom(state) % (320 - frame.width + 1));
            frame.y = -160 + static_cast<int>(NextRandom(state) % (278 - frame.height + 1));
            frame.rows = RandomRows(state, frame.width, frame.height);
            const size_t sample = NextRandom(state) % SampleTotal;
            parts.samples[sample * 4] = static_cast<uint8_t>(NextRandom(state) % FrameTotal);
            parts.samples[sample * 4 + 3] =
                (NextRandom(state) & 1) != 0 ? 255 : static_cast<uint8_t>(7 + NextRandom(state) % 48);
        }
        else
        {
            const auto sometimes = [&](int value, int limit) {
                return (NextRandom(state) & 1) != 0 ? value
                                                    : static_cast<int>(NextRandom(state) % limit);
            };
            frame.x = sometimes(frame.x, 400) - ((NextRandom(state) & 1) != 0 ? 0 : 200);
            frame.y = sometimes(frame.y, 400) - ((NextRandom(state) & 1) != 0 ? 0 : 200);
            frame.width = sometimes(frame.width, 200);
            frame.height = sometimes(frame.height, 200);
            if ((NextRandom(state) & 3) == 0)
            {
                frame.rows.resize(NextRandom(state) % (frame.rows.size() + 1));
            }
            parts.samples[(NextRandom(state) % SampleTotal) * 4 + NextRandom(state) % 4] =
                static_cast<uint8_t>(NextRandom(state));
        }
        const Bytes bytes = Join(parts);
        const Placed placed(bytes);
        FileView view;
        const FileStatus status = FileView::Parse(placed.Data(), placed.Size(), &view);
        if (status == FileStatus::Ok)
        {
            ++accepted;
            CHECK(ReadAll(view) != 0);
        }
        else if (round % 2 == 0)
        {
            // Only the file's size can refuse a good frame.
            CHECK(status == FileStatus::Size);
        }
    }
    // The good half is accepted, the damaged half almost never.
    CHECK(accepted >= Rounds / 2 - 100);
    CHECK(accepted < Rounds - 100);
}
