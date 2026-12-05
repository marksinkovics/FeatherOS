#include <catch2/catch_test_macros.hpp>

#include "user/boot_picture/frame_file.h"
#include "user/boot_picture/layout.h"
#include "user/boot_picture/painter.h"
#include "user/graphics/blend.h"
#include "user/graphics/canvas.h"
#include "user/graphics/mask.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace Picture = FeatherOS::BootPicture;
namespace Graphics = FeatherOS::Graphics;
using Picture::FileView;
using Picture::Stage;
using Picture::State;

namespace
{

// The prototype's colours, spelled out here and not taken from the library: `#boot{background:
// #10151f}`, `#boot .vane{fill:#f4efe2}`, `.rach{stroke:#f0a840}`, `#boot{color:#e9e4d8}` (the
// wordmark), `#bpbar{background:#2a3341}`, `#bpbar i{background:#f0a840}`, `#bstage{color:
// #9aa6b6}`, `.bshadow{background:#000}`.
constexpr uint32_t Background = 0x10151F;
constexpr uint32_t Vane = 0xF4EFE2;
constexpr uint32_t Shaft = 0xF0A840;
constexpr uint32_t Wordmark = 0xE9E4D8;
constexpr uint32_t Track = 0x2A3341;
constexpr uint32_t Bar = 0xF0A840;
constexpr uint32_t StageText = 0x9AA6B6;

// The column of 1.1 from the top of the feather box: 104, a gap of 14, 32, 14, 3, 14, 16.
constexpr int WordmarkAt = 118;
constexpr int TrackAt = 164;
constexpr int StageAt = 181;
constexpr int ColumnHigh = 197;

using Bytes = std::vector<uint8_t>;

const FileView& View()
{
    static const Bytes bytes = []
    {
        std::ifstream file(FEATHEROS_BOOT_FILE, std::ios::binary);
        REQUIRE(file.good());
        return Bytes(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }();
    static const FileView view = []
    {
        FileView parsed;
        REQUIRE(FileView::Parse(bytes.data(), bytes.size(), &parsed) == Picture::FileStatus::Ok);
        return parsed;
    }();
    return view;
}

int Floor2(int value)
{
    return value >= 0 ? value / 2 : -((1 - value) / 2);
}

struct Geometry
{
    int box_x;
    int top;
    int track;
};

Geometry GeometryOf(int width, int height)
{
    Geometry g{};
    g.box_x = Floor2(width - 104);
    g.top = Floor2(height - ColumnHigh);
    // `#bpbar{width:min(220px,70%)}` of the width less `#boot{padding:16px}`.
    g.track = std::clamp((width - 32) * 70 / 100, 0, 220);
    return g;
}

Graphics::Mask MaskOf(const Picture::Mask& stored)
{
    Graphics::Mask mask(static_cast<int32_t>(stored.width), static_cast<int32_t>(stored.height));
    REQUIRE(mask.Valid());
    for (uint32_t y = 0; y < stored.height; ++y)
    {
        for (uint32_t x = 0; x < stored.width; ++x)
        {
            mask.SetCoverage(static_cast<int32_t>(x), static_cast<int32_t>(y),
                             stored.data[y * stored.width + x]);
        }
    }
    return mask;
}

// A frame's runs decoded to two coverage planes, as the file's format says.
struct Planes
{
    Graphics::Mask vane;
    Graphics::Mask shaft;
};

Planes Decode(const Picture::Frame& frame)
{
    Planes planes{
        Graphics::Mask(static_cast<int32_t>(frame.width), static_cast<int32_t>(frame.height)),
        Graphics::Mask(static_cast<int32_t>(frame.width), static_cast<int32_t>(frame.height))};
    size_t position = 0;
    for (uint32_t row = 0; row < frame.height; ++row)
    {
        Picture::RowReader reader(frame.data + position, frame.length - position, frame.width);
        Picture::Run run;
        while (reader.Next(&run))
        {
            for (uint32_t i = 0; i < run.length; ++i)
            {
                const auto x = static_cast<int32_t>(run.x + i);
                const auto y = static_cast<int32_t>(row);
                if (run.kind == Picture::RunKind::Vane)
                {
                    planes.vane.SetCoverage(x, y, 255);
                }
                else if (run.kind == Picture::RunKind::Shaft)
                {
                    planes.shaft.SetCoverage(x, y, 255);
                }
                else if (run.kind == Picture::RunKind::Mixed)
                {
                    planes.vane.SetCoverage(x, y, run.pairs[2 * i]);
                    planes.shaft.SetCoverage(x, y, run.pairs[2 * i + 1]);
                }
            }
        }
        REQUIRE(reader.Done());
        position += reader.Used();
    }
    return planes;
}

// The picture built the other way: Canvas and the file's masks, one layer at a time in the order
// of the prototype's DOM. `.bdrop` (feather group, `bfade` opacity) comes before `.bshadow`, so
// the shadow is over the feather and is not under the group's opacity; the wordmark follows,
// `#bpbar`'s track and its bar (clipped by the track's rounded shape again), and `#bstage`.
Graphics::Surface Reference(const FileView& view, int width, int height, const State& state)
{
    const Geometry g = GeometryOf(width, height);
    Graphics::Surface surface(width, height);
    surface.Fill(Background);
    Graphics::Canvas canvas(surface);
    const uint32_t index = std::min(state.sample, Picture::LastSample);
    const Picture::Sample sample = view.SampleAt(index);
    if (sample.opacity != 0)
    {
        const Picture::Frame frame = view.FrameAt(sample.frame);
        const Planes planes = Decode(frame);
        Graphics::Surface group(static_cast<int32_t>(frame.width),
                                static_cast<int32_t>(frame.height));
        group.Fill(Background);
        Graphics::Canvas inner(group);
        inner.DrawMask(planes.vane, 0, 0, 0xFF000000U | Vane);
        inner.DrawMask(planes.shaft, 0, 0, 0xFF000000U | Shaft);
        canvas.DrawSurfaceFaded(group, g.box_x + frame.x, g.top + frame.y, sample.opacity);
    }
    Picture::Mask shadow{};
    if (view.ShadowOf(index, &shadow))
    {
        canvas.DrawMask(MaskOf(shadow), g.box_x + shadow.x, g.top + shadow.y, 0xFF000000U);
    }
    // `.b-wm{opacity:0;animation:fadeIn .4s 1.9s linear}`.
    const Picture::Mask wordmark = view.MaskAt(Picture::WordmarkMask);
    canvas.DrawMask(MaskOf(wordmark), Floor2(width - static_cast<int>(wordmark.width)),
                    g.top + WordmarkAt, (static_cast<uint32_t>(sample.wordmark) << 24) | Wordmark);
    if (g.track > 0)
    {
        const Picture::Mask left = view.MaskAt(Picture::LeftCapMask);
        const Picture::Mask right = view.MaskAt(Picture::RightCapMask);
        Graphics::Mask track(g.track, 3);
        Graphics::Mask fill(g.track, 3);
        const int bar = static_cast<int>(std::min<uint32_t>(state.bar, g.track));
        for (int y = 0; y < 3; ++y)
        {
            for (int x = 0; x < g.track; ++x)
            {
                uint8_t cover = 255;
                if (x < 2)
                {
                    cover = left.data[y * 2 + x];
                }
                else if (x >= g.track - 2)
                {
                    cover = right.data[y * 2 + (x - (g.track - 2))];
                }
                track.SetCoverage(x, y, cover);
                fill.SetCoverage(x, y, x < bar ? cover : 0);
            }
        }
        const int track_x = Floor2(width - g.track);
        canvas.DrawMask(track, track_x, g.top + TrackAt, 0xFF000000U | Track);
        canvas.DrawMask(fill, track_x, g.top + TrackAt, 0xFF000000U | Bar);
    }
    const Picture::Mask line = view.MaskAt(
        Picture::FirstStageMask + std::min<uint32_t>(static_cast<uint32_t>(state.stage), 3));
    canvas.DrawMask(MaskOf(line), Floor2(width - static_cast<int>(line.width)), g.top + StageAt,
                    0xFF000000U | StageText);
    return surface;
}

// Records what the painter does: every pixel written, every flush, and anything outside the
// screen or the parts of 1.4.
class Capture : public Picture::Target
{
public:
    Capture(Graphics::Surface& surface, const FileView& view)
        : m_surface(surface), m_view(view),
          m_geometry(GeometryOf(surface.Width(), surface.Height())),
          m_writes(static_cast<size_t>(surface.Width()) * surface.Height(), 0)
    {
    }

    void PutRow(int32_t x, int32_t y, const uint32_t* colors, uint32_t count) override
    {
        ++m_rows;
        if (count == 0 || count > Picture::Painter::RowCapacity)
        {
            ++m_bad_rows;
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            const int64_t px = static_cast<int64_t>(x) + i;
            if (px < 0 || px >= m_surface.Width() || y < 0 || y >= m_surface.Height())
            {
                ++m_outside_screen;
                continue;
            }
            uint8_t& writes = m_writes[static_cast<size_t>(y) * m_surface.Width() + px];
            ++writes;
            ++m_total;
            if (writes > 1)
            {
                ++m_twice;
            }
            if (!InParts(static_cast<int>(px), y))
            {
                ++m_outside_parts;
            }
            m_surface.Pixels()[static_cast<size_t>(y) * m_surface.Width() + px] = colors[i];
        }
    }

    void Flush(int32_t x, int32_t y, uint32_t width, uint32_t height) override
    {
        m_flushes.push_back({x, y, static_cast<int32_t>(width), static_cast<int32_t>(height)});
    }

    // The four parts of 1.4 on this screen, from the numbers of 1.1 and the file's text widths.
    bool InParts(int x, int y) const
    {
        const int ry = y - m_geometry.top;
        if (x >= m_geometry.box_x - 128 && x < m_geometry.box_x + 192 && ry >= -160 &&
            ry < WordmarkAt)
        {
            return true;
        }
        if (ry >= WordmarkAt && ry < WordmarkAt + 32)
        {
            return InText(Picture::WordmarkMask, x);
        }
        if (ry >= TrackAt && ry < TrackAt + 3)
        {
            const int track_x = Floor2(m_surface.Width() - m_geometry.track);
            return x >= track_x && x < track_x + m_geometry.track;
        }
        if (ry >= StageAt && ry < StageAt + 16)
        {
            for (uint32_t i = 0; i < 4; ++i)
            {
                if (InText(Picture::FirstStageMask + i, x))
                {
                    return true;
                }
            }
        }
        return false;
    }

    // Every written pixel is inside a flushed rectangle. The flushes are the parts', which never
    // overlap, so the pixels written inside them add up to all that were written.
    bool Covered() const
    {
        uint64_t inside = 0;
        for (const Picture::Rect& r : m_flushes)
        {
            for (int y = std::max(r.y, 0); y < std::min(r.y + r.height, m_surface.Height()); ++y)
            {
                for (int x = std::max(r.x, 0); x < std::min(r.x + r.width, m_surface.Width()); ++x)
                {
                    inside += m_writes[static_cast<size_t>(y) * m_surface.Width() + x] != 0 ? 1 : 0;
                }
            }
        }
        return inside == m_total;
    }

    bool FlushesInScreen() const
    {
        for (const Picture::Rect& r : m_flushes)
        {
            if (r.x < 0 || r.y < 0 || r.width < 1 || r.height < 1 ||
                r.x + r.width > m_surface.Width() || r.y + r.height > m_surface.Height())
            {
                return false;
            }
        }
        return true;
    }

    uint32_t Rows() const
    {
        return m_rows;
    }
    uint32_t BadRows() const
    {
        return m_bad_rows;
    }
    uint32_t OutsideScreen() const
    {
        return m_outside_screen;
    }
    uint32_t OutsideParts() const
    {
        return m_outside_parts;
    }
    uint32_t Twice() const
    {
        return m_twice;
    }
    size_t Flushes() const
    {
        return m_flushes.size();
    }

private:
    bool InText(uint32_t mask_index, int x) const
    {
        const Picture::Mask mask = m_view.MaskAt(mask_index);
        const int left = Floor2(m_surface.Width() - static_cast<int>(mask.width));
        return x >= left && x < left + static_cast<int>(mask.width);
    }

    Graphics::Surface& m_surface;
    const FileView& m_view;
    Geometry m_geometry;
    std::vector<uint8_t> m_writes;
    std::vector<Picture::Rect> m_flushes;
    uint32_t m_rows = 0;
    uint32_t m_bad_rows = 0;
    uint32_t m_outside_screen = 0;
    uint32_t m_outside_parts = 0;
    uint32_t m_twice = 0;
    uint64_t m_total = 0;
};

Graphics::Surface Blank(int width, int height)
{
    Graphics::Surface surface(width, height);
    surface.Fill(Background);
    return surface;
}

// The painter's picture of one state on the background.
Graphics::Surface PaintedAll(int width, int height, const State& state)
{
    Graphics::Surface surface = Blank(width, height);
    Capture capture(surface, View());
    Picture::Painter painter(View(), static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    painter.PaintAll(state, capture);
    CHECK(capture.OutsideScreen() == 0);
    CHECK(capture.OutsideParts() == 0);
    CHECK(capture.Twice() == 0);
    CHECK(capture.BadRows() == 0);
    CHECK(capture.FlushesInScreen());
    CHECK(capture.Covered());
    return surface;
}

bool Same(const Graphics::Surface& a, const Graphics::Surface& b, int* where = nullptr)
{
    if (a.Width() != b.Width() || a.Height() != b.Height())
    {
        return false;
    }
    const size_t count = static_cast<size_t>(a.Width()) * static_cast<size_t>(a.Height());
    if (std::memcmp(a.Pixels(), b.Pixels(), count * sizeof(uint32_t)) == 0)
    {
        return true;
    }
    for (size_t index = 0; index < count; ++index)
    {
        if (a.Pixels()[index] != b.Pixels()[index])
        {
            if (where != nullptr)
            {
                *where = static_cast<int>(index);
            }
            break;
        }
    }
    return false;
}

struct Case
{
    uint32_t sample;
    uint32_t bar;
    Stage stage;
};

// Design T3 and T7's samples, with the bar and stage the prototype's timeline has at each:
// stages begin at 0, 650, 1400 and 2200 ms (samples 0, 33, 70, 110) and the bar takes 260 ms to
// reach 12, 38, 64 and 88% of 220 px (26, 84, 141, 194).
constexpr Case Cases[] = {
    {0, 0, Stage::Processors},   {8, 26, Stage::Processors},  {17, 26, Stage::Processors},
    {28, 26, Stage::Processors}, {45, 84, Stage::Disk},       {52, 84, Stage::Disk},
    {57, 84, Stage::Disk},       {58, 84, Stage::Disk},       {75, 141, Stage::Services},
    {95, 141, Stage::Services},  {104, 141, Stage::Services}, {110, 194, Stage::Desktop},
    {115, 220, Stage::Desktop},
};

struct Screen
{
    int width;
    int height;
};

} // namespace

TEST_CASE("boot picture: the library's colours are the prototype's", "[bootpicture][painter]")
{
    CHECK(Picture::BackgroundColor == Background);
    CHECK(Picture::VaneColor == Vane);
    CHECK(Picture::ShaftColor == Shaft);
    CHECK(Picture::WordmarkColor == Wordmark);
    CHECK(Picture::TrackColor == Track);
    CHECK(Picture::BarColor == Bar);
    CHECK(Picture::StageColor == StageText);
    CHECK(Picture::ShadowColor == 0x000000);
}

TEST_CASE("boot picture: the layout is the column of 1.1 on whole pixels", "[bootpicture][layout]")
{
    // top = (H - 197) / 2 floored, x = (W - 104) / 2 floored.
    Picture::Layout layout = Picture::MakeLayout(1024, 768);
    CHECK(layout.x == 460);
    CHECK(layout.top == 285);
    CHECK(layout.track_width == 220);
    CHECK(layout.log_top == 285 + 197 + 16);
    // room = 768 - 44 - 498 = 226 px under the 44% limit (337 px): 14 rows of 16.
    CHECK(layout.log_rows == 14);

    // Design 4: "320x320: the track is 201 px, no log rectangle".
    layout = Picture::MakeLayout(320, 320);
    CHECK(layout.x == 108);
    CHECK(layout.top == 61);
    CHECK(layout.track_width == 201);
    CHECK(layout.log_rows == 0);

    layout = Picture::MakeLayout(1920, 1080);
    CHECK(layout.x == 908);
    CHECK(layout.top == 441);
    CHECK(layout.track_width == 220);
    // 44% of 1080 is 475 px: 29 rows; the room is 1080 - 44 - 654 = 382 px: 23 rows.
    CHECK(layout.log_rows == 23);

    // 3840x2160 and 1366x768 are centred at 1x.
    CHECK(Picture::MakeLayout(3840, 2160).x == 1868);
    CHECK(Picture::MakeLayout(1366, 768).x == 631);

    // Floor and not truncation, for a screen smaller than the box (the fall is clipped).
    layout = Picture::MakeLayout(1, 1);
    CHECK(layout.x == -52);
    CHECK(layout.top == -98);
    CHECK(layout.track_width == 0);
    CHECK(layout.log_rows == 0);
    CHECK(Picture::MakeLayout(103, 2).x == -1);
    CHECK(Picture::MakeLayout(2, 2).top == -98);
    CHECK(Picture::MakeLayout(0, 0).track_width == 0);

    // 70% of what is left of the width after the padding, at most 220.
    CHECK(Picture::MakeLayout(32, 400).track_width == 0);
    CHECK(Picture::MakeLayout(33, 400).track_width == 0);
    CHECK(Picture::MakeLayout(34, 400).track_width == 1);
    CHECK(Picture::MakeLayout(346, 400).track_width == 219);
    CHECK(Picture::MakeLayout(347, 400).track_width == 220);
    CHECK(Picture::MakeLayout(0xFFFFFFFFU, 0xFFFFFFFFU).track_width == 220);

    const Picture::State final = Picture::FinalState(Picture::MakeLayout(1024, 768));
    CHECK(final.sample == 115);
    CHECK(final.bar == 220);
    CHECK(final.stage == Stage::Desktop);
    CHECK(Picture::FinalState(Picture::MakeLayout(320, 320)).bar == 201);
}

TEST_CASE("boot picture: PaintAll equals a reference made with Canvas and the masks",
          "[bootpicture][painter]")
{
    for (const Screen screen :
         {Screen{320, 320}, Screen{1024, 768}, Screen{1366, 768}, Screen{1920, 1080}})
    {
        for (const Case& c : Cases)
        {
            const Geometry g = GeometryOf(screen.width, screen.height);
            const State state{c.sample, std::min<uint32_t>(c.bar, g.track), c.stage};
            const Graphics::Surface got = PaintedAll(screen.width, screen.height, state);
            const Graphics::Surface want = Reference(View(), screen.width, screen.height, state);
            int where = -1;
            INFO(screen.width << "x" << screen.height << " sample " << c.sample << " first "
                              << where);
            CHECK(Same(got, want, &where));
        }
    }
}

TEST_CASE("boot picture: pinned checksums of 13 states at 1024x768", "[bootpicture][painter]")
{
    // From the committed boot.ffbp: a changed picture changes these, and a look at it comes first.
    constexpr uint32_t Pins[13] = {0x09894A85, 0xD70F7149, 0xF5B648CB, 0xBBAF3466, 0xB441388D,
                                   0x15E3D6D6, 0x7A4383AA, 0x1FFF99CC, 0x10BC0599, 0x8F08D214,
                                   0x46A9D5E1, 0xD4365B1C, 0x94975EDD};
    uint32_t index = 0;
    for (const Case& c : Cases)
    {
        const Graphics::Surface got = PaintedAll(1024, 768, State{c.sample, c.bar, c.stage});
        INFO("sample " << c.sample);
        CHECK(got.Checksum() == Pins[index]);
        ++index;
    }
}

TEST_CASE("boot picture: the shadow is painted over the feather, and not faded with it",
          "[bootpicture][painter]")
{
    // `.bshadow` comes after `.bdrop` in `.bfall`, so it is over the feather; it is a sibling of
    // `.bdrop`, so `bfade`'s opacity is not on it (the shadow only exists from sample 58, when
    // the feather is already whole).
    const FileView& view = View();
    constexpr uint32_t Rest = Picture::LastSample;
    const Picture::Sample sample = view.SampleAt(Rest);
    REQUIRE(sample.opacity == 255);
    Picture::Mask shadow{};
    REQUIRE(view.ShadowOf(Rest, &shadow));
    const Picture::Frame frame = view.FrameAt(sample.frame);
    const Planes planes = Decode(frame);
    const Geometry g = GeometryOf(1024, 768);
    const Graphics::Surface got = PaintedAll(1024, 768, State{Rest, 220, Stage::Desktop});

    uint32_t overlapped = 0;
    for (uint32_t sy = 0; sy < shadow.height; ++sy)
    {
        for (uint32_t sx = 0; sx < shadow.width; ++sx)
        {
            const int x = g.box_x + shadow.x + static_cast<int>(sx);
            const int y = g.top + shadow.y + static_cast<int>(sy);
            const int fx = x - (g.box_x + frame.x);
            const int fy = y - (g.top + frame.y);
            const uint32_t cover = shadow.data[sy * shadow.width + sx];
            if (cover == 0 || fx < 0 || fy < 0 || fx >= static_cast<int>(frame.width) ||
                fy >= static_cast<int>(frame.height))
            {
                continue;
            }
            const uint32_t vane = planes.vane.CoverageAt(fx, fy);
            const uint32_t shaft = planes.shaft.CoverageAt(fx, fy);
            if (vane == 0 && shaft == 0)
            {
                continue;
            }
            ++overlapped;
            uint32_t feather = Background;
            feather = vane != 0 ? Graphics::MixPixel(feather, Vane, vane) : feather;
            feather = shaft != 0 ? Graphics::MixPixel(feather, Shaft, shaft) : feather;
            CHECK(got.PixelAt(x, y) == Graphics::MixPixel(feather, 0x000000, cover));
            // Under the feather the pixel would be the feather's own colour.
            CHECK(got.PixelAt(x, y) != feather);
        }
    }
    CHECK(overlapped > 0);
}

TEST_CASE("boot picture: the feather fades in as one group over the background",
          "[bootpicture][painter]")
{
    const FileView& view = View();
    uint32_t partial = 0;
    for (uint32_t sample = 0; sample < Picture::LastSample; ++sample)
    {
        const uint32_t opacity = view.SampleAt(sample).opacity;
        partial += opacity > 0 && opacity < 255 ? 1 : 0;
        if (opacity == 0)
        {
            // Nothing of the feather is drawn at opacity 0, not even its frame's rectangle.
            Graphics::Surface surface = Blank(1024, 768);
            Capture capture(surface, view);
            Picture::Painter painter(view, 1024, 768);
            painter.PaintAll(State{sample, 0, Stage::Processors}, capture);
            const Graphics::Surface want =
                Reference(view, 1024, 768, State{sample, 0, Stage::Processors});
            CHECK(Same(surface, want));
        }
    }
    CHECK(partial > 0);
    for (uint32_t sample = 0; sample < Picture::LastSample; ++sample)
    {
        const uint32_t opacity = view.SampleAt(sample).opacity;
        if (opacity > 0 && opacity < 255)
        {
            const State state{sample, 0, Stage::Processors};
            CHECK(Same(PaintedAll(1024, 768, state), Reference(view, 1024, 768, state)));
        }
    }
}

TEST_CASE("boot picture: the wordmark appears from sample 95 and is whole at 115",
          "[bootpicture][painter]")
{
    // `.b-wm{animation:fadeIn .4s 1.9s linear}`: 1900 ms is sample 95.
    const FileView& view = View();
    for (uint32_t sample = 0; sample <= 95; ++sample)
    {
        CHECK(view.SampleAt(sample).wordmark == 0);
    }
    CHECK(view.SampleAt(96).wordmark > 0);
    CHECK(view.SampleAt(Picture::LastSample).wordmark == 255);
    for (uint32_t sample = 1; sample <= Picture::LastSample; ++sample)
    {
        CHECK(view.SampleAt(sample).wordmark >= view.SampleAt(sample - 1).wordmark);
    }
    // A sample with the wordmark under way matches the reference.
    const State state{100, 100, Stage::Services};
    CHECK(Same(PaintedAll(1024, 768, state), Reference(view, 1024, 768, state)));
}

TEST_CASE("boot picture: the bar is mixed over the track with the track's ends",
          "[bootpicture][painter]")
{
    const Geometry g = GeometryOf(1024, 768);
    const int track_x = Floor2(1024 - g.track);
    for (const uint32_t bar : {0U, 1U, 2U, 3U, 26U, 219U, 220U, 500U})
    {
        const State state{115, bar, Stage::Desktop};
        const Graphics::Surface got = PaintedAll(1024, 768, state);
        CHECK(Same(got, Reference(View(), 1024, 768, state)));
        const uint32_t drawn = std::min<uint32_t>(bar, 220);
        // The middle row, away from the ends: a flat track colour, then the bar's.
        const int y = g.top + TrackAt + 1;
        for (uint32_t x = 2; x < 218; ++x)
        {
            CHECK(got.PixelAt(track_x + static_cast<int>(x), y) == (x < drawn ? Bar : Track));
        }
        // The rounded ends leave the corner pixels dark.
        CHECK(got.PixelAt(track_x, g.top + TrackAt) != Track);
        CHECK(got.PixelAt(track_x, g.top + TrackAt) != Bar);
    }
}

TEST_CASE("boot picture: screens the picture does not fit are clipped, never wrapped",
          "[bootpicture][painter]")
{
    // Heights below 439 clip the fall at the top (`overflow:hidden`), widths below the text
    // masks clip the lines on both sides, and a box wider than the screen clips the feather.
    for (const Screen screen :
         {Screen{320, 320}, Screen{100, 100}, Screen{103, 300}, Screen{600, 197}, Screen{600, 150},
          Screen{64, 768}, Screen{1, 768}, Screen{768, 1}, Screen{1, 1}, Screen{33, 33},
          Screen{38, 438}, Screen{160, 120}, Screen{1024, 438}, Screen{50, 50}})
    {
        for (uint32_t sample = 0; sample <= Picture::LastSample; sample += 5)
        {
            for (uint32_t stage = 0; stage < 4; ++stage)
            {
                const State state{sample, sample + stage * 40, static_cast<Stage>(stage)};
                const Graphics::Surface got = PaintedAll(screen.width, screen.height, state);
                INFO(screen.width << "x" << screen.height << " sample " << sample);
                CHECK(Same(got, Reference(View(), screen.width, screen.height, state)));
            }
        }
    }
}

TEST_CASE("boot picture: a state out of range is clamped", "[bootpicture][painter]")
{
    const Graphics::Surface want = PaintedAll(1024, 768, State{115, 220, Stage::Desktop});
    CHECK(Same(PaintedAll(1024, 768, State{1000, 5000, static_cast<Stage>(9)}), want));
    CHECK(Same(PaintedAll(1024, 768, State{0xFFFFFFFFU, 0xFFFFFFFFU, static_cast<Stage>(255)}),
               want));
}

TEST_CASE("boot picture: a screen with no pixels or no valid file paints nothing",
          "[bootpicture][painter]")
{
    for (const Screen screen : {Screen{0, 0}, Screen{0, 100}, Screen{100, 0}})
    {
        Graphics::Surface surface = Blank(1, 1);
        Capture capture(surface, View());
        Picture::Painter painter(View(), static_cast<uint32_t>(screen.width),
                                 static_cast<uint32_t>(screen.height));
        painter.PaintAll(State{115, 220, Stage::Desktop}, capture);
        painter.PaintChange(State{0, 0, Stage::Processors}, State{115, 220, Stage::Desktop},
                            capture);
        CHECK(capture.Rows() == 0);
        CHECK(capture.Flushes() == 0);
    }
    // No file, and a file that Parse refused, give a view that is not valid.
    const Bytes junk(Picture::HeaderSize + 40, 7);
    FileView refused;
    REQUIRE(FileView::Parse(junk.data(), junk.size(), &refused) != Picture::FileStatus::Ok);
    for (const FileView& view : {FileView(), refused})
    {
        Graphics::Surface surface = Blank(1024, 768);
        Capture capture(surface, view);
        Picture::Painter painter(view, 1024, 768);
        painter.PaintAll(State{115, 220, Stage::Desktop}, capture);
        painter.PaintChange(State{0, 0, Stage::Processors}, State{115, 220, Stage::Desktop},
                            capture);
        CHECK(capture.Rows() == 0);
        CHECK(capture.Flushes() == 0);
    }
}

TEST_CASE("boot picture: PaintChange of an unchanged picture writes nothing",
          "[bootpicture][painter]")
{
    // Two samples with the same frame, opacity, shadow and wordmark, and a bar and stage that
    // are the same, even if the sample or the bar beyond the track differs.
    Graphics::Surface surface = Blank(1024, 768);
    Picture::Painter painter(View(), 1024, 768);
    {
        Capture capture(surface, View());
        painter.PaintAll(State{115, 220, Stage::Desktop}, capture);
    }
    Capture again(surface, View());
    painter.PaintChange(State{115, 220, Stage::Desktop}, State{115, 220, Stage::Desktop}, again);
    painter.PaintChange(State{115, 220, Stage::Desktop}, State{115, 900, Stage::Desktop}, again);
    CHECK(again.Rows() == 0);
    CHECK(again.Flushes() == 0);
}

TEST_CASE("boot picture: the old frame's box is repainted, forwards and backwards",
          "[bootpicture][painter]")
{
    struct Jump
    {
        uint32_t from;
        uint32_t to;
    };
    for (const Jump jump :
         {Jump{40, 41}, Jump{41, 40}, Jump{10, 60}, Jump{60, 10}, Jump{115, 0}, Jump{0, 115},
          Jump{57, 58}, Jump{58, 57}, Jump{104, 105}, Jump{105, 106}, Jump{20, 20}})
    {
        const State a{jump.from, 26, Stage::Processors};
        const State b{jump.to, 84, Stage::Disk};
        Graphics::Surface surface = Blank(1024, 768);
        Picture::Painter painter(View(), 1024, 768);
        {
            Capture capture(surface, View());
            painter.PaintAll(a, capture);
        }
        Capture capture(surface, View());
        painter.PaintChange(a, b, capture);
        INFO(jump.from << " to " << jump.to);
        CHECK(capture.Twice() == 0);
        CHECK(capture.OutsideParts() == 0);
        CHECK(capture.OutsideScreen() == 0);
        CHECK(capture.Covered());
        CHECK(Same(surface, PaintedAll(1024, 768, b)));
    }
}

namespace
{

class Random
{
public:
    explicit Random(uint64_t seed) : m_state(seed) {}
    uint32_t Next(uint32_t limit)
    {
        m_state = m_state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<uint32_t>((m_state >> 33) % limit);
    }

private:
    uint64_t m_state;
};

State RandomState(Random& random, uint32_t track)
{
    // Mostly the animation's own range, sometimes past it, and bars past the track.
    return State{random.Next(8) == 0 ? random.Next(300) : random.Next(Picture::LastSample + 1),
                 random.Next(5) == 0 ? random.Next(track + 40) : random.Next(track + 1),
                 static_cast<Stage>(random.Next(4))};
}

} // namespace

TEST_CASE("boot picture: PaintChange equals PaintAll for any order of states",
          "[bootpicture][painter][property]")
{
    // 2000 steps in sequences of 8 states over several screens, jumps backwards and forwards
    // included: after every step the screen is PaintAll of that state on the background, no pixel
    // was written twice, and nothing outside the four parts or the screen.
    struct Run
    {
        Screen screen;
        uint32_t sequences;
    };
    Random random(0xFEA7E205ULL);
    uint32_t steps = 0;
    for (const Run run : {Run{{320, 320}, 70}, Run{{640, 200}, 40}, Run{{100, 100}, 60},
                          Run{{35, 300}, 40}, Run{{160, 120}, 40}, Run{{1, 1}, 5}, Run{{1, 768}, 5},
                          Run{{400, 439}, 30}, Run{{1024, 768}, 8}, Run{{1920, 1080}, 2}})
    {
        const Geometry g = GeometryOf(run.screen.width, run.screen.height);
        for (uint32_t sequence = 0; sequence < run.sequences; ++sequence)
        {
            Graphics::Surface surface = Blank(run.screen.width, run.screen.height);
            Picture::Painter painter(View(), static_cast<uint32_t>(run.screen.width),
                                     static_cast<uint32_t>(run.screen.height));
            State shown = RandomState(random, static_cast<uint32_t>(g.track));
            {
                Capture capture(surface, View());
                painter.PaintAll(shown, capture);
            }
            for (uint32_t step = 0; step < 7; ++step)
            {
                const State next = RandomState(random, static_cast<uint32_t>(g.track));
                Capture capture(surface, View());
                painter.PaintChange(shown, next, capture);
                REQUIRE(capture.Twice() == 0);
                REQUIRE(capture.OutsideScreen() == 0);
                REQUIRE(capture.OutsideParts() == 0);
                REQUIRE(capture.BadRows() == 0);
                REQUIRE(capture.FlushesInScreen());
                REQUIRE(capture.Covered());
                int where = -1;
                const bool same =
                    Same(surface, PaintedAll(run.screen.width, run.screen.height, next), &where);
                INFO(run.screen.width << "x" << run.screen.height << " " << shown.sample << ","
                                      << shown.bar << " -> " << next.sample << "," << next.bar
                                      << " at " << where);
                REQUIRE(same);
                shown = next;
                ++steps;
            }
        }
    }
    CHECK(steps >= 2000);
}
