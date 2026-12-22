#include <catch2/catch_test_macros.hpp>

#include "libc/temporary_name.h"

#include <cstring>

namespace
{

namespace LibC = FeatherOS::LibC;

} // namespace

TEST_CASE("a temporary name replaces only the trailing six X", "[libc][temporary_name]")
{
    char path[] = "/opt/work/a.out.tmpXXXXXX";
    const uint8_t random[6] = {0, 1, 26, 52, 61, 62};
    REQUIRE(LibC::FillTemporaryName(path, random));
    CHECK(std::strcmp(path, "/opt/work/a.out.tmpabA09a") == 0);
}

TEST_CASE("a template without the six trailing X is refused untouched", "[libc][temporary_name]")
{
    const uint8_t random[6] = {};
    char short_path[] = "XXXXX";
    char early[] = "XXXXXXa";
    char empty[] = "";
    CHECK_FALSE(LibC::FillTemporaryName(short_path, random));
    CHECK_FALSE(LibC::FillTemporaryName(early, random));
    CHECK_FALSE(LibC::FillTemporaryName(empty, random));
    CHECK(std::strcmp(short_path, "XXXXX") == 0);
    CHECK(std::strcmp(early, "XXXXXXa") == 0);
}

TEST_CASE("every random byte gives a name character", "[libc][temporary_name]")
{
    for (int value = 0; value < 256; ++value)
    {
        char path[] = "XXXXXX";
        const uint8_t random[6] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value),
                                   static_cast<uint8_t>(value), static_cast<uint8_t>(value),
                                   static_cast<uint8_t>(value), static_cast<uint8_t>(value)};
        REQUIRE(LibC::FillTemporaryName(path, random));
        for (const char c : path)
        {
            if (c != '\0')
            {
                CHECK(((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')));
            }
        }
    }
}
