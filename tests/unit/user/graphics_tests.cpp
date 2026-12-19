#include <catch2/catch_test_macros.hpp>

#include "libc/include/featheros/framebuffer.h"
#include "user/gfx_check.h"
#include "user/graphics/display.h"
#include "user/graphics/display_backend.h"
#include "user/graphics/font.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
using Graphics::Display;
using Graphics::DirtyRegion;
using Graphics::Event;
using Graphics::EventKind;
using Graphics::Modes;
using Graphics::Status;
using Graphics::Surface;

namespace
{

constexpr uint32_t Red = 0xFF0000;
constexpr uint32_t Green = 0x00FF00;
constexpr uint32_t Blue = 0x0000FF;

size_t Count(const Surface& surface, uint32_t color)
{
    size_t count = 0;
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            count += surface.PixelAt(x, y) == color ? 1 : 0;
        }
    }
    return count;
}

} // namespace

TEST_CASE("a surface has the size it was asked for or none", "[graphics]")
{
    const Surface surface(5, 3);
    REQUIRE(surface.Valid());
    CHECK(surface.Width() == 5);
    CHECK(surface.Height() == 3);
    CHECK(Count(surface, 0) == 15);
    for (const auto& [width, height] : std::vector<std::pair<int32_t, int32_t>>{
             {0, 4}, {4, 0}, {-1, 4}, {4, -1}, {Graphics::MaximumDimension + 1, 1}})
    {
        const Surface refused(width, height);
        CHECK_FALSE(refused.Valid());
        CHECK(refused.Width() == 0);
        CHECK(refused.PixelAt(0, 0) == 0);
    }
}

TEST_CASE("a surface copies deeply and moves its pixels", "[graphics]")
{
    Surface original(4, 4);
    original.Fill(Red);
    Surface copy(original);
    copy.FillRectangle(0, 0, 2, 2, Blue);
    CHECK(Count(original, Red) == 16);
    CHECK(Count(copy, Blue) == 4);

    Surface assigned(1, 1);
    assigned = original;
    CHECK(assigned.Width() == 4);
    CHECK(Count(assigned, Red) == 16);

    Surface moved(static_cast<Surface&&>(copy));
    CHECK(moved.Valid());
    CHECK_FALSE(copy.Valid());
    CHECK(Count(moved, Blue) == 4);
    Surface other(2, 2);
    other = static_cast<Surface&&>(moved);
    CHECK(other.Width() == 4);
    CHECK_FALSE(moved.Valid());
}

TEST_CASE("fills stay inside the surface", "[graphics]")
{
    Surface surface(10, 8);
    surface.Fill(Red);
    CHECK(Count(surface, Red) == 80);

    SECTION("a rectangle across the top left corner")
    {
        surface.FillRectangle(-3, -2, 5, 4, Green);
        CHECK(Count(surface, Green) == 2 * 2);
        CHECK(surface.PixelAt(1, 1) == Green);
        CHECK(surface.PixelAt(2, 1) == Red);
        CHECK(surface.PixelAt(1, 2) == Red);
    }
    SECTION("a rectangle across the bottom right corner")
    {
        surface.FillRectangle(8, 6, 100, 100, Green);
        CHECK(Count(surface, Green) == 2 * 2);
    }
    SECTION("a rectangle outside, empty or negative draws nothing")
    {
        surface.FillRectangle(10, 0, 4, 4, Green);
        surface.FillRectangle(0, 8, 4, 4, Green);
        surface.FillRectangle(-4, 0, 4, 4, Green);
        surface.FillRectangle(0, -4, 4, 4, Green);
        surface.FillRectangle(2, 2, 0, 3, Green);
        surface.FillRectangle(2, 2, 3, -1, Green);
        CHECK(Count(surface, Green) == 0);
    }
    SECTION("extreme coordinates do not overflow")
    {
        surface.FillRectangle(INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX, Green);
        surface.FillRectangle(INT32_MIN, INT32_MIN, 10, 10, Green);
        CHECK(Count(surface, Green) == 0);
        surface.FillRectangle(INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX, Green);
        CHECK(Count(surface, Green) == 0);
        surface.FillRectangle(-5, -5, INT32_MAX, INT32_MAX, Green);
        CHECK(Count(surface, Green) == 80);
    }
    SECTION("the unused byte of a color is dropped")
    {
        surface.FillRectangle(0, 0, 1, 1, 0xAB123456);
        CHECK(surface.PixelAt(0, 0) == 0x123456);
    }
}

TEST_CASE("rectangle outlines", "[graphics]")
{
    Surface surface(8, 8);

    SECTION("a plain outline")
    {
        surface.DrawRectangle(1, 1, 5, 4, Green);
        CHECK(Count(surface, Green) == 2 * 5 + 2 * 2);
        CHECK(surface.PixelAt(1, 1) == Green);
        CHECK(surface.PixelAt(5, 4) == Green);
        CHECK(surface.PixelAt(3, 2) == 0);
    }
    SECTION("one pixel wide or high is a line")
    {
        surface.DrawRectangle(0, 0, 1, 4, Green);
        CHECK(Count(surface, Green) == 4);
        surface.DrawRectangle(2, 0, 4, 1, Blue);
        CHECK(Count(surface, Blue) == 4);
        surface.DrawRectangle(7, 7, 1, 1, Red);
        CHECK(Count(surface, Red) == 1);
    }
    SECTION("only the visible edges of a clipped outline")
    {
        surface.DrawRectangle(-2, -2, 5, 5, Green);
        CHECK(surface.PixelAt(2, 0) == Green);
        CHECK(surface.PixelAt(2, 2) == Green);
        CHECK(surface.PixelAt(0, 2) == Green);
        CHECK(surface.PixelAt(1, 1) == 0);
        CHECK(Count(surface, Green) == 3 + 2);
    }
    SECTION("an empty outline draws nothing")
    {
        surface.DrawRectangle(1, 1, 0, 3, Green);
        surface.DrawRectangle(1, 1, 3, -2, Green);
        CHECK(Count(surface, Green) == 0);
    }
}

