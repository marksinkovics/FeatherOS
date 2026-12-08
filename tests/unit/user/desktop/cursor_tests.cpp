#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/cursor.h"
#include "user/desktop/scene/scene.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <random>
#include <vector>

using namespace FeatherOS;
using namespace FeatherOS::Desktop;
using Graphics::Rectangle;
using Graphics::Surface;

namespace
{

constexpr uint32_t Mask24 = 0x00FFFFFFU;

void UseRealFile()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

uint32_t Noise(int32_t x, int32_t y, uint32_t seed)
{
    uint32_t value = static_cast<uint32_t>(x) * 73856093U ^ static_cast<uint32_t>(y) * 19349663U ^
                     seed * 83492791U;
    value ^= value >> 13;
    value *= 0x5BD1E995U;
    value ^= value >> 15;
    return value & Mask24;
}

void FillNoise(Surface& surface, uint32_t seed)
{
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            surface.Pixels()[y * surface.Width() + x] = Noise(x, y, seed);
        }
    }
}

void FillRect(Surface& surface, const Rectangle& area, uint32_t color)
{
    for (int32_t y = std::max(0, area.y); y < std::min(surface.Height(), area.y + area.height);
         ++y)
    {
        for (int32_t x = std::max(0, area.x); x < std::min(surface.Width(), area.x + area.width);
             ++x)
        {
            surface.Pixels()[y * surface.Width() + x] = color;
        }
    }
}

bool Inside(const Rectangle& area, int32_t x, int32_t y)
{
    return x >= area.x && x < area.x + area.width && y >= area.y && y < area.y + area.height;
}

bool Equal(const Surface& first, const Surface& second)
{
    if (first.Width() != second.Width() || first.Height() != second.Height())
    {
        return false;
    }
    for (int32_t y = 0; y < first.Height(); ++y)
    {
        for (int32_t x = 0; x < first.Width(); ++x)
        {
            if ((first.PixelAt(x, y) & Mask24) != (second.PixelAt(x, y) & Mask24))
            {
                return false;
            }
        }
    }
    return true;
}

// Pixels that differ between the two and are in none of the rectangles.
int Uncovered(const Surface& before, const Surface& after, std::initializer_list<Rectangle> areas)
{
    int count = 0;
    for (int32_t y = 0; y < before.Height(); ++y)
    {
        for (int32_t x = 0; x < before.Width(); ++x)
        {
            if ((before.PixelAt(x, y) & Mask24) == (after.PixelAt(x, y) & Mask24))
            {
                continue;
            }
            bool covered = false;
            for (const Rectangle& area : areas)
            {
                covered = covered || Inside(area, x, y);
            }
            count += covered ? 0 : 1;
        }
    }
    return count;
}

struct Look
{
    bool visible = true;
    UI::PointerId shape = UI::PointerId::Arrow;
    int32_t x = 0;
    int32_t y = 0;
    int32_t size = 24;
    Graphics::Color accent = Graphics::Rgb(0x30, 0x80, 0xF0);
    uint32_t frame = 0;
};

void Apply(Cursor& cursor, const Look& look)
{
    cursor.SetVisible(look.visible);
    cursor.SetPosition(look.x, look.y);
    cursor.SetShape(look.shape);
    cursor.SetSize(look.size);
    cursor.SetAccent(look.accent);
    cursor.SetFrame(look.frame);
}

// The pointer drawn by the art on a copy, unclipped to its square.
Surface Expected(const Surface& model, const Look& look)
{
    Surface picture = model;
    if (look.visible)
    {
        Graphics::Canvas canvas(picture);
        UI::DrawPointer(canvas, look.shape, look.x, look.y, look.size, look.accent, look.frame);
    }
    return picture;
}

