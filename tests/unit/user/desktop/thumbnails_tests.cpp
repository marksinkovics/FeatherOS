#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/thumbnails.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/geometry.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <set>
#include <vector>

namespace Desktop = FeatherOS::Desktop;
namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wm = FeatherOS::Desktop::Wm;
using Desktop::FrameLook;
using Desktop::Layer;
using Desktop::LayoutThumbnail;
using Desktop::NodeId;
using Desktop::Scene;
using Desktop::SurfaceId;
using Desktop::ThumbnailLayout;
using Desktop::ThumbnailSpec;
using Desktop::Thumbnails;
using Graphics::Canvas;
using Graphics::PixelFormat;
using Graphics::Rectangle;
using Graphics::Surface;

namespace
{

void Setup()
{
    static bool done = false;
    if (!done)
    {
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        UITest::UseSystemFonts();
        done = true;
    }
}

std::vector<uint32_t> PixelsOf(const Surface& surface)
{
    return std::vector<uint32_t>(surface.Pixels(),
                                 surface.Pixels() + static_cast<size_t>(surface.Width()) *
                                                        static_cast<size_t>(surface.Height()));
}

Surface Noise(std::mt19937& random, int32_t width, int32_t height,
              PixelFormat format = PixelFormat::Xrgb)
{
    Surface surface(width, height, format);
    for (int32_t i = 0; i < width * height; ++i)
    {
        const auto pixel = static_cast<uint32_t>(random());
        if (format == PixelFormat::Xrgb)
        {
            surface.Pixels()[i] = pixel & 0xFFFFFF;
            continue;
        }
        const uint32_t alpha = 128 + (pixel >> 25);
        surface.Pixels()[i] = (alpha << 24) | ((((pixel >> 16) & 0xFF) * alpha / 255) << 16) |
                              ((((pixel >> 8) & 0xFF) * alpha / 255) << 8) |
                              ((pixel & 0xFF) * alpha / 255);
    }
    return surface;
}

FrameLook LookOf(int32_t width, int32_t height, UI::ThemeId theme = UI::ThemeId::Dusk)
{
    FrameLook look;
    look.theme = UI::BaseTheme(theme);
    look.style = Desktop::StyleOf(look.theme, Wm::ButtonLayout::Left);
    look.frame = {width, height};
    look.title = "System Settings";
    look.glyph = Desktop::GlyphForApp("settings");
    return look;
}

// A window as the desk keeps one: a content node over a buffer, shown through the content area.
struct Fixture
{
    Scene scene;
    std::unique_ptr<Surface> buffer;
    NodeId content = 0;
    SurfaceId window = 7;

    Fixture()
    {
        Setup();
        scene.SetOutput(1200, 900);
        content = scene.Add(Layer::Normal);
    }

    void SetBuffer(Surface surface)
    {
        buffer = std::make_unique<Surface>(std::move(surface));
        scene.SetSource(content, buffer.get());
    }

    Wm::Size BufferSize() const
    {
        return buffer != nullptr ? Wm::Size{buffer->Width(), buffer->Height()} : Wm::Size{0, 0};
    }

    void Touch(Thumbnails* thumbs) const
    {
        thumbs->Touch(window, BufferSize());
    }

    ThumbnailSpec Spec(int32_t width, int32_t height, Wm::Size box, SurfaceId id = 0) const
    {
        ThumbnailSpec spec;
        spec.window = id != 0 ? id : window;
        spec.content = content;
        spec.look = LookOf(width, height);
        spec.look.buffer = BufferSize();
        spec.box = box;
        return spec;
    }

