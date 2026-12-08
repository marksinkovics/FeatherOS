#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/effects.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/geometry.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

namespace Desktop = FeatherOS::Desktop;
namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wm = FeatherOS::Desktop::Wm;
using Graphics::Rectangle;
using Graphics::Surface;

namespace
{

constexpr int32_t Width = 320;
constexpr int32_t Height = 240;
constexpr uint32_t Ground = 0x203040;

UI::Theme ThemeOf(UI::ThemeId id, UI::AccentId accent = UI::AccentId::Default)
{
    return UI::WithAccent(UI::BaseTheme(id), accent);
}

struct Stage
{
    Surface background{Width, Height};
    Desktop::Scene scene;
    Desktop::NodeId node = 0;

    Stage()
    {
        background.Fill(Ground);
        scene.SetOutput(Width, Height);
        scene.SetSource(scene.Add(Desktop::Layer::Background), &background);
        node = scene.Add(Desktop::Layer::Effect);
    }
};

Surface Painted(Desktop::Scene& scene)
{
    Surface target(Width, Height);
    target.Fill(0);
    scene.SetOutput(Width, Height);
    scene.Paint(&target);
    return target;
}

uint32_t Channel(uint32_t pixel, int shift)
{
    return (pixel >> shift) & 0xFFU;
}

// accent at 16% over the ground, as straight alpha: each channel within 1 of the exact value.
void CheckTint(uint32_t pixel, uint32_t accent)
{
    for (const int shift : {16, 8, 0})
    {
        const int32_t exact =
            (static_cast<int32_t>(Channel(accent, shift)) * 41 +
             static_cast<int32_t>(Channel(Ground, shift)) * (255 - 41) + 127) /
            255;
        const int32_t got = static_cast<int32_t>(Channel(pixel, shift));
        INFO("channel at shift " << shift << ": " << got << " for " << exact);
        CHECK(std::abs(got - exact) <= 1);
    }
}

} // namespace

TEST_CASE("the preview is a 2 px accent border of radius 6 round accent at 16%", "[effects]")
{
    const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    Stage stage;
    Desktop::SnapPreview preview;
    preview.Show(stage.scene, stage.node, {10, 20, 200, 100}, theme);
    const Surface picture = Painted(stage.scene);
    auto at = [&](int32_t x, int32_t y) { return picture.PixelAt(10 + x, 20 + y) | 0xFF000000U; };
    // The border's two rows and columns, away from the corners, are the accent whole.
    for (const int32_t offset : {0, 1})
    {
        CHECK(at(100, offset) == theme.accent);
        CHECK(at(100, 99 - offset) == theme.accent);
        CHECK(at(offset, 50) == theme.accent);
        CHECK(at(199 - offset, 50) == theme.accent);
    }
    // Inside it the accent is 16% over what lies below, and no more.
    CheckTint(at(100, 2), theme.accent);
    CheckTint(at(100, 50), theme.accent);
    CheckTint(at(2, 50), theme.accent);
    CheckTint(at(195, 95), theme.accent);
    // The outer corner is rounded: its square's own corner is what lay below.
    CHECK(at(0, 0) == (Ground | 0xFF000000U));
    CHECK(at(199, 0) == (Ground | 0xFF000000U));
    CHECK(at(0, 99) == (Ground | 0xFF000000U));
    CHECK(at(199, 99) == (Ground | 0xFF000000U));
    // Nothing outside the zone.
    CHECK(picture.PixelAt(9, 50) == Ground);
    CHECK(picture.PixelAt(210, 50) == Ground);
    CHECK(picture.PixelAt(100, 19) == Ground);
    CHECK(picture.PixelAt(100, 120) == Ground);
}