Rectangle Square(const Look& look, int32_t width, int32_t height)
{
    if (!look.visible)
    {
        return {0, 0, 0, 0};
    }
    const UI::PointerPoint hotspot = UI::PointerHotspot(look.shape, look.size);
    const int64_t left = std::max<int64_t>(0, look.x - hotspot.x);
    const int64_t top = std::max<int64_t>(0, look.y - hotspot.y);
    const int64_t right = std::min<int64_t>(width, int64_t{look.x} - hotspot.x + look.size);
    const int64_t bottom = std::min<int64_t>(height, int64_t{look.y} - hotspot.y + look.size);
    if (right <= left || bottom <= top)
    {
        return {0, 0, 0, 0};
    }
    return {static_cast<int32_t>(left), static_cast<int32_t>(top),
            static_cast<int32_t>(right - left), static_cast<int32_t>(bottom - top)};
}

bool SameRectangle(const Rectangle& first, const Rectangle& second)
{
    const bool first_empty = first.width <= 0 || first.height <= 0;
    const bool second_empty = second.width <= 0 || second.height <= 0;
    if (first_empty || second_empty)
    {
        return first_empty == second_empty;
    }
    return first.x == second.x && first.y == second.y && first.width == second.width &&
           first.height == second.height;
}

} // namespace

TEST_CASE("a drawn pointer is restored to the exact pixels under it", "[cursor]")
{
    UseRealFile();
    constexpr int32_t Width = 100;
    constexpr int32_t Height = 80;
    Surface model(Width, Height);
    FillNoise(model, 1);
    const int32_t places[][2] = {{50, 40}, {0, 0},     {-10, -10},  {Width - 3, Height - 3},
                                 {Width + 50, 5},      {-30, 40},   {5, Height + 30},
                                 {Width - 1, Height - 1}, {Width, Height}, {1, 1}};
    for (const auto& place : places)
    {
        Surface back = model;
        Cursor cursor;
        Look look;
        look.x = place[0];
        look.y = place[1];
        Apply(cursor, look);
        const Rectangle drawn = cursor.Draw(&back);
        CHECK(SameRectangle(drawn, Square(look, Width, Height)));
        CHECK(Equal(back, Expected(model, look)));
        CHECK(Uncovered(model, back, {drawn}) == 0);
        const Rectangle restored = cursor.Restore(&back);
        CHECK(SameRectangle(restored, drawn));
        CHECK(Equal(back, model));
        CHECK(cursor.Restore(&back).width == 0);
    }
}

TEST_CASE("every pointer at every size draws inside its square", "[cursor]")
{
    UseRealFile();
    Surface model(120, 120);
    FillNoise(model, 2);
    for (uint32_t shape = 0; shape < UI::PointerCount; ++shape)
    {
        for (const int32_t size : {1, 7, 24, 32, 48, 128})
        {
            for (uint32_t frame = 0; frame < UI::PointerFrameCount(static_cast<UI::PointerId>(shape));
                 ++frame)
            {
                Surface back = model;
                Cursor cursor;
                Look look;
                look.shape = static_cast<UI::PointerId>(shape);
                look.size = size;
                look.frame = frame;
                look.x = 60;
                look.y = 60;
                Apply(cursor, look);
                const Rectangle drawn = cursor.Draw(&back);
                INFO("shape " << shape << " size " << size << " frame " << frame);
                CHECK(Equal(back, Expected(model, look)));
                CHECK(Uncovered(model, back, {drawn}) == 0);
                cursor.Restore(&back);
                CHECK(Equal(back, model));
            }
        }
    }
}