TEST_CASE("blits copy and clip", "[graphics]")
{
    Surface sprite(4, 3);
    for (int32_t y = 0; y < 3; ++y)
    {
        for (int32_t x = 0; x < 4; ++x)
        {
            sprite.FillRectangle(x, y, 1, 1, static_cast<uint32_t>(0x100 + y * 4 + x));
        }
    }
    Surface target(6, 5);
    target.Fill(Red);

    SECTION("inside")
    {
        target.Blit(&sprite, 1, 1);
        CHECK(target.PixelAt(1, 1) == 0x100);
        CHECK(target.PixelAt(4, 3) == 0x100 + 11);
        CHECK(target.PixelAt(0, 1) == Red);
        CHECK(target.PixelAt(5, 1) == Red);
        CHECK(Count(target, Red) == 30 - 12);
    }
    SECTION("past the left and top edges shows the lower right of the sprite")
    {
        target.Blit(&sprite, -2, -1);
        CHECK(target.PixelAt(0, 0) == 0x100 + 4 + 2);
        CHECK(target.PixelAt(1, 1) == 0x100 + 8 + 3);
        CHECK(Count(target, Red) == 30 - 2 * 2);
    }
    SECTION("past the right and bottom edges shows the upper left of the sprite")
    {
        target.Blit(&sprite, 4, 3);
        CHECK(target.PixelAt(4, 3) == 0x100);
        CHECK(target.PixelAt(5, 4) == 0x100 + 4 + 1);
        CHECK(Count(target, Red) == 30 - 2 * 2);
    }
    SECTION("entirely outside, and a missing or empty source")
    {
        const Surface empty(0, 0);
        target.Blit(&sprite, 6, 0);
        target.Blit(&sprite, -4, 0);
        target.Blit(&sprite, 0, 5);
        target.Blit(&sprite, 0, -3);
        target.Blit(&sprite, INT32_MAX, INT32_MIN);
        target.Blit(nullptr, 0, 0);
        target.Blit(&empty, 0, 0);
        target.Blit(&target, 1, 1);
        CHECK(Count(target, Red) == 30);
    }
    SECTION("a transparent color leaves the target showing")
    {
        sprite.FillRectangle(1, 0, 2, 3, Green);
        target.BlitKeyed(&sprite, 1, 1, Green);
        CHECK(target.PixelAt(2, 1) == Red);
        CHECK(target.PixelAt(3, 3) == Red);
        CHECK(target.PixelAt(1, 1) == 0x100);
        CHECK(target.PixelAt(4, 1) == 0x100 + 3);
        CHECK(Count(target, Red) == 30 - 12 + 6);
    }
    SECTION("a transparent color is clipped with the blit and ignores the unused byte")
    {
        sprite.Fill(Green);
        sprite.FillRectangle(0, 0, 1, 1, Blue);
        target.BlitKeyed(&sprite, -1, -1, 0x7F000000 | Green);
        CHECK(Count(target, Blue) == 0);
        CHECK(Count(target, Red) == 30);
        target.BlitKeyed(&sprite, 0, 0, 0x7F000000 | Green);
        CHECK(Count(target, Blue) == 1);
        CHECK(Count(target, Red) == 29);
    }
}

TEST_CASE("part blits copy a rectangle of the source and clip it", "[graphics]")
{
    Surface sprite(4, 3);
    for (int32_t y = 0; y < 3; ++y)
    {
        for (int32_t x = 0; x < 4; ++x)
        {
            sprite.FillRectangle(x, y, 1, 1, static_cast<uint32_t>(0x100 + y * 4 + x));
        }
    }
    Surface target(6, 5);
    target.Fill(Red);

    SECTION("a part inside the source")
    {
        target.BlitPart(&sprite, 1, 1, 2, 2, 3, 2, false, 0);
        CHECK(target.PixelAt(3, 2) == 0x100 + 4 + 1);
        CHECK(target.PixelAt(4, 3) == 0x100 + 8 + 2);
        CHECK(target.PixelAt(2, 2) == Red);
        CHECK(target.PixelAt(5, 2) == Red);
        CHECK(Count(target, Red) == 30 - 4);
    }
    SECTION("the whole source is a plain blit")
    {
        Surface other(6, 5);
        other.Fill(Red);
        target.BlitPart(&sprite, 0, 0, 4, 3, 1, 1, false, 0);
        other.Blit(&sprite, 1, 1);
        CHECK(target.Checksum() == other.Checksum());
    }
    SECTION("a part past the source is cut to it and the position follows")
    {
        target.BlitPart(&sprite, -2, -1, 4, 3, 1, 1, false, 0);
        CHECK(target.PixelAt(3, 2) == 0x100);
        CHECK(target.PixelAt(4, 2) == 0x100 + 1);
        CHECK(target.PixelAt(3, 3) == 0x100 + 4);
        CHECK(Count(target, Red) == 30 - 4);
        target.Fill(Red);
        target.BlitPart(&sprite, 3, 2, 10, 10, 0, 0, false, 0);
        CHECK(target.PixelAt(0, 0) == 0x100 + 8 + 3);
        CHECK(Count(target, Red) == 29);
    }
    SECTION("a negative or off-surface position shows the matching part")
    {
        target.BlitPart(&sprite, 1, 0, 3, 3, -1, -1, false, 0);
        CHECK(target.PixelAt(0, 0) == 0x100 + 4 + 2);
        CHECK(target.PixelAt(1, 1) == 0x100 + 8 + 3);
        CHECK(Count(target, Red) == 30 - 2 * 2);
        target.Fill(Red);
        target.BlitPart(&sprite, 0, 0, 3, 3, 5, 4, false, 0);
        CHECK(target.PixelAt(5, 4) == 0x100);
        CHECK(Count(target, Red) == 29);
    }
    SECTION("nothing happens for empty, outside or invalid parts")
    {
        const Surface empty(0, 0);
        target.BlitPart(&sprite, 0, 0, 0, 3, 0, 0, false, 0);
        target.BlitPart(&sprite, 0, 0, 3, -1, 0, 0, false, 0);
        target.BlitPart(&sprite, 4, 0, 2, 2, 0, 0, false, 0);
        target.BlitPart(&sprite, 0, 3, 2, 2, 0, 0, false, 0);
        target.BlitPart(&sprite, -5, 0, 5, 3, 0, 0, false, 0);
        target.BlitPart(&sprite, 0, 0, 2, 2, 6, 0, false, 0);
        target.BlitPart(&sprite, 0, 0, 2, 2, -2, 0, false, 0);
        target.BlitPart(&sprite, 0, 0, 2, 2, 0, 5, false, 0);
        target.BlitPart(&sprite, 0, 0, 2, 2, INT32_MAX, INT32_MIN, false, 0);
        target.BlitPart(&sprite, INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX, 0, 0, false, 0);
        target.BlitPart(&sprite, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX, 0, 0, false, 0);
        target.BlitPart(nullptr, 0, 0, 2, 2, 0, 0, false, 0);
        target.BlitPart(&empty, 0, 0, 2, 2, 0, 0, false, 0);
        target.BlitPart(&target, 0, 0, 2, 2, 1, 1, false, 0);
        CHECK(Count(target, Red) == 30);
    }
    SECTION("a huge part is cut without overflowing")
    {
        target.BlitPart(&sprite, INT32_MIN + 1, 0, INT32_MAX, 3, 0, 0, false, 0);
        CHECK(Count(target, Red) == 30);
        target.BlitPart(&sprite, 0, 0, INT32_MAX, INT32_MAX, INT32_MAX - 1, 0, false, 0);
        CHECK(Count(target, Red) == 30);
        target.BlitPart(&sprite, 0, 0, INT32_MAX, INT32_MAX, 0, 0, false, 0);
        CHECK(Count(target, Red) == 30 - 12);
    }
    SECTION("a transparent color is skipped inside the clipped part")
    {
        sprite.FillRectangle(1, 1, 2, 1, Green);
        target.BlitPart(&sprite, 1, 0, 3, 3, 0, 0, true, 0x7F000000 | Green);
        CHECK(target.PixelAt(0, 0) == 0x101);
        CHECK(target.PixelAt(0, 1) == Red);
        CHECK(target.PixelAt(1, 1) == Red);
        CHECK(target.PixelAt(2, 1) == 0x100 + 4 + 3);
        CHECK(Count(target, Red) == 30 - 9 + 2);
        target.Fill(Red);
        target.BlitPart(&sprite, 1, 0, 3, 3, -1, -1, true, Green);
        CHECK(target.PixelAt(0, 0) == Red);
        CHECK(target.PixelAt(1, 0) == 0x100 + 4 + 3);
        CHECK(target.PixelAt(0, 1) == 0x100 + 8 + 2);
    }
}

