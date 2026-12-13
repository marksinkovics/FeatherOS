#include <catch2/catch_test_macros.hpp>

#include "user/ntp_schedule.h"

#include <string>

namespace Ntp = FeatherOS::User::Ntp;

TEST_CASE("ntp -r takes 30 to 86400 seconds and nothing else")
{
    unsigned long seconds = 0;
    for (const char* text : {"30", "60", "3600", "86400"})
    {
        CHECK(Ntp::ParseRepeat(text, &seconds));
        CHECK(seconds == std::stoul(text));
    }

    seconds = 7;
    for (const char* text : {"", "0", "29", "86401", "99999999999999999999", "-60", "+60", " 60",
                             "60 ", "6e1", "0x40", "1.5", "sixty"})
    {
        CHECK_FALSE(Ntp::ParseRepeat(text, &seconds));
    }
    CHECK_FALSE(Ntp::ParseRepeat(nullptr, &seconds));
    CHECK(seconds == 7);
}

TEST_CASE("ntp -r sleeps the period after a success and 60 seconds after a failure")
{
    CHECK(Ntp::NextWaitSeconds(3600, true) == 3600);
    CHECK(Ntp::NextWaitSeconds(3600, false) == 60);
    CHECK(Ntp::NextWaitSeconds(30, true) == 30);
    CHECK(Ntp::NextWaitSeconds(30, false) == 60);
    CHECK(Ntp::NextWaitSeconds(86400, false) == 60);
    CHECK(Ntp::RetrySeconds == 60);
}