    void Place(const ThumbnailSpec& spec)
    {
        const Wm::Rectangle area = Wm::ContentRect(spec.look.frame, spec.look.style);
        scene.SetSourceOffset(content, 0, 0, area.width, area.height);
    }
};

// The picture one pass draws, from the pieces' own definitions and nothing of Thumbnails.
Surface ReferenceOf(const ThumbnailSpec& spec, const Surface& buffer)
{
    const ThumbnailLayout layout = LayoutThumbnail(spec.look.frame, spec.box, spec.look.style);
    Surface work(layout.size.width, layout.size.height);
    work.Fill(spec.look.theme.surface & Graphics::ColorMask);
    if (layout.strip_rows > 0)
    {
        Surface strip(spec.look.frame.width, layout.strip_rows);
        strip.Fill(spec.look.theme.desk & Graphics::ColorMask);
        FrameLook look = spec.look;
        look.focused = false;
        Canvas canvas(strip);
        Desktop::FramePainter(look).Paint(canvas);
        Canvas(work).DrawSurfaceScaled(strip, layout.strip);
    }
    const Wm::Rectangle area = Wm::ContentRect(spec.look.frame, spec.look.style);
    Canvas(work).DrawSurfaceScaledFrom(buffer, {0, 0, area.width, area.height}, layout.content);
    return work;
}

// Advances frame by frame until nothing is owed; the frames it took.
int Finish(Thumbnails* thumbs, const Scene& scene, int64_t* now, int64_t budget)
{
    int frames = 0;
    while (thumbs->Pending() && frames < 100000)
    {
        thumbs->Advance(scene, *now, budget);
        *now += 20;
        ++frames;
    }
    return frames;
}

} // namespace

TEST_CASE("thumbnails.layout: the frame is scaled by the smaller ratio and never enlarged",
          "[thumbnails]")
{
    Setup();
    const Wm::FrameStyle style = Desktop::StyleOf(UI::BaseTheme(UI::ThemeId::Dusk),
                                                  Wm::ButtonLayout::Left);
    struct Case
    {
        Wm::Size frame;
        Wm::Size box;
        Wm::Size expected;
    };
    const Case cases[] = {
        {{640, 480}, {180, 112}, {149, 112}},   // the box's height decides
        {{100, 50}, {180, 112}, {100, 50}},     // smaller than the box: as it is
        {{1000, 100}, {180, 112}, {180, 18}},   // the box's width decides
        {{4, 6}, {3, 100}, {3, 5}},             // 4.5 rounds up
        {{1920, 1080}, {180, 112}, {180, 101}}, // 101.25
        {{180, 112}, {180, 112}, {180, 112}},
        {{5000, 1}, {180, 112}, {180, 1}},      // never below one pixel
        {{0, 10}, {180, 112}, {0, 0}},
        {{10, 10}, {0, 5}, {0, 0}},
    };
    for (const Case& test : cases)
    {
        const ThumbnailLayout layout = LayoutThumbnail(test.frame, test.box, style);
        CHECK(layout.size == test.expected);
    }

    std::mt19937 random(201);
    for (int round = 0; round < 5000; ++round)
    {
        const Wm::Size frame{1 + static_cast<int32_t>(random() % 3000),
                             1 + static_cast<int32_t>(random() % 2000)};
        const Wm::Size box{1 + static_cast<int32_t>(random() % 500),
                           1 + static_cast<int32_t>(random() % 500)};
        const ThumbnailLayout layout = LayoutThumbnail(frame, box, style);
        REQUIRE(layout.size.width >= 1);
        REQUIRE(layout.size.height >= 1);
        REQUIRE(layout.size.width <= std::max(box.width, 1));
        REQUIRE(layout.size.height <= box.height);
        REQUIRE(layout.size.width <= frame.width);
        REQUIRE(layout.size.height <= frame.height);
        // The pieces tile: the strip is on top, the content under it, nothing past the picture.
        REQUIRE(layout.strip.y == 0);
        REQUIRE(layout.strip.width == layout.size.width);
        const Wm::Rectangle area = Wm::ContentRect(frame, style);
        if (area.width > 0 && area.height > 0)
        {
            REQUIRE(layout.content.y == layout.strip.height);
            REQUIRE(layout.content.x >= 0);
            REQUIRE(layout.content.x + layout.content.width <= layout.size.width);
            REQUIRE(layout.content.y + layout.content.height <= layout.size.height);
        }
    }
}