TEST_CASE("the preview takes the theme's accent", "[effects]")
{
    for (const UI::AccentId accent : {UI::AccentId::Default, UI::AccentId::Green})
    {
        const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk, accent);
        Stage stage;
        Desktop::SnapPreview preview;
        preview.Show(stage.scene, stage.node, {0, 0, 100, 60}, theme);
        const Surface picture = Painted(stage.scene);
        CHECK((picture.PixelAt(50, 0) | 0xFF000000U) == theme.accent);
        CheckTint(picture.PixelAt(50, 30), theme.accent);
    }
    CHECK(ThemeOf(UI::ThemeId::Dusk, UI::AccentId::Green).accent !=
          ThemeOf(UI::ThemeId::Dusk).accent);
}

TEST_CASE("the preview is the same in every clip and writes nothing outside its node",
          "[effects]")
{
    const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    Desktop::SnapPreview preview;
    Stage stage;
    preview.Show(stage.scene, stage.node, {0, 0, 150, 90}, theme);
    std::mt19937 random(5);
    Surface noise(Width, Height);
    for (int32_t index = 0; index < Width * Height; ++index)
    {
        noise.Pixels()[index] = random() & 0x00FFFFFFU;
    }
    auto draw = [&](Surface& target, const Rectangle* clip)
    {
        Graphics::Canvas canvas(target);
        canvas.Translate(30, 20);
        canvas.ClipTo(clip != nullptr ? *clip : Rectangle{0, 0, 150, 90});
        preview.Paint(canvas);
    };
    Surface whole = noise;
    draw(whole, nullptr);
    for (int32_t y = 0; y < Height; ++y)
    {
        for (int32_t x = 0; x < Width; ++x)
        {
            if (x < 30 || x >= 180 || y < 20 || y >= 110)
            {
                REQUIRE(whole.PixelAt(x, y) == noise.PixelAt(x, y));
            }
        }
    }
    for (int round = 0; round < 40; ++round)
    {
        const Rectangle clip{static_cast<int32_t>(random() % 150),
                             static_cast<int32_t>(random() % 90),
                             1 + static_cast<int32_t>(random() % 100),
                             1 + static_cast<int32_t>(random() % 60)};
        Surface part = noise;
        draw(part, &clip);
        for (int32_t y = 0; y < 90; ++y)
        {
            for (int32_t x = 0; x < 150; ++x)
            {
                const bool in = x >= clip.x && x < clip.x + clip.width && y >= clip.y &&
                                y < clip.y + clip.height;
                const uint32_t want = in ? whole.PixelAt(30 + x, 20 + y) : noise.PixelAt(30 + x, 20 + y);
                if (part.PixelAt(30 + x, 20 + y) != want)
                {
                    INFO("clip " << clip.x << "," << clip.y << " pixel " << x << "," << y);
                    REQUIRE(part.PixelAt(30 + x, 20 + y) == want);
                }
            }
        }
    }
}

TEST_CASE("every zone of the work area makes a preview that fits it", "[effects]")
{
    const Wm::Rectangle area = Wm::Area({Width, Height}, {28, 0, 62, 0});
    const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    for (const Wm::Zone zone :
         {Wm::Zone::Max, Wm::Zone::Left, Wm::Zone::Right, Wm::Zone::TopLeft, Wm::Zone::TopRight,
          Wm::Zone::BottomLeft, Wm::Zone::BottomRight})
    {
        Stage stage;
        Desktop::SnapPreview preview;
        const Wm::Rectangle rectangle = Wm::ZoneRect(zone, area);
        preview.Show(stage.scene, stage.node, rectangle, theme);
        CHECK(preview.Shown());
        CHECK(preview.Zone().x == rectangle.x);
        const Surface picture = Painted(stage.scene);
        // The top edge's middle is the border, and nothing is drawn outside the rectangle.
        CHECK((picture.PixelAt(rectangle.x + rectangle.width / 2, rectangle.y) | 0xFF000000U) ==
              theme.accent);
        for (int32_t y = 0; y < Height; ++y)
        {
            for (int32_t x = 0; x < Width; ++x)
            {
                const bool inside = x >= rectangle.x && x < rectangle.x + rectangle.width &&
                                    y >= rectangle.y && y < rectangle.y + rectangle.height;
                if (!inside)
                {
                    REQUIRE(picture.PixelAt(x, y) == Ground);
                }
            }
        }
    }
}