TEST_CASE("the checksum follows the pixels", "[graphics]")
{
    Surface first(3, 2);
    Surface second(3, 2);
    CHECK(first.Checksum() == second.Checksum());
    first.FillRectangle(1, 1, 1, 1, Green);
    CHECK(first.Checksum() != second.Checksum());
    second.FillRectangle(1, 1, 1, 1, Green);
    CHECK(first.Checksum() == second.Checksum());
    Surface empty(0, 0);
    CHECK(empty.Checksum() == 2166136261U);
}

TEST_CASE("a checksum writes its picture into FEATHEROS_PICTURE_DUMP, and only then", "[graphics]")
{
    namespace Fs = std::filesystem;
    const Fs::path folder =
        Fs::temp_directory_path() / ("featheros_dump_" + std::to_string(::getpid()));
    Fs::remove_all(folder);
    Surface picture(3, 2);
    picture.Fill(0x102030);
    picture.FillRectangle(1, 1, 1, 1, Green);
    const char* saved = std::getenv("FEATHEROS_PICTURE_DUMP");
    const std::string kept = saved == nullptr ? "" : saved;

    ::unsetenv("FEATHEROS_PICTURE_DUMP");
    const uint32_t checksum = picture.Checksum();
    CHECK_FALSE(Fs::exists(folder));

    ::setenv("FEATHEROS_PICTURE_DUMP", folder.c_str(), 1);
    CHECK(picture.Checksum() == checksum);
    char name[32];
    std::snprintf(name, sizeof(name), "%08x.ppm", checksum);
    std::ifstream file(folder / name, std::ios::binary);
    REQUIRE(file.good());
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const std::string header = "P6\n3 2\n255\n";
    REQUIRE(bytes.size() == header.size() + 18);
    CHECK(bytes.substr(0, header.size()) == header);
    CHECK(static_cast<uint8_t>(bytes[header.size()]) == 0x10);
    CHECK(static_cast<uint8_t>(bytes[header.size() + 2]) == 0x30);
    const size_t middle = header.size() + (3 + 1) * 3;
    CHECK(static_cast<uint8_t>(bytes[middle + 1]) == (Green >> 8 & 0xFF));
    size_t files = 0;
    for (const auto& entry : Fs::directory_iterator(folder))
    {
        static_cast<void>(entry);
        ++files;
    }
    CHECK(files == 1);

    if (saved == nullptr)
    {
        ::unsetenv("FEATHEROS_PICTURE_DUMP");
    }
    else
    {
        ::setenv("FEATHEROS_PICTURE_DUMP", kept.c_str(), 1);
    }
    Fs::remove_all(folder);
}

TEST_CASE("the picture gfxcheck draws matches its independent checksum", "[graphics][font]")
{
    namespace Check = FeatherOS::User::GfxCheck;
    const std::string directory = FEATHEROS_FONT_DIRECTORY;
    const std::string sans_path = directory + "/sans-16.ffnt";
    const std::string mono_path = directory + "/mono-32.ffnt";
    Graphics::Font sans;
    Graphics::Font mono;
    REQUIRE(sans.Load(sans_path.c_str()) == FeatherOS::Text::FontStatus::Ok);
    REQUIRE(mono.Load(mono_path.c_str()) == FeatherOS::Text::FontStatus::Ok);
    Surface surface(Check::Width, Check::Height);
    surface.Fill(0x101820);
    surface.FillRectangle(4, 4, 30, 20, 0xC03030);
    surface.DrawRectangle(-2, -2, 20, 12, 0xFFFFFF);
    surface.DrawText(&sans, 6, 6, "Feather", 0xFFFF00);
    surface.DrawText(&mono, 12, 22, "OS", 0x00FF00);
    Surface sprite(8, 8);
    sprite.Fill(0xFF00FF);
    sprite.FillRectangle(2, 2, 4, 4, 0x00FFFF);
    surface.BlitKeyed(&sprite, 50, 30, 0xFF00FF);
    const uint32_t expected = Check::ExpectedChecksum(sans_path.c_str(), mono_path.c_str());
    CHECK(expected == 1038214569U);
    CHECK(surface.Checksum() == expected);
    CHECK(Check::ExpectedChecksum("/nonexistent", mono_path.c_str()) == 0);
    CHECK(Check::ExpectedChecksum(sans_path.c_str(), "/nonexistent") == 0);
}

namespace
{

struct Rectangles
{
    std::vector<Graphics::Rectangle> list;

    explicit Rectangles(const DirtyRegion& region)
    {
        for (uint32_t index = 0; index < region.Count(); ++index)
        {
            list.push_back(region.At(index));
        }
    }
};

bool Is(const Graphics::Rectangle& rectangle, int32_t x, int32_t y, int32_t width, int32_t height)
{
    return rectangle.x == x && rectangle.y == y && rectangle.width == width &&
           rectangle.height == height;
}

} // namespace

