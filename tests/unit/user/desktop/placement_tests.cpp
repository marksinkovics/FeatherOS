#include <catch2/catch_test_macros.hpp>

#include "user/desktop/placement.h"

#include <algorithm>
#include <cstdint>
#include <random>

using namespace FeatherOS::Desktop;
namespace G = FeatherOS::Graphics;

namespace
{

constexpr G::Rectangle Screen = {0, 0, 1024, 768};
constexpr PopupMargin NoMargin = {0, 0, 0, 0};

PopupPosition Place(const G::Rectangle& anchor, int32_t width, int32_t height,
                    const PopupMargin& margin, PopupSide side,
                    const G::Rectangle& output = Screen)
{
    return PlacePopup(anchor, width, height, margin, output, side);
}

// The same rules written the other way round, with a wider type: used for the random cases.
PopupPosition Reference(const G::Rectangle& anchor, int32_t buffer_width, int32_t buffer_height,
                        const PopupMargin& margin, const G::Rectangle& output, PopupSide side)
{
    const __int128 ml = margin.left < 0 ? 0 : margin.left;
    const __int128 mt = margin.top < 0 ? 0 : margin.top;
    const __int128 mr = margin.right < 0 ? 0 : margin.right;
    const __int128 mb = margin.bottom < 0 ? 0 : margin.bottom;
    __int128 bw = static_cast<__int128>(buffer_width) - ml - mr;
    __int128 bh = static_cast<__int128>(buffer_height) - mt - mb;
    bw = bw < 0 ? 0 : bw;
    bh = bh < 0 ? 0 : bh;
    const __int128 aw = anchor.width < 0 ? 0 : anchor.width;
    const __int128 ah = anchor.height < 0 ? 0 : anchor.height;
    __int128 x = anchor.x;
    __int128 y = static_cast<__int128>(anchor.y) + ah + 3;
    __int128 clamp = 6;
    if (side == PopupSide::BelowRight)
    {
        x = static_cast<__int128>(anchor.x) + aw - bw;
    }
    else if (side == PopupSide::Corner)
    {
        y = anchor.y;
    }
    else if (side == PopupSide::Above)
    {
        clamp = 4;
        const __int128 twice = 2 * static_cast<__int128>(anchor.x) + aw - bw;
        x = twice >= 0 ? twice / 2 : -((-twice + 1) / 2);
        y = static_cast<__int128>(anchor.y) - bh - 6;
        if (y < static_cast<__int128>(output.y) + 4)
        {
            y = static_cast<__int128>(anchor.y) + ah + 6;
        }
    }
    const auto fit = [clamp](__int128 value, __int128 size, __int128 low, __int128 extent)
    {
        const __int128 high = low + extent - size - clamp;
        const __int128 capped = value > high ? high : value;
        return capped < low + clamp ? low + clamp : capped;
    };
    const __int128 ow = output.width < 0 ? 0 : output.width;
    const __int128 oh = output.height < 0 ? 0 : output.height;
    x = fit(x, bw, output.x, ow) - ml;
    y = fit(y, bh, output.y, oh) - mt;
    const auto cut = [](__int128 value)
    {
        return static_cast<int32_t>(value < INT32_MIN ? INT32_MIN
                                                      : (value > INT32_MAX ? INT32_MAX : value));
    };
    return PopupPosition{cut(x), cut(y)};
}

} // namespace

// ----------------------------------------------------------------------------------------------
// T15: placement (D14)

TEST_CASE("placement below the anchor is 3 px under it with its left edges aligned", "[placement]")
{
    const PopupMargin margin = {10, 8, 10, 16};
    // The box is 180x76: the buffer less the shadow.
    const PopupPosition at = Place({100, 50, 80, 24}, 200, 100, margin, PopupSide::Below);
    CHECK(at.x == 100 - 10);
    CHECK(at.y == 50 + 24 + 3 - 8);
}

TEST_CASE("placement below and right-aligned puts the box's right edge at the anchor's", "[placement]")
{
    const PopupPosition at = Place({400, 50, 80, 24}, 200, 100, NoMargin, PopupSide::BelowRight);
    CHECK(at.x == 400 + 80 - 200);
    CHECK(at.y == 77);
}