TEST_CASE("the preview is over the windows, under the popups and the menu, and is never hit",
          "[effects]")
{
    Stage stage;
    Surface window(100, 100);
    window.Fill(0xAA0000);
    Surface popup(40, 40);
    popup.Fill(0x00AA00);
    Surface menu(40, 40);
    menu.Fill(0x0000AA);
    const Desktop::NodeId below = stage.scene.Add(Desktop::Layer::Normal);
    stage.scene.SetSource(below, &window);
    stage.scene.SetPosition(below, 20, 20);
    stage.scene.SetVisible(below, true);
    const Desktop::NodeId over = stage.scene.Add(Desktop::Layer::Overlay);
    stage.scene.SetSource(over, &popup);
    stage.scene.SetPosition(over, 60, 60);
    stage.scene.SetVisible(over, true);
    const Desktop::NodeId top = stage.scene.Add(Desktop::Layer::Top);
    stage.scene.SetSource(top, &menu);
    stage.scene.SetPosition(top, 100, 100);
    stage.scene.SetVisible(top, true);
    Desktop::SnapPreview preview;
    preview.Show(stage.scene, stage.node, {0, 0, 160, 160}, ThemeOf(UI::ThemeId::Dusk));
    const Surface picture = Painted(stage.scene);
    // A window pixel is tinted, a popup's and the menu's are not.
    CHECK(picture.PixelAt(30, 30) != 0xAA0000);
    CHECK(picture.PixelAt(70, 70) == 0x00AA00);
    CHECK(picture.PixelAt(110, 110) == 0x0000AA);
    CHECK(stage.scene.NodeAt(30, 30) == below);
    CHECK(stage.scene.NodeAt(1, 1) == 0);
}

TEST_CASE("a preview with nothing to show draws nothing and Hide removes it", "[effects]")
{
    Stage stage;
    Desktop::SnapPreview preview;
    preview.Show(stage.scene, stage.node, {10, 10, 0, 0}, ThemeOf(UI::ThemeId::Dusk));
    Surface picture = Painted(stage.scene);
    CHECK(picture.PixelAt(10, 10) == Ground);
    preview.Show(stage.scene, stage.node, {10, 10, 1, 1}, ThemeOf(UI::ThemeId::Dusk));
    preview.Show(stage.scene, stage.node, {10, 10, 3, 200}, ThemeOf(UI::ThemeId::Dusk));
    picture = Painted(stage.scene);
    preview.Hide(stage.scene, stage.node);
    CHECK_FALSE(preview.Shown());
    picture = Painted(stage.scene);
    for (int32_t y = 0; y < Height; ++y)
    {
        for (int32_t x = 0; x < Width; ++x)
        {
            REQUIRE(picture.PixelAt(x, y) == Ground);
        }
    }
    // Hiding twice and showing again are fine.
    preview.Hide(stage.scene, stage.node);
    preview.Show(stage.scene, stage.node, {0, 0, 50, 50}, ThemeOf(UI::ThemeId::Dusk));
    CHECK(preview.Shown());
}

