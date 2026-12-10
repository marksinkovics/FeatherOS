#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/access_relay.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

using FeatherOS::Desktop::AccessRelay;
using FeatherOS::Desktop::ClampToSurface;
using Reply = AccessRelay::Reply;

TEST_CASE("access relay: a query waits with the server's serial and ends by its reply",
          "[access][relay]")
{
    AccessRelay relay;
    uint32_t serial = 0;
    REQUIRE(relay.Begin(7, 100, 55, Reply::Node, 1000, &serial) == AccessRelay::Start::Ok);
    CHECK(relay.Count() == 1);
    CHECK(relay.Deadline() == 1500);
    AccessRelay::Pending pending = {};
    SECTION("the serial, the app, the surface and the kind of reply must agree")
    {
        CHECK_FALSE(relay.Match(7, 100, serial + 1, Reply::Node, &pending));
        CHECK_FALSE(relay.Match(8, 100, serial, Reply::Node, &pending));
        CHECK_FALSE(relay.Match(7, 101, serial, Reply::Node, &pending));
        CHECK_FALSE(relay.Match(7, 100, serial, Reply::Children, &pending));
        CHECK(relay.Count() == 1);
        REQUIRE(relay.Match(7, 100, serial, Reply::Node, &pending));
        CHECK(pending.reader_serial == 55);
        CHECK(relay.Count() == 0);
        CHECK_FALSE(relay.Match(7, 100, serial, Reply::Node, &pending));
    }
    SECTION("500 ms, then it is expired once")
    {
        std::vector<AccessRelay::Pending> expired;
        relay.Expire(1499, &expired);
        CHECK(expired.empty());
        relay.Expire(1500, &expired);
        REQUIRE(expired.size() == 1);
        CHECK(expired[0].reader_serial == 55);
        relay.Expire(9999, &expired);
        CHECK(expired.size() == 1);
        CHECK(relay.Deadline() == -1);
    }
    SECTION("an app that goes has its queries dropped, and nobody else's")
    {
        uint32_t other = 0;
        REQUIRE(relay.Begin(8, 200, 56, Reply::Done, 1000, &other) == AccessRelay::Start::Ok);
        std::vector<AccessRelay::Pending> gone;
        relay.DropApp(7, &gone);
        REQUIRE(gone.size() == 1);
        CHECK(gone[0].reader_serial == 55);
        CHECK(relay.Count() == 1);
        CHECK(relay.PendingOf(8) == 1);
    }
}

TEST_CASE("access relay: 32 pending for the reader and 8 for one app, never more", "[access][relay]")
{
    AccessRelay relay;
    uint32_t serial = 0;
    for (uint32_t index = 0; index < AccessRelay::AppPending; ++index)
    {
        REQUIRE(relay.Begin(1, 10, index, Reply::Node, 0, &serial) == AccessRelay::Start::Ok);
    }
    CHECK(relay.Begin(1, 10, 99, Reply::Node, 0, &serial) == AccessRelay::Start::AppFull);
    for (uint32_t app = 2; app <= 4; ++app)
    {
        for (uint32_t index = 0; index < AccessRelay::AppPending; ++index)
        {
            REQUIRE(relay.Begin(app, 10 * app, index, Reply::Node, 0, &serial) ==
                    AccessRelay::Start::Ok);
        }
    }
    CHECK(relay.Count() == AccessRelay::ReaderPending);
    CHECK(relay.Begin(5, 50, 0, Reply::Node, 0, &serial) == AccessRelay::Start::ReaderFull);
    CHECK(relay.Count() == AccessRelay::ReaderPending);
}

