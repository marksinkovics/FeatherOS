#include "user/desktop/session/session_config.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace S = FeatherOS::Desktop::Session;

TEST_CASE("session config: the scales are 100, 125, 150 and 200%", "[session]")
{
    CHECK(S::SessionScale("") == 1000);
    CHECK(S::SessionScale("scale=100\n") == 1000);
    CHECK(S::SessionScale("scale=200\n") == 2000);
    CHECK(S::SessionScale("scale=200") == 2000);
    CHECK(S::SessionScale("# note\nscale=200\n") == 2000);
    CHECK(S::SessionScale("scale=200\nscale=100\n") == 1000);
    CHECK(S::SessionScale("scale=2000\n") == 1000);
    CHECK(S::SessionScale("scale=200 \n") == 1000);
    CHECK(S::SessionScale("scale=125\n") == 1250);
    CHECK(S::SessionScale("scale=150\n") == 1500);
    CHECK(S::SessionScale("scale=175\n") == 1000);
    CHECK(S::SessionScale(" scale=200\n") == 1000);
}

TEST_CASE("session config: a text over 1 KiB is not read", "[session]")
{
    std::string text = "scale=200\n";
    text.resize(S::MaxSessionConfigBytes, '\n');
    CHECK(S::SessionScale(text) == 2000);
    text += '\n';
    CHECK(S::SessionScale(text) == 1000);
}

TEST_CASE("session config: a missing file is 100%", "[session]")
{
    CHECK(S::ReadSessionScale("/nonexistent/session") == 1000);
}
