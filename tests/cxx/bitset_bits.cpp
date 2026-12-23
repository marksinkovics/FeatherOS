#include "check.h"
#include <bit>
#include <bitset>
#include <cstdint>

TEST_MAIN("bitset_bits")
{
    std::bitset<16> b;
    b.set(3).set(5);
    CHECK(b.count() == 2 && b.test(3) && !b.test(4));
    CHECK(b.to_ulong() == 40);
    CHECK(b.to_string().substr(10) == "101000");
    CHECK(std::popcount(255u) == 8);
    CHECK(std::countl_zero(uint32_t(1)) == 31);
    CHECK(std::bit_ceil(5u) == 8u);
    CHECK(std::rotl(uint8_t(0x81), 1) == 3);
    CHECK(std::has_single_bit(64u));
}