TEST_CASE("dirty rectangles are clipped, merged and capped", "[graphics]")
{
    DirtyRegion region(100, 80);
    CHECK(region.Count() == 0);

    SECTION("a rectangle is clipped to the bounds")
    {
        region.Add(-10, -10, 20, 20);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 10, 10));
    }
    SECTION("nothing outside, empty or negative is kept")
    {
        region.Add(100, 0, 5, 5);
        region.Add(0, 80, 5, 5);
        region.Add(-5, 0, 5, 5);
        region.Add(0, 0, 0, 5);
        region.Add(0, 0, 5, -5);
        region.Add(INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX);
        CHECK(region.Count() == 0);
    }
    SECTION("separate rectangles stay separate")
    {
        region.Add(0, 0, 10, 10);
        region.Add(20, 0, 10, 10);
        const Rectangles all(region);
        REQUIRE(all.list.size() == 2);
        CHECK(Is(all.list[0], 0, 0, 10, 10));
        CHECK(Is(all.list[1], 20, 0, 10, 10));
        CHECK(Is(region.At(2), 0, 0, 0, 0));
    }
    SECTION("overlapping rectangles become their bounding box")
    {
        region.Add(0, 0, 10, 10);
        region.Add(5, 5, 10, 10);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 15, 15));
    }
    SECTION("rectangles that touch are merged")
    {
        region.Add(0, 0, 10, 5);
        region.Add(10, 0, 5, 5);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 15, 5));
    }
    SECTION("a rectangle inside another changes nothing")
    {
        region.Add(0, 0, 30, 10);
        region.Add(5, 2, 3, 3);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 30, 10));
    }
    SECTION("a rectangle bridging two merges both")
    {
        region.Add(0, 0, 5, 5);
        region.Add(30, 0, 5, 5);
        region.Add(5, 0, 25, 5);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 35, 5));
    }
    SECTION("a merge that grows into a neighbor takes it in")
    {
        region.Add(0, 0, 4, 4);
        region.Add(10, 10, 4, 4);
        region.Add(3, 3, 8, 8);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 14, 14));
    }
    SECTION("past the capacity it is the whole of the bounds")
    {
        for (uint32_t index = 0; index < DirtyRegion::Capacity; ++index)
        {
            region.Add(static_cast<int32_t>(index) * 12, 0, 6, 6);
        }
        CHECK(region.Count() == DirtyRegion::Capacity);
        region.Add(0, 40, 2, 2);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 100, 80));
    }
    SECTION("once the rectangles cover half the bounds it is the whole of the bounds")
    {
        region.Add(0, 0, 100, 39);
        CHECK(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 100, 39));
        region.Add(0, 60, 100, 1);
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 100, 80));
    }
    SECTION("clearing and adding everything")
    {
        region.Add(0, 0, 3, 3);
        region.Clear();
        CHECK(region.Count() == 0);
        region.Add(0, 0, 3, 3);
        region.AddAll();
        REQUIRE(region.Count() == 1);
        CHECK(Is(region.At(0), 0, 0, 100, 80));
    }
}

TEST_CASE("a region with no bounds stays empty", "[graphics]")
{
    DirtyRegion region(0, 0);
    region.Add(0, 0, 10, 10);
    region.AddAll();
    CHECK(region.Count() == 0);
}

namespace
{

constexpr int ScreenWidth = 64;
constexpr int ScreenHeight = 48;

struct PresentCall
{
    const uint32_t* pixels;
    uint32_t stride;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
};

struct Kernel
{
    bool open_fails = false;
    int open_error = ENOENT;
    bool info_fails = false;
    bool acquire_fails = false;
    int acquire_error = EBUSY;
    bool present_fails = false;
    uint32_t console = 2;
    uint32_t dropped = 0;
    uint32_t width = ScreenWidth;
    uint32_t height = ScreenHeight;
    bool changeable = true;
    uint32_t modes_asked = 0;
    fb_mode mode_set = {};
    std::vector<uint8_t> queued;
    int read_error = 0;
    long read_length = -2;
    int poll_result = 1;
    int poll_error = 0;
    int polled_timeout = -1;
    int reads = 0;
    int polls = 0;
    int opened = 0;
    int closed = 0;
    int acquired = 0;
    uintptr_t acquire_flags = 0;
    int released = 0;
    std::vector<PresentCall> presents;
};

Kernel Fake;

int FakeOpen(const char* path)
{
    if (std::strcmp(path, "/dev/fb0") != 0)
    {
        errno = ENOENT;
        return -1;
    }
    if (Fake.open_fails)
    {
        errno = Fake.open_error;
        return -1;
    }
    ++Fake.opened;
    return 7;
}

int FakeControl(int descriptor, unsigned long request, void* argument)
{
    REQUIRE(descriptor == 7);
    switch (request)
    {
    case FB_GET_INFO:
    {
        if (Fake.info_fails)
        {
            errno = EIO;
            return -1;
        }
        auto* info = static_cast<fb_info*>(argument);
        *info = {Fake.width, Fake.height, Fake.console, Fake.dropped};
        return 0;
    }
    case FB_ACQUIRE:
        if (Fake.acquire_fails)
        {
            errno = Fake.acquire_error;
            return -1;
        }
        ++Fake.acquired;
        Fake.acquire_flags = reinterpret_cast<uintptr_t>(argument);
        return 0;
    case FB_PRESENT:
    {
        if (Fake.present_fails)
        {
            errno = EFAULT;
            return -1;
        }
        const auto* request_data = static_cast<const fb_present*>(argument);
        Fake.presents.push_back({request_data->pixels, request_data->stride, request_data->x,
                                 request_data->y, request_data->width, request_data->height});
        REQUIRE(request_data->flags == 0);
        return 0;
    }
    case FB_RELEASE:
        ++Fake.released;
        return 0;
    case FB_GET_MODES:
    {
        auto* modes = static_cast<fb_modes*>(argument);
        *modes = {};
        modes->count = 2;
        modes->changeable = Fake.changeable ? 1 : 0;
        modes->modes[0] = {1920, 1080};
        modes->modes[1] = {640, 480};
        ++Fake.modes_asked;
        return 0;
    }
    case FB_SET_MODE:
        Fake.mode_set = *static_cast<const fb_mode*>(argument);
        if (!Fake.changeable)
        {
            errno = EINVAL;
            return -1;
        }
        return 0;
    default:
        errno = ENOTTY;
        return -1;
    }
}

long FakeRead(int descriptor, void* buffer, size_t length)
{
    REQUIRE(descriptor == 7);
    ++Fake.reads;
    if (Fake.read_error != 0)
    {
        errno = Fake.read_error;
        return -1;
    }
    if (Fake.read_length != -2)
    {
        return Fake.read_length;
    }
    if (Fake.queued.empty())
    {
        errno = EAGAIN;
        return -1;
    }
    const size_t taken = std::min(Fake.queued.size(), length / sizeof(fb_event) * sizeof(fb_event));
    std::memcpy(buffer, Fake.queued.data(), taken);
    Fake.queued.erase(Fake.queued.begin(), Fake.queued.begin() + static_cast<long>(taken));
    return static_cast<long>(taken);
}

int FakePoll(int descriptor, int timeout_ms)
{
    REQUIRE(descriptor == 7);
    ++Fake.polls;
    Fake.polled_timeout = timeout_ms;
    if (Fake.poll_error != 0)
    {
        errno = Fake.poll_error;
        return -1;
    }
    return Fake.poll_result;
}

int FakeClose(int descriptor)
{
    REQUIRE(descriptor == 7);
    ++Fake.closed;
    return 0;
}

const Graphics::System FakeSystem = {FakeOpen, FakeControl, FakeRead, FakePoll, FakeClose};

void Queue(uint8_t kind, uint16_t code, uint8_t modifiers, uint32_t time_ms)
{
    const fb_event event = {code, kind, modifiers, time_ms};
    const auto* bytes = reinterpret_cast<const uint8_t*>(&event);
    Fake.queued.insert(Fake.queued.end(), bytes, bytes + sizeof(event));
}

} // namespace

