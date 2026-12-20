#include "libc/bit_count.h"

#include <catch2/catch_test_macros.hpp>

#include <bit>

using FeatherOS::LibC::PopCount64;

TEST_CASE("pop count matches std::popcount at the edges and on a sweep", "[libc][bit-count]")
{
    CHECK(PopCount64(0) == 0);
    CHECK(PopCount64(1) == 1);
    CHECK(PopCount64(0x8000000000000000ULL) == 1);
    CHECK(PopCount64(~0ULL) == 64);
    CHECK(PopCount64(0xFFFFFFFFULL) == 32);
    uint64_t value = 0x9E3779B97F4A7C15ULL;
    for (int round = 0; round < 10000; ++round)
    {
        value = value * 6364136223846793005ULL + 1442695040888963407ULL;
        REQUIRE(PopCount64(value) == std::popcount(value));
    }
}
