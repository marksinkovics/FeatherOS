#include <catch2/catch_test_macros.hpp>

#include "user/tool_launcher.h"

#include <cstring>

using FeatherOS::User::FindLauncherEntry;
using FeatherOS::User::LauncherBaseName;
using FeatherOS::User::LauncherEntry;
using FeatherOS::User::ParseLauncherConfig;

TEST_CASE("the launcher table reads names, page limits and programs")
{
    LauncherEntry entries[8];
    const size_t count = ParseLauncherConfig("# the tools\n"
                                             "clang 65536 /opt/bin/clang\n"
                                             "\n"
                                             "  cc\t65536  /opt/bin/clang  \n"
                                             "ld.lld 131072 /opt/bin/ld.lld",
                                             entries, 8);
    REQUIRE(count == 3);
    CHECK(std::strcmp(entries[0].name, "clang") == 0);
    CHECK(entries[0].pages == 65536);
    CHECK(std::strcmp(entries[1].program, "/opt/bin/clang") == 0);
    CHECK(entries[2].pages == 131072);
    const LauncherEntry* found = FindLauncherEntry(entries, count, "ld.lld");
    REQUIRE(found != nullptr);
    CHECK(std::strcmp(found->program, "/opt/bin/ld.lld") == 0);
    CHECK(FindLauncherEntry(entries, count, "ninja") == nullptr);
}

TEST_CASE("the launcher table skips lines that do not parse")
{
    LauncherEntry entries[8];
    const size_t count = ParseLauncherConfig("nopages\n"
                                             "zero 0 /bin/x\n"
                                             "text 12ab /bin/x\n"
                                             "extra 5 /bin/x trailing\n"
                                             "missing 5\n"
                                             "good 7 /bin/good\n",
                                             entries, 8);
    REQUIRE(count == 1);
    CHECK(std::strcmp(entries[0].name, "good") == 0);
}

TEST_CASE("the launcher table stops at its capacity")
{
    LauncherEntry entries[2];
    CHECK(ParseLauncherConfig("a 1 /a\nb 2 /b\nc 3 /c\n", entries, 2) == 2);
}

TEST_CASE("the launcher names a tool by the end of its path")
{
    CHECK(std::strcmp(LauncherBaseName("/opt/dev/clang"), "clang") == 0);
    CHECK(std::strcmp(LauncherBaseName("clang"), "clang") == 0);
}
