#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/clock.h"

#include <cstdint>
#include <limits>
#include <random>
#include <vector>

using namespace FeatherOS::Desktop;

namespace
{

int64_t Micros(int64_t milliseconds)
{
    return milliseconds * 1000;
}

int64_t Max64(int64_t first, int64_t second)
{
    return first > second ? first : second;
}

} // namespace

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
    CHECK(clock.TimeoutMs(Micros(500)) == -1);
    CHECK_FALSE(clock.Due(500));
    clock.Presented(500, 500);
    CHECK(clock.TimeoutMs(Micros(501)) == -1);
    clock.Damaged(600);
    clock.Presented(600, 620);
    CHECK(clock.TimeoutMs(Micros(621)) == -1);
    clock.PointerMoved(700);
    clock.Presented(700, 700);
    CHECK(clock.TimeoutMs(Micros(701)) == -1);
}

TEST_CASE("damage is presented on the next tick of the grid", "[clock]")
{
    FrameClock clock;
    clock.Damaged(5);
    CHECK(clock.DueAt(5) == 20);
    CHECK(clock.TimeoutMs(Micros(5)) == 15);
    CHECK_FALSE(clock.Due(19));
    CHECK(clock.Due(20));
    CHECK(clock.TimeoutMs(Micros(20)) == 0);
    CHECK(clock.TimeoutMs(Micros(33)) == 0);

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
        clock.Presented(20, 20);
        clock.Damaged(20);
        CHECK(clock.DueAt(20) == 40);
        clock.Presented(40, 40);
        clock.Damaged(41);
        CHECK(clock.DueAt(41) == 60);
        clock.Presented(60, 60);
        clock.Damaged(95);
        CHECK(clock.DueAt(95) == 100);
    }
}

namespace
{

int64_t IdleAfter(int64_t cost)
{
    return (cost + IdleDivisor - 1) / IdleDivisor;
}

struct Frames
{
    std::vector<int64_t> starts;
    std::vector<int64_t> ends;
};

// Damage arrives the moment each frame ends, as it does while a window is dragged.
Frames DragFrames(int64_t cost, int64_t until)
{
    FrameClock clock;
    int64_t now = 3;
    clock.Damaged(now);
    Frames frames;
    for (int guard = 0; now < until; ++guard)
    {
        REQUIRE(guard < 1000);
        const int32_t wait = clock.TimeoutMs(Micros(now));
        REQUIRE(wait >= 0);
        now += wait;
        REQUIRE(clock.Due(now));
        const int64_t start = now;
        now += cost;
        clock.Presented(start, now);
        frames.starts.push_back(start);
        frames.ends.push_back(now);
        clock.Damaged(now);
    }
    return frames;
}

} // namespace

TEST_CASE("a late frame does not make the grid burst", "[clock]")
{
    for (const int64_t cost : {0, 1, 7, 12, 15, 16, 17, 19, 21, 35, 60, 155})
    {
        const Frames frames = DragFrames(cost, 3000);
        CAPTURE(cost);
        for (size_t index = 1; index < frames.starts.size(); ++index)
        {
            const int64_t gap = frames.starts[index] - frames.starts[index - 1];
            CHECK(gap >= PointerGap);
            CHECK(frames.starts[index] >= frames.ends[index - 1] + IdleAfter(cost));
            CHECK(gap <= Max64(cost + IdleAfter(cost), PointerGap) + FrameGrid);
        }
        if (cost == 0)
        {
            for (const int64_t time : frames.starts)
            {
                CHECK(time % FrameGrid == 0);
            }
        }
    }
}

TEST_CASE("frames of up to 16 ms follow each other on every tick, longer ones skip one", "[clock]")
{
    for (const int64_t cost : {1, 11, 12, 15, 16})
    {
        const Frames frames = DragFrames(cost, 2000);
        CAPTURE(cost);
        for (size_t index = 1; index < frames.starts.size(); ++index)
        {
            CHECK(frames.starts[index] - frames.starts[index - 1] == FrameGrid);
        }
    }
    for (const int64_t cost : {17, 19, 24})
    {
        const Frames frames = DragFrames(cost, 2000);
        CAPTURE(cost);
        for (size_t index = 1; index < frames.starts.size(); ++index)
        {
            CHECK(frames.starts[index] - frames.starts[index - 1] == 2 * FrameGrid);
        }
    }
}