TEST_CASE("a Resized event brings the display's surface to the new size", "[graphics]")
{
    Fake = Kernel{};
    Display display(&FakeSystem);
    REQUIRE(display.Open() == Status::Ok);
    CHECK(display.Width() == ScreenWidth);
    Fake.width = 100;
    Fake.height = 30;
    Queue(FB_EVENT_RESIZED, 0, 0, 5);
    Event event = {};
    REQUIRE(display.WaitEvent(0, &event) == Status::Ok);
    CHECK(event.kind == EventKind::Resized);
    CHECK(display.Width() == 100);
    CHECK(display.Height() == 30);
    CHECK(display.Screen()->Width() == 100);
    CHECK(display.Present() == Status::Ok);
    REQUIRE(Fake.presents.size() == 1);
    CHECK(Fake.presents[0].width == 100);
    CHECK(Fake.presents[0].height == 30);

    Fake.info_fails = true;
    Queue(FB_EVENT_RESIZED, 0, 0, 6);
    CHECK(display.WaitEvent(0, &event) == Status::InfoFailed);
    CHECK(display.Width() == 100);
}

TEST_CASE("a display lists its modes and asks for one", "[graphics]")
{
    Fake = Kernel{};
    Display display(&FakeSystem);
    Modes modes = {};
    CHECK(display.ListModes(&modes) == Status::NotOpen);
    REQUIRE(display.Open() == Status::Ok);
    REQUIRE(display.ListModes(&modes) == Status::Ok);
    CHECK(modes.count == 2);
    CHECK(modes.changeable);
    CHECK(modes.modes[0].width == 1920);
    CHECK(modes.modes[1].height == 480);
    CHECK(display.SetMode(640, 480) == Status::Ok);
    CHECK(Fake.mode_set.width == 640);
    Fake.changeable = false;
    CHECK(display.SetMode(1, 1) == Status::ModeFailed);
    CHECK(display.Error() == EINVAL);
    Modes single = {};
    REQUIRE(display.ListModes(&single) == Status::Ok);
    CHECK_FALSE(single.changeable);
}

TEST_CASE("a display opens and acquires the framebuffer", "[graphics]")
{
    Fake = Kernel{};
    Display display(&FakeSystem);
    CHECK_FALSE(display.IsOpen());
    CHECK(display.Present() == Status::NotOpen);
    CHECK(display.WaitEvent(0, nullptr) == Status::NotOpen);
    uint32_t dropped = 0;
    CHECK(display.DroppedEvents(&dropped) == Status::NotOpen);

    SECTION("success gives a screen of the reported size")
    {
        REQUIRE(display.Open() == Status::Ok);
        CHECK(display.IsOpen());
        CHECK(display.Width() == ScreenWidth);
        CHECK(display.Height() == ScreenHeight);
        CHECK(display.Console() == 2);
        CHECK(display.Screen()->Width() == ScreenWidth);
        CHECK(Fake.acquired == 1);
        CHECK(display.Open() == Status::Ok);
        CHECK(Fake.opened == 1);
    }
    SECTION("Open(flags) passes the flags to FB_ACQUIRE, and Open() passes none")
    {
        Fake.acquire_flags = 99;
        REQUIRE(display.Open() == Status::Ok);
        CHECK(Fake.acquire_flags == 0);
        display.Close();
        for (const uint32_t flags : {FB_ACQUIRE_RAW_KEYS, FB_ACQUIRE_KEEP_SCREEN,
                                     FB_ACQUIRE_RAW_KEYS | FB_ACQUIRE_KEEP_SCREEN})
        {
            REQUIRE(display.Open(flags) == Status::Ok);
            CHECK(Fake.acquire_flags == flags);
            CHECK(display.Open(0) == Status::Ok);
            CHECK(Fake.acquire_flags == flags);
            display.Close();
        }
        Fake.acquire_fails = true;
        Fake.acquire_error = EINVAL;
        CHECK(display.Open(FB_ACQUIRE_RAW_KEYS) == Status::AcquireFailed);
        CHECK(display.Error() == EINVAL);
        CHECK_FALSE(display.IsOpen());
    }
    SECTION("an open that fails")
    {
        Fake.open_fails = true;
        Fake.open_error = EACCES;
        CHECK(display.Open() == Status::OpenFailed);
        CHECK(display.Error() == EACCES);
        CHECK_FALSE(display.IsOpen());
    }
    SECTION("an info request that fails closes the file")
    {
        Fake.info_fails = true;
        CHECK(display.Open() == Status::InfoFailed);
        CHECK(display.Error() == EIO);
        CHECK(Fake.closed == 1);
        CHECK(Fake.released == 0);
    }
    SECTION("an acquire that fails closes the file without a release")
    {
        Fake.acquire_fails = true;
        Fake.acquire_error = ENOTTY;
        CHECK(display.Open() == Status::AcquireFailed);
        CHECK(display.Error() == ENOTTY);
        CHECK(Fake.closed == 1);
        CHECK(Fake.released == 0);
        CHECK_FALSE(display.IsOpen());
    }
}

