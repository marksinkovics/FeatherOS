#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/idle_lock.h"

using FeatherOS::Desktop::IdleLock;

TEST_CASE("idle T19: off never fires and has no deadline", "[idle]")
{
    IdleLock idle;
    CHECK_FALSE(idle.Fire(1000000));
    CHECK(idle.Deadline() == -1);
    idle.Activity(5);
    CHECK_FALSE(idle.Fire(1000000000));
    CHECK(idle.Deadline() == -1);
}

TEST_CASE("idle T19: fires once at the period, activity moves it and re-arms", "[idle]")
{
    IdleLock idle;
    idle.Configure(60, 1000);
    CHECK(idle.Deadline() == 61000);
    CHECK_FALSE(idle.Fire(60999));
    idle.Activity(30000);
    CHECK(idle.Deadline() == 90000);
    CHECK_FALSE(idle.Fire(61000));
    CHECK(idle.Fire(90000));
    CHECK_FALSE(idle.Fire(90001));
    CHECK(idle.Deadline() == -1);
    idle.Activity(100000);
    CHECK(idle.Fire(160000));
}

TEST_CASE("idle T19: the same period keeps the clock, another one restarts it, zero turns it off",
          "[idle]")
{
    IdleLock idle;
    idle.Configure(60, 0);
    idle.Configure(60, 50000);
    CHECK(idle.Deadline() == 60000);
    idle.Configure(300, 50000);
    CHECK(idle.Deadline() == 350000);
    idle.Configure(0, 60000);
    CHECK(idle.Deadline() == -1);
    CHECK_FALSE(idle.Fire(10000000));
}
