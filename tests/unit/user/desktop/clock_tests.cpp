#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/clock.h"

#include <cstdint>
#include <limits>
#include <random>
#include <vector>

using namespace FeatherOS::Desktop;

TEST_CASE("milliseconds come from seconds and nanoseconds without wrapping", "[clock]")
{
    CHECK(MillisecondsOf(5, 1'500'000) == 5001);
    CHECK(MillisecondsOf(0, 999'999) == 0);
    CHECK(MillisecondsOf(0, 1'000'000) == 1);
    CHECK(MillisecondsOf(100'000'000, 0) == 100'000'000'000);
    CHECK(MillisecondsOf(-1, 0) == 0);
    CHECK(MillisecondsOf(0, -5'000'000) == 0);
    const int64_t saturated = MillisecondsOf(std::numeric_limits<int64_t>::max(), 999'999'999);
    CHECK(saturated > 0);
    CHECK(saturated <= std::numeric_limits<int64_t>::max() / 4);
    // 2^32 ms is 49.7 days: the 64-bit value goes on where an event time wraps.
    CHECK(MillisecondsOf(4'294'968, 0) == 4'294'968'000);
}

TEST_CASE("event times compare across the 32-bit wrap", "[clock]")
{
    CHECK(TimeBefore(1, 2));
    CHECK_FALSE(TimeBefore(2, 1));
    CHECK_FALSE(TimeBefore(7, 7));
    CHECK(TimeBefore(0xFFFFFFF0U, 5));
    CHECK_FALSE(TimeBefore(5, 0xFFFFFFF0U));
    CHECK(TimeBefore(0x7FFFFFFFU, 0x80000000U));
}

TEST_CASE("a clock with nothing asked for has no deadline", "[clock]")
{
    FrameClock clock;
    CHECK(clock.DueAt(0) == NoDeadline);
    CHECK(clock.DueAt(123456) == NoDeadline);
    CHECK(clock.TimeoutMs(500) == -1);
    CHECK_FALSE(clock.Due(500));
    clock.Presented(500);
    CHECK(clock.TimeoutMs(501) == -1);
    clock.Damaged(600);
    clock.Presented(620);
    CHECK(clock.TimeoutMs(621) == -1);
    clock.PointerMoved(700);
    clock.Presented(700);
    CHECK(clock.TimeoutMs(701) == -1);
}

TEST_CASE("damage is presented on the next tick of the grid", "[clock]")
{
    FrameClock clock;
    clock.Damaged(5);
    CHECK(clock.DueAt(5) == 20);
    CHECK(clock.TimeoutMs(5) == 15);
    CHECK_FALSE(clock.Due(19));
    CHECK(clock.Due(20));
    CHECK(clock.TimeoutMs(20) == 0);
    CHECK(clock.TimeoutMs(33) == 0);

    SECTION("damage on a tick is due at once when nothing was presented")
    {
        FrameClock fresh;
        fresh.Damaged(40);
        CHECK(fresh.Due(40));
        CHECK(fresh.DueAt(40) == 40);
    }
    SECTION("more damage does not move the deadline")
    {
        clock.Damaged(12);
        clock.Damaged(19);
        CHECK(clock.DueAt(19) == 20);
    }
    SECTION("after a frame the next one is on a later tick")
    {
        clock.Presented(20);
        clock.Damaged(20);
        CHECK(clock.DueAt(20) == 40);
        clock.Presented(40);
        clock.Damaged(41);
        CHECK(clock.DueAt(41) == 60);
        clock.Presented(60);
        clock.Damaged(95);
        CHECK(clock.DueAt(95) == 100);
    }
}

TEST_CASE("a late frame does not make the grid burst", "[clock]")
{
    for (const int64_t cost : {0, 1, 7, 12, 19, 21, 35, 60, 155})
    {
        FrameClock clock;
        int64_t now = 3;
        clock.Damaged(now);
        std::vector<int64_t> presents;
        for (int guard = 0; now < 3000; ++guard)
        {
            REQUIRE(guard < 1000);
            const int32_t wait = clock.TimeoutMs(now);
            REQUIRE(wait >= 0);
            now += wait;
            REQUIRE(clock.Due(now));
            now += cost;
            clock.Presented(now);
            presents.push_back(now);
            clock.Damaged(now);
        }
        for (size_t index = 1; index < presents.size(); ++index)
        {
            CHECK(presents[index] - presents[index - 1] >= PointerGap + cost);
            CHECK(presents[index] - presents[index - 1] <= FrameGrid * 2 + cost);
        }
        if (cost == 0)
        {
            for (const int64_t time : presents)
            {
                CHECK(time % FrameGrid == 0);
            }
        }
    }
}

TEST_CASE("a frame that is late by almost a tick is not followed by one at once", "[clock]")
{
    FrameClock clock;
    clock.Damaged(1);
    clock.Presented(39);
    clock.Damaged(39);
    CHECK(clock.DueAt(39) == 60);
}

TEST_CASE("a pointer move alone is presented at once but not within 10 ms", "[clock]")
{
    FrameClock clock;
    clock.PointerMoved(3);
    CHECK(clock.TimeoutMs(3) == 0);
    CHECK(clock.Due(3));
    clock.Presented(3);
    clock.PointerMoved(5);
    CHECK(clock.DueAt(5) == 13);
    CHECK(clock.TimeoutMs(5) == 8);
    CHECK_FALSE(clock.Due(12));
    CHECK(clock.Due(13));
    clock.Presented(13);
    clock.PointerMoved(50);
    CHECK(clock.Due(50));
    CHECK(clock.DueAt(50) == 50);
    clock.PointerMoved(52);
    CHECK(clock.DueAt(52) == 50);
}

TEST_CASE("a pointer move beside damage waits for the grid", "[clock]")
{
    FrameClock clock;
    clock.Presented(0);
    clock.PointerMoved(3);
    CHECK(clock.DueAt(3) == 10);
    clock.Damaged(4);
    CHECK(clock.DueAt(4) == 20);
    clock.Presented(20);
    CHECK(clock.DueAt(21) == NoDeadline);
}

TEST_CASE("a suspended clock has no deadline and keeps what was asked for", "[clock]")
{
    FrameClock clock;
    clock.Damaged(5);
    clock.PointerMoved(6);
    clock.Suspend(true);
    CHECK(clock.DueAt(100) == NoDeadline);
    CHECK(clock.TimeoutMs(100) == -1);
    CHECK_FALSE(clock.Due(100));
    clock.Suspend(false);
    CHECK(clock.Due(100));
    CHECK(clock.TimeoutMs(100) == 0);
}

TEST_CASE("a clock that jumps forward is due once and then back on the grid", "[clock]")
{
    FrameClock clock;
    clock.Damaged(100);
    clock.Presented(120);
    clock.Damaged(121);
    const int64_t jumped = 10'000'003;
    CHECK(clock.Due(jumped));
    CHECK(clock.TimeoutMs(jumped) == 0);
    clock.Presented(jumped);
    CHECK(clock.TimeoutMs(jumped) == -1);
    clock.Damaged(jumped + 1);
    CHECK(clock.DueAt(jumped + 1) == 10'000'020);
    CHECK(clock.TimeoutMs(jumped + 1) == 16);
}

TEST_CASE("a clock that goes back is not stuck far in the future", "[clock]")
{
    FrameClock clock;
    clock.Presented(1000);
    clock.Damaged(5);
    CHECK(clock.DueAt(5) <= 5 + FrameGrid + PointerGap);
    clock.PointerMoved(6);
    clock.Presented(6);
    clock.PointerMoved(2);
    CHECK(clock.DueAt(2) <= 2 + PointerGap);
}

TEST_CASE("times beyond 2^32 milliseconds and near the largest keep their order", "[clock]")
{
    FrameClock clock;
    const int64_t base = (int64_t{1} << 33) + 7;
    clock.Damaged(base);
    CHECK(clock.DueAt(base) % FrameGrid == 0);
    CHECK(clock.DueAt(base) >= base);
    CHECK(clock.DueAt(base) < base + FrameGrid);
    clock.Presented(base + 25);

    const int64_t huge = std::numeric_limits<int64_t>::max() / 4;
    clock.Damaged(huge);
    CHECK(clock.DueAt(huge) >= huge);
    CHECK(clock.TimeoutMs(huge) >= 0);
    clock.Presented(huge);
    clock.PointerMoved(huge);
    CHECK(clock.TimeoutMs(huge) > 0);
}

TEST_CASE("random calls never give a deadline before what was asked for", "[clock]")
{
    std::mt19937 random(12345);
    FrameClock clock;
    int64_t now = 0;
    int64_t last_presented = -1000;
    bool damaged = false;
    bool pointer = false;
    int64_t damaged_since = 0;
    int64_t pointer_since = 0;
    for (int step = 0; step < 20000; ++step)
    {
        now += static_cast<int64_t>(random() % 30);
        switch (random() % 4)
        {
        case 0:
            if (!damaged)
            {
                damaged_since = now;
            }
            damaged = true;
            clock.Damaged(now);
            break;
        case 1:
            if (!pointer)
            {
                pointer_since = now;
            }
            pointer = true;
            clock.PointerMoved(now);
            break;
        case 2:
            if (clock.Due(now))
            {
                REQUIRE((damaged || pointer));
                CHECK(now - last_presented >= PointerGap);
                clock.Presented(now);
                last_presented = now;
                damaged = false;
                pointer = false;
            }
            break;
        default:
            break;
        }
        const int64_t due = clock.DueAt(now);
        if (!damaged && !pointer)
        {
            REQUIRE(due == NoDeadline);
            continue;
        }
        REQUIRE(due != NoDeadline);
        if (damaged)
        {
            CHECK(due >= damaged_since);
            CHECK(due % FrameGrid == 0);
            CHECK(due >= last_presented + PointerGap);
        }
        else
        {
            CHECK(due >= pointer_since);
            CHECK(due >= last_presented + PointerGap);
        }
        CHECK(clock.TimeoutMs(now) == (due <= now ? 0 : static_cast<int32_t>(due - now)));
    }
}