TEST_CASE("a hidden pointer, a missing target and a pointer off the screen draw nothing", "[cursor]")
{
    UseRealFile();
    Surface model(64, 64);
    FillNoise(model, 3);
    Surface back = model;
    Cursor cursor;
    Look look;
    look.x = 30;
    look.y = 30;

    SECTION("hidden")
    {
        look.visible = false;
        Apply(cursor, look);
        CHECK_FALSE(cursor.Changed());
        CHECK(cursor.Draw(&back).width == 0);
        CHECK(Equal(back, model));
        look.visible = true;
        Apply(cursor, look);
        CHECK(cursor.Changed());
        CHECK(cursor.Draw(&back).width > 0);
        CHECK_FALSE(cursor.Changed());
        look.visible = false;
        Apply(cursor, look);
        CHECK(cursor.Changed());
        CHECK(cursor.Restore(&back).width > 0);
        CHECK(cursor.Draw(&back).width == 0);
        CHECK(Equal(back, model));
        CHECK_FALSE(cursor.Changed());
    }
    SECTION("far off the screen without overflow")
    {
        for (const int32_t far : {std::numeric_limits<int32_t>::max(),
                                  std::numeric_limits<int32_t>::min(), 1 << 22, -(1 << 22)})
        {
            look.x = far;
            look.y = far;
            Apply(cursor, look);
            CHECK(cursor.Draw(&back).width == 0);
            CHECK(Equal(back, model));
            CHECK(cursor.Restore(&back).width == 0);
        }
    }
    SECTION("no target and a target that is not XRGB")
    {
        Apply(cursor, look);
        CHECK(cursor.Draw(nullptr).width == 0);
        Surface argb(64, 64, Graphics::PixelFormat::PremultipliedArgb);
        CHECK(cursor.Draw(&argb).width == 0);
        Surface invalid(0, 0);
        CHECK(cursor.Draw(&invalid).width == 0);
        CHECK(cursor.Restore(nullptr).width == 0);
    }
}

TEST_CASE("changed follows what would be drawn differently", "[cursor]")
{
    UseRealFile();
    Surface back(200, 200);
    Cursor cursor;
    Look look;
    look.x = 100;
    look.y = 100;
    Apply(cursor, look);
    CHECK(cursor.Changed());
    cursor.Draw(&back);
    CHECK_FALSE(cursor.Changed());

    cursor.SetPosition(101, 100);
    CHECK(cursor.Changed());
    cursor.Restore(&back);
    cursor.Draw(&back);
    CHECK_FALSE(cursor.Changed());
    cursor.SetShape(UI::PointerId::Text);
    CHECK(cursor.Changed());
    cursor.Restore(&back);
    cursor.Draw(&back);
    cursor.SetSize(32);
    CHECK(cursor.Changed());
    cursor.Restore(&back);
    cursor.Draw(&back);
    cursor.SetAccent(Graphics::Rgb(1, 2, 3));
    CHECK(cursor.Changed());
    cursor.Restore(&back);
    cursor.Draw(&back);
    CHECK_FALSE(cursor.Changed());

    cursor.SetFrame(5);
    CHECK_FALSE(cursor.Changed());
    cursor.SetShape(UI::PointerId::Working);
    cursor.Restore(&back);
    cursor.Draw(&back);
    cursor.SetFrame(UI::PointerFrameCount(UI::PointerId::Working) + 5);
    CHECK_FALSE(cursor.Changed());
    cursor.SetFrame(6);
    CHECK(cursor.Changed());
}

TEST_CASE("a size is limited to 1 and the largest", "[cursor]")
{
    UseRealFile();
    Surface back(500, 500);
    Cursor cursor;
    cursor.SetVisible(true);
    cursor.SetPosition(250, 250);
    cursor.SetSize(0);
    CHECK(cursor.Draw(&back).width == 1);
    cursor.SetSize(-5);
    cursor.Restore(&back);
    CHECK(cursor.Draw(&back).width == 1);
    cursor.SetSize(100000);
    cursor.Restore(&back);
    CHECK(cursor.Draw(&back).width == Cursor::MaxSize);
}

TEST_CASE("a target of another size drops the saved pixels instead of writing them", "[cursor]")
{
    UseRealFile();
    Surface first(100, 80);
    FillNoise(first, 4);
    Surface second(120, 90);
    FillNoise(second, 5);
    const Surface second_before = second;
    Cursor cursor;
    Look look;
    look.x = 50;
    look.y = 40;
    Apply(cursor, look);
    cursor.Draw(&first);
    CHECK(cursor.Restore(&second).width == 0);
    CHECK(Equal(second, second_before));
    CHECK(cursor.Changed());
    const Rectangle drawn = cursor.Draw(&second);
    CHECK(SameRectangle(drawn, Square(look, 120, 90)));
    CHECK(Equal(second, Expected(second_before, look)));
    cursor.Restore(&second);
    CHECK(Equal(second, second_before));
}