TEST_CASE("a display releases the screen when it goes away", "[graphics]")
{
    Fake = Kernel{};
    {
        Display display(&FakeSystem);
        REQUIRE(display.Open() == Status::Ok);
    }
    CHECK(Fake.released == 1);
    CHECK(Fake.closed == 1);

    Display display(&FakeSystem);
    REQUIRE(display.Open() == Status::Ok);
    display.Close();
    display.Close();
    CHECK(Fake.released == 2);
    CHECK(Fake.closed == 2);
    CHECK_FALSE(display.IsOpen());
    CHECK(display.Open() == Status::Ok);
    CHECK(Fake.opened == 3);
}

TEST_CASE("a moved display keeps the screen and the moved-from one releases nothing", "[graphics]")
{
    Fake = Kernel{};
    {
        Display first(&FakeSystem);
        REQUIRE(first.Open() == Status::Ok);
        first.Screen()->Fill(0x123456);
        first.Invalidate(1, 2, 3, 4);
        Display second(static_cast<Display&&>(first));
        CHECK_FALSE(first.IsOpen());
        CHECK(second.IsOpen());
        CHECK(second.Console() == 2);
        CHECK(second.Screen()->PixelAt(5, 5) == 0x123456);
        REQUIRE(second.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].x == 1);
        CHECK(Fake.presents[0].height == 4);
    }
    CHECK(Fake.released == 1);
    CHECK(Fake.closed == 1);
}

TEST_CASE("a display presents the rectangles it was told about", "[graphics]")
{
    Fake = Kernel{};
    Display display(&FakeSystem);
    REQUIRE(display.Open() == Status::Ok);
    const uint32_t* pixels = display.Screen()->Pixels();

    SECTION("nothing dirty presents nothing")
    {
        CHECK(display.Present() == Status::Ok);
        CHECK(Fake.presents.empty());
    }
    SECTION("a rectangle is presented from its place in the surface")
    {
        display.Invalidate(5, 3, 10, 4);
        CHECK(display.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        const PresentCall& call = Fake.presents[0];
        CHECK(call.pixels == pixels + 3 * ScreenWidth + 5);
        CHECK(call.stride == ScreenWidth);
        CHECK(call.x == 5);
        CHECK(call.y == 3);
        CHECK(call.width == 10);
        CHECK(call.height == 4);
        CHECK(display.Present() == Status::Ok);
        CHECK(Fake.presents.size() == 1);
    }
    SECTION("separate and overlapping rectangles are presented merged")
    {
        display.Invalidate(0, 0, 4, 4);
        display.Invalidate(40, 30, 4, 4);
        display.Invalidate(2, 2, 6, 6);
        CHECK(display.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 2);
        CHECK(Fake.presents[0].x == 40);
        CHECK(Fake.presents[1].x == 0);
        CHECK(Fake.presents[1].width == 8);
        CHECK(Fake.presents[1].height == 8);
    }
    SECTION("rectangles past the threshold become the whole screen")
    {
        display.Invalidate(0, 0, ScreenWidth, ScreenHeight / 2);
        REQUIRE(display.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].pixels == pixels);
        CHECK(Fake.presents[0].width == ScreenWidth);
        CHECK(Fake.presents[0].height == ScreenHeight);
    }
    SECTION("everything invalid is the whole screen")
    {
        display.InvalidateAll();
        REQUIRE(display.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].width == ScreenWidth);
    }
    SECTION("a rectangle off the screen is clipped before it is sent")
    {
        display.Invalidate(-10, ScreenHeight - 2, 20, 20);
        REQUIRE(display.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].x == 0);
        CHECK(Fake.presents[0].y == ScreenHeight - 2);
        CHECK(Fake.presents[0].width == 10);
        CHECK(Fake.presents[0].height == 2);
    }
    SECTION("a present that fails keeps the rectangles for the next try")
    {
        display.Invalidate(1, 1, 4, 4);
        Fake.present_fails = true;
        CHECK(display.Present() == Status::PresentFailed);
        CHECK(display.Error() == EFAULT);
        Fake.present_fails = false;
        CHECK(display.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].x == 1);
    }
}

TEST_CASE("a display presents a region rectangle by rectangle", "[graphics]")
{
    Fake = Kernel{};
    Display display(&FakeSystem);
    Graphics::Region region;
    CHECK(display.Present(region) == Status::NotOpen);
    REQUIRE(display.Open() == Status::Ok);
    const uint32_t* pixels = display.Screen()->Pixels();

    SECTION("an empty region presents nothing")
    {
        CHECK(display.Present(region) == Status::Ok);
        CHECK(Fake.presents.empty());
    }
    SECTION("each rectangle is presented from its place in the surface")
    {
        region.Add({5, 3, 10, 4});
        region.Add({40, 30, 4, 4});
        CHECK(display.Present(region) == Status::Ok);
        REQUIRE(Fake.presents.size() == 2);
        CHECK(Fake.presents[0].pixels == pixels + 3 * ScreenWidth + 5);
        CHECK(Fake.presents[0].stride == ScreenWidth);
        CHECK(Fake.presents[0].x == 5);
        CHECK(Fake.presents[0].y == 3);
        CHECK(Fake.presents[0].width == 10);
        CHECK(Fake.presents[0].height == 4);
        CHECK(Fake.presents[1].x == 40);
        CHECK(Fake.presents[1].y == 30);
    }
    SECTION("it does not touch the rectangles Invalidate collected")
    {
        display.Invalidate(1, 1, 2, 2);
        region.Add({10, 10, 3, 3});
        CHECK(display.Present(region) == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].x == 10);
        CHECK(display.Present() == Status::Ok);
        REQUIRE(Fake.presents.size() == 2);
        CHECK(Fake.presents[1].x == 1);
    }
    SECTION("rectangles are clipped to the screen and the ones outside dropped")
    {
        region.Add({-10, ScreenHeight - 2, 20, 20});
        region.Add({ScreenWidth + 5, 0, 10, 10});
        region.Add({-30, -30, 10, 10});
        CHECK(display.Present(region) == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].x == 0);
        CHECK(Fake.presents[0].y == ScreenHeight - 2);
        CHECK(Fake.presents[0].width == 10);
        CHECK(Fake.presents[0].height == 2);
    }
    SECTION("16 rectangles are sent one by one")
    {
        for (int index = 0; index < 16; ++index)
        {
            region.Add({(index % 4) * 16, (index / 4) * 12, 4, 4});
        }
        REQUIRE(region.RectangleCount() == 16);
        CHECK(display.Present(region) == Status::Ok);
        CHECK(Fake.presents.size() == 16);
    }
    SECTION("more than 16 rectangles become their bounding box")
    {
        for (int index = 0; index < 17; ++index)
        {
            region.Add({(index % 5) * 12, (index / 5) * 10, 4, 4});
        }
        REQUIRE(region.RectangleCount() > 16);
        CHECK(display.Present(region) == Status::Ok);
        REQUIRE(Fake.presents.size() == 1);
        CHECK(Fake.presents[0].x == 0);
        CHECK(Fake.presents[0].y == 0);
        CHECK(Fake.presents[0].width == 4 * 12 + 4);
        CHECK(Fake.presents[0].height == 3 * 10 + 4);
    }
    SECTION("a failed present returns the failure and the next one still works")
    {
        region.Add({1, 1, 4, 4});
        region.Add({20, 20, 4, 4});
        Fake.present_fails = true;
        CHECK(display.Present(region) == Status::PresentFailed);
        CHECK(display.Error() == EFAULT);
        CHECK(Fake.presents.empty());
        Fake.present_fails = false;
        CHECK(display.Present(region) == Status::Ok);
        CHECK(Fake.presents.size() == 2);
    }
}

