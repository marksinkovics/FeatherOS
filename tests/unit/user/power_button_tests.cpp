#include <catch2/catch_test_macros.hpp>

#include "user/power_button.h"

#include <cstring>

using FeatherOS::User::ParsePowerButton;

namespace
{

bool Parse(const char* text, unsigned long* presses)
{
    return ParsePowerButton(text, std::strlen(text), presses);
}

} // namespace

TEST_CASE("the power button count parses from /proc/power's text")
{
    unsigned long presses = 99;
    REQUIRE(Parse("button 0\n", &presses));
    REQUIRE(presses == 0);
    REQUIRE(Parse("button 12\n", &presses));
    REQUIRE(presses == 12);
}

TEST_CASE("malformed power button text is refused and leaves the count alone")
{
    unsigned long presses = 7;
    REQUIRE_FALSE(Parse("", &presses));
    REQUIRE_FALSE(Parse("button \n", &presses));
    REQUIRE_FALSE(Parse("button x\n", &presses));
    REQUIRE_FALSE(Parse("button 3", &presses));
    REQUIRE_FALSE(Parse("button 3x\n", &presses));
    REQUIRE_FALSE(Parse("button -1\n", &presses));
    REQUIRE_FALSE(Parse("press 3\n", &presses));
    REQUIRE(presses == 7);
}
