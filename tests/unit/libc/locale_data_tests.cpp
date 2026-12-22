#include <catch2/catch_test_macros.hpp>

#include "libc/locale_data.h"

#include <langinfo.h>
#include <cstring>

namespace LibC = FeatherOS::LibC;

TEST_CASE("only the C locale names resolve", "[libc][locale]")
{
    CHECK(std::strcmp(LibC::ResolveLocaleName(nullptr), "C") == 0);
    CHECK(std::strcmp(LibC::ResolveLocaleName(""), "C") == 0);
    CHECK(std::strcmp(LibC::ResolveLocaleName("C"), "C") == 0);
    CHECK(std::strcmp(LibC::ResolveLocaleName("POSIX"), "C") == 0);
    CHECK(LibC::ResolveLocaleName("en_US.UTF-8") == nullptr);
}

TEST_CASE("language information is the C locale's", "[libc][locale]")
{
    CHECK(std::strcmp(LibC::LanguageInformation(RADIXCHAR), ".") == 0);
    CHECK(std::strcmp(LibC::LanguageInformation(CODESET), "UTF-8") == 0);
    CHECK(std::strcmp(LibC::LanguageInformation(DAY_1), "Sunday") == 0);
    CHECK(std::strcmp(LibC::LanguageInformation(ABDAY_7), "Sat") == 0);
    CHECK(std::strcmp(LibC::LanguageInformation(MON_12), "December") == 0);
    CHECK(std::strcmp(LibC::LanguageInformation(ABMON_3), "Mar") == 0);
    CHECK(std::strcmp(LibC::LanguageInformation(-1), "") == 0);
}
