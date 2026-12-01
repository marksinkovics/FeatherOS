#include <catch2/catch_test_macros.hpp>

#include "kernel/storage/completion_deadline.h"

#include <vector>

using FeatherOS::BlockDevice::CompletionDeadline;
using FeatherOS::BlockDevice::WaitForCompletion;
using FeatherOS::BlockDevice::WaitResult;

namespace
{

constexpr uint64_t Second = 1000;
constexpr uint64_t Timeout = 10 * Second;
constexpr uint32_t Restarts = 4;

CompletionDeadline MakeDeadline()
{
    return CompletionDeadline(Timeout, Second, Restarts);
}

} // namespace

TEST_CASE("completion deadline expires after the timeout without gaps", "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    deadline.Start(500);
    uint64_t now = 500;
    while (now + 1 < 500 + Timeout)
    {
        now += 1;
        REQUIRE_FALSE(deadline.Expired(now));
    }
    REQUIRE(deadline.Expired(500 + Timeout));
    REQUIRE(deadline.Restarts() == 0);
    REQUIRE(deadline.LargestGap() == 1);
}

namespace
{

// Reads the clock every half second, as a running guest would, and requires no expiry on the way.
uint64_t Walk(CompletionDeadline& deadline, uint64_t from, uint64_t to)
{
    while (from < to)
    {
        from += Second / 2;
        REQUIRE_FALSE(deadline.Expired(from));
    }
    return from;
}

} // namespace

TEST_CASE("a gap above the limit starts the deadline again", "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    deadline.Start(0);
    uint64_t now = Walk(deadline, 0, Timeout - Second);
    // The guest did not run for 5 s: the old deadline would have passed.
    now += 5 * Second;
    REQUIRE_FALSE(deadline.Expired(now));
    REQUIRE(deadline.Restarts() == 1);
    REQUIRE(deadline.LargestGap() == 5 * Second);
    now = Walk(deadline, now, now + Timeout - Second / 2);
    now += Second / 2;
    REQUIRE(deadline.Expired(now));
}

TEST_CASE("a gap of exactly the limit is not a stall", "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    deadline.Start(0);
    uint64_t now = Second;
    REQUIRE_FALSE(deadline.Expired(now));
    REQUIRE(deadline.Restarts() == 0);
    now = Walk(deadline, now, Timeout - Second / 2);
    REQUIRE(deadline.Expired(Timeout));
}

TEST_CASE("restarts are bounded", "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    deadline.Start(0);
    uint64_t now = 0;
    for (uint32_t index = 0; index < Restarts; ++index)
    {
        now = Walk(deadline, now, now + Timeout - Second);
        now += 2 * Second;
        REQUIRE_FALSE(deadline.Expired(now));
        REQUIRE(deadline.Restarts() == index + 1);
    }
    // The fifth gap no longer restarts, so the time since the fourth restart counts.
    now = Walk(deadline, now, now + Timeout - Second);
    now += 2 * Second;
    REQUIRE(deadline.Expired(now));
    REQUIRE(deadline.Restarts() == Restarts);
}

TEST_CASE("many gaps within the bound keep the wait alive", "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    deadline.Start(0);
    uint64_t now = 0;
    for (uint32_t index = 0; index < Restarts; ++index)
    {
        now += 3 * Second;
        REQUIRE_FALSE(deadline.Expired(now));
    }
    REQUIRE(deadline.Restarts() == Restarts);
    REQUIRE(deadline.LargestGap() == 3 * Second);
}

TEST_CASE("start clears the earlier wait", "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    deadline.Start(0);
    REQUIRE_FALSE(deadline.Expired(5 * Second));
    REQUIRE(deadline.Restarts() == 1);
    deadline.Start(100 * Second);
    REQUIRE(deadline.Restarts() == 0);
    REQUIRE(deadline.LargestGap() == 0);
    const uint64_t now = Walk(deadline, 100 * Second, 100 * Second + Timeout - Second / 2);
    REQUIRE(deadline.Expired(now + Second / 2));
}

TEST_CASE("a completion that lands during the last stall is seen", "[storage][deadline]")
{
    CompletionDeadline deadline = CompletionDeadline(Timeout, Second, 0);
    uint64_t now = 0;
    bool completed = false;
    int clock_reads = 0;
    auto clock = [&]()
    {
        ++clock_reads;
        if (clock_reads == 2)
        {
            now += 2 * Timeout;
            completed = true;
        }
        return now;
    };
    REQUIRE(WaitForCompletion(deadline, clock, [&]() { return completed; }, []() {}) ==
            WaitResult::Completed);
}

TEST_CASE("a request that never completes times out", "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    uint64_t now = 0;
    REQUIRE(WaitForCompletion(
                deadline, [&]() { return now += Second / 2; }, []() { return false; }, []() {}) ==
            WaitResult::TimedOut);
    REQUIRE(now == Timeout + Second / 2);
}

TEST_CASE("a stalled guest and a completion that arrives later still completes",
          "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    uint64_t now = 0;
    int idles = 0;
    auto clock = [&]()
    {
        if (idles == 5)
        {
            now += 3 * Timeout;
        }
        else
        {
            now += Second / 2;
        }
        return now;
    };
    REQUIRE(WaitForCompletion(deadline, clock, [&]() { return idles > 6; }, [&]() { ++idles; }) ==
            WaitResult::Completed);
    REQUIRE(deadline.Restarts() == 1);
}

TEST_CASE("a hung device with repeated stalls ends after the bounded restarts",
          "[storage][deadline]")
{
    CompletionDeadline deadline = MakeDeadline();
    uint64_t now = 0;
    uint64_t reads = 0;
    auto clock = [&]()
    {
        ++reads;
        now += (reads % 5 == 0) ? 3 * Second : Second / 10;
        return now;
    };
    REQUIRE(WaitForCompletion(deadline, clock, []() { return false; }, []() {}) ==
            WaitResult::TimedOut);
    REQUIRE(deadline.Restarts() == Restarts);
}