TEST_CASE("thumbnails.slices: a job in slices draws the picture of one pass", "[thumbnails]")
{
    std::mt19937 random(202);
    struct Case
    {
        int32_t width;
        int32_t height;
        Wm::Size box;
        int32_t buffer_width;
        int32_t buffer_height;
        PixelFormat format;
    };
    const Case cases[] = {
        {640, 480, {180, 112}, 606, 447, PixelFormat::Xrgb},   // a buffer as large as the content
        {640, 480, {180, 112}, 300, 200, PixelFormat::Xrgb},   // a small buffer: `surface` shows
        {640, 480, {180, 112}, 900, 700, PixelFormat::Xrgb},   // a larger one, cut to the window
        {301, 227, {120, 90}, 267, 190, PixelFormat::PremultipliedArgb},
        {260, 160, {260, 160}, 226, 125, PixelFormat::Xrgb},   // as it is: no scaling
        {1500, 40, {80, 60}, 1400, 5, PixelFormat::Xrgb},      // a strip of a window
        {138, 800, {80, 60}, 120, 750, PixelFormat::Xrgb},
        {1100, 700, {444, 232}, 1066, 635, PixelFormat::Xrgb},
    };
    for (const Case& test : cases)
    {
        Fixture fixture;
        fixture.SetBuffer(Noise(random, test.buffer_width, test.buffer_height, test.format));
        ThumbnailSpec spec = fixture.Spec(test.width, test.height, test.box);
        fixture.Place(spec);
        const Surface expected = ReferenceOf(spec, *fixture.buffer);

        for (const int64_t budget : {int64_t{1}, int64_t{3000}, int64_t{70000},
                                     Desktop::ThumbnailSlice, int64_t{1} << 40})
        {
            Thumbnails thumbs;
            thumbs.Set({spec});
            REQUIRE(thumbs.Admitted(fixture.window));
            int64_t now = 0;
            const int frames = Finish(&thumbs, fixture.scene, &now, budget);
            INFO("budget " << budget << " frames " << frames << " for " << test.width << "x"
                           << test.height);
            REQUIRE(thumbs.Finished(fixture.window) != nullptr);
            REQUIRE(PixelsOf(*thumbs.Finished(fixture.window)) == PixelsOf(expected));
            REQUIRE(thumbs.TakeFinished() == std::vector<SurfaceId>{fixture.window});
            REQUIRE(thumbs.TakeFinished().empty());
        }
    }
}

TEST_CASE("thumbnails.slices: no frame reads more than the slice and a big window takes several",
          "[thumbnails]")
{
    std::mt19937 random(203);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 1800, 1000));
    ThumbnailSpec spec = fixture.Spec(1806, 1033, {180, 112});
    fixture.Place(spec);
    for (const int64_t budget : {int64_t{500}, int64_t{20000}, Desktop::ThumbnailSlice})
    {
        Thumbnails thumbs;
        thumbs.Set({spec});
        int64_t now = 0;
        int frames = 0;
        int64_t total = 0;
        // One piece is at least a row of the strip or a destination pixel's range.
        const int64_t piece = std::max<int64_t>(spec.look.frame.width, 20 * 20);
        while (thumbs.Pending())
        {
            thumbs.Advance(fixture.scene, now, budget);
            CHECK(thumbs.LastWork() <= budget + Desktop::ThumbnailJobCharge + piece);
            total += thumbs.LastWork();
            now += 20;
            ++frames;
            REQUIRE(frames < 100000);
        }
        // The content's 1800 x 1000 is read once; the strip adds its own pixels.
        CHECK(total >= 1800 * 1000 / 2);
        if (budget == Desktop::ThumbnailSlice)
        {
            CHECK(frames >= 1800 * 1000 / Desktop::ThumbnailSlice);
            CHECK(frames <= 2 * 1800 * 1000 / Desktop::ThumbnailSlice);
        }
    }
}

TEST_CASE("thumbnails.slices: the unfocused title bar is drawn whatever the spec says",
          "[thumbnails]")
{
    std::mt19937 random(204);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 400, 300));
    ThumbnailSpec spec = fixture.Spec(406, 333, {180, 112});
    fixture.Place(spec);
    const Surface expected = ReferenceOf(spec, *fixture.buffer);
    spec.look.focused = true;
    spec.look.hovered = Wm::Part::Close;
    spec.look.pressed = Wm::Part::Menu;
    spec.look.buffer = {123, 45};
    Thumbnails thumbs;
    thumbs.Set({spec});
    int64_t now = 0;
    Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    CHECK(PixelsOf(*thumbs.Finished(fixture.window)) == PixelsOf(expected));
}

namespace
{

// Every pixel of the content area, as colours.
std::set<uint32_t> ContentColours(const Surface& shown, const ThumbnailLayout& layout)
{
    std::set<uint32_t> colours;
    for (int32_t y = layout.content.y; y < layout.content.y + layout.content.height; ++y)
    {
        for (int32_t x = layout.content.x; x < layout.content.x + layout.content.width; ++x)
        {
            colours.insert(shown.PixelAt(x, y));
        }
    }
    return colours;
}

void Commit(Fixture* fixture, uint32_t colour)
{
    Surface buffer(300, 200);
    buffer.Fill(colour);
    fixture->SetBuffer(std::move(buffer));
}

} // namespace