TEST_CASE("a scene painted by damage equals one painted whole as the preview moves, changes and "
          "goes",
          "[effects]")
{
    std::mt19937 random(11);
    Stage stage;
    Desktop::SnapPreview preview;
    Surface target(Width, Height);
    target.Fill(0);
    stage.scene.Paint(&target);
    const Wm::Rectangle area = Wm::Area({Width, Height}, {20, 0, 30, 0});
    constexpr Wm::Zone Zones[] = {Wm::Zone::Max,     Wm::Zone::Left,       Wm::Zone::Right,
                                  Wm::Zone::TopLeft, Wm::Zone::TopRight,   Wm::Zone::BottomLeft,
                                  Wm::Zone::BottomRight};
    bool shown = false;
    Wm::Rectangle at{0, 0, 0, 0};
    UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    for (int step = 0; step < 80; ++step)
    {
        if (shown && random() % 4 == 0)
        {
            preview.Hide(stage.scene, stage.node);
            shown = false;
        }
        else
        {
            at = Wm::ZoneRect(Zones[random() % 7], area);
            if (random() % 5 == 0)
            {
                theme = ThemeOf(UI::ThemeId::Dusk,
                                random() % 2 == 0 ? UI::AccentId::Green : UI::AccentId::Default);
            }
            preview.Show(stage.scene, stage.node, at, theme);
            shown = true;
        }
        stage.scene.Paint(&target);

        Stage fresh;
        Desktop::SnapPreview again;
        if (shown)
        {
            again.Show(fresh.scene, fresh.node, at, theme);
        }
        const Surface expected = Painted(fresh.scene);
        REQUIRE(std::equal(target.Pixels(), target.Pixels() + static_cast<size_t>(Width) * Height,
                           expected.Pixels()));
    }
}

TEST_CASE("showing the same preview again damages nothing, and a move damages the two places",
          "[effects]")
{
    Stage stage;
    Desktop::SnapPreview preview;
    const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    preview.Show(stage.scene, stage.node, {0, 0, 100, 60}, theme);
    Surface target(Width, Height);
    stage.scene.Paint(&target);
    preview.Show(stage.scene, stage.node, {0, 0, 100, 60}, theme);
    CHECK(stage.scene.Damaged().RectangleCount() == 0);
    // The same size elsewhere: the old rectangle and the new one, and nothing between them.
    preview.Show(stage.scene, stage.node, {200, 150, 100, 60}, theme);
    const Graphics::Region& damage = stage.scene.Damaged();
    CHECK(damage.Contains(50, 30));
    CHECK(damage.Contains(250, 180));
    CHECK_FALSE(damage.Contains(150, 100));
    stage.scene.Paint(&target);
    // A new accent over the same place repaints it.
    preview.Show(stage.scene, stage.node, {200, 150, 100, 60},
                 ThemeOf(UI::ThemeId::Dusk, UI::AccentId::Green));
    CHECK(stage.scene.Damaged().Contains(250, 180));
}

namespace
{

struct Windows
{
    Stage stage;
    Surface opaque{60, 40};
    Surface soft{50, 50, Graphics::PixelFormat::PremultipliedArgb};
    Desktop::NodeId first = 0;
    Desktop::NodeId second = 0;

    Windows()
    {
        opaque.Fill(0xFF204080);
        opaque.FillRectangle(10, 10, 20, 10, 0xFFF0E010);
        soft.Fill(0);
        soft.FillRectangle(5, 5, 40, 40, 0x80400000);
        soft.FillRectangle(20, 20, 10, 10, 0xFF00C000);
        first = stage.scene.Add(Desktop::Layer::Normal);
        stage.scene.SetSource(first, &opaque);
        stage.scene.SetPosition(first, 30, 40);
        second = stage.scene.Add(Desktop::Layer::Normal);
        stage.scene.SetSource(second, &soft);
        stage.scene.SetPosition(second, 60, 55);
    }

    std::vector<Desktop::NodeId> Nodes() const
    {
        return {first, second};
    }

    void Hide()
    {
        stage.scene.SetVisible(first, false);
        stage.scene.SetVisible(second, false);
    }
};

bool SamePixels(const Surface& a, const Surface& b)
{
    return a.Width() == b.Width() && a.Height() == b.Height() &&
           std::equal(a.Pixels(), a.Pixels() + static_cast<size_t>(a.Width()) * a.Height(),
                      b.Pixels());
}

} // namespace

