#include <catch2/catch_test_macros.hpp>

#include "libc/clock_ticks.h"

using FeatherOS::LibC::ElapsedMicroseconds;

TEST_CASE("elapsed microseconds truncate nanoseconds")
{
    CHECK(ElapsedMicroseconds(5000, 5000) == 0);
    CHECK(ElapsedMicroseconds(5999, 5000) == 0);
    CHECK(ElapsedMicroseconds(6000, 5000) == 1);
    CHECK(ElapsedMicroseconds(3000000000ULL, 1000000000ULL) == 2000000);
}

TEST_CASE("a base after the reading counts as zero")
{
    CHECK(ElapsedMicroseconds(10, 20) == 0);
}