TEST_CASE("a display decodes the events it reads", "[graphics]")
{
    Fake = Kernel{};
    Display display(&FakeSystem);
    REQUIRE(display.Open() == Status::Ok);
    Event event = {};

    SECTION("events come out in order, several to a read")
    {
        Queue(FB_EVENT_SHOWN, 0, 0, 100);
        Queue(FB_EVENT_PRESS, KEY_A, FB_MOD_SHIFT | FB_MOD_CAPS_LOCK, 110);
        Queue(FB_EVENT_REPEAT, KEY_A, FB_MOD_SHIFT, 150);
        Queue(FB_EVENT_RELEASE, KEY_A, 0, 190);
        Queue(FB_EVENT_HIDDEN, 0, 0, 200);

        REQUIRE(display.WaitEvent(50, &event) == Status::Ok);
        CHECK(Fake.polled_timeout == 50);
        CHECK(event.kind == EventKind::Shown);
        CHECK(event.time_ms == 100);
        REQUIRE(display.WaitEvent(50, &event) == Status::Ok);
        CHECK(event.kind == EventKind::Press);
        CHECK(event.code == KEY_A);
        CHECK(event.modifiers == (FB_MOD_SHIFT | FB_MOD_CAPS_LOCK));
        CHECK(event.time_ms == 110);
        REQUIRE(display.WaitEvent(50, &event) == Status::Ok);
        CHECK(event.kind == EventKind::Repeat);
        REQUIRE(display.WaitEvent(50, &event) == Status::Ok);
        CHECK(event.kind == EventKind::Release);
        CHECK(event.modifiers == 0);
        REQUIRE(display.WaitEvent(50, &event) == Status::Ok);
        CHECK(event.kind == EventKind::Hidden);
        CHECK(Fake.reads == 1);
        CHECK(Fake.polls == 1);
        CHECK(display.WaitEvent(0, &event) == Status::Timeout);
        CHECK(Fake.polls == 2);
    }
    SECTION("more events than one read holds need a second read")
    {
        for (uint32_t index = 0; index < 20; ++index)
        {
            Queue(FB_EVENT_PRESS, KEY_B, 0, index);
        }
        for (uint32_t index = 0; index < 20; ++index)
        {
            REQUIRE(display.WaitEvent(0, &event) == Status::Ok);
            CHECK(event.time_ms == index);
        }
        CHECK(Fake.reads == 2);
    }
    SECTION("a kind the library does not know")
    {
        Queue(9, 5, 0, 1);
        REQUIRE(display.WaitEvent(0, &event) == Status::Ok);
        CHECK(event.kind == EventKind::Unknown);
        CHECK(event.code == 5);
    }
    SECTION("an event can be skipped without a place for it")
    {
        Queue(FB_EVENT_PRESS, KEY_C, 0, 1);
        CHECK(display.WaitEvent(0, nullptr) == Status::Ok);
        CHECK(display.WaitEvent(0, &event) == Status::Timeout);
    }
    SECTION("a timeout reads nothing")
    {
        Fake.poll_result = 0;
        CHECK(display.WaitEvent(10, &event) == Status::Timeout);
        CHECK(Fake.reads == 0);
    }
    SECTION("a signal in poll or read is reported as such")
    {
        Fake.poll_error = EINTR;
        CHECK(display.WaitEvent(10, &event) == Status::Interrupted);
        Fake.poll_error = 0;
        Fake.read_error = EINTR;
        CHECK(display.WaitEvent(10, &event) == Status::Interrupted);
    }
    SECTION("an empty queue after poll is a timeout")
    {
        CHECK(display.WaitEvent(10, &event) == Status::Timeout);
        CHECK(Fake.reads == 1);
    }
    SECTION("other errors fail with their number")
    {
        Fake.poll_error = EBADF;
        CHECK(display.WaitEvent(10, &event) == Status::ReadFailed);
        CHECK(display.Error() == EBADF);
        Fake.poll_error = 0;
        Fake.read_error = EINVAL;
        CHECK(display.WaitEvent(10, &event) == Status::ReadFailed);
        CHECK(display.Error() == EINVAL);
    }
    SECTION("a read that is not whole events fails")
    {
        Fake.read_length = 5;
        CHECK(display.WaitEvent(10, &event) == Status::ReadFailed);
        Fake.read_length = 0;
        CHECK(display.WaitEvent(10, &event) == Status::ReadFailed);
    }
    SECTION("the dropped count comes from the info request")
    {
        Fake.dropped = 3;
        uint32_t dropped = 0;
        CHECK(display.DroppedEvents(&dropped) == Status::Ok);
        CHECK(dropped == 3);
        Fake.info_fails = true;
        CHECK(display.DroppedEvents(&dropped) == Status::InfoFailed);
    }
}

namespace
{

struct BackendLog
{
    int made = 0;
    int opened = 0;
    int started = 0;
    int closed = 0;
    int destroyed = 0;
    bool open_fails = false;
    std::vector<Graphics::Rectangle> presented;
    std::vector<size_t> calls;
    std::vector<Graphics::Event> events;
    int present_error = 0;
};

BackendLog Backend;

class FakeBackend final : public Graphics::DisplayBackend
{
public:
    ~FakeBackend() override { ++Backend.destroyed; }