TEST_CASE("a snapshot shown in place over the background is the nodes it drew", "[effects]")
{
    Windows w;
    const Surface before = Painted(w.stage.scene);
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    CHECK(fade.Held());
    CHECK(fade.Box().x == 20);
    CHECK(fade.Box().width == 120);
    CHECK(fade.Pixels() == 120U * 90U);
    w.Hide();
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 255);
    const Surface after = Painted(w.stage.scene);
    CHECK(SamePixels(before, after));
    fade.Release(w.stage.scene, w.stage.node);
}

TEST_CASE("a snapshot holds the pixels, not the windows: the sources may go", "[effects]")
{
    auto w = std::make_unique<Windows>();
    const Surface before = Painted(w->stage.scene);
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w->stage.scene, w->Nodes(), {20, 30, 120, 90}, Width, Height));
    // What a closing window leaves: the node stops showing the buffer, the buffer is poisoned.
    w->stage.scene.SetSource(w->first, nullptr);
    w->stage.scene.SetSource(w->second, nullptr);
    w->opaque.Fill(0xFFDEAD99);
    w->soft.Fill(0xFFDEAD99);
    fade.Show(w->stage.scene, w->stage.node, 20, 30, 255);
    CHECK(SamePixels(before, Painted(w->stage.scene)));
    fade.Release(w->stage.scene, w->stage.node);
}

TEST_CASE("a snapshot is cut to the output, and one with no pixel is refused", "[effects]")
{
    Windows w;
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {-50, -20, 80, 70}, Width, Height));
    CHECK(fade.Box().x == 0);
    CHECK(fade.Box().y == 0);
    CHECK(fade.Box().width == 30);
    CHECK(fade.Box().height == 50);
    fade.Release(w.stage.scene, w.stage.node);

    // I13: never more pixels than the output, whatever the box.
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {-1000, -1000, 5000, 5000}, Width, Height));
    CHECK(fade.Pixels() == static_cast<uint64_t>(Width) * Height);
    fade.Release(w.stage.scene, w.stage.node);
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {Width - 10, Height - 5, 500, 500}, Width,
                         Height));
    CHECK(fade.Pixels() == 50U);
    fade.Release(w.stage.scene, w.stage.node);

    CHECK_FALSE(fade.Capture(w.stage.scene, w.Nodes(), {Width, 0, 10, 10}, Width, Height));
    CHECK_FALSE(fade.Capture(w.stage.scene, w.Nodes(), {0, Height, 10, 10}, Width, Height));
    CHECK_FALSE(fade.Capture(w.stage.scene, w.Nodes(), {10, 10, 0, 10}, Width, Height));
    CHECK_FALSE(fade.Capture(w.stage.scene, w.Nodes(), {10, 10, -5, 10}, Width, Height));
    CHECK_FALSE(fade.Capture(w.stage.scene, w.Nodes(), {-30, -30, 30, 30}, Width, Height));
    CHECK_FALSE(fade.Capture(w.stage.scene, w.Nodes(), {INT32_MAX - 5, 0, 100, 100}, Width, Height));
    CHECK_FALSE(fade.Held());
    CHECK(fade.Pixels() == 0);
}

TEST_CASE("one snapshot is held at a time: a second waits for Release", "[effects]")
{
    Windows w;
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    CHECK_FALSE(fade.Capture(w.stage.scene, w.Nodes(), {0, 0, 10, 10}, Width, Height));
    CHECK(fade.Box().width == 120);
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 255);
    fade.Release(w.stage.scene, w.stage.node);
    CHECK_FALSE(fade.Held());
    CHECK(fade.Pixels() == 0);
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {0, 0, 10, 10}, Width, Height));
    CHECK(fade.Box().width == 10);
    fade.Release(w.stage.scene, w.stage.node);
}