TEST_CASE("thumbnails.commit: a commit during the first job goes on and a follow-up draws one "
          "commit",
          "[thumbnails]")
{
    Fixture fixture;
    Commit(&fixture, 0x112233);
    ThumbnailSpec spec = fixture.Spec(306, 233, {150, 90});
    fixture.Place(spec);
    Thumbnails thumbs;
    thumbs.Set({spec});
    int64_t now = 0;
    // Slices of 3000 pixels: the content of 300 x 200 needs about 20 of them.
    for (int step = 0; step < 12; ++step)
    {
        thumbs.Advance(fixture.scene, now, 3000);
        now += 20;
    }
    REQUIRE(thumbs.Finished(fixture.window) == nullptr);
    REQUIRE(thumbs.Pending());

    // With no picture to fall back on the job is not dropped, and the entry stays due.
    Commit(&fixture, 0x445566);
    fixture.Touch(&thumbs);
    CHECK(thumbs.JobsDropped() == 0);
    while (thumbs.Pending())
    {
        thumbs.Advance(fixture.scene, now, 3000);
        now += 20;
        REQUIRE(now < 100000);
    }
    // The follow-up job drew the last commit alone.
    CHECK(thumbs.JobsStarted() == 2);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    const ThumbnailLayout layout = LayoutThumbnail(spec.look.frame, spec.box, spec.look.style);
    const std::set<uint32_t> colours = ContentColours(*thumbs.Finished(fixture.window), layout);
    CHECK(colours.count(0x112233) == 0);
    CHECK(colours.count(0x445566) == 1);
}

TEST_CASE("thumbnails.commit: after a picture the first commit drops the job, the next goes on",
          "[thumbnails]")
{
    Fixture fixture;
    Commit(&fixture, 0x101010);
    ThumbnailSpec spec = fixture.Spec(306, 233, {150, 90});
    fixture.Place(spec);
    Thumbnails thumbs;
    thumbs.Set({spec});
    int64_t now = 0;
    Finish(&thumbs, fixture.scene, &now, 3000);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    CHECK(thumbs.JobsDropped() == 0);
    thumbs.TakeFinished();

    const auto run_until_job = [&]
    {
        const uint64_t started = thumbs.JobsStarted();
        while (thumbs.JobsStarted() == started)
        {
            now += 20;
            thumbs.Advance(fixture.scene, now, 3000);
            REQUIRE(now < 100000);
        }
        for (int step = 0; step < 3; ++step)
        {
            now += 20;
            thumbs.Advance(fixture.scene, now, 3000);
        }
        REQUIRE(thumbs.Pending());
    };
    Commit(&fixture, 0x202020);
    fixture.Touch(&thumbs);
    run_until_job();
    Commit(&fixture, 0x303030);
    fixture.Touch(&thumbs);
    CHECK(thumbs.JobsDropped() == 1);
    run_until_job();
    Commit(&fixture, 0x404040);
    fixture.Touch(&thumbs);
    CHECK(thumbs.JobsDropped() == 1);
    Finish(&thumbs, fixture.scene, &now, 3000);
    const ThumbnailLayout layout = LayoutThumbnail(spec.look.frame, spec.box, spec.look.style);
    const std::set<uint32_t> colours = ContentColours(*thumbs.Finished(fixture.window), layout);
    CHECK(colours.count(0x404040) == 1);
    CHECK(colours.count(0x101010) + colours.count(0x202020) + colours.count(0x303030) == 0);
}

