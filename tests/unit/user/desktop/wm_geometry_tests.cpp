#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wm/geometry.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <ostream>
#include <random>
#include <string>
#include <vector>

namespace Wm = FeatherOS::Desktop::Wm;
using Wm::Part;
using Wm::Rectangle;
using Wm::Size;
using Wm::Zone;

// Found by argument-dependent lookup, which an unnamed namespace here would not be.
namespace FeatherOS::Graphics
{

static bool operator==(const Rectangle& a, const Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static std::ostream& operator<<(std::ostream& stream, const Rectangle& r)
{
    return stream << "(" << r.x << "," << r.y << " " << r.width << "x" << r.height << ")";
}

} // namespace FeatherOS::Graphics

namespace
{

constexpr int32_t Min32 = INT32_MIN;
constexpr int32_t Max32 = INT32_MAX;

struct Screen
{
    Size output;
    Wm::Reserved reserved;
};

// The sizes the design pins (1.3) and the smallest it names; the reserved sides are the
// prototype's bar (28) and bottom dock (44 + 18).
const Screen Screens[] = {
    {{1024, 768}, {28, 0, 62, 0}},
    {{1920, 1080}, {28, 0, 62, 0}},
    {{1366, 768}, {0, 0, 0, 0}},
    {{320, 320}, {28, 0, 62, 0}},
    {{1024, 768}, {28, 62, 0, 0}},
    {{1024, 768}, {28, 0, 0, 62}},
};


// What the prototype's area() does with a dock on `side` ("bottom", "left", "right" or auto).
Rectangle PrototypeArea(int32_t w, int32_t h, const char* side, int32_t dock_size)
{
    const int32_t bar = 28;
    Rectangle a{0, bar, w, h - bar};
    const std::string where = side;
    const int32_t t = dock_size + 18;
    if (where == "bottom")
    {
        a.height -= t;
    }
    if (where == "left")
    {
        a.x += t;
        a.width -= t;
    }
    if (where == "right")
    {
        a.width -= t;
    }
    return a;
}

// zoneRect() with Math.round on doubles: a different way to the same halves.
Rectangle PrototypeZone(const char* zone, const Rectangle& a)
{
    const int32_t hw = static_cast<int32_t>(std::floor(a.width / 2.0 + 0.5));
    const int32_t hh = static_cast<int32_t>(std::floor(a.height / 2.0 + 0.5));
    const std::string z = zone;
    if (z == "max")
    {
        return {a.x, a.y, a.width, a.height};
    }
    if (z == "left")
    {
        return {a.x, a.y, hw, a.height};
    }
    if (z == "right")
    {
        return {a.x + hw, a.y, a.width - hw, a.height};
    }
    if (z == "tl")
    {
        return {a.x, a.y, hw, hh};
    }
    if (z == "tr")
    {
        return {a.x + hw, a.y, a.width - hw, hh};
    }
    if (z == "bl")
    {
        return {a.x, a.y + hh, hw, a.height - hh};
    }
    return {a.x + hw, a.y + hh, a.width - hw, a.height - hh};
}

struct NamedZone
{
    const char* name;
    Zone zone;
};

constexpr NamedZone Zones[] = {
    {"max", Zone::Max},        {"left", Zone::Left},          {"right", Zone::Right},
    {"tl", Zone::TopLeft},     {"tr", Zone::TopRight},        {"bl", Zone::BottomLeft},
    {"br", Zone::BottomRight},
};

// openApp() and clampWin(), line by line.
Rectangle PrototypePlace(int32_t app_w, int32_t app_h, int32_t n, const Rectangle& ar)
{
    Rectangle w{ar.x + 24 + n * 26, ar.y + 12 + n * 22, std::min(app_w, ar.width - 16),
                std::min(app_h, ar.height - 12)};
    w.width = std::min(w.width, ar.width);
    w.height = std::min(w.height, ar.height);
    w.x = std::max(ar.x, std::min(w.x, ar.x + ar.width - w.width));
    w.y = std::max(ar.y, std::min(w.y, ar.y + ar.height - w.height));
    return w;
}

} // namespace

TEST_CASE("Area is the output less the reserved sides, as area() in the prototype", "[wm]")
{
    for (const Screen& screen : Screens)
    {
        const Rectangle area = Wm::Area(screen.output, screen.reserved);
        CHECK(area.x == screen.reserved.left);
        CHECK(area.y == screen.reserved.top);
        CHECK(area.width == screen.output.width - screen.reserved.left - screen.reserved.right);
        CHECK(area.height == screen.output.height - screen.reserved.top - screen.reserved.bottom);
    }
    for (const char* side : {"bottom", "left", "right"})
    {
        Wm::Reserved reserved{28, 0, 0, 0};
        const std::string where = side;
        (where == "bottom" ? reserved.bottom : where == "left" ? reserved.left : reserved.right) =
            62;
        CHECK(Wm::Area({1024, 768}, reserved) == PrototypeArea(1024, 768, side, 44));
    }
    // A dock that hides reserves nothing.
    CHECK(Wm::Area({1024, 768}, {28, 0, 0, 0}) == PrototypeArea(1024, 768, "auto", 44));
}

TEST_CASE("Area never goes negative and takes no negative reserved side", "[wm]")
{
    CHECK(Wm::Area({100, 100}, {80, 0, 80, 0}) == Rectangle{0, 80, 100, 0});
    CHECK(Wm::Area({100, 100}, {-5, -5, -5, -5}) == Rectangle{0, 0, 100, 100});
    const Rectangle extreme = Wm::Area({Max32, Max32}, {Min32, Min32, Min32, Min32});
    CHECK(extreme.width == Max32);
    CHECK(Wm::Area({-5, -5}, {}).width == 0);
    const Rectangle huge = Wm::Area({0, 0}, {Max32, Max32, Max32, Max32});
    CHECK(huge.width == 0);
    CHECK(huge.height == 0);
}

TEST_CASE("the pinned work areas and zones of design 1.3", "[wm]")
{
    const Rectangle small = Wm::Area({1024, 768}, {28, 0, 62, 0});
    CHECK(small == Rectangle{0, 28, 1024, 678});
    CHECK(Wm::ZoneRect(Zone::Left, small) == Rectangle{0, 28, 512, 678});
    CHECK(Wm::ZoneRect(Zone::Right, small) == Rectangle{512, 28, 512, 678});
    CHECK(Wm::ZoneRect(Zone::BottomLeft, small) == Rectangle{0, 367, 512, 339});
    CHECK(Wm::ZoneRect(Zone::TopRight, small) == Rectangle{512, 28, 512, 339});

    const Rectangle large = Wm::Area({1920, 1080}, {28, 0, 62, 0});
    CHECK(large == Rectangle{0, 28, 1920, 990});
    CHECK(Wm::ZoneRect(Zone::Left, large) == Rectangle{0, 28, 960, 990});
    CHECK(Wm::ZoneRect(Zone::Right, large) == Rectangle{960, 28, 960, 990});
    CHECK(Wm::ZoneRect(Zone::TopLeft, large) == Rectangle{0, 28, 960, 495});
    CHECK(Wm::ZoneRect(Zone::BottomRight, large) == Rectangle{960, 523, 960, 495});

    const Rectangle wide = Wm::Area({1366, 768}, {});
    CHECK(wide == Rectangle{0, 0, 1366, 768});
    CHECK(Wm::ZoneRect(Zone::Left, wide) == Rectangle{0, 0, 683, 768});
    CHECK(Wm::ZoneRect(Zone::Right, wide) == Rectangle{683, 0, 683, 768});
}

TEST_CASE("ZoneRect rounds half up, as Math.round, and the second half takes the rest", "[wm]")
{
    for (const int32_t width : {0, 1, 2, 3, 99, 100, 101, 679, 1023, 1024})
    {
        for (const int32_t height : {0, 1, 2, 3, 99, 677, 678, 679})
        {
            const Rectangle area{7, 28, width, height};
            for (const NamedZone& zone : Zones)
            {
                INFO(zone.name << " in " << width << "x" << height);
                CHECK(Wm::ZoneRect(zone.zone, area) == PrototypeZone(zone.name, area));
            }
            const Rectangle left = Wm::ZoneRect(Zone::Left, area);
            const Rectangle right = Wm::ZoneRect(Zone::Right, area);
            CHECK(left.width + right.width == area.width);
            CHECK(left.x + left.width == right.x);
        }
    }
    const Rectangle area{3, 4, 50, 60};
    CHECK(Wm::ZoneRect(Zone::None, area) == area);
    CHECK(Wm::ZoneRect(static_cast<Zone>(99), area) == area);
    const Rectangle extreme = Wm::ZoneRect(Zone::BottomRight, {Max32, Max32, Max32, Max32});
    CHECK(extreme.width >= 0);
    CHECK(Wm::ZoneRect(Zone::Left, {0, 0, -5, -5}) == Rectangle{0, 0, 0, 0});
}

TEST_CASE("DetectZone at every pixel of the output against detectZone()", "[wm]")
{
    for (const Screen& screen : Screens)
    {
        const Rectangle a = Wm::Area(screen.output, screen.reserved);
        for (int32_t y = 0; y < screen.output.height; ++y)
        {
            for (int32_t x = 0; x < screen.output.width; ++x)
            {
                const int32_t E = 10;
                const bool L = x <= a.x + E;
                const bool R = x >= a.x + a.width - E;
                const bool T = y <= a.y + E;
                const bool B = y >= a.y + a.height - E;
                Zone expected = Zone::None;
                if (L && T)
                {
                    expected = Zone::TopLeft;
                }
                else if (R && T)
                {
                    expected = Zone::TopRight;
                }
                else if (L && B)
                {
                    expected = Zone::BottomLeft;
                }
                else if (R && B)
                {
                    expected = Zone::BottomRight;
                }
                else if (T)
                {
                    expected = Zone::Max;
                }
                else if (L)
                {
                    expected = Zone::Left;
                }
                else if (R)
                {
                    expected = Zone::Right;
                }
                if (Wm::DetectZone(x, y, a) != expected)
                {
                    FAIL("pixel " << x << "," << y << " in " << screen.output.width << "x"
                                  << screen.output.height);
                }
            }
        }
    }
}

TEST_CASE("DetectZone's bands, the bottom edge alone and far-away points", "[wm]")
{
    const Rectangle a = Wm::Area({1024, 768}, {28, 0, 62, 0});
    CHECK(Wm::DetectZone(512, 28 + 10, a) == Zone::Max);
    CHECK(Wm::DetectZone(512, 28 + 11, a) == Zone::None);
    CHECK(Wm::DetectZone(10, 400, a) == Zone::Left);
    CHECK(Wm::DetectZone(11, 400, a) == Zone::None);
    CHECK(Wm::DetectZone(1014, 400, a) == Zone::Right);
    CHECK(Wm::DetectZone(1013, 400, a) == Zone::None);
    CHECK(Wm::DetectZone(512, 28 + 678 - 10, a) == Zone::None);
    CHECK(Wm::DetectZone(10, 28 + 678 - 10, a) == Zone::BottomLeft);
    CHECK(Wm::DetectZone(1014, 28 + 678 - 10, a) == Zone::BottomRight);
    CHECK(Wm::DetectZone(0, 0, a) == Zone::TopLeft);
    CHECK(Wm::DetectZone(Min32, Min32, a) == Zone::TopLeft);
    CHECK(Wm::DetectZone(Max32, Min32, a) == Zone::TopRight);
    CHECK(Wm::DetectZone(Min32, Max32, a) == Zone::BottomLeft);
    CHECK(Wm::DetectZone(Max32, Max32, a) == Zone::BottomRight);
    CHECK(Wm::DetectZone(5, 5, {0, 0, 0, 0}) == Zone::TopLeft);
    CHECK(Wm::DetectZone(Max32, Max32, {Max32, Max32, Max32, Max32}) != Zone::Max);
}

TEST_CASE("Place gives the prototype's cascade for 1 to 40 windows at four sizes", "[wm]")
{
    const Size apps[] = {{762, 542}, {560, 340}, {250, 340}, {600, 400}, {760, 540}, {4096, 4096}};
    for (const Screen& screen : Screens)
    {
        const Rectangle ar = Wm::Area(screen.output, screen.reserved);
        for (const Size app : apps)
        {
            for (int32_t n = 0; n < 40; ++n)
            {
                INFO("window " << n << " of " << app.width << "x" << app.height << " in "
                               << screen.output.width << "x" << screen.output.height);
                CHECK(Wm::Place(app, static_cast<uint32_t>(n), ar) ==
                      PrototypePlace(app.width, app.height, n, ar));
            }
        }
    }
}

TEST_CASE("Place pins the first windows at 1024x768 and 1920x1080", "[wm]")
{
    const Rectangle small = Wm::Area({1024, 768}, {28, 0, 62, 0});
    CHECK(Wm::Place({762, 542}, 0, small) == Rectangle{24, 40, 762, 542});
    CHECK(Wm::Place({762, 542}, 1, small) == Rectangle{50, 62, 762, 542});
    // 3 * 22 + 40 + 542 is past the bottom (28 + 678): the position is pulled in.
    CHECK(Wm::Place({762, 542}, 7, small) == Rectangle{206, 164, 762, 542});
    CHECK(Wm::Place({2000, 2000}, 0, small) == Rectangle{16, 40, 1008, 666});
    const Rectangle large = Wm::Area({1920, 1080}, {28, 0, 62, 0});
    CHECK(Wm::Place({762, 542}, 0, large) == Rectangle{24, 40, 762, 542});
    CHECK(Wm::Place({762, 542}, 3, large) == Rectangle{102, 106, 762, 542});
}

TEST_CASE("the windows of seed() at 1024x768 and 1920x1080", "[wm]")
{
    // seed(): terminal 560x340 at (a.x + 18, a.y + 18); tasks 600x430 at (max(a.x + 40,
    // a.x + a.w - 650), a.y + 40); settings 640x500 at (a.x + max(40, round(a.w * .1)),
    // a.y + min(116, max(12, a.h - 512))).
    for (const Screen& screen : {Screens[0], Screens[1]})
    {
        const Rectangle a = Wm::Area(screen.output, screen.reserved);
        const Rectangle terminal = Wm::PlaceAt({560, 340}, a.x + 18, a.y + 18, a);
        const Rectangle tasks =
            Wm::PlaceAt({600, 430}, std::max(a.x + 40, a.x + a.width - 650), a.y + 40, a);
        const Rectangle settings =
            Wm::PlaceAt({640, 500},
                        a.x + std::max(40, static_cast<int32_t>(std::floor(a.width * 0.1 + 0.5))),
                        a.y + std::min(116, std::max(12, a.height - 512)), a);
        if (screen.output.width == 1024)
        {
            CHECK(terminal == Rectangle{18, 46, 560, 340});
            CHECK(tasks == Rectangle{374, 68, 600, 430});
            CHECK(settings == Rectangle{102, 144, 640, 500});
        }
        else
        {
            CHECK(terminal == Rectangle{18, 46, 560, 340});
            CHECK(tasks == Rectangle{1270, 68, 600, 430});
            CHECK(settings == Rectangle{192, 144, 640, 500});
        }
    }
}

TEST_CASE("Place never puts a window off the work area, with any count or size", "[wm]")
{
    std::mt19937 random(1);
    for (const Screen& screen : Screens)
    {
        const Rectangle a = Wm::Area(screen.output, screen.reserved);
        for (int round = 0; round < 2000; ++round)
        {
            const Size wanted{static_cast<int32_t>(random() % 6000) - 100,
                              static_cast<int32_t>(random() % 6000) - 100};
            const uint32_t count = round % 7 == 0 ? UINT32_MAX - random() % 3 : random() % 300;
            const Rectangle r = Wm::Place(wanted, count, a);
            INFO("count " << count);
            REQUIRE(r.x >= a.x);
            REQUIRE(r.y >= a.y);
            REQUIRE(static_cast<int64_t>(r.x) + r.width <= static_cast<int64_t>(a.x) + a.width);
            REQUIRE(static_cast<int64_t>(r.y) + r.height <= static_cast<int64_t>(a.y) + a.height);
            REQUIRE(r.width >= 0);
            REQUIRE(r.height >= 0);
        }
    }
    Wm::Place({Max32, Max32}, UINT32_MAX, {Min32, Min32, Max32, Max32});
    Wm::PlaceAt({Min32, Min32}, Max32, Min32, {0, 0, 10, 10});
}

TEST_CASE("windows 1 to 256 cascade and then sit in the corner", "[wm]")
{
    const Rectangle a = Wm::Area({1024, 768}, {28, 0, 62, 0});
    Rectangle last{};
    for (uint32_t n = 100; n < 256; ++n)
    {
        last = Wm::Place({762, 542}, n, a);
        CHECK(last.x == a.x + a.width - 762);
        CHECK(last.y == a.y + a.height - 542);
    }
}

TEST_CASE("ClampToArea keeps every window inside, at the sizes of design 1.3", "[wm]")
{
    std::mt19937 random(2);
    const Screen sizes[] = {{{320, 320}, {0, 0, 0, 0}}, {{1024, 768}, {28, 0, 62, 0}},
                            {{1920, 1080}, {28, 0, 62, 0}}};
    for (const Screen& screen : sizes)
    {
        const Rectangle a = Wm::Area(screen.output, screen.reserved);
        for (int round = 0; round < 3000; ++round)
        {
            Rectangle r{static_cast<int32_t>(random()), static_cast<int32_t>(random()),
                        static_cast<int32_t>(random() % 4000), static_cast<int32_t>(random() % 4000)};
            if (round % 3 == 0)
            {
                r.x %= 3000;
                r.y %= 3000;
            }
            const Rectangle c = Wm::ClampToArea(r, a);
            REQUIRE(c.width == std::min(r.width, a.width));
            REQUIRE(c.height == std::min(r.height, a.height));
            REQUIRE(c.x >= a.x);
            REQUIRE(c.y >= a.y);
            REQUIRE(c.x + c.width <= a.x + a.width);
            REQUIRE(c.y + c.height <= a.y + a.height);
            // A window already inside is not moved.
            if (r.x >= a.x && r.y >= a.y && r.x + r.width <= a.x + a.width &&
                r.y + r.height <= a.y + a.height)
            {
                REQUIRE(c == r);
            }
        }
    }
    const Rectangle a{0, 28, 1024, 678};
    CHECK(Wm::ClampToArea({900, 600, 400, 300}, a) == Rectangle{624, 406, 400, 300});
    CHECK(Wm::ClampToArea({-50, 0, 2000, 2000}, a) == Rectangle{0, 28, 1024, 678});
    for (const int32_t value : {Min32, -1, 0, 1, Max32})
    {
        for (const int32_t size : {Min32, -1, 0, 1, Max32})
        {
            const Rectangle c = Wm::ClampToArea({value, value, size, size}, a);
            CHECK(c.width <= a.width);
            CHECK(c.height <= a.height);
            CHECK(c.x >= a.x);
        }
    }
    CHECK(Wm::ClampToArea({5, 5, 10, 10}, {0, 0, 0, 0}) == Rectangle{0, 0, 0, 0});
}

TEST_CASE("Reachable keeps 90 px of the width and the top inside, as the end of a move", "[wm]")
{
    const Rectangle a{0, 28, 1024, 678};
    // The prototype: x = max(-w + 90, min(x, W - 90)); y = min(y, H - 40); and the top of the
    // area from the drag's own clamp.
    CHECK(Wm::Reachable({-2000, 100, 762, 542}, a) == Rectangle{-672, 100, 762, 542});
    CHECK(Wm::Reachable({5000, 100, 762, 542}, a) == Rectangle{934, 100, 762, 542});
    CHECK(Wm::Reachable({100, 5000, 762, 542}, a) == Rectangle{100, 666, 762, 542});
    CHECK(Wm::Reachable({100, -5000, 762, 542}, a) == Rectangle{100, 28, 762, 542});
    CHECK(Wm::Reachable({100, 100, 762, 542}, a) == Rectangle{100, 100, 762, 542});
    CHECK(Wm::Reachable({-672, 666, 762, 542}, a) == Rectangle{-672, 666, 762, 542});
    CHECK(Wm::Reachable({-673, 667, 762, 542}, a) == Rectangle{-672, 666, 762, 542});
}

TEST_CASE("Reachable at every size, with windows larger than the area and 32-bit extremes",
          "[wm]")
{
    std::mt19937 random(3);
    const Screen sizes[] = {{{320, 320}, {28, 0, 62, 0}}, {{1024, 768}, {28, 0, 62, 0}},
                            {{1920, 1080}, {28, 0, 62, 0}}, {{320, 320}, {0, 0, 0, 0}}};
    for (const Screen& screen : sizes)
    {
        const Rectangle a = Wm::Area(screen.output, screen.reserved);
        for (int round = 0; round < 3000; ++round)
        {
            const Rectangle r{static_cast<int32_t>(random()), static_cast<int32_t>(random()),
                              static_cast<int32_t>(random() % 5000),
                              static_cast<int32_t>(random() % 5000)};
            const Rectangle c = Wm::Reachable(r, a);
            const int64_t left = c.x;
            const int64_t right = left + c.width;
            REQUIRE(left <= static_cast<int64_t>(a.x) + a.width - 90);
            REQUIRE(right >= static_cast<int64_t>(a.x) + 90);
            REQUIRE(c.y >= a.y);
            REQUIRE(c.y <= a.y + a.height - 40);
            REQUIRE(c.width == r.width);
            REQUIRE(c.height == r.height);
        }
    }
    for (const int32_t value : {Min32, -1, 0, 1, Max32})
    {
        for (const int32_t size : {Min32, 0, 1, Max32})
        {
            Wm::Reachable({value, value, size, size}, {value, value, size, size});
            Wm::Reachable({value, value, size, size}, {0, 0, 0, 0});
        }
    }
    // A window and an area too small for both bounds: the lower bound wins.
    const Rectangle tiny = Wm::Reachable({500, 500, 50, 200}, {0, 0, 30, 20});
    CHECK(tiny.x == 40);
    CHECK(tiny.y == 0);
}

TEST_CASE("a move starts at 4 px from the press, Euclidean, in any direction", "[wm]")
{
    CHECK_FALSE(Wm::MoveStarted(0, 0));
    CHECK_FALSE(Wm::MoveStarted(3, 0));
    CHECK_FALSE(Wm::MoveStarted(0, -3));
    CHECK_FALSE(Wm::MoveStarted(2, 2));
    CHECK_FALSE(Wm::MoveStarted(-2, 3));
    CHECK(Wm::MoveStarted(4, 0));
    CHECK(Wm::MoveStarted(0, -4));
    CHECK(Wm::MoveStarted(-4, 0));
    CHECK(Wm::MoveStarted(3, 3));
    CHECK(Wm::MoveStarted(-3, -3));
    CHECK(Wm::MoveStarted(Min32, Min32));
    CHECK(Wm::MoveStarted(Max32, Min32));
}

TEST_CASE("a move puts the frame under the pointer by where the press was, x free, y not above "
          "the area",
          "[wm]")
{
    const Rectangle a{0, 28, 1024, 678};
    const Rectangle frame{100, 200, 300, 220};
    // The press was 20 across and 8 down.
    CHECK(Wm::MovedFrame(frame, 20, 8, 120, 208, a) == Rectangle{100, 200, 300, 220});
    CHECK(Wm::MovedFrame(frame, 20, 8, 150, 300, a) == Rectangle{130, 292, 300, 220});
    // Far off to the left and the right: a move may leave the area on a side; Reachable is the
    // end's.
    CHECK(Wm::MovedFrame(frame, 20, 8, 0, 208, a) == Rectangle{-20, 200, 300, 220});
    CHECK(Wm::MovedFrame(frame, 20, 8, 1023, 208, a) == Rectangle{1003, 200, 300, 220});
    // Not above the top, to the pixel.
    CHECK(Wm::MovedFrame(frame, 20, 8, 120, 36, a) == Rectangle{100, 28, 300, 220});
    CHECK(Wm::MovedFrame(frame, 20, 8, 120, 37, a) == Rectangle{100, 29, 300, 220});
    CHECK(Wm::MovedFrame(frame, 20, 8, 120, 35, a) == Rectangle{100, 28, 300, 220});
    CHECK(Wm::MovedFrame(frame, 20, 8, 120, 0, a) == Rectangle{100, 28, 300, 220});
    // Below the bottom is free too.
    CHECK(Wm::MovedFrame(frame, 20, 8, 120, 767, a) == Rectangle{100, 759, 300, 220});
    for (const int32_t value : {Min32, -1, 0, 1, Max32})
    {
        for (const int32_t offset : {Min32, 0, Max32})
        {
            Wm::MovedFrame({value, value, value, value}, offset, offset, value, value,
                           {value, value, value, value});
        }
    }
}

TEST_CASE("a move out of a zone puts the window as far across the pointer as the press was, "
          "rounded half up",
          "[wm]")
{
    const Rectangle zone{0, 28, 1024, 678};
    const Rectangle floating{200, 100, 300, 200};
    // The middle of the zone's frame is the middle of the floating one.
    CHECK(Wm::LeaveZone(floating, zone, 512, 700, 300) == Rectangle{550, 286, 300, 200});
    CHECK(Wm::LeaveZone(floating, zone, 0, 700, 300) == Rectangle{700, 286, 300, 200});
    CHECK(Wm::LeaveZone(floating, zone, 1024, 700, 300) == Rectangle{400, 286, 300, 200});
    CHECK(Wm::LeaveZone(floating, zone, 1000, 700, 300) == Rectangle{700 - 293, 286, 300, 200});
    // The zone's frame does not start at 0.
    CHECK(Wm::LeaveZone(floating, {512, 28, 512, 339}, 768, 100, 100) ==
          Rectangle{-50, 86, 300, 200});
    // 5 of 10 across a 5-wide window is 2.5: the half goes up, as Math.round does.
    CHECK(Wm::LeaveZone({0, 0, 5, 5}, {0, 0, 10, 10}, 5, 50, 50) == Rectangle{47, 36, 5, 5});
    CHECK(Wm::LeaveZone({0, 0, 5, 5}, {0, 0, 10, 10}, 3, 50, 50) == Rectangle{48, 36, 5, 5});
    CHECK(Wm::LeaveZone({0, 0, 5, 5}, {0, 0, 10, 10}, 1, 50, 50) == Rectangle{49, 36, 5, 5});
    CHECK(Wm::LeaveZone({0, 0, 5, 5}, {0, 0, 10, 10}, 2, 50, 50) == Rectangle{49, 36, 5, 5});
    // A press outside the frame counts as on its edge; a zone with no width puts the window's
    // left edge under the pointer.
    CHECK(Wm::LeaveZone(floating, zone, -500, 700, 300) == Rectangle{700, 286, 300, 200});
    CHECK(Wm::LeaveZone(floating, zone, 5000, 700, 300) == Rectangle{400, 286, 300, 200});
    CHECK(Wm::LeaveZone(floating, {0, 0, 0, 0}, 5, 700, 300) == Rectangle{700, 286, 300, 200});
    for (const int32_t value : {Min32, -1, 0, 1, Max32})
    {
        Wm::LeaveZone({value, value, value, value}, {value, value, value, value}, value, value,
                      value);
    }
}

TEST_CASE("two presses are a double click within 400 ms and 4 px, and not when the clock went "
          "back",
          "[wm]")
{
    CHECK(Wm::DoubleClick(1000, 50, 50, 1000, 50, 50));
    CHECK(Wm::DoubleClick(1000, 50, 50, 1400, 50, 50));
    CHECK_FALSE(Wm::DoubleClick(1000, 50, 50, 1401, 50, 50));
    CHECK(Wm::DoubleClick(1000, 50, 50, 1100, 54, 50));
    CHECK(Wm::DoubleClick(1000, 50, 50, 1100, 50, 46));
    CHECK(Wm::DoubleClick(1000, 50, 50, 1100, 52, 52));
    CHECK_FALSE(Wm::DoubleClick(1000, 50, 50, 1100, 55, 50));
    CHECK_FALSE(Wm::DoubleClick(1000, 50, 50, 1100, 53, 53));
    CHECK_FALSE(Wm::DoubleClick(1000, 50, 50, 999, 50, 50));
    CHECK_FALSE(Wm::DoubleClick(UINT32_MAX - 10, 50, 50, 5, 50, 50));
    CHECK_FALSE(Wm::DoubleClick(0, Min32, Min32, 0, Max32, Max32));
}

TEST_CASE("the frame's insets, minimum and content", "[wm]")
{
    const Wm::FrameStyle thin;
    Wm::FrameStyle thick;
    thick.border = 2;
    CHECK(Wm::MinimumFrame(thin) == Size{140, 35});
    CHECK(Wm::MinimumFrame(thick) == Size{142, 37});
    // M41 1.9: the content of a 760x540 window is 760x508, a frame of 762x542.
    CHECK(Wm::FrameSize({760, 508}, thin) == Size{762, 542});
    CHECK(Wm::FrameSize({760, 508}, thick) == Size{764, 544});
    CHECK(Wm::ContentSize({762, 542}, thin) == Size{760, 508});
    CHECK(Wm::ContentSize({10, 10}, thin) == Size{8, 0});
    CHECK(Wm::FrameSize({Max32, Max32}, thin) == Size{Max32, Max32});
    CHECK(Wm::FrameSize({-4, Min32}, thin) == Size{2, 34});
    CHECK(Wm::ContentSize({Min32, Min32}, thick) == Size{0, 0});
    Wm::FrameStyle odd;
    odd.border = 99;
    CHECK(Wm::BorderOf(odd) == 4);
    odd.border = -3;
    CHECK(Wm::BorderOf(odd) == 1);
}

TEST_CASE("LimitsOf adds the insets, cuts to 4096 and the area, and ignores a maximum below the "
          "minimum",
          "[wm]")
{
    const Wm::FrameStyle thin;
    Wm::FrameStyle thick;
    thick.border = 2;
    const Rectangle area{0, 28, 1024, 678};

    const Wm::FrameLimits none = Wm::LimitsOf({}, thin, area);
    CHECK(none.minimum == Size{140, 35});
    CHECK(none.maximum == Size{4098, 4130});

    // 0 is "none"; a size is the content's.
    const Wm::FrameLimits set = Wm::LimitsOf({300, 200, 900, 600}, thin, area);
    CHECK(set.minimum == Size{302, 234});
    CHECK(set.maximum == Size{902, 634});
    const Wm::FrameLimits set_thick = Wm::LimitsOf({300, 200, 900, 600}, thick, area);
    CHECK(set_thick.minimum == Size{304, 236});
    CHECK(set_thick.maximum == Size{904, 636});

    // A minimum above the work area is the work area.
    const Wm::FrameLimits large = Wm::LimitsOf({5000, 5000, 0, 0}, thin, area);
    CHECK(large.minimum == Size{1024, 678});
    CHECK(large.maximum == Size{4098, 4130});

    // A maximum below the minimum is ignored, and so is one below the smallest frame.
    const Wm::FrameLimits swapped = Wm::LimitsOf({600, 400, 300, 200}, thin, area);
    CHECK(swapped.minimum == Size{602, 434});
    CHECK(swapped.maximum == Size{4098, 4130});
    const Wm::FrameLimits tiny = Wm::LimitsOf({0, 0, 1, 1}, thin, area);
    CHECK(tiny.minimum == Size{140, 35});
    // The width's maximum (3) is below the smallest frame and ignored; the height's (35) is not.
    CHECK(tiny.maximum == Size{4098, 35});
    // Only the side that is wrong is ignored.
    const Wm::FrameLimits mixed = Wm::LimitsOf({600, 100, 300, 800}, thin, area);
    CHECK(mixed.maximum == Size{4098, 834});

    // The same size for both is allowed: a fixed-size window.
    const Wm::FrameLimits fixed = Wm::LimitsOf({400, 300, 400, 300}, thin, area);
    CHECK(fixed.minimum == Size{402, 334});
    CHECK(fixed.maximum == Size{402, 334});

    const Wm::FrameLimits huge = Wm::LimitsOf({UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX},
                                              thin, {0, 0, 5000, 5000});
    CHECK(huge.minimum == Size{4098, 4130});
    CHECK(huge.maximum == Size{4098, 4130});
    const Wm::FrameLimits small_area =
        Wm::LimitsOf({UINT32_MAX, UINT32_MAX, 0, 0}, thin, {0, 0, 200, 100});
    CHECK(small_area.minimum == Size{200, 100});
    Wm::LimitsOf({1, 1, UINT32_MAX, UINT32_MAX}, thick, {Min32, Min32, Min32, Min32});
}

TEST_CASE("ClampFrameSize applies the limits, then the area", "[wm]")
{
    const Wm::FrameStyle style;
    const Rectangle area{0, 28, 1024, 678};
    const Wm::FrameLimits limits = Wm::LimitsOf({300, 200, 900, 600}, style, area);
    CHECK(Wm::ClampFrameSize({100, 100}, limits, area) == Size{302, 234});
    CHECK(Wm::ClampFrameSize({5000, 5000}, limits, area) == Size{902, 634});
    CHECK(Wm::ClampFrameSize({500, 400}, limits, area) == Size{500, 400});
    // The area has the last word.
    CHECK(Wm::ClampFrameSize({2000, 2000}, Wm::LimitsOf({}, style, area), area) ==
          Size{1024, 678});
    CHECK(Wm::ClampFrameSize({Min32, Max32}, limits, {0, 0, 0, 0}) == Size{0, 0});
    CHECK(Wm::ClampFrameSize({Max32, Min32}, limits, area).height == 234);
}

namespace
{

struct Handle
{
    Part part;
    // The prototype's `.hd` rules, in px from the padding box; INT32_MIN for "not set".
    int32_t left;
    int32_t right;
    int32_t top;
    int32_t bottom;
    int32_t width;
    int32_t height;
};

constexpr int32_t Unset = INT32_MIN;

// In the order of the DOM: ['n','s','e','w','ne','nw','se','sw'] (a later one is drawn over an
// earlier one at the same z-index).
const Handle Handles[] = {
    {Part::North, 6, 6, -3, Unset, Unset, 6},      {Part::South, 6, 6, Unset, -3, Unset, 6},
    {Part::East, Unset, -3, 6, 6, 6, Unset},       {Part::West, -3, Unset, 6, 6, 6, Unset},
    {Part::NorthEast, Unset, -3, -3, Unset, 10, 10}, {Part::NorthWest, -3, Unset, -3, Unset, 10, 10},
    {Part::SouthEast, Unset, -3, Unset, -3, 10, 10}, {Part::SouthWest, -3, Unset, Unset, -3, 10, 10},
};

// The handle's box in the frame's coordinates, by CSS absolute positioning inside a padding box
// whose top-left is (b, b) and whose size is (W - 2b, H - 2b).
Rectangle HandleBox(const Handle& h, int32_t frame_w, int32_t frame_h, int32_t b)
{
    const int32_t pw = frame_w - 2 * b;
    const int32_t ph = frame_h - 2 * b;
    int32_t x = 0;
    int32_t w = 0;
    if (h.left != Unset)
    {
        x = h.left;
        w = h.width != Unset ? h.width : pw - h.left - h.right;
    }
    else
    {
        w = h.width;
        x = pw - h.right - w;
    }
    int32_t y = 0;
    int32_t hgt = 0;
    if (h.top != Unset)
    {
        y = h.top;
        hgt = h.height != Unset ? h.height : ph - h.top - h.bottom;
    }
    else
    {
        hgt = h.height;
        y = ph - h.bottom - hgt;
    }
    return {b + x, b + y, w, hgt};
}

bool Hit(const Rectangle& r, int32_t x, int32_t y)
{
    return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

// What the browser would hit: handles (later over earlier) above the title bar's buttons, then
// the bar, then the body.
Part PrototypePart(int32_t x, int32_t y, int32_t frame_w, int32_t frame_h, int32_t b, bool left)
{
    Part found = Part::None;
    for (const Handle& h : Handles)
    {
        if (Hit(HandleBox(h, frame_w, frame_h, b), x, y))
        {
            found = h.part;
        }
    }
    if (found != Part::None)
    {
        return found;
    }
    // `.tb`: padding 0 4 0 6, gap 6, 26x24 buttons centred in 32 (4 px; the CSS has 4.5).
    struct Item
    {
        Part part;
        int32_t width;
    };
    const Item order_left[] = {{Part::Close, 26}, {Part::Minimize, 26}, {Part::Maximize, 26},
                               {Part::Title, 0},  {Part::Menu, 26}};
    const Item order_right[] = {{Part::Menu, 26}, {Part::Title, 0}, {Part::Minimize, 26},
                                {Part::Maximize, 26}, {Part::Close, 26}};
    const Item* order = left ? order_left : order_right;
    int32_t fixed = 6 + 4 + 4 * 6;
    for (int i = 0; i < 5; ++i)
    {
        fixed += order[i].width;
    }
    const int32_t title_width = std::max(0, frame_w - 2 * b - fixed);
    int32_t pen = b + 6;
    for (int i = 0; i < 5; ++i)
    {
        const int32_t w = order[i].part == Part::Title ? title_width : order[i].width;
        if (order[i].part != Part::Title)
        {
            if (Hit({pen, b + 4, w, 24}, x, y))
            {
                return order[i].part;
            }
        }
        pen += w + 6;
    }
    if (Hit({b, b, frame_w - 2 * b, 32}, x, y))
    {
        return Part::Title;
    }
    if (Hit({b, b + 32, frame_w - 2 * b, frame_h - 32 - 2 * b}, x, y))
    {
        return Part::Content;
    }
    return Part::None;
}

} // namespace

TEST_CASE("PartAt at every pixel of a 260x200 frame against the CSS rectangles", "[wm]")
{
    for (const int32_t border : {1, 2})
    {
        for (const Wm::ButtonLayout layout : {Wm::ButtonLayout::Left, Wm::ButtonLayout::Right})
        {
            Wm::FrameStyle style;
            style.border = border;
            style.layout = layout;
            const Size frame{260, 200};
            for (int32_t y = -6; y < frame.height + 6; ++y)
            {
                for (int32_t x = -6; x < frame.width + 6; ++x)
                {
                    const Part expected = PrototypePart(x, y, frame.width, frame.height, border,
                                                        layout == Wm::ButtonLayout::Left);
                    if (Wm::PartAt(x, y, frame, style) != expected)
                    {
                        FAIL("border " << border << " layout " << static_cast<int>(layout)
                                       << " at " << x << "," << y << ": got "
                                       << static_cast<int>(Wm::PartAt(x, y, frame, style))
                                       << ", want " << static_cast<int>(expected));
                    }
                }
            }
        }
    }
}

TEST_CASE("PartAt: the bands' edges, corners before edges, 2 px outside a 1 px frame", "[wm]")
{
    const Wm::FrameStyle style;
    const Size frame{260, 200};
    CHECK(Wm::PartAt(-2, 100, frame, style) == Part::West);
    CHECK(Wm::PartAt(-3, 100, frame, style) == Part::None);
    CHECK(Wm::PartAt(3, 100, frame, style) == Part::West);
    CHECK(Wm::PartAt(4, 100, frame, style) == Part::Content);
    CHECK(Wm::PartAt(100, -2, frame, style) == Part::North);
    CHECK(Wm::PartAt(100, 3, frame, style) == Part::North);
    CHECK(Wm::PartAt(100, 4, frame, style) == Part::Title);
    CHECK(Wm::PartAt(259 + 2, 100, frame, style) == Part::East);
    CHECK(Wm::PartAt(259 + 3, 100, frame, style) == Part::None);
    CHECK(Wm::PartAt(100, 199 + 2, frame, style) == Part::South);
    // 10x10 corners from b - 3: the edge starts at b + 6, so x = 7 is already the edge.
    CHECK(Wm::PartAt(6, -2, frame, style) == Part::NorthWest);
    CHECK(Wm::PartAt(7, -2, frame, style) == Part::NorthWest);
    CHECK(Wm::PartAt(8, -2, frame, style) == Part::North);
    CHECK(Wm::PartAt(-2, 6, frame, style) == Part::NorthWest);
    CHECK(Wm::PartAt(-2, 7, frame, style) == Part::NorthWest);
    CHECK(Wm::PartAt(-2, 8, frame, style) == Part::West);
    CHECK(Wm::PartAt(255, 195, frame, style) == Part::SouthEast);
    CHECK(Wm::PartAt(5, 195, frame, style) == Part::SouthWest);
    CHECK(Wm::PartAt(255, 5, frame, style) == Part::NorthEast);
    // A handle covers the top of a button.
    CHECK(Wm::PartAt(20, 3, frame, style) == Part::North);
    CHECK(Wm::PartAt(20, 5, frame, style) == Part::Close);
}

TEST_CASE("PartAt is safe at 32-bit extremes and for frames smaller than their insets", "[wm]")
{
    const Wm::FrameStyle style;
    for (const int32_t value : {Min32, -1, 0, 1, Max32})
    {
        for (const int32_t size : {Min32, -1, 0, 1, 5, Max32})
        {
            Wm::PartAt(value, value, {size, size}, style);
            Wm::PartAt(0, value, {size, size}, style);
        }
    }
    CHECK(Wm::PartAt(Min32, Min32, {260, 200}, style) == Part::None);
}

TEST_CASE("the buttons and the title text, in both layouts", "[wm]")
{
    Wm::FrameStyle left;
    Wm::FrameStyle right;
    right.layout = Wm::ButtonLayout::Right;
    const Size frame{762, 542};
    // Design 1.2: the left layout puts Close at b + 6, Minimize b + 38, Maximize b + 70 and the
    // window menu at W - b - 30, each 26x24 at y = b + 4.
    CHECK(Wm::ButtonRect(Part::Close, frame, left) == Rectangle{7, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Minimize, frame, left) == Rectangle{39, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Maximize, frame, left) == Rectangle{71, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Menu, frame, left) == Rectangle{731, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Menu, frame, right) == Rectangle{7, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Minimize, frame, right) == Rectangle{667, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Maximize, frame, right) == Rectangle{699, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Close, frame, right) == Rectangle{731, 5, 26, 24});
    CHECK(Wm::ButtonRect(Part::Title, frame, right) == Rectangle{0, 0, 0, 0});
    // The title text: left is centred in (b + 102 .. W - b - 36) less 64 on the right, right
    // runs from b + 38 to W - b - 100.
    CHECK(Wm::TitleTextRect(frame, left) == Rectangle{103, 9, 558, 16});
    CHECK(Wm::TitleTextRect(frame, right) == Rectangle{39, 9, 622, 16});
    Wm::FrameStyle thick;
    thick.border = 2;
    CHECK(Wm::ButtonRect(Part::Close, frame, thick) == Rectangle{8, 6, 26, 24});
    CHECK(Wm::TitleTextRect(frame, thick) == Rectangle{104, 10, 556, 16});
    CHECK(Wm::TitleBarRect(frame, left) == Rectangle{1, 1, 760, 32});
    CHECK(Wm::ContentRect(frame, left) == Rectangle{1, 33, 760, 508});
    CHECK(Wm::ContentRect(frame, thick) == Rectangle{2, 34, 758, 506});

    // The smallest frame: the four buttons fit side by side with no title between them.
    const Size smallest = Wm::MinimumFrame(left);
    CHECK(Wm::ButtonRect(Part::Maximize, smallest, left).x + 26 + 6 + 6 ==
          Wm::ButtonRect(Part::Menu, smallest, left).x);
    // A frame narrower than that is laid out as that one.
    CHECK(Wm::ButtonRect(Part::Menu, {50, 50}, left) == Wm::ButtonRect(Part::Menu, smallest, left));
    CHECK(Wm::TitleTextRect({50, 50}, left).width == 0);
}

TEST_CASE("a shell's reserved zones are cut to leave the minimum work area", "[wm]")
{
    const Size output{1024, 768};
    CHECK(Wm::ReservedFits(output, {28, 0, 62, 0}));
    CHECK(Wm::ReservedFits(output, {0, 0, 0, 0}));
    // Exactly the minimum left is allowed, one pixel less is not.
    CHECK(Wm::ReservedFits(output, {0, 0, 768 - Wm::MinimumAreaHeight, 0}));
    CHECK_FALSE(Wm::ReservedFits(output, {0, 0, 768 - Wm::MinimumAreaHeight + 1, 0}));
    CHECK(Wm::ReservedFits(output, {0, 1024 - Wm::MinimumAreaWidth, 0, 0}));
    CHECK_FALSE(Wm::ReservedFits(output, {0, 1024, 0, 0}));
    CHECK_FALSE(Wm::ReservedFits(output, {0, 600, 0, 600}));
    CHECK_FALSE(Wm::ReservedFits(output, {500, 0, 300, 0}));
    // A negative side counts as nothing.
    CHECK(Wm::ReservedFits(output, {-5, -5, -5, -5}));

    // What fits is kept as it is; what does not is cut, the bottom and the right first.
    CHECK(Wm::ClampReserved(output, {28, 0, 62, 0}) == Wm::Reserved{28, 0, 62, 0});
    const Wm::Reserved cut = Wm::ClampReserved(output, {500, 700, 900, 400});
    CHECK(cut.bottom == 768 - Wm::MinimumAreaHeight);
    CHECK(cut.top == 0);
    CHECK(cut.right == 700);
    CHECK(cut.left == 1024 - Wm::MinimumAreaWidth - 700);
    CHECK(Wm::ReservedFits(output, cut));
    CHECK(Wm::ClampReserved(output, {-3, -4, -5, -6}) == Wm::Reserved{0, 0, 0, 0});
    // An output smaller than the minimum has nothing to give, and a huge value cannot overflow.
    CHECK(Wm::ClampReserved({150, 60}, {10, 10, 10, 10}) == Wm::Reserved{0, 0, 0, 0});
    CHECK(Wm::ClampReserved({0, 0}, {INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX}) ==
          Wm::Reserved{0, 0, 0, 0});
    CHECK(Wm::ReservedFits({4096, 4096}, {1900, 1900, 1900, 1900}));
    CHECK_FALSE(Wm::ReservedFits({4096, 4096}, {INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX}));

    std::mt19937 random(7);
    for (int round = 0; round < 20000; ++round)
    {
        const Size size{static_cast<int32_t>(random() % 3000), static_cast<int32_t>(random() % 2000)};
        const Wm::Reserved asked{static_cast<int32_t>(random() % 4000) - 500,
                                 static_cast<int32_t>(random() % 4000) - 500,
                                 static_cast<int32_t>(random() % 4000) - 500,
                                 static_cast<int32_t>(random() % 4000) - 500};
        const Wm::Reserved kept = Wm::ClampReserved(size, asked);
        REQUIRE(Wm::ReservedFits(size, kept));
        const Rectangle area = Wm::Area(size, kept);
        REQUIRE(area.width >= std::min(size.width, Wm::MinimumAreaWidth));
        REQUIRE(area.height >= std::min(size.height, Wm::MinimumAreaHeight));
        if (Wm::ReservedFits(size, asked))
        {
            REQUIRE(Wm::Area(size, asked).width == area.width);
        }
    }
}

TEST_CASE("the frame, its parts, zones and thresholds at an interface scale (M45 D35, T23)", "[wm]")
{
    Wm::FrameStyle one;
    Wm::FrameStyle two;
    two.scale = 2000;
    const Size frame{600, 400};

    CHECK(Wm::Px(1, 2000) == 2);
    CHECK(Wm::Px(0, 2000) == 0);
    CHECK(Wm::Px(3, 1500) == 5);

    SECTION("the chrome around the content is twice as large and the content maps back")
    {
        const Size content{300, 200};
        const Size at_one = Wm::FrameSize(content, one);
        const Size at_two = Wm::FrameSize(content, two);
        CHECK(at_two.width - content.width == 2 * (at_one.width - content.width));
        CHECK(at_two.height - content.height == 2 * (at_one.height - content.height));
        CHECK(Wm::ContentSize(at_two, two).width == content.width);
        CHECK(Wm::ContentSize(at_two, two).height == content.height);
        CHECK(Wm::MinimumFrame(two).width == 2 * Wm::MinimumFrame(one).width);
        CHECK(Wm::MinimumFrame(two).height == 2 * Wm::MinimumFrame(one).height);

        const Rectangle bar_one = Wm::TitleBarRect(frame, one);
        const Rectangle bar_two = Wm::TitleBarRect(frame, two);
        CHECK(bar_two.height == 2 * bar_one.height);
        CHECK(bar_two.x == 2 * bar_one.x);
        const Rectangle area_two = Wm::ContentRect(frame, two);
        CHECK(area_two.y == bar_two.y + bar_two.height);
    }

    SECTION("buttons are twice as large and still found by PartAt")
    {
        for (const Part button : {Part::Close, Part::Minimize, Part::Maximize})
        {
            const Rectangle at_one = Wm::ButtonRect(button, frame, one);
            const Rectangle at_two = Wm::ButtonRect(button, frame, two);
            CHECK(at_two.width == 2 * at_one.width);
            CHECK(at_two.height == 2 * at_one.height);
            CHECK(Wm::PartAt(at_two.x + at_two.width / 2, at_two.y + at_two.height / 2, frame,
                             two) == button);
        }
    }

    SECTION("zone band, move threshold, double click and the resize floor")
    {
        const Rectangle area{0, 0, 1000, 800};
        CHECK(Wm::DetectZone(15, 400, area, 1000) == Zone::None);
        CHECK(Wm::DetectZone(15, 400, area, 2000) == Zone::Left);
        CHECK(Wm::DetectZone(25, 400, area, 2000) == Zone::None);

        CHECK(Wm::MoveStarted(6, 0, 1000));
        CHECK_FALSE(Wm::MoveStarted(6, 0, 2000));
        CHECK(Wm::MoveStarted(8, 0, 2000));

        CHECK(Wm::DoubleClick(0, 0, 0, 100, 6, 0, 1000) == false);
        CHECK(Wm::DoubleClick(0, 0, 0, 100, 6, 0, 2000) == true);

        const Wm::FrameLimits free{{0, 0}, {Wm::LimitCap, Wm::LimitCap}};
        CHECK(Wm::ResizeFloor(free, 1000).width == Wm::ResizeMinimumWidth);
        CHECK(Wm::ResizeFloor(free, 2000).width == 2 * Wm::ResizeMinimumWidth);
        CHECK(Wm::ResizeFloor(free, 2000).height == 2 * Wm::ResizeMinimumHeight);
    }

    SECTION("a new window is placed with scaled margins")
    {
        const Rectangle area{0, 0, 1600, 1000};
        const Rectangle at_one = Wm::Place({400, 300}, 0, area, 1000);
        const Rectangle at_two = Wm::Place({400, 300}, 0, area, 2000);
        CHECK(at_two.width == 400);
        CHECK(at_two.height == 300);
        CHECK(at_two.x >= at_one.x);
    }
}