TEST_CASE("a frame never takes more than IdleDivisor of IdleDivisor + 1 of the time", "[clock]")
{
    for (const int64_t cost : {1, 2, 3, 5, 9, 10, 13, 16, 17, 20, 21, 33, 40, 41, 99, 100, 250})
    {
        const Frames frames = DragFrames(cost, 20'000);
        CAPTURE(cost);
        REQUIRE(frames.starts.size() > 4);
        for (size_t index = 1; index < frames.starts.size(); ++index)
        {
            const int64_t gap = frames.starts[index] - frames.starts[index - 1];
            CHECK(cost * (IdleDivisor + 1) <= gap * IdleDivisor);
        }
    }
}

TEST_CASE("a frame that is late by almost a tick is not followed by one at once", "[clock]")
{
    FrameClock clock;
    clock.Damaged(1);
    clock.Presented(20, 39);
    clock.Damaged(39);
    CHECK(clock.DueAt(39) == 60);

    SECTION("a frame that leaves its idle share before the tick is followed by the tick")
    {
        FrameClock shorter;
        shorter.Presented(20, 36);
        shorter.Damaged(36);
        CHECK(shorter.DueAt(36) == 40);
        FrameClock longer;
        longer.Presented(20, 37);
        longer.Damaged(37);
        CHECK(longer.DueAt(37) == 60);
    }
    SECTION("the gap is counted from the start of the frame")
    {
        FrameClock early;
        early.Presented(20, 31);
        early.Damaged(31);
        CHECK(early.DueAt(31) == 40);
    }
}

TEST_CASE("a pointer move alone is presented at once but not within 10 ms", "[clock]")
{
    FrameClock clock;
    clock.PointerMoved(3);
    CHECK(clock.TimeoutMs(Micros(3)) == 0);
    CHECK(clock.Due(3));
    clock.Presented(3, 3);
    clock.PointerMoved(5);
    CHECK(clock.DueAt(5) == 13);
    CHECK(clock.TimeoutMs(Micros(5)) == 8);
    CHECK_FALSE(clock.Due(12));
    CHECK(clock.Due(13));
    clock.Presented(13, 13);
    clock.PointerMoved(50);
    CHECK(clock.Due(50));
    CHECK(clock.DueAt(50) == 50);
    clock.PointerMoved(52);
    CHECK(clock.DueAt(52) == 50);
}

TEST_CASE("a pointer-only frame counts 10 ms from its start, and a long one rests", "[clock]")
{
    FrameClock clock;
    clock.Presented(3, 7);
    clock.PointerMoved(7);
    CHECK(clock.DueAt(7) == 13);

    // A frame of 37 ms must not be followed by another at once, but by one a quarter of its length
    // later.
    FrameClock slow;
    slow.Presented(3, 40);
    slow.PointerMoved(40);
    CHECK(slow.DueAt(40) == 40 + IdleAfter(37));
    CHECK_FALSE(slow.Due(40));
    CHECK(slow.Due(40 + IdleAfter(37)));
    slow.PointerMoved(41);
    CHECK(slow.DueAt(41) == 40 + IdleAfter(37));
}

TEST_CASE("a pointer move beside damage waits for the grid", "[clock]")
{
    FrameClock clock;
    clock.Presented(0, 0);
    clock.PointerMoved(3);
    CHECK(clock.DueAt(3) == 10);
    clock.Damaged(4);
    CHECK(clock.DueAt(4) == 20);
    clock.Presented(20, 20);
    CHECK(clock.DueAt(21) == NoDeadline);
}

TEST_CASE("a suspended clock has no deadline and keeps what was asked for", "[clock]")
{
    FrameClock clock;
    clock.Damaged(5);
    clock.PointerMoved(6);
    clock.Suspend(true);
    CHECK(clock.DueAt(100) == NoDeadline);
    CHECK(clock.TimeoutMs(Micros(100)) == -1);
    CHECK_FALSE(clock.Due(100));
    clock.Suspend(false);
    CHECK(clock.Due(100));
    CHECK(clock.TimeoutMs(Micros(100)) == 0);
}

TEST_CASE("a clock that jumps forward is due once and then back on the grid", "[clock]")
{
    FrameClock clock;
    clock.Damaged(100);
    clock.Presented(100, 120);
    clock.Damaged(121);
    const int64_t jumped = 10'000'003;
    CHECK(clock.Due(jumped));
    CHECK(clock.TimeoutMs(Micros(jumped)) == 0);
    clock.Presented(jumped, jumped);
    CHECK(clock.TimeoutMs(Micros(jumped)) == -1);
    clock.Damaged(jumped + 1);
    CHECK(clock.DueAt(jumped + 1) == 10'000'020);
    CHECK(clock.TimeoutMs(Micros(jumped + 1)) == 16);
}

TEST_CASE("a clock that goes back is not stuck far in the future", "[clock]")
{
    FrameClock clock;
    clock.Presented(990, 1000);
    clock.Damaged(5);
    CHECK(clock.DueAt(5) <= 5 + FrameGrid + PointerGap);
    clock.PointerMoved(6);
    clock.Presented(6, 6);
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
    clock.Presented(base + 5, base + 25);

    const int64_t huge = std::numeric_limits<int64_t>::max() / 4;
    const int64_t huge_us = huge / 1000 * 1000;
    clock.Damaged(huge);
    CHECK(clock.DueAt(huge) >= huge);
    CHECK(clock.TimeoutMs(huge_us) >= 0);
    clock.Presented(huge - 4, huge);
    clock.PointerMoved(huge);
    CHECK(clock.TimeoutMs(huge_us) > 0);
}

TEST_CASE("random calls never give a deadline before what was asked for", "[clock]")
{
    std::mt19937 random(12345);
    FrameClock clock;
    int64_t now = 0;
    int64_t last_start = -1000;
    int64_t last_end = -1000;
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
                CHECK(now - last_start >= PointerGap);
                CHECK(now >= last_end + IdleAfter(last_end - last_start));
                last_start = now;
                now += static_cast<int64_t>(random() % 25);
                last_end = now;
                clock.Presented(last_start, last_end);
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
            CHECK(due >= last_start + PointerGap);
            CHECK(due >= last_end + IdleAfter(last_end - last_start));
        }
        else
        {
            CHECK(due >= pointer_since);
            CHECK(due >= last_start + PointerGap);
            CHECK(due >= last_end + IdleAfter(last_end - last_start));
        }
        CHECK(clock.TimeoutMs(Micros(now)) == (due <= now ? 0 : static_cast<int32_t>(due - now)));
    }
}