TEST_CASE("thumbnails.commit: a window that commits before every frame still gets pictures",
          "[thumbnails]")
{
    std::mt19937 random(212);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 300, 200));
    ThumbnailSpec spec = fixture.Spec(306, 233, {150, 90});
    fixture.Place(spec);
    Thumbnails thumbs;
    thumbs.Set({spec});
    int64_t first = -1;
    size_t pictures = 0;
    int64_t now = 0;
    for (; now < 1000; now += 20)
    {
        fixture.SetBuffer(Noise(random, 300, 200));
        fixture.Touch(&thumbs);
        thumbs.Advance(fixture.scene, now, 20000);
        const size_t finished = thumbs.TakeFinished().size();
        pictures += finished;
        if (finished != 0 && first < 0)
        {
            first = now;
        }
    }
    CHECK(first >= 0);
    CHECK(first <= 2 * Desktop::ThumbnailInterval);
    CHECK(pictures >= 2);
    // A new job at most every interval, so at most a picture for each.
    CHECK(thumbs.JobsStarted() <= static_cast<uint64_t>(1000 / Desktop::ThumbnailInterval) + 1);
    CHECK(pictures <= thumbs.JobsStarted());

    // It stops: the picture that ends up is the last commit alone, as one pass draws it.
    Finish(&thumbs, fixture.scene, &now, 20000);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    CHECK(PixelsOf(*thumbs.Finished(fixture.window)) == PixelsOf(ReferenceOf(spec, *fixture.buffer)));
    CHECK(!thumbs.Pending());
}

TEST_CASE("thumbnails.resize: a resize during the slices starts over and keeps the old picture",
          "[thumbnails]")
{
    std::mt19937 random(205);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 500, 400));
    ThumbnailSpec first = fixture.Spec(506, 433, {160, 100});
    fixture.Place(first);
    Thumbnails thumbs;
    thumbs.Set({first});
    int64_t now = 0;
    Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    const std::vector<uint32_t> old_picture = PixelsOf(*thumbs.Finished(fixture.window));

    // The client commits a new size: a new buffer, a new frame, and the notice.
    fixture.SetBuffer(Noise(random, 300, 380));
    ThumbnailSpec second = fixture.Spec(306, 413, {160, 100});
    fixture.Place(second);
    fixture.Touch(&thumbs);
    thumbs.Set({second});
    now += 200;
    for (int step = 0; step < 4; ++step)
    {
        thumbs.Advance(fixture.scene, now, 2000);
        now += 20;
    }
    // The first picture still stands until the second is complete.
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    CHECK(PixelsOf(*thumbs.Finished(fixture.window)) == old_picture);
    CHECK(thumbs.SizeOf(fixture.window) ==
          LayoutThumbnail(second.look.frame, second.box, second.look.style).size);
    // A spec that changes again mid-job drops that job too.
    const uint64_t dropped = thumbs.JobsDropped();
    ThumbnailSpec third = fixture.Spec(310, 420, {160, 100});
    fixture.Place(third);
    thumbs.Set({third});
    CHECK(thumbs.JobsDropped() == dropped + 1);
    Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    CHECK(PixelsOf(*thumbs.Finished(fixture.window)) ==
          PixelsOf(ReferenceOf(third, *fixture.buffer)));
}

TEST_CASE("thumbnails.resize: a commit of another size drops a job that has no picture yet",
          "[thumbnails]")
{
    std::mt19937 random(213);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 500, 400));
    ThumbnailSpec spec = fixture.Spec(506, 433, {160, 100});
    fixture.Place(spec);
    Thumbnails thumbs;
    thumbs.Set({spec});
    int64_t now = 0;
    for (int step = 0; step < 3; ++step)
    {
        thumbs.Advance(fixture.scene, now, 5000);
        now += 20;
    }
    REQUIRE(thumbs.Pending());
    REQUIRE(thumbs.Finished(fixture.window) == nullptr);
    // The same size goes on (nothing finished yet); another size does not.
    fixture.SetBuffer(Noise(random, 500, 400));
    fixture.Touch(&thumbs);
    CHECK(thumbs.JobsDropped() == 0);
    fixture.SetBuffer(Noise(random, 400, 500));
    fixture.Touch(&thumbs);
    CHECK(thumbs.JobsDropped() == 1);
    ThumbnailSpec resized = fixture.Spec(406, 533, {160, 100});
    fixture.Place(resized);
    thumbs.Set({resized});
    Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    CHECK(PixelsOf(*thumbs.Finished(fixture.window)) ==
          PixelsOf(ReferenceOf(resized, *fixture.buffer)));
}

