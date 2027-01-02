#include <catch2/catch_test_macros.hpp>

#include "user/editor/build_history.h"

using namespace FeatherOS::Editor;

TEST_CASE("build history: newest first and capped", "[editor][build]")
{
    BuildHistory history;
    for (int64_t index = 0; index < 25; ++index)
    {
        history.Add({index, 1000U * static_cast<uint64_t>(index), index % 2 == 0, "Debug"});
    }
    REQUIRE(history.Records().size() == BuildHistory::Limit);
    CHECK(history.Records().front().when == 24);
    CHECK(history.Records().back().when == 5);
}

TEST_CASE("build history: text round trip", "[editor][build]")
{
    BuildHistory history;
    history.Add({100, 190300, true, "Release"});
    history.Add({200, 5, false, "Debug"});
    const BuildHistory again = BuildHistory::Parse(history.Serialize());
    REQUIRE(again.Records().size() == 2);
    CHECK(again.Records()[0].when == 200);
    CHECK_FALSE(again.Records()[0].ok);
    CHECK(again.Records()[1].ms == 190300);
    CHECK(again.Records()[1].config == "Release");
}

TEST_CASE("build history: bad text is skipped", "[editor][build]")
{
    CHECK(BuildHistory::Parse("").Records().empty());
    CHECK(BuildHistory::Parse("nonsense\n1\t2\t1\tDebug\n").Records().empty());
    const BuildHistory history = BuildHistory::Parse(
        "build-history 1\n1\t2\t1\tDebug\nx\t2\t1\tDebug\n3\t4\t2\tDebug\n5\t6\t0\tRelease\n");
    REQUIRE(history.Records().size() == 2);
    CHECK(history.Records()[1].config == "Release");
}

TEST_CASE("build history: a row reads time, duration, result, config", "[editor][build]")
{
    CHECK(FormatRecord({0, 190300, true, "Debug"}, "05-12 14:03") ==
          "05-12 14:03  190 s  ok  Debug");
    CHECK(FormatRecord({0, 2500, false, "Release"}, "t") == "t  2.5 s  failed  Release");
}