TEST_CASE("forget drops the saved pixels without writing them", "[cursor]")
{
    UseRealFile();
    Surface model(80, 80);
    FillNoise(model, 6);
    Surface back = model;
    Cursor cursor;
    Look look;
    look.x = 40;
    look.y = 40;
    Apply(cursor, look);
    cursor.Draw(&back);
    const Surface drawn = back;
    cursor.Forget();
    CHECK(cursor.Restore(&back).width == 0);
    CHECK(Equal(back, drawn));
    CHECK(cursor.Changed());
}

TEST_CASE("a draw without a restore puts the old pixels back and reports both places", "[cursor]")
{
    UseRealFile();
    Surface model(200, 200);
    FillNoise(model, 7);
    Surface back = model;
    Cursor cursor;
    Look look;
    look.x = 20;
    look.y = 20;
    Apply(cursor, look);
    const Rectangle first = cursor.Draw(&back);
    look.x = 150;
    look.y = 160;
    Apply(cursor, look);
    const Rectangle both = cursor.Draw(&back);
    CHECK(Equal(back, Expected(model, look)));
    CHECK(both.x <= first.x);
    CHECK(both.y <= first.y);
    CHECK(both.x + both.width >= Square(look, 200, 200).x + Square(look, 200, 200).width);
    CHECK(Uncovered(Expected(model, Look{.x = 20, .y = 20}), back, {both}) == 0);
}

TEST_CASE("the pointer works on a surface over memory it does not own", "[cursor]")
{
    UseRealFile();
    Surface model(90, 70);
    FillNoise(model, 8);
    std::vector<uint32_t> memory(90 * 70);
    for (int index = 0; index < 90 * 70; ++index)
    {
        memory[static_cast<size_t>(index)] = model.Pixels()[index];
    }
    Surface view = Surface::View(memory.data(), 90, 70);
    Cursor cursor;
    Look look;
    look.x = 85;
    look.y = 3;
    Apply(cursor, look);
    cursor.Draw(&view);
    CHECK(Equal(view, Expected(model, look)));
    cursor.Restore(&view);
    CHECK(Equal(view, model));
}

namespace
{

Look RandomLook(std::mt19937& random, int32_t width, int32_t height)
{
    Look look;
    look.visible = random() % 6 != 0;
    look.shape = static_cast<UI::PointerId>(random() % UI::PointerCount);
    static constexpr int32_t Sizes[] = {24, 32, 48, 5, 128};
    look.size = Sizes[random() % 5];
    look.x = static_cast<int32_t>(random() % static_cast<uint32_t>(width + 120)) - 60;
    look.y = static_cast<int32_t>(random() % static_cast<uint32_t>(height + 120)) - 60;
    look.frame = random() % 20;
    look.accent = Graphics::Rgb(random() & 0xFF, random() & 0xFF, random() & 0xFF);
    return look;
}

void RandomFrames(uint32_t seed, bool use_view)
{
    std::mt19937 random(seed);
    int32_t width = static_cast<int32_t>(30 + random() % 120);
    int32_t height = static_cast<int32_t>(30 + random() % 90);
    Surface model(width, height);
    FillNoise(model, seed);
    std::vector<uint32_t> memory;
    Surface back(0, 0);
    const auto make_back = [&]
    {
        if (use_view)
        {
            memory.assign(model.Pixels(), model.Pixels() + static_cast<size_t>(width) * height);
            back = Surface::View(memory.data(), width, height);
        }
        else
        {
            back = model;
        }
    };
    make_back();
    Cursor cursor;
    Look look = RandomLook(random, width, height);
    Apply(cursor, look);
    Look drawn_look = look;
    drawn_look.visible = false;
    Surface previous = back;

    for (int frame = 0; frame < 60; ++frame)
    {
        INFO("seed " << seed << " frame " << frame);
        if (random() % 40 == 0)
        {
            const int32_t old_width = width;
            const int32_t old_height = height;
            width = static_cast<int32_t>(30 + random() % 120);
            height = static_cast<int32_t>(30 + random() % 90);
            if (width == old_width && height == old_height)
            {
                cursor.Forget();
            }
            model = Surface(width, height);
            FillNoise(model, seed + 1000U * static_cast<uint32_t>(frame));
            make_back();
            previous = back;
            drawn_look.visible = false;
            CHECK(cursor.Restore(&back).width == 0);
        }
        else
        {
            const Rectangle restored = cursor.Restore(&back);
            CHECK(SameRectangle(restored, Square(drawn_look, width, height)));
            CHECK(Equal(back, model));
        }

        const Surface restored_picture = back;
        Rectangle painted = {0, 0, 0, 0};
        if (random() % 2 == 0)
        {
            painted = {static_cast<int32_t>(random() % static_cast<uint32_t>(width)) - 10,
                       static_cast<int32_t>(random() % static_cast<uint32_t>(height)) - 10,
                       static_cast<int32_t>(1 + random() % 60), static_cast<int32_t>(1 + random() % 60)};
            const uint32_t color = random() & Mask24;
            FillRect(back, painted, color);
            FillRect(model, painted, color);
        }
        if (random() % 3 != 0)
        {
            look = RandomLook(random, width, height);
            Apply(cursor, look);
        }
        const Surface painted_picture = back;

        const Rectangle drawn = cursor.Draw(&back);
        CHECK(SameRectangle(drawn, Square(look, width, height)));
        CHECK(Equal(back, Expected(model, look)));
        CHECK(Uncovered(painted_picture, back, {drawn}) == 0);
        CHECK(Uncovered(restored_picture, painted_picture, {painted}) == 0);
        CHECK(Uncovered(previous, back,
                        {Square(drawn_look, width, height), painted, drawn}) == 0);
        CHECK_FALSE(cursor.Changed());

        previous = back;
        drawn_look = look;
    }
}

} // namespace