TEST_CASE("thumbnails.lifetime: nothing is read from a buffer that is gone", "[thumbnails]")
{
    std::mt19937 random(206);
    const auto begin = [&](Fixture& fixture, Thumbnails& thumbs, int64_t* now)
    {
        fixture.SetBuffer(Noise(random, 600, 500));
        ThumbnailSpec spec = fixture.Spec(606, 533, {160, 100});
        fixture.Place(spec);
        thumbs.Set({spec});
        for (int step = 0; step < 5; ++step)
        {
            thumbs.Advance(fixture.scene, *now, 4000);
            *now += 20;
        }
        REQUIRE(thumbs.Pending());
        REQUIRE(thumbs.JobsStarted() == 1);
    };

    SECTION("the server clears the source, tells Gone, and frees the buffer")
    {
        Fixture fixture;
        Thumbnails thumbs;
        int64_t now = 0;
        begin(fixture, thumbs, &now);
        fixture.scene.SetSource(fixture.content, nullptr);
        thumbs.Gone(fixture.window);
        fixture.buffer.reset();
        for (int step = 0; step < 20; ++step)
        {
            thumbs.Advance(fixture.scene, now, Desktop::ThumbnailSlice);
            now += 200;
        }
        CHECK(thumbs.Finished(fixture.window) == nullptr);
        CHECK(!thumbs.Pending());
        CHECK(thumbs.Bytes() == 0);
        CHECK(thumbs.Count() == 0);
    }

    SECTION("the source is cleared and freed but nobody said Gone")
    {
        Fixture fixture;
        Thumbnails thumbs;
        int64_t now = 0;
        begin(fixture, thumbs, &now);
        fixture.scene.SetSource(fixture.content, nullptr);
        fixture.buffer.reset();
        for (int step = 0; step < 20; ++step)
        {
            thumbs.Advance(fixture.scene, now, Desktop::ThumbnailSlice);
            now += 200;
        }
        CHECK(thumbs.Finished(fixture.window) == nullptr);
        // Nothing to draw until the window commits again: nothing is owed.
        CHECK(!thumbs.Pending());
        CHECK(!thumbs.Working(now));
        CHECK(thumbs.NextWake(now) == -1);
        // A new buffer and a commit make it draw.
        fixture.SetBuffer(Noise(random, 600, 500));
        fixture.Touch(&thumbs);
        Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
        CHECK(thumbs.Finished(fixture.window) != nullptr);
    }

    SECTION("the node is removed from the scene")
    {
        Fixture fixture;
        Thumbnails thumbs;
        int64_t now = 0;
        begin(fixture, thumbs, &now);
        fixture.scene.SetSource(fixture.content, nullptr);
        fixture.scene.Remove(fixture.content);
        fixture.buffer.reset();
        thumbs.Advance(fixture.scene, now, Desktop::ThumbnailSlice);
        CHECK(thumbs.Finished(fixture.window) == nullptr);
        CHECK(!thumbs.Pending());
    }

    SECTION("a smaller buffer replaces it behind Thumbnails' back")
    {
        // No Touch: the reads are still bounded by what the node has now (the old buffer is freed,
        // so a read of it is an error under ASan), and the picture is simply discarded at the
        // commit's notice in the real server.
        Fixture fixture;
        Thumbnails thumbs;
        int64_t now = 0;
        begin(fixture, thumbs, &now);
        fixture.SetBuffer(Noise(random, 40, 30));
        Finish(&thumbs, fixture.scene, &now, 2000);
        CHECK(thumbs.Finished(fixture.window) != nullptr);
    }

    SECTION("the window is dropped from the wanted list")
    {
        Fixture fixture;
        Thumbnails thumbs;
        int64_t now = 0;
        begin(fixture, thumbs, &now);
        thumbs.Set({});
        fixture.scene.SetSource(fixture.content, nullptr);
        fixture.buffer.reset();
        thumbs.Advance(fixture.scene, now, Desktop::ThumbnailSlice);
        CHECK(thumbs.Bytes() == 0);
        CHECK(!thumbs.Pending());
        CHECK(thumbs.Finished(fixture.window) == nullptr);
    }
}

