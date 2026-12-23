#include <catch2/catch_test_macros.hpp>

#include "user/compile_split.h"

#include <string>
#include <vector>

using FeatherOS::User::SplitCompileAndLink;
using Strings = std::vector<std::string>;

TEST_CASE("a compile-only command is not split")
{
    CHECK_FALSE(SplitCompileAndLink({"clang", "-c", "a.c"}).needed);
    CHECK_FALSE(SplitCompileAndLink({"clang", "a.o", "-o", "a"}).needed);
    CHECK_FALSE(SplitCompileAndLink({"clang", "-v", "a.c"}).needed);
}

TEST_CASE("compile and link becomes one compile per source and a link")
{
    const auto split = SplitCompileAndLink(
        {"clang", "-O2", "-I", "inc", "a.c", "b.o", "-lm", "-o", "prog", "c.cpp"});
    REQUIRE(split.needed);
    REQUIRE(split.compiles.size() == 2);
    CHECK(split.compiles[0] ==
          Strings{"clang", "-O2", "-I", "inc", "-c", "a.c", "-o", split.objects[0]});
    CHECK(split.compiles[1].back() == split.objects[1]);
    CHECK(split.link == Strings{"clang", "-O2", "-I", "inc", split.objects[0], "b.o", "-lm", "-o",
                                "prog", split.objects[1]});
}