TEST_CASE("released, the node shows nothing and the picture is the scene's alone", "[effects]")
{
    Windows w;
    w.Hide();
    const Surface bare = Painted(w.stage.scene);
    w.stage.scene.SetVisible(w.first, true);
    w.stage.scene.SetVisible(w.second, true);
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    w.Hide();
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 255);
    CHECK_FALSE(SamePixels(bare, Painted(w.stage.scene)));
    fade.Release(w.stage.scene, w.stage.node);
    CHECK(SamePixels(bare, Painted(w.stage.scene)));
    // Showing nothing held does nothing.
    fade.Show(w.stage.scene, w.stage.node, 0, 0, 255);
    CHECK(SamePixels(bare, Painted(w.stage.scene)));
}

TEST_CASE("a snapshot reuses the memory of the last one and clears what the new one does not "
          "cover",
          "[effects]")
{
    Windows w;
    Desktop::SnapshotFade fade;
    CHECK(fade.KeptPixels() == 0);
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    CHECK(fade.KeptPixels() == 120U * 90U);
    fade.Release(w.stage.scene, w.stage.node);
    // Kept at rest, and a smaller picture over it keeps the larger storage.
    CHECK(fade.KeptPixels() == 120U * 90U);
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {0, 0, 50, 40}, Width, Height));
    CHECK(fade.Pixels() == 50U * 40U);
    CHECK(fade.KeptPixels() == 120U * 90U);
    fade.Release(w.stage.scene, w.stage.node);

    // The first picture left the windows' pixels in the memory; a snapshot of no node over it
    // must be transparent everywhere, or they would show.
    w.Hide();
    const Surface bare = Painted(w.stage.scene);
    REQUIRE(fade.Capture(w.stage.scene, {}, {20, 30, 100, 80}, Width, Height));
    CHECK(fade.KeptPixels() == 120U * 90U);
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 255);
    CHECK(SamePixels(bare, Painted(w.stage.scene)));
    fade.Release(w.stage.scene, w.stage.node);

    // A bigger one replaces the storage; the biggest is kept, never more than the output.
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {0, 0, Width * 2, Height * 2}, Width, Height));
    CHECK(fade.KeptPixels() == static_cast<uint64_t>(Width) * Height);
    fade.Release(w.stage.scene, w.stage.node);
}

TEST_CASE("Trim gives the kept memory back, but never while a snapshot is held", "[effects]")
{
    Windows w;
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    fade.Trim();
    CHECK(fade.Held());
    CHECK(fade.KeptPixels() == 120U * 90U);
    fade.Release(w.stage.scene, w.stage.node);
    fade.Trim();
    CHECK(fade.KeptPixels() == 0);
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    fade.Release(w.stage.scene, w.stage.node);
}

TEST_CASE("a snapshot fades as a group: the opacity blends the whole picture once", "[effects]")
{
    Windows w;
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    w.Hide();
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 128);
    const Surface half = Painted(w.stage.scene);
    // Under the soft window's opaque green square, the overlap of both nodes: the group's blend
    // with the ground, not each window's.
    const uint32_t green = 0x00C000;
    for (const int shift : {16, 8, 0})
    {
        const int32_t exact = (static_cast<int32_t>(Channel(green, shift)) * 128 +
                               static_cast<int32_t>(Channel(Ground, shift)) * 127 + 127) /
                              255;
        const int32_t got = static_cast<int32_t>(Channel(half.PixelAt(60 + 25, 55 + 25), shift));
        INFO("shift " << shift);
        CHECK(std::abs(got - exact) <= 2);
    }
    // Where nothing was drawn the ground shows unchanged.
    CHECK(half.PixelAt(25, 35) == Ground);
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 0);
    w.stage.scene.SetVisible(w.stage.node, true);
    CHECK(Painted(w.stage.scene).PixelAt(60 + 25, 55 + 25) == Ground);
    fade.Release(w.stage.scene, w.stage.node);
}