TEST_CASE("random frames restore the exact pixels and damage exactly what changed", "[cursor]")
{
    UseRealFile();
    for (uint32_t seed = 1; seed <= 120; ++seed)
    {
        RandomFrames(seed, seed % 2 == 0);
    }
}

TEST_CASE("without the art file the pointer is an empty box and still restores", "[cursor]")
{
    REQUIRE(UI::LoadArt("/nonexistent/outlines.fvo") != Graphics::OutlineStatus::Ok);
    for (uint32_t seed = 500; seed < 520; ++seed)
    {
        RandomFrames(seed, false);
    }
    UseRealFile();
}

TEST_CASE("a pointer drawn over a painted scene and restored before each paint equals a full paint",
          "[cursor]")
{
    UseRealFile();
    constexpr int32_t Width = 160;
    constexpr int32_t Height = 120;
    Surface wallpaper(Width, Height);
    FillNoise(wallpaper, 9);
    Surface window(60, 40);
    FillNoise(window, 10);

    Scene scene;
    scene.SetOutput(Width, Height);
    const NodeId background = scene.Add(Layer::Background);
    scene.SetSource(background, &wallpaper);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &window);
    scene.SetPosition(node, 20, 20);

    Scene reference;
    reference.SetOutput(Width, Height);
    const NodeId reference_background = reference.Add(Layer::Background);
    reference.SetSource(reference_background, &wallpaper);
    const NodeId reference_node = reference.Add(Layer::Normal);
    reference.SetSource(reference_node, &window);

    Surface back(Width, Height);
    Cursor cursor;
    std::mt19937 random(77);
    for (int frame = 0; frame < 300; ++frame)
    {
        const int32_t x = static_cast<int32_t>(random() % 140) + 10;
        const int32_t y = static_cast<int32_t>(random() % 100) + 10;
        if (random() % 3 == 0)
        {
            const int32_t window_x = static_cast<int32_t>(random() % 140) - 20;
            const int32_t window_y = static_cast<int32_t>(random() % 100) - 20;
            scene.SetPosition(node, window_x, window_y);
            reference.SetPosition(reference_node, window_x, window_y);
        }
        cursor.SetVisible(true);
        cursor.SetPosition(x, y);

        cursor.Restore(&back);
        scene.Paint(&back);
        cursor.Draw(&back);

        Surface full(Width, Height);
        reference.SetOutput(Width, Height);
        reference.Paint(&full);
        REQUIRE(Equal(back, Expected(full, Look{.x = x, .y = y})));
    }
}