    Graphics::Status Open(int32_t* width, int32_t* height, uint32_t* console) override
    {
        ++Backend.opened;
        if (Backend.open_fails)
        {
            return Graphics::Status::OpenFailed;
        }
        *width = 40;
        *height = 30;
        *console = 0;
        return Graphics::Status::Ok;
    }
    Graphics::Status Start(uint32_t) override
    {
        ++Backend.started;
        return Graphics::Status::Ok;
    }
    void Close() override { ++Backend.closed; }
    Graphics::Status Present(const Graphics::Surface&, const Graphics::Rectangle* areas,
                             size_t count) override
    {
        Backend.calls.push_back(count);
        Backend.presented.insert(Backend.presented.end(), areas, areas + count);
        return Backend.present_error != 0 ? Graphics::Status::PresentFailed : Graphics::Status::Ok;
    }
    Graphics::Status WaitEvent(int32_t, Graphics::Event* event) override
    {
        if (Backend.events.empty())
        {
            return Graphics::Status::Timeout;
        }
        *event = Backend.events.front();
        Backend.events.erase(Backend.events.begin());
        return Graphics::Status::Ok;
    }
    Graphics::Status DroppedEvents(uint32_t* count) override
    {
        *count = 7;
        return Graphics::Status::Ok;
    }
    int Descriptor() const override { return 42; }
    int Error() const override { return Backend.present_error; }
};

Graphics::DisplayBackend* MakeFakeBackend()
{
    ++Backend.made;
    return new FakeBackend;
}

Graphics::DisplayBackend* MakeNoBackend()
{
    ++Backend.made;
    return nullptr;
}

struct FactoryScope
{
    explicit FactoryScope(Graphics::WindowBackendFactory factory)
    {
        Backend = BackendLog{};
        Graphics::SetWindowBackendFactory(factory);
    }
    ~FactoryScope() { Graphics::SetWindowBackendFactory(nullptr); }
};

} // namespace

TEST_CASE("a display on a console never asks for a window (I28, T30)", "[graphics][display]")
{
    Fake = Kernel{};
    FactoryScope scope(MakeFakeBackend);
    Fake.console = 2;
    Display display(&FakeSystem);
    REQUIRE(display.Open() == Status::Ok);
    CHECK(Backend.made == 0);
    CHECK(Fake.acquired == 1);
    CHECK(display.Console() == 2);
    CHECK(display.Descriptor() == 7);
    display.Close();
    CHECK(Fake.released == 1);
}

TEST_CASE("a display off a console uses the window backend (T30)", "[graphics][display]")
{
    Fake = Kernel{};
    FactoryScope scope(MakeFakeBackend);
    Fake.console = 0;
    Display display(&FakeSystem);

    SECTION("the backend gives the size and the descriptor, and the framebuffer is untouched")
    {
        REQUIRE(display.Open() == Status::Ok);
        CHECK(Backend.made == 1);
        CHECK(Backend.started == 1);
        CHECK(Fake.acquired == 0);
        CHECK(display.Width() == 40);
        CHECK(display.Height() == 30);
        CHECK(display.Console() == 0);
        CHECK(display.Descriptor() == 42);
        CHECK(display.Open() == Status::Ok);
        CHECK(Backend.made == 1);
        display.Close();
        CHECK(Backend.closed == 1);
        CHECK(display.Descriptor() == -1);
    }
    SECTION("the rectangles reach the backend as they are, in one call")
    {
        REQUIRE(display.Open() == Status::Ok);
        display.Invalidate(2, 3, 4, 5);
        display.Invalidate(20, 20, 6, 6);
        CHECK(display.Present() == Status::Ok);
        REQUIRE(Backend.calls.size() == 1);
        REQUIRE(Backend.presented.size() == 2);
        CHECK(Backend.presented[0].x == 2);
        CHECK(Backend.presented[0].width == 4);
        CHECK(Backend.presented[1].y == 20);
        CHECK(display.Present() == Status::Ok);
        CHECK(Backend.presented.size() == 2 + 0);
    }
    SECTION("a region is clipped to the screen, and many rectangles become their bounds")
    {
        REQUIRE(display.Open() == Status::Ok);
        Graphics::Region region;
        region.Add(Graphics::Rectangle{30, 20, 30, 30});
        CHECK(display.Present(region) == Status::Ok);
        REQUIRE(Backend.presented.size() == 1);
        CHECK(Backend.presented[0].width == 10);
        CHECK(Backend.presented[0].height == 10);
        Backend.presented.clear();
        Graphics::Region many;
        for (int index = 0; index < 20; ++index)
        {
            many.Add(Graphics::Rectangle{index * 2, 0, 1, 1});
        }
        CHECK(display.Present(many) == Status::Ok);
        REQUIRE(Backend.presented.size() == 1);
        CHECK(Backend.presented[0].width == 39);
    }
    SECTION("events, dropped counts and failures come from the backend")
    {
        REQUIRE(display.Open() == Status::Ok);
        Backend.events.push_back({Graphics::EventKind::Press, 2, 30, 99});
        Graphics::Event event = {};
        CHECK(display.WaitEvent(0, &event) == Status::Ok);
        CHECK(event.kind == Graphics::EventKind::Press);
        CHECK(event.code == 30);
        CHECK(event.modifiers == 2);
        CHECK(display.WaitEvent(0, &event) == Status::Timeout);
        uint32_t dropped = 0;
        CHECK(display.DroppedEvents(&dropped) == Status::Ok);
        CHECK(dropped == 7);
        Backend.present_error = EPIPE;
        display.InvalidateAll();
        CHECK(display.Present() == Status::PresentFailed);
        CHECK(display.Error() == EPIPE);
    }
    SECTION("a backend that fails to open is dropped and the framebuffer is tried")
    {
        Backend.open_fails = true;
        Fake.acquire_fails = true;
        Fake.acquire_error = ENOTTY;
        CHECK(display.Open() == Status::AcquireFailed);
        CHECK(display.Error() == ENOTTY);
        CHECK(Backend.opened == 1);
        CHECK(Backend.destroyed == 1);
        CHECK(Fake.opened == 2);
    }
    SECTION("a program that cannot connect gets the framebuffer")
    {
        Graphics::SetWindowBackendFactory(MakeNoBackend);
        Fake.acquire_fails = true;
        Fake.acquire_error = ENOTTY;
        CHECK(display.Open() == Status::AcquireFailed);
        CHECK(Backend.made == 1);
        CHECK(Fake.acquired == 0);
    }
    SECTION("the backend goes with the display")
    {
        {
            Display inner(&FakeSystem);
            REQUIRE(inner.Open() == Status::Ok);
            Display moved(static_cast<Display&&>(inner));
            CHECK_FALSE(inner.IsOpen());
            CHECK(moved.IsOpen());
        }
        CHECK(Backend.closed == 1);
        CHECK(Backend.destroyed == 1);
    }
}

TEST_CASE("a display with no registered factory ignores the terminal", "[graphics][display]")
{
    Fake = Kernel{};
    Fake.console = 0;
    Display display(&FakeSystem);
    REQUIRE(display.Open() == Status::Ok);
    CHECK(Fake.opened == 1);
    CHECK(Fake.acquired == 1);
}