TEST_CASE("moving and fading a snapshot damages its old and new places only, and the picture is "
          "the whole's",
          "[effects]")
{
    std::mt19937 random(23);
    Windows w;
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    w.Hide();
    Surface target(Width, Height);
    target.Fill(0);
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 255);
    w.stage.scene.Paint(&target);
    int32_t x = 20;
    int32_t y = 30;
    for (int step = 0; step < 60; ++step)
    {
        const int32_t old_x = x;
        const int32_t old_y = y;
        x = static_cast<int32_t>(random() % 220) - 20;
        y = static_cast<int32_t>(random() % 160) - 20;
        const auto opacity = static_cast<uint8_t>(random() % 256);
        fade.Show(w.stage.scene, w.stage.node, x, y, opacity);
        const Graphics::Region& damage = w.stage.scene.Damaged();
        for (int32_t py = 0; py < Height; py += 3)
        {
            for (int32_t px = 0; px < Width; px += 3)
            {
                const bool in_old = px >= old_x && px < old_x + 120 && py >= old_y && py < old_y + 90;
                const bool in_new = px >= x && px < x + 120 && py >= y && py < y + 90;
                if (damage.Contains(px, py))
                {
                    REQUIRE((in_old || in_new));
                }
            }
        }
        w.stage.scene.Paint(&target);

        Windows fresh;
        Desktop::SnapshotFade again;
        REQUIRE(again.Capture(fresh.stage.scene, fresh.Nodes(), {20, 30, 120, 90}, Width, Height));
        fresh.Hide();
        again.Show(fresh.stage.scene, fresh.stage.node, x, y, opacity);
        REQUIRE(SamePixels(target, Painted(fresh.stage.scene)));
        again.Release(fresh.stage.scene, fresh.stage.node);
    }
    fade.Release(w.stage.scene, w.stage.node);
}

TEST_CASE("the snapshot's node is in the Effect layer: over the windows, never hit", "[effects]")
{
    Windows w;
    Desktop::SnapshotFade fade;
    REQUIRE(fade.Capture(w.stage.scene, w.Nodes(), {20, 30, 120, 90}, Width, Height));
    fade.Show(w.stage.scene, w.stage.node, 20, 30, 255);
    CHECK(w.stage.scene.NodeAt(40, 50) == w.first);
    CHECK(w.stage.scene.NodeAt(70, 65) == w.second);
    fade.Release(w.stage.scene, w.stage.node);
}

TEST_CASE("an outline flight is the accent border and its shape is the border's strips",
          "[effects]")
{
    Stage stage;
    Desktop::OutlineFlight flight;
    const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    flight.Show(stage.scene, stage.node, {40, 50, 120, 80}, theme);
    CHECK(flight.Shown());
    const Surface picture = Painted(stage.scene);
    const uint32_t accent = theme.accent | 0xFF000000U;
    // The edges' middles are the accent, the inside and the outside are the ground.
    CHECK((picture.PixelAt(100, 50) | 0xFF000000U) == accent);
    CHECK((picture.PixelAt(100, 51) | 0xFF000000U) == accent);
    CHECK((picture.PixelAt(100, 129) | 0xFF000000U) == accent);
    CHECK((picture.PixelAt(40, 90) | 0xFF000000U) == accent);
    CHECK((picture.PixelAt(159, 90) | 0xFF000000U) == accent);
    CHECK(picture.PixelAt(100, 52) == Ground);
    CHECK(picture.PixelAt(100, 49) == Ground);
    CHECK(picture.PixelAt(100, 90) == Ground);
    CHECK(picture.PixelAt(39, 90) == Ground);
    // The corner is rounded: the square's own corner is not drawn.
    CHECK(picture.PixelAt(40, 50) == Ground);

    // The shape is four strips as wide as the radius; a small rectangle is all shape.
    const Graphics::Region ring = Desktop::OutlineFlight::ShapeOf(120, 80);
    CHECK(ring.Contains(0, 0));
    CHECK(ring.Contains(119, 79));
    CHECK(ring.Contains(60, 5));
    CHECK(ring.Contains(5, 40));
    CHECK_FALSE(ring.Contains(60, 40));
    CHECK_FALSE(ring.Contains(UI::RadiusMedium, UI::RadiusMedium));
    CHECK(ring.RectangleCount() == 4);
    CHECK(Desktop::OutlineFlight::ShapeOf(12, 40).Contains(6, 20));
    CHECK(Desktop::OutlineFlight::ShapeOf(40, 12).Contains(20, 6));

    flight.Hide(stage.scene, stage.node);
    CHECK_FALSE(flight.Shown());
    CHECK(Painted(stage.scene).PixelAt(100, 50) == Ground);
    // No area is no flight.
    flight.Show(stage.scene, stage.node, {10, 10, 0, 30}, theme);
    CHECK_FALSE(flight.Shown());
}

