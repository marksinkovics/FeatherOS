#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/stage.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"

#include <cstdint>
#include <random>
#include <vector>

using namespace FeatherOS;
using namespace FeatherOS::Desktop;
using Graphics::Rectangle;
using Graphics::Region;
using Graphics::Surface;

namespace
{

constexpr uint32_t Mask24 = 0x00FFFFFFU;
constexpr int32_t Width = 200;
constexpr int32_t Height = 140;

void UseRealFile()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

bool Equal(const Surface& first, const Surface& second)
{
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

// Pixels that differ and lie outside the region.
int Uncovered(const Surface& before, const Surface& after, const Region& region)
{
    int count = 0;
    for (int32_t y = 0; y < before.Height(); ++y)
    {
        for (int32_t x = 0; x < before.Width(); ++x)
        {
            if ((before.PixelAt(x, y) & Mask24) != (after.PixelAt(x, y) & Mask24) &&
                !region.Contains(x, y))
            {
                ++count;
            }
        }
    }
    return count;
}

void Place(Stage& stage, int32_t x, int32_t y)
{
    stage.GetCursor().SetVisible(true);
    stage.GetCursor().SetPosition(x, y);
}

Surface Fresh(int32_t x, int32_t y, bool pointer, UI::ThemeId theme = UI::ThemeId::Dusk)
{
    Stage stage;
    stage.SetOutput(Width, Height);
    stage.SetTheme(theme, UI::AccentId::Default);
    if (pointer)
    {
        Place(stage, x, y);
    }
    Surface target(Width, Height);
    stage.Compose(&target);
    return target;
}

} // namespace

TEST_CASE("stage: the first compose is the whole output", "[desktop][stage]")
{
    UseRealFile();
    Stage stage;
    stage.SetOutput(Width, Height);
    REQUIRE(stage.Pending());
    Surface target(Width, Height);
    const Region changed = stage.Compose(&target);
    CHECK(changed.Contains(0, 0));
    CHECK(changed.Contains(Width - 1, Height - 1));
    CHECK_FALSE(stage.Pending());
    CHECK(Equal(target, Fresh(0, 0, false)));
}

TEST_CASE("stage: a pointer is hidden until it is wanted", "[desktop][stage]")
{
    UseRealFile();
    Stage stage;
    stage.SetOutput(Width, Height);
    Surface target(Width, Height);
    stage.Compose(&target);
    Place(stage, 80, 60);
    CHECK(stage.Pending());
    stage.Compose(&target);
    CHECK_FALSE(Equal(target, Fresh(0, 0, false)));
    stage.GetCursor().SetVisible(false);
    CHECK(stage.Pending());
    stage.Compose(&target);
    CHECK(Equal(target, Fresh(0, 0, false)));
}

TEST_CASE("stage: moving the pointer repaints exactly what changed", "[desktop][stage]")
{
    UseRealFile();
    std::mt19937 random(7);
    Stage stage;
    stage.SetOutput(Width, Height);
    Surface target(Width, Height);
    stage.Compose(&target);
    for (int round = 0; round < 40; ++round)
    {
        const int32_t x = static_cast<int32_t>(random() % (Width + 60)) - 30;
        const int32_t y = static_cast<int32_t>(random() % (Height + 60)) - 30;
        Surface before = target;
        Place(stage, x, y);
        const Region changed = stage.Compose(&target);
        CHECK(Uncovered(before, target, changed) == 0);
        CHECK(Equal(target, Fresh(x, y, true)));
    }
}

TEST_CASE("stage: the pointer visits the corners and edges one axis at a time",
          "[desktop][stage]")
{
    UseRealFile();
    Stage stage;
    stage.SetOutput(Width, Height);
    Surface target(Width, Height);
    stage.Compose(&target);
    constexpr int32_t Right = Width - 1;
    constexpr int32_t Bottom = Height - 1;
    const int32_t path[][2] = {{Width / 2, Height / 2}, {0, 0},         {Right, 0},
                               {Right, Bottom},         {0, Bottom},    {0, 0},
                               {Right, Bottom},         {Right, 0},     {Width / 2, Bottom}};
    for (const auto& point : path)
    {
        Surface before = target;
        Place(stage, point[0], point[1]);
        const Region changed = stage.Compose(&target);
        CHECK(Uncovered(before, target, changed) == 0);
        CHECK(Equal(target, Fresh(point[0], point[1], true)));
    }
}

TEST_CASE("stage: damage under the pointer keeps the pointer on top", "[desktop][stage]")
{
    UseRealFile();
    Stage stage;
    stage.SetOutput(Width, Height);
    Surface target(Width, Height);
    Place(stage, 100, 70);
    stage.Compose(&target);
    Surface patch(40, 40);
    patch.Fill(0x336699);
    const NodeId node = stage.GetScene().Add(Layer::Normal);
    stage.GetScene().SetSource(node, &patch);
    stage.GetScene().SetPosition(node, 90, 60);
    Surface before = target;
    const Region changed = stage.Compose(&target);
    CHECK(Uncovered(before, target, changed) == 0);

    Stage reference;
    reference.SetOutput(Width, Height);
    const NodeId same = reference.GetScene().Add(Layer::Normal);
    reference.GetScene().SetSource(same, &patch);
    reference.GetScene().SetPosition(same, 90, 60);
    Place(reference, 100, 70);
    Surface expected(Width, Height);
    reference.Compose(&expected);
    CHECK(Equal(target, expected));

    stage.GetScene().SetPosition(node, 10, 10);
    stage.Compose(&target);
    reference.GetScene().SetPosition(same, 10, 10);
    reference.Compose(&expected);
    CHECK(Equal(target, expected));
}

TEST_CASE("stage: a new size or theme redraws the wallpaper", "[desktop][stage]")
{
    UseRealFile();
    Stage stage;
    stage.SetOutput(Width, Height);
    Surface target(Width, Height);
    Place(stage, 50, 50);
    stage.Compose(&target);

    stage.SetTheme(UI::ThemeId::ContrastLight, UI::AccentId::Default);
    CHECK(stage.Pending());
    stage.Compose(&target);
    CHECK(Equal(target, Fresh(50, 50, true, UI::ThemeId::ContrastLight)));
    CHECK_FALSE(Equal(target, Fresh(50, 50, true)));

    stage.SetOutput(Width + 20, Height - 20);
    Surface bigger(Width + 20, Height - 20);
    stage.Compose(&bigger);
    Stage reference;
    reference.SetOutput(Width + 20, Height - 20);
    reference.SetTheme(UI::ThemeId::ContrastLight, UI::AccentId::Default);
    Place(reference, 50, 50);
    Surface expected(Width + 20, Height - 20);
    reference.Compose(&expected);
    CHECK(Equal(bigger, expected));
}

TEST_CASE("stage: without the art file the desk colour and an empty box", "[desktop][stage]")
{
    REQUIRE(UI::LoadArt("/nonexistent/outlines.fvo") != Graphics::OutlineStatus::Ok);
    Stage stage;
    stage.SetOutput(Width, Height);
    Place(stage, 100, 70);
    Surface target(Width, Height);
    const Region changed = stage.Compose(&target);
    CHECK(changed.Contains(0, 0));
    const uint32_t desk = UI::BaseTheme(UI::ThemeId::Dusk).desk & Mask24;
    CHECK((target.PixelAt(0, 0) & Mask24) == desk);
    CHECK((target.PixelAt(Width - 1, Height - 1) & Mask24) == desk);
    UseRealFile();
}

TEST_CASE("stage: the plain wallpaper is the theme's desk colour and nothing else", "[stage]")
{
    UseRealFile();
    Stage stage;
    stage.SetOutput(Width, Height);
    stage.SetTheme(UI::ThemeId::Ember, UI::AccentId::Teal);
    Surface drawn(Width, Height);
    stage.Compose(&drawn);
    const Graphics::Color desk =
        UI::WithAccent(UI::BaseTheme(UI::ThemeId::Ember), UI::AccentId::Teal).desk;
    // The feather is drawn: not every pixel is the desk's.
    bool feather = false;
    for (int32_t y = 0; y < Height && !feather; ++y)
    {
        for (int32_t x = 0; x < Width; ++x)
        {
            feather = feather || (drawn.PixelAt(x, y) & Mask24) != (desk & Mask24);
        }
    }
    CHECK(feather);

    stage.SetPlainWallpaper(true);
    CHECK(stage.Pending());
    Surface plain(Width, Height);
    const Region changed = stage.Compose(&plain);
    CHECK(changed.Contains(Width / 2, Height / 2));
    for (int32_t y = 0; y < Height; ++y)
    {
        for (int32_t x = 0; x < Width; ++x)
        {
            REQUIRE((plain.PixelAt(x, y) & Mask24) == (desk & Mask24));
        }
    }

    SECTION("the same again changes nothing, and false brings the feather back")
    {
        stage.SetPlainWallpaper(true);
        CHECK_FALSE(stage.Pending());
        stage.SetPlainWallpaper(false);
        CHECK(stage.Pending());
        Surface again(Width, Height);
        stage.Compose(&again);
        CHECK(Equal(again, drawn));
    }
}
