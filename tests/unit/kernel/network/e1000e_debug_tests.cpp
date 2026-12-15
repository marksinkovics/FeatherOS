#include <catch2/catch_test_macros.hpp>

#include "kernel/network/e1000e/debug_request.h"

#include <cstring>

using namespace FeatherOS::Network::E1000e;

namespace
{

bool Parse(const char* text, DebugRequest* request)
{
    return ParseDebugRequest(text, std::strlen(text), request);
}

} // namespace

TEST_CASE("nicdbg requests parse into operations", "[e1000e][nicdbg]")
{
    DebugRequest request;
    REQUIRE(Parse("stats\n", &request));
    CHECK(request.operation == DebugOperation::Stats);

    REQUIRE(Parse("reinit\n", &request));
    CHECK(request.operation == DebugOperation::Reinit);

    REQUIRE(Parse("mac 0x5B54", &request));
    CHECK(request.operation == DebugOperation::ReadMac);
    CHECK(request.offset == 0x5B54);

    REQUIRE(Parse("  mac 8 0xFFFFFFFF ", &request));
    CHECK(request.operation == DebugOperation::WriteMac);
    CHECK(request.offset == 8);
    CHECK(request.value == 0xFFFFFFFFU);

    REQUIRE(Parse("phy 769 23", &request));
    CHECK(request.operation == DebugOperation::ReadPhy);
    CHECK(request.page == 769);
    CHECK(request.phy_register == 23);
    CHECK(request.phy_address == 0);

    REQUIRE(Parse("phyat 1 0 0 0x1140", &request));
    CHECK(request.operation == DebugOperation::WritePhy);
    CHECK(request.phy_address == 1);
    CHECK(request.value == 0x1140);

    REQUIRE(Parse("cfg 0xd0", &request));
    CHECK(request.operation == DebugOperation::ReadConfig);
    CHECK(request.offset == 0xD0);
}

TEST_CASE("nicdbg refuses requests out of bounds or malformed", "[e1000e][nicdbg]")
{
    DebugRequest request;
    for (const char* text :
         {"", " \n", "stat", "stats 1", "reinit 1", "mac", "mac 0x20000", "mac 2", "mac 0x1FFFC 0x100000000",
          "mac -4", "mac 0x", "mac 12a", "mac 4 5 6", "phy 0x800 0", "phy 0 32", "phy 0 1 0x10000",
          "phy 0", "phyat 0 0 1", "phyat 3 0 1", "phyat 1 0", "cfg 0x1000", "cfg 3",
          "mac 99999999999999999999", "mac 0 1 2 3 4 5"})
    {
        INFO(text);
        CHECK_FALSE(Parse(text, &request));
    }
    CHECK(Parse("mac 0x1FFFC", &request));
    CHECK(Parse("phy 0x7FF 31 0xFFFF", &request));
    char embedded[] = "mac 4\0 8";
    CHECK_FALSE(ParseDebugRequest(embedded, sizeof(embedded) - 1, &request));
    char too_long[DebugRequestLimit + 2];
    std::memset(too_long, ' ', sizeof(too_long));
    std::memcpy(too_long, "stats", 5);
    CHECK_FALSE(ParseDebugRequest(too_long, sizeof(too_long), &request));
    CHECK_FALSE(ParseDebugRequest(nullptr, 0, &request));
}