TEST_CASE("a moving and growing flight damages only its old and new border, and paints as a whole "
          "scene does",
          "[effects]")
{
    std::mt19937 random(31);
    Stage stage;
    Desktop::OutlineFlight flight;
    const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    Surface target(Width, Height);
    target.Fill(0);
    stage.scene.Paint(&target);
    Graphics::Rectangle old{0, 0, 0, 0};
    for (int step = 0; step < 80; ++step)
    {
        const Graphics::Rectangle now{static_cast<int32_t>(random() % 200),
                                      static_cast<int32_t>(random() % 150),
                                      1 + static_cast<int32_t>(random() % 140),
                                      1 + static_cast<int32_t>(random() % 100)};
        flight.Show(stage.scene, stage.node, now, theme);
        const Graphics::Region& damage = stage.scene.Damaged();
        const Graphics::Region ring_old = Desktop::OutlineFlight::ShapeOf(old.width, old.height);
        const Graphics::Region ring_new = Desktop::OutlineFlight::ShapeOf(now.width, now.height);
        for (int32_t y = 0; y < Height; ++y)
        {
            for (int32_t x = 0; x < Width; ++x)
            {
                if (damage.Contains(x, y))
                {
                    const bool in_old = ring_old.Contains(x - old.x, y - old.y);
                    const bool in_new = ring_new.Contains(x - now.x, y - now.y);
                    INFO("pixel " << x << "," << y << " step " << step);
                    REQUIRE((in_old || in_new));
                }
            }
        }
        stage.scene.Paint(&target);
        Stage fresh;
        Desktop::OutlineFlight again;
        again.Show(fresh.scene, fresh.node, now, theme);
        REQUIRE(std::equal(target.Pixels(), target.Pixels() + static_cast<size_t>(Width) * Height,
                           Painted(fresh.scene).Pixels()));
        old = now;
    }
}

TEST_CASE("the preview's border and the flight's ring are 4 px at 200%, with a shape to match",
          "[effects]")
{
    const UI::Theme theme = ThemeOf(UI::ThemeId::Dusk);
    Stage stage;
    Desktop::SnapPreview preview;
    preview.Show(stage.scene, stage.node, {10, 20, 200, 100}, theme, 2000);
    const Surface picture = Painted(stage.scene);
    auto at = [&](int32_t x, int32_t y) { return picture.PixelAt(10 + x, 20 + y) | 0xFF000000U; };
    for (const int32_t offset : {0, 1, 2, 3})
    {
        CHECK(at(100, offset) == theme.accent);
        CHECK(at(offset, 50) == theme.accent);
    }
    CHECK(at(100, 4) != theme.accent);

    const Graphics::Region ring = Desktop::OutlineFlight::ShapeOf(120, 80, 2000);
    CHECK(ring.Contains(60, 11));
    CHECK_FALSE(ring.Contains(60, 12));
    CHECK(Desktop::OutlineFlight::ShapeOf(24, 40, 2000).Contains(12, 20));
}
