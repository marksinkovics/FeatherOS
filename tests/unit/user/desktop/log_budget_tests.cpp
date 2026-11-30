#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/log_budget.h"

#include <cstdint>

using namespace FeatherOS::Desktop;

TEST_CASE("log budget allows a burst of its capacity and then one line per refill", "[log]")
{
    LogBudget budget;
    int taken = 0;
    while (budget.Take(1000))
    {
        ++taken;
        REQUIRE(taken <= 10 * LogBudget::Capacity);
    }
    CHECK(taken == LogBudget::Capacity);
    CHECK_FALSE(budget.Take(1000 + LogBudget::RefillMs - 1));
    CHECK(budget.Take(1000 + LogBudget::RefillMs));
    CHECK_FALSE(budget.Take(1000 + LogBudget::RefillMs));
}

TEST_CASE("log budget over a long time never lets more than capacity plus the refill through",
          "[log]")
{
    LogBudget budget;
    const int64_t seconds = 600;
    int64_t taken = 0;
    // A client that makes the compositor want to print every millisecond for ten minutes.
    for (int64_t now = 0; now < seconds * 1000; ++now)
    {
        taken += budget.Take(now) ? 1 : 0;
    }
    CHECK(taken <= LogBudget::Capacity + seconds * 1000 / LogBudget::RefillMs);
    CHECK(taken >= seconds * 1000 / LogBudget::RefillMs);
}

TEST_CASE("log budget says when the next line can be taken", "[log]")
{
    LogBudget budget;
    CHECK(budget.NextAt(50) == 50);
    while (budget.Take(50))
    {
    }
    const int64_t next = budget.NextAt(50);
    CHECK(next > 50);
    CHECK(next <= 50 + LogBudget::RefillMs);
    CHECK_FALSE(budget.Take(next - 1));
    CHECK(budget.Take(next));
}

TEST_CASE("log budget does not credit time that goes backwards and caps what idles earn", "[log]")
{
    LogBudget budget;
    while (budget.Take(10'000))
    {
    }
    CHECK_FALSE(budget.Take(5'000));
    CHECK_FALSE(budget.Take(10'000));
    // A day of quiet is still only a burst.
    int taken = 0;
    while (budget.Take(10'000 + 86'400'000))
    {
        ++taken;
        REQUIRE(taken <= 2 * LogBudget::Capacity);
    }
    CHECK(taken == LogBudget::Capacity);
}

TEST_CASE("log budget counts the lines it dropped and forgets them when asked", "[log]")
{
    LogBudget budget;
    CHECK(budget.TakeDropped() == 0);
    budget.CountDropped();
    budget.CountDropped();
    budget.CountDropped();
    CHECK(budget.TakeDropped() == 3);
    CHECK(budget.TakeDropped() == 0);
}