TEST_CASE("placement at the corner is the anchor's top-left, with no gap", "[placement]")
{
    const PopupPosition at = Place({500, 400, 0, 0}, 200, 100, {10, 8, 10, 16}, PopupSide::Corner);
    CHECK(at.x == 490);
    CHECK(at.y == 392);
}

TEST_CASE("placement above is a tooltip: centred, 6 px up, 4 px from the edges", "[placement]")
{
    const PopupPosition at = Place({500, 400, 80, 24}, 100, 30, NoMargin, PopupSide::Above);
    CHECK(at.x == 500 + (80 - 100) / 2);
    CHECK(at.y == 400 - 30 - 6);
}

TEST_CASE("placement of a tooltip with no room above goes below, 6 px under", "[placement]")
{
    const PopupPosition at = Place({500, 10, 80, 24}, 100, 30, NoMargin, PopupSide::Above);
    CHECK(at.y == 10 + 24 + 6);
    // Room for exactly the 4 px clamp stays above.
    const PopupPosition tight = Place({500, 4 + 30 + 6, 80, 24}, 100, 30, NoMargin, PopupSide::Above);
    CHECK(tight.y == 4);
    const PopupPosition short_by_one =
        Place({500, 4 + 30 + 6 - 1, 80, 24}, 100, 30, NoMargin, PopupSide::Above);
    CHECK(short_by_one.y == 4 + 30 + 6 - 1 + 24 + 6);
}

TEST_CASE("placement centres an odd difference by rounding down on both sides", "[placement]")
{
    CHECK(Place({500, 400, 81, 24}, 100, 30, NoMargin, PopupSide::Above).x == 500 - 10);
    CHECK(Place({500, 400, 100, 24}, 81, 30, NoMargin, PopupSide::Above).x == 500 + 9);
    // Negative positions round down too (an anchor left of the output, then clamped).
    const G::Rectangle wide = {-1000, 0, 2000, 768};
    CHECK(Place({-501, 400, 0, 24}, 101, 30, NoMargin, PopupSide::Above, wide).x == -501 - 51);
}

TEST_CASE("placement clamps a menu 6 px inside the output at every corner, without flipping",
          "[placement]")
{
    const PopupMargin margin = {10, 8, 10, 16};
    // The box is 180x76: its left edge is at most 1024 - 180 - 6 = 838 and its top at most
    // 768 - 76 - 6 = 686; the buffer starts 10 and 8 px before the box.
    const struct
    {
        G::Rectangle anchor;
        PopupSide side;
        int32_t x;
        int32_t y;
    } cases[] = {
        {{0, 0, 10, 10}, PopupSide::Below, 6 - 10, 13 - 8},
        {{1010, 0, 10, 10}, PopupSide::Below, 838 - 10, 13 - 8},
        {{0, 750, 10, 10}, PopupSide::Below, 6 - 10, 686 - 8},
        {{1010, 750, 10, 10}, PopupSide::Below, 838 - 10, 686 - 8},
        {{0, 0, 0, 0}, PopupSide::Corner, 6 - 10, 6 - 8},
        {{1023, 0, 0, 0}, PopupSide::Corner, 838 - 10, 6 - 8},
        {{0, 767, 0, 0}, PopupSide::Corner, 6 - 10, 686 - 8},
        {{1023, 767, 0, 0}, PopupSide::Corner, 838 - 10, 686 - 8},
        {{0, 0, 10, 10}, PopupSide::BelowRight, 6 - 10, 13 - 8},
        {{1014, 750, 10, 10}, PopupSide::BelowRight, 838 - 10, 686 - 8},
    };
    for (const auto& item : cases)
    {
        const PopupPosition at = Place(item.anchor, 200, 100, margin, item.side);
        CHECK(at.x == item.x);
        CHECK(at.y == item.y);
    }
}

TEST_CASE("placement of a tooltip is clamped 4 px inside the output", "[placement]")
{
    CHECK(Place({0, 300, 10, 10}, 100, 30, NoMargin, PopupSide::Above).x == 4);
    CHECK(Place({1020, 300, 4, 10}, 100, 30, NoMargin, PopupSide::Above).x == 1024 - 100 - 4);
    // The far clamp holds, also when the fallback below would leave the output.
    CHECK(Place({500, 760, 10, 10}, 100, 30, NoMargin, PopupSide::Above).y == 760 - 30 - 6);
    CHECK(Place({500, 0, 10, 760}, 100, 30, NoMargin, PopupSide::Above).y == 768 - 30 - 4);
}

