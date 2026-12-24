#include <catch2/catch_test_macros.hpp>

#include "user/editor/bookmarks.h"

using namespace FeatherOS::Editor;

TEST_CASE("bookmarks: toggle adds, removes and keeps the order", "[editor][bookmarks]")
{
    Bookmarks marks;
    CHECK(marks.Toggle("/p/b.c", 5));
    CHECK(marks.Toggle("/p/a.c", 9));
    CHECK(marks.Toggle("/p/a.c", 2));
    REQUIRE(marks.All().size() == 3);
    CHECK(marks.All()[0] == Bookmark{"/p/a.c", 2});
    CHECK(marks.All()[2] == Bookmark{"/p/b.c", 5});
    CHECK(marks.Has("/p/a.c", 9));
    CHECK_FALSE(marks.Toggle("/p/a.c", 9));
    CHECK_FALSE(marks.Has("/p/a.c", 9));
    CHECK(marks.LinesIn("/p/a.c") == std::vector<size_t>{2});
}

TEST_CASE("bookmarks: Set sorts, drops duplicates and caps", "[editor][bookmarks]")
{
    Bookmarks marks;
    marks.Set({{"b", 1}, {"a", 3}, {"a", 3}});
    REQUIRE(marks.All().size() == 2);
    CHECK(marks.All()[0].path == "a");
    std::vector<Bookmark> many;
    for (size_t line = 0; line < Bookmarks::Limit + 10; ++line)
    {
        many.push_back({"f", line});
    }
    marks.Set(many);
    CHECK(marks.All().size() == Bookmarks::Limit);
    CHECK_FALSE(marks.Toggle("g", 0));
}