TEST_CASE("thumbnails.interval: a thumbnail is drawn again at most every 100 ms", "[thumbnails]")
{
    std::mt19937 random(207);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 200, 150));
    ThumbnailSpec spec = fixture.Spec(206, 183, {160, 100});
    fixture.Place(spec);
    Thumbnails thumbs;
    thumbs.Set({spec});
    CHECK(thumbs.Working(0));
    thumbs.Advance(fixture.scene, 0, Desktop::ThumbnailSlice);
    CHECK(thumbs.JobsStarted() == 1);
    REQUIRE(thumbs.Finished(fixture.window) != nullptr);
    CHECK(!thumbs.Pending());
    CHECK(!thumbs.Working(1));
    CHECK(thumbs.NextWake(1) == -1);

    fixture.Touch(&thumbs);
    CHECK(thumbs.Pending());
    CHECK(!thumbs.Working(10));
    CHECK(thumbs.NextWake(10) == 100);
    thumbs.Advance(fixture.scene, 50, Desktop::ThumbnailSlice);
    thumbs.Advance(fixture.scene, 99, Desktop::ThumbnailSlice);
    CHECK(thumbs.JobsStarted() == 1);
    CHECK(thumbs.Working(100));
    CHECK(thumbs.NextWake(100) == -1);
    thumbs.Advance(fixture.scene, 100, Desktop::ThumbnailSlice);
    CHECK(thumbs.JobsStarted() == 2);
    CHECK(!thumbs.Pending());

    // A flood of commits, one a millisecond for ten seconds: a job every 100 ms.
    for (int64_t time = 101; time <= 10100; ++time)
    {
        fixture.SetBuffer(Noise(random, 200, 150));
        fixture.Touch(&thumbs);
        thumbs.Advance(fixture.scene, time, Desktop::ThumbnailSlice);
    }
    CHECK(thumbs.JobsStarted() == 2 + 100);

}

TEST_CASE("thumbnails.interval: the thumbnail waiting longest is drawn first", "[thumbnails]")
{
    std::mt19937 random(208);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 200, 150));
    const ThumbnailSpec b = fixture.Spec(206, 183, {160, 100}, 8);
    const ThumbnailSpec c = fixture.Spec(206, 183, {160, 100}, 9);
    fixture.Place(b);
    Thumbnails thumbs;
    thumbs.Set({b});
    int64_t now = 0;
    Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
    thumbs.TakeFinished();
    thumbs.Set({b, c});
    now = 40;
    Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
    CHECK(thumbs.TakeFinished() == std::vector<SurfaceId>{9});
    // Both are due again, the older job first, whatever their order in the list.
    thumbs.Set({c, b});
    thumbs.Touch(8, fixture.BufferSize());
    thumbs.Touch(9, fixture.BufferSize());
    now = 300;
    thumbs.Advance(fixture.scene, now, int64_t{1} << 40);
    CHECK(thumbs.TakeFinished() == std::vector<SurfaceId>{8, 9});
}

TEST_CASE("thumbnails.idle: with every picture up to date nothing is owed", "[thumbnails]")
{
    std::mt19937 random(209);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 200, 150));
    ThumbnailSpec spec = fixture.Spec(206, 183, {160, 100});
    fixture.Place(spec);
    Thumbnails thumbs;
    CHECK(!thumbs.Pending());
    CHECK(!thumbs.Working(0));
    CHECK(thumbs.NextWake(0) == -1);
    thumbs.Set({spec});
    CHECK(thumbs.Pending());
    int64_t now = 0;
    Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
    CHECK(!thumbs.Pending());
    CHECK(!thumbs.Working(now));
    CHECK(thumbs.NextWake(now) == -1);
    // The same list again changes nothing and starts nothing.
    const uint64_t started = thumbs.JobsStarted();
    thumbs.Set({spec});
    thumbs.Advance(fixture.scene, now + 1000, Desktop::ThumbnailSlice);
    CHECK(thumbs.JobsStarted() == started);
    CHECK(!thumbs.Pending());
    // Taking the list away frees everything.
    thumbs.Set({});
    CHECK(thumbs.Bytes() == 0);
    CHECK(thumbs.Count() == 0);
    CHECK(thumbs.Finished(fixture.window) == nullptr);
}