TEST_CASE("access relay: serials are never shared by two waiting queries", "[access][relay]")
{
    AccessRelay relay;
    std::mt19937 random(7);
    std::vector<uint32_t> waiting;
    for (int step = 0; step < 20000; ++step)
    {
        uint32_t serial = 0;
        const uint32_t app = 1 + random() % 6;
        if (relay.Begin(app, app, step, Reply::Node, step, &serial) == AccessRelay::Start::Ok)
        {
            CHECK(serial != 0);
            for (const uint32_t other : waiting)
            {
                REQUIRE(other != serial);
            }
            waiting.push_back(serial);
        }
        if (random() % 3 == 0)
        {
            std::vector<AccessRelay::Pending> expired;
            relay.Expire(step, &expired);
            for (const AccessRelay::Pending& entry : expired)
            {
                waiting.erase(std::find(waiting.begin(), waiting.end(), entry.serial));
            }
        }
        CHECK(relay.Count() <= AccessRelay::ReaderPending);
    }
}

TEST_CASE("access relay: the 17th reply nobody waits for is a fault", "[access][relay]")
{
    AccessRelay relay;
    for (uint32_t count = 1; count <= AccessRelay::MaxUnmatched; ++count)
    {
        CHECK_FALSE(relay.Unmatched(3));
    }
    CHECK(relay.Unmatched(3));
    CHECK(relay.Unmatched(3));
    CHECK_FALSE(relay.Unmatched(4));
    std::vector<AccessRelay::Pending> gone;
    relay.DropApp(3, &gone);
    CHECK_FALSE(relay.Unmatched(3));
}

TEST_CASE("access relay: 32 events in 20 ms, then one Reset, then nothing", "[access][relay]")
{
    AccessRelay relay;
    for (uint32_t index = 0; index < AccessRelay::EventsPerWindow; ++index)
    {
        CHECK(relay.Event(1, 100 + index % 10) == AccessRelay::Pass::Send);
    }
    CHECK(relay.Event(1, 110) == AccessRelay::Pass::Reset);
    CHECK(relay.Event(1, 111) == AccessRelay::Pass::Drop);
    CHECK(relay.Event(2, 111) == AccessRelay::Pass::Send);
    CHECK(relay.Event(1, 120) == AccessRelay::Pass::Send);
    CHECK(relay.Event(1, 50) == AccessRelay::Pass::Send);
}

TEST_CASE("access relay: 4 announcements a second", "[access][relay]")
{
    AccessRelay relay;
    for (int index = 0; index < 4; ++index)
    {
        CHECK(relay.Announce(1, 5000 + index));
    }
    CHECK_FALSE(relay.Announce(1, 5900));
    CHECK(relay.Announce(2, 5900));
    CHECK(relay.Announce(1, 6000));
}

TEST_CASE("access relay: a rectangle passed on lies inside its surface", "[access][relay]")
{
    int32_t x = -10;
    int32_t y = 5;
    int32_t width = 50;
    int32_t height = 1000;
    ClampToSurface(100, 40, &x, &y, &width, &height);
    CHECK(x == 0);
    CHECK(y == 5);
    CHECK(width == 40);
    CHECK(height == 35);
    x = 500;
    y = -500;
    width = 10;
    height = 10;
    ClampToSurface(100, 40, &x, &y, &width, &height);
    CHECK(width == 0);
    CHECK(height == 0);
    CHECK(x == 100);
    CHECK(y == 0);

    std::mt19937 random(11);
    for (int index = 0; index < 100000; ++index)
    {
        int32_t rx = static_cast<int32_t>(random());
        int32_t ry = static_cast<int32_t>(random());
        int32_t rw = static_cast<int32_t>(random());
        int32_t rh = static_cast<int32_t>(random());
        const uint32_t across = random() % 300;
        const uint32_t down = random() % 300;
        ClampToSurface(across, down, &rx, &ry, &rw, &rh);
        REQUIRE(rx >= 0);
        REQUIRE(ry >= 0);
        REQUIRE(rw >= 0);
        REQUIRE(rh >= 0);
        REQUIRE(int64_t{rx} + rw <= across);
        REQUIRE(int64_t{ry} + rh <= down);
    }
}
