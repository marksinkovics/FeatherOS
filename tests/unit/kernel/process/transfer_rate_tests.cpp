#include "user/transfer_rate.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace
{

std::string Format(uint64_t bytes, uint64_t microseconds)
{
    char buffer[128];
    FeatherOS::User::FormatTransfer(bytes, microseconds, buffer, sizeof(buffer));
    return buffer;
}

} // namespace

TEST_CASE("Transfer rates are decimal and rounded", "[user][speedtest]")
{
    CHECK(Format(10000000, 1000000) == "10000000 bytes in 1.00 s, 10.00 MB/s, 80.00 Mb/s");
    CHECK(Format(2000000, 3000000) == "2000000 bytes in 3.00 s, 0.67 MB/s, 5.33 Mb/s");
    CHECK(Format(1, 1234567) == "1 bytes in 1.23 s, 0.00 MB/s, 0.00 Mb/s");
    CHECK(Format(0, 0) == "0 bytes in 0.00 s, 0.00 MB/s, 0.00 Mb/s");
    CHECK(Format(5000, 0) == "5000 bytes in 0.00 s, 0.00 MB/s, 0.00 Mb/s");
    // Past 32 bits.
    CHECK(Format(8000000000ULL, 4000000) ==
          "8000000000 bytes in 4.00 s, 2000.00 MB/s, 16000.00 Mb/s");
}
