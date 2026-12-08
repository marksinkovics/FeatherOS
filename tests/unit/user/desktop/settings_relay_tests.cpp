#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/settings_relay.h"

#include <cstdint>
#include <cstring>
#include <random>
#include <string>

using FeatherOS::Desktop::SettingsRelay;
namespace W = FeatherOS::Desktop::Wire;

namespace
{

W::SettingSet Ask(uint32_t serial, const char* text)
{
    W::SettingSet set = {};
    set.serial = serial;
    W::CopyString(set.text, W::SettingTextLength, text);
    return set;
}

} // namespace

TEST_CASE("settings relay T16: an ask gets the relay's number and waits for the shell",
          "[settings][relay]")
{
    SettingsRelay relay;
    REQUIRE(relay.Accept(7, Ask(41, "theme.mode=light"), 100));
    REQUIRE(relay.Accept(8, Ask(41, "motion"), 100));
    CHECK(relay.UnsentCount() == 2);
    const SettingsRelay::Ask* first = relay.Unsent();
    REQUIRE(first != nullptr);
    CHECK(first->app == 7);
    CHECK(first->body.serial == first->relay);
    CHECK(first->serial == 41);
    CHECK(std::string(first->body.text) == "theme.mode=light");
    const uint32_t first_relay = first->relay;
    relay.MarkSent();
    const SettingsRelay::Ask* second = relay.Unsent();
    REQUIRE(second != nullptr);
    CHECK(second->app == 8);
    CHECK(second->relay != first_relay);
    relay.MarkSent();
    CHECK(relay.Unsent() == nullptr);
    CHECK(relay.Count() == 2);

    uint32_t app = 0;
    uint32_t serial = 0;
    CHECK(relay.Answer(first_relay, &app, &serial));
    CHECK(app == 7);
    CHECK(serial == 41);
    CHECK_FALSE(relay.Answer(first_relay, &app, &serial));
    CHECK_FALSE(relay.Answer(0, &app, &serial));
    CHECK(relay.Count() == 1);
}

TEST_CASE("settings relay T16: a ninth pending ask of a client is dropped, another client's is not",
          "[settings][relay]")
{
    SettingsRelay relay;
    for (uint32_t index = 0; index < W::MaxPendingSettings; ++index)
    {
        REQUIRE(relay.Accept(1, Ask(index, "motion"), 0));
    }
    CHECK_FALSE(relay.Accept(1, Ask(99, "motion"), 0));
    CHECK(relay.Pending(1) == W::MaxPendingSettings);
    CHECK(relay.Dropped() == 1);
    CHECK(relay.Accept(2, Ask(1, "motion"), 0));

    uint32_t app = 0;
    uint32_t serial = 0;
    REQUIRE(relay.Answer(relay.Unsent()->relay, &app, &serial));
    CHECK(relay.Accept(1, Ask(100, "motion"), 0));
}

TEST_CASE("settings relay T16: 16 a second for a client, refilled with time", "[settings][relay]")
{
    SettingsRelay relay;
    uint32_t accepted = 0;
    uint32_t app = 0;
    uint32_t serial = 0;
    // Answered at once, so only the rate limits.
    for (uint32_t index = 0; index < 40; ++index)
    {
        if (relay.Accept(1, Ask(index, "motion"), 0))
        {
            ++accepted;
            REQUIRE(relay.Answer(relay.Unsent()->relay, &app, &serial));
        }
    }
    CHECK(accepted == W::SettingsPerSecond);
    CHECK(relay.Dropped() == 40 - W::SettingsPerSecond);
    CHECK_FALSE(relay.Accept(1, Ask(1, "motion"), 10));
    CHECK(relay.Accept(1, Ask(1, "motion"), 70));
    // Another client has a bucket of its own.
    CHECK(relay.Accept(2, Ask(1, "motion"), 70));
    // A clock that goes back is not credit.
    CHECK_FALSE(relay.Accept(1, Ask(1, "motion"), 0));
}

TEST_CASE("settings relay T16: no answer within 2 s forgets the ask", "[settings][relay]")
{
    SettingsRelay relay;
    CHECK(relay.Deadline() == -1);
    REQUIRE(relay.Accept(1, Ask(1, "motion"), 1000));
    REQUIRE(relay.Accept(1, Ask(2, "motion"), 1500));
    CHECK(relay.Deadline() == 1000 + W::SettingAnswerMs);
    relay.Expire(2999);
    CHECK(relay.Count() == 2);
    relay.Expire(3000);
    CHECK(relay.Count() == 1);
    CHECK(relay.Deadline() == 1500 + W::SettingAnswerMs);
    const uint32_t late = relay.Unsent()->relay;
    relay.Expire(3500);
    CHECK(relay.Count() == 0);
    uint32_t app = 0;
    uint32_t serial = 0;
    CHECK_FALSE(relay.Answer(late, &app, &serial));
    CHECK(relay.Deadline() == -1);
    // The room is back.
    for (uint32_t index = 0; index < W::MaxPendingSettings; ++index)
    {
        CHECK(relay.Accept(1, Ask(index, "motion"), 5000 + index * 100));
    }
}

TEST_CASE("settings relay T16: a client that ends, or a shell that does, leaves nothing behind",
          "[settings][relay]")
{
    SettingsRelay relay;
    REQUIRE(relay.Accept(1, Ask(1, "motion"), 0));
    REQUIRE(relay.Accept(2, Ask(1, "motion"), 0));
    relay.DropClient(1);
    CHECK(relay.Count() == 1);
    CHECK(relay.Unsent()->app == 2);
    relay.Clear();
    CHECK(relay.Count() == 0);
    CHECK(relay.Unsent() == nullptr);
}

TEST_CASE("settings relay T16: random asks, sends, answers and time keep every bound",
          "[settings][relay][random]")
{
    std::mt19937 random(16);
    SettingsRelay relay;
    int64_t now = 0;
    for (int round = 0; round < 100000; ++round)
    {
        now += random() % 120;
        const uint32_t app = 1 + random() % 4;
        switch (random() % 6)
        {
        case 0:
        case 1:
            relay.Accept(app, Ask(random(), "motion"), now);
            break;
        case 2:
            relay.MarkSent();
            break;
        case 3:
        {
            uint32_t from = 0;
            uint32_t serial = 0;
            relay.Answer(1 + random() % 200, &from, &serial);
            break;
        }
        case 4:
            relay.Expire(now);
            break;
        default:
            if (random() % 50 == 0)
            {
                relay.DropClient(app);
            }
            break;
        }
        for (uint32_t client = 1; client <= 4; ++client)
        {
            REQUIRE(relay.Pending(client) <= W::MaxPendingSettings);
        }
        REQUIRE(relay.UnsentCount() <= relay.Count());
        if (const SettingsRelay::Ask* ask = relay.Unsent())
        {
            REQUIRE(ask->relay != 0);
            REQUIRE(ask->body.serial == ask->relay);
        }
    }
}
