#include "user/tls/tls_client.h"

#include <catch2/catch_test_macros.hpp>

namespace Tls = FeatherOS::User::Tls;

TEST_CASE("a clock before 2026 is not trusted for certificate dates")
{
    REQUIRE_FALSE(Tls::ClockIsPlausible(0));
    REQUIRE_FALSE(Tls::ClockIsPlausible(1700000000));
    REQUIRE_FALSE(Tls::ClockIsPlausible(Tls::EarliestPlausibleTime - 1));
    REQUIRE(Tls::ClockIsPlausible(Tls::EarliestPlausibleTime));
    REQUIRE(Tls::ClockIsPlausible(1800000000));
}