TEST_CASE("thumbnails.cap: at most 64 thumbnails and 4 MiB, the later ones are left out",
          "[thumbnails]")
{
    std::mt19937 random(210);
    SECTION("the count")
    {
        Fixture fixture;
        fixture.SetBuffer(Noise(random, 200, 150));
        std::vector<ThumbnailSpec> specs;
        for (SurfaceId id = 1; id <= 70; ++id)
        {
            specs.push_back(fixture.Spec(206, 183, {40, 30}, id));
        }
        fixture.Place(specs[0]);
        Thumbnails thumbs;
        thumbs.Set(specs);
        CHECK(thumbs.Count() == Desktop::MaximumThumbnails);
        for (SurfaceId id = 1; id <= 70; ++id)
        {
            CHECK(thumbs.Admitted(id) == (id <= Desktop::MaximumThumbnails));
            CHECK((thumbs.SizeOf(id).width > 0) == (id <= Desktop::MaximumThumbnails));
        }
        int64_t now = 0;
        Finish(&thumbs, fixture.scene, &now, Desktop::ThumbnailSlice);
        for (SurfaceId id = 1; id <= 70; ++id)
        {
            CHECK((thumbs.Finished(id) != nullptr) == (id <= Desktop::MaximumThumbnails));
        }
        // One goes: the next one in the list takes its place.
        thumbs.Gone(3);
        CHECK(thumbs.Count() == Desktop::MaximumThumbnails);
        CHECK(thumbs.Admitted(65));
    }

    SECTION("the bytes")
    {
        Fixture fixture;
        fixture.SetBuffer(Noise(random, 700, 470));
        std::vector<ThumbnailSpec> specs;
        for (SurfaceId id = 1; id <= 8; ++id)
        {
            specs.push_back(fixture.Spec(700, 500, {640, 400}, id));
        }
        fixture.Place(specs[0]);
        Thumbnails thumbs;
        thumbs.Set(specs);
        CHECK(thumbs.Count() == 3);
        CHECK(thumbs.Admitted(3));
        CHECK(!thumbs.Admitted(4));
        int64_t now = 0;
        while (thumbs.Pending())
        {
            thumbs.Advance(fixture.scene, now, 30000);
            CHECK(thumbs.Bytes() <= Desktop::MaximumThumbnailBytes);
            now += 20;
        }
        CHECK(thumbs.Finished(4) == nullptr);
        CHECK(thumbs.Finished(3) != nullptr);
        CHECK(thumbs.Bytes() <= Desktop::MaximumThumbnailBytes);
        // A later one in the list that is smaller fits where a larger earlier one did not.
        std::vector<ThumbnailSpec> mixed = {specs[0], specs[1], specs[2],
                                            fixture.Spec(700, 500, {40, 30}, 20)};
        thumbs.Set(mixed);
        CHECK(thumbs.Admitted(20));
    }

    SECTION("a window with no area is not admitted")
    {
        Fixture fixture;
        fixture.SetBuffer(Noise(random, 50, 50));
        Thumbnails thumbs;
        ThumbnailSpec nobody = fixture.Spec(100, 100, {50, 50});
        nobody.window = 0;
        thumbs.Set({fixture.Spec(0, 100, {50, 50}, 1), fixture.Spec(100, 100, {0, 50}, 2),
                    nobody});
        CHECK(thumbs.Count() == 0);
        CHECK(!thumbs.Admitted(1));
        CHECK(!thumbs.Admitted(2));
        CHECK(!thumbs.Pending());
        CHECK(thumbs.Bytes() == 0);
    }
}

TEST_CASE("thumbnails.random: memory stays inside its limit whatever is asked", "[thumbnails]")
{
    std::mt19937 random(211);
    Fixture fixture;
    fixture.SetBuffer(Noise(random, 900, 600));
    fixture.Place(fixture.Spec(906, 633, {100, 100}));
    Thumbnails thumbs;
    int64_t now = 0;
    for (int step = 0; step < 4000; ++step)
    {
        switch (random() % 6)
        {
        case 0:
        {
            std::vector<ThumbnailSpec> specs;
            const size_t count = random() % 90;
            for (size_t index = 0; index < count; ++index)
            {
                const auto id = static_cast<SurfaceId>(1 + random() % 100);
                specs.push_back(fixture.Spec(
                    static_cast<int32_t>(random() % 1500), static_cast<int32_t>(random() % 1000),
                    {static_cast<int32_t>(random() % 700), static_cast<int32_t>(random() % 500)},
                    id));
            }
            thumbs.Set(specs);
            break;
        }
        case 1:
            thumbs.Touch(static_cast<SurfaceId>(1 + random() % 100), {900, 600});
            break;
        case 2:
            thumbs.Gone(static_cast<SurfaceId>(1 + random() % 100));
            break;
        default:
            now += static_cast<int64_t>(random() % 120);
            thumbs.Advance(fixture.scene, now, static_cast<int64_t>(random() % 300000));
            break;
        }
        REQUIRE(thumbs.Bytes() <= Desktop::MaximumThumbnailBytes);
        REQUIRE(thumbs.Count() <= Desktop::MaximumThumbnails);
        thumbs.TakeFinished();
    }
}