TEST_CASE("placement of a box larger than the output keeps its top-left inside", "[placement]")
{
    // The far edge is applied first and the near edge wins: the box starts at the clamp.
    const PopupPosition plain = Place({300, 300, 10, 10}, 2000, 1000, NoMargin, PopupSide::Below);
    CHECK(plain.x == 6);
    CHECK(plain.y == 6);
    const PopupPosition shadow =
        Place({300, 300, 10, 10}, 2000, 1000, {10, 8, 10, 16}, PopupSide::Below);
    CHECK(shadow.x == 6 - 10);
    CHECK(shadow.y == 6 - 8);
    const PopupPosition tip = Place({300, 300, 10, 10}, 2000, 1000, NoMargin, PopupSide::Above);
    CHECK(tip.x == 4);
    CHECK(tip.y == 4);
    // An output smaller than the clamps themselves.
    const G::Rectangle tiny = {0, 0, 5, 5};
    const PopupPosition small = Place({0, 0, 0, 0}, 50, 50, NoMargin, PopupSide::Corner, tiny);
    CHECK(small.x == 6);
    CHECK(small.y == 6);
}

TEST_CASE("placement follows an output that does not start at 0", "[placement]")
{
    const G::Rectangle output = {100, 50, 800, 600};
    CHECK(Place({0, 0, 10, 10}, 200, 100, NoMargin, PopupSide::Below, output).x == 106);
    CHECK(Place({0, 0, 10, 10}, 200, 100, NoMargin, PopupSide::Below, output).y == 56);
    CHECK(Place({5000, 5000, 10, 10}, 200, 100, NoMargin, PopupSide::Below, output).x ==
          100 + 800 - 200 - 6);
    CHECK(Place({5000, 5000, 10, 10}, 200, 100, NoMargin, PopupSide::Below, output).y ==
          50 + 600 - 100 - 6);
    // A tooltip has no room above the output's own top, not above 0.
    CHECK(Place({400, 60, 10, 10}, 50, 30, NoMargin, PopupSide::Above, output).y == 60 + 10 + 6);
}

TEST_CASE("placement ignores negative margins and a margin larger than the buffer", "[placement]")
{
    const PopupPosition negative =
        Place({100, 100, 10, 10}, 200, 100, {-5, -5, -5, -5}, PopupSide::Below);
    CHECK(negative.x == 100);
    CHECK(negative.y == 113);
    // The box is 0x0: the anchor's corner, and the shadow reaches back by the margin.
    const PopupPosition big = Place({100, 100, 10, 10}, 20, 20, {30, 30, 30, 30}, PopupSide::Below);
    CHECK(big.x == 100 - 30);
    CHECK(big.y == 113 - 30);
    const PopupPosition at_edge =
        Place({1023, 760, 0, 0}, 20, 20, {30, 30, 30, 30}, PopupSide::Below);
    CHECK(at_edge.x == 1024 - 6 - 30);
    CHECK(at_edge.y == 768 - 6 - 30);
}

TEST_CASE("placement treats a negative anchor size as none", "[placement]")
{
    const PopupPosition negative = Place({100, 100, -50, -60}, 100, 50, NoMargin, PopupSide::Below);
    const PopupPosition zero = Place({100, 100, 0, 0}, 100, 50, NoMargin, PopupSide::Below);
    CHECK(negative.x == zero.x);
    CHECK(negative.y == zero.y);
    const PopupPosition right =
        Place({100, 100, INT32_MIN, INT32_MIN}, 40, 50, NoMargin, PopupSide::BelowRight);
    CHECK(right.x == 100 - 40);
    CHECK(right.y == 103);
}