TEST_CASE("the wait for a frame is rounded down to whole milliseconds", "[clock]")
{
    FrameClock clock;
    clock.Damaged(1);
    CHECK(clock.DueAt(1) == 20);
    for (int64_t now_us = 1000; now_us <= 40000; ++now_us)
    {
        const int32_t timeout = clock.TimeoutMs(now_us);
        REQUIRE(timeout >= 0);
        if (now_us >= 20000)
        {
            CHECK(timeout == 0);
            continue;
        }
        const int64_t left_us = 20000 - now_us;
        CHECK(timeout * 1000 <= left_us);
        CHECK(left_us - timeout * 1000 < 1000);
        CHECK((timeout == 0) == (left_us < 1000));
    }
}

TEST_CASE("a time before the epoch or one that is not on a millisecond is handled", "[clock]")
{
    FrameClock clock;
    CHECK(clock.TimeoutMs(-5) == -1);
    clock.Damaged(0);
    CHECK(clock.TimeoutMs(-5) == 0);
    clock.Presented(0, 0);
    clock.PointerMoved(0);
    CHECK(clock.TimeoutMs(0) == 10);
    CHECK(clock.TimeoutMs(1) == 9);
    CHECK(clock.TimeoutMs(999) == 9);
    CHECK(clock.TimeoutMs(1000) == 9);
    CHECK(clock.TimeoutMs(10'000) == 0);
}

namespace
{

constexpr int64_t TickMicroseconds = 10'000;
constexpr int64_t SpinMicroseconds = 30;

// poll() of libc over the kernel's wait: the deadline is a whole number of ticks from the tick
// count, which can be early, and libc then polls again for what is left (src/libc/poll.cpp,
// process.cpp). A tick is acted on `latency` after it began.
int64_t PollEnd(int64_t start_us, int32_t timeout_ms, int64_t latency)
{
    if (timeout_ms == 0)
    {
        return start_us + SpinMicroseconds;
    }
    const int64_t requested = timeout_ms * 1000;
    int64_t now = start_us;
    int64_t milliseconds = timeout_ms;
    for (;;)
    {
        const int64_t tick = now / TickMicroseconds + (milliseconds + 9) / 10;
        now = tick * TickMicroseconds + latency;
        if (now - start_us >= requested)
        {
            return now;
        }
        milliseconds = (requested - (now - start_us) + 999) / 1000;
    }
}

// The compositor's loop until the frame starts.
int64_t FrameStart(const FrameClock& clock, int64_t now_us, int64_t latency)
{
    for (int guard = 0; guard < 100'000; ++guard)
    {
        const int32_t timeout = clock.TimeoutMs(now_us);
        REQUIRE(timeout >= 0);
        now_us = PollEnd(now_us, timeout, latency);
        if (clock.Due(now_us / 1000))
        {
            return now_us;
        }
    }
    FAIL("the frame never became due");
    return 0;
}

} // namespace

// Damage only: a pointer move alone is due off the tick grid, which costs up to a tick (M39 K2).
TEST_CASE("a frame starts within the wake latency of its due time, never a tick late", "[clock]")
{
    std::mt19937 random(777);
    for (const int64_t latency : {0, 50, 300, 900})
    {
        for (int trial = 0; trial < 4000; ++trial)
        {
            FrameClock clock;
            const int64_t now_us = 1000 + static_cast<int64_t>(random() % 200'000);
            const int64_t now = now_us / 1000;
            if (random() % 2 == 0)
            {
                const int64_t end = now - static_cast<int64_t>(random() % 30);
                clock.Presented(end - static_cast<int64_t>(random() % 20), end);
            }
            clock.Damaged(now);
            const int64_t due = clock.DueAt(now);
            REQUIRE(due != NoDeadline);
            const int64_t start = FrameStart(clock, now_us, latency);
            CAPTURE(latency, now_us, due);
            if (due <= now)
            {
                CHECK(start - now_us == SpinMicroseconds);
                continue;
            }
            CHECK(start >= due * 1000);
            CHECK(start - due * 1000 <= latency + SpinMicroseconds);
        }
    }
}