TEST_CASE("placement survives anchors at the limits of int32", "[placement]")
{
    const int32_t limits[] = {INT32_MIN, INT32_MIN + 1, -1, 0, 1, INT32_MAX - 1, INT32_MAX};
    for (const PopupSide side :
         {PopupSide::Below, PopupSide::BelowRight, PopupSide::Corner, PopupSide::Above})
    {
        for (const int32_t x : limits)
        {
            for (const int32_t y : limits)
            {
                for (const int32_t w : limits)
                {
                    for (const int32_t h : limits)
                    {
                        const G::Rectangle anchor = {x, y, w, h};
                        const PopupPosition at =
                            Place(anchor, 200, 100, {10, 8, 10, 16}, side);
                        const PopupPosition want =
                            Reference(anchor, 200, 100, {10, 8, 10, 16}, Screen, side);
                        REQUIRE(at.x == want.x);
                        REQUIRE(at.y == want.y);
                        // Far off the output still lands on it.
                        REQUIRE(at.x >= 4 - 10);
                        REQUIRE(at.y >= 4 - 8);
                        REQUIRE(at.x <= 1024 - 6);
                        REQUIRE(at.y <= 768 - 4);
                    }
                }
            }
        }
    }
}

TEST_CASE("placement with huge margins, buffers and outputs stays in int32", "[placement]")
{
    const PopupMargin huge = {INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX};
    const PopupPosition at = Place({100, 100, 10, 10}, INT32_MAX, INT32_MAX, huge, PopupSide::Below);
    const PopupPosition want = Reference({100, 100, 10, 10}, INT32_MAX, INT32_MAX, huge, Screen,
                                         PopupSide::Below);
    CHECK(at.x == want.x);
    CHECK(at.y == want.y);
    const G::Rectangle big = {INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX};
    const PopupPosition far =
        Place({INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX}, INT32_MAX, INT32_MAX,
              {INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN}, PopupSide::BelowRight, big);
    const PopupPosition far_want =
        Reference({INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX}, INT32_MAX, INT32_MAX,
                  {INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN}, big, PopupSide::BelowRight);
    CHECK(far.x == far_want.x);
    CHECK(far.y == far_want.y);
}

TEST_CASE("placement of a box that fits is always inside the output by the clamp", "[placement]")
{
    std::mt19937 random(41);
    const auto pick = [&random](int32_t low, int32_t high)
    { return std::uniform_int_distribution<int32_t>(low, high)(random); };
    for (int round = 0; round < 200000; ++round)
    {
        const G::Rectangle output = {pick(-300, 300), pick(-300, 300), pick(0, 2200), pick(0, 1500)};
        const G::Rectangle anchor = {pick(-3000, 3000), pick(-3000, 3000), pick(-50, 400),
                                     pick(-50, 300)};
        const PopupMargin margin = {pick(-5, 40), pick(-5, 40), pick(-5, 60), pick(-5, 60)};
        const int32_t width = pick(0, 2500);
        const int32_t height = pick(0, 1700);
        const auto side = static_cast<PopupSide>(pick(1, 4));
        const PopupPosition at = Place(anchor, width, height, margin, side, output);
        const PopupPosition want = Reference(anchor, width, height, margin, output, side);
        REQUIRE(at.x == want.x);
        REQUIRE(at.y == want.y);

        const int64_t clamp = side == PopupSide::Above ? 4 : 6;
        const int64_t ml = margin.left < 0 ? 0 : margin.left;
        const int64_t mt = margin.top < 0 ? 0 : margin.top;
        const int64_t mr = margin.right < 0 ? 0 : margin.right;
        const int64_t mb = margin.bottom < 0 ? 0 : margin.bottom;
        const int64_t bw = std::max<int64_t>(width - ml - mr, 0);
        const int64_t bh = std::max<int64_t>(height - mt - mb, 0);
        const int64_t box_x = int64_t{at.x} + ml;
        const int64_t box_y = int64_t{at.y} + mt;
        REQUIRE(box_x >= output.x + clamp);
        REQUIRE(box_y >= output.y + clamp);
        if (bw <= output.width - 2 * clamp)
        {
            REQUIRE(box_x + bw <= int64_t{output.x} + output.width - clamp);
        }
        if (bh <= output.height - 2 * clamp)
        {
            REQUIRE(box_y + bh <= int64_t{output.y} + output.height - clamp);
        }
    }
}
