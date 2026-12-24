#include <catch2/catch_test_macros.hpp>

#include "user/editor/search.h"

#include <string>

using namespace FeatherOS::Editor;

namespace
{

SearchOptions Exact()
{
    SearchOptions options;
    options.match_case = true;
    return options;
}

} // namespace

TEST_CASE("search: forward finds the first match at or after the start", "[editor][search]")
{
    const std::string text = "one two one two";
    auto match = FindNext(text, "two", 0, true, false, Exact());
    REQUIRE(match);
    CHECK(match->offset == 4);
    match = FindNext(text, "two", 4, true, false, Exact());
    CHECK(match->offset == 4);
    match = FindNext(text, "two", 5, true, false, Exact());
    CHECK(match->offset == 12);
    CHECK_FALSE(FindNext(text, "two", 13, true, false, Exact()));
}

TEST_CASE("search: wrap goes on from the other end", "[editor][search]")
{
    const std::string text = "one two one two";
    auto match = FindNext(text, "one", 13, true, true, Exact());
    REQUIRE(match);
    CHECK(match->offset == 0);
    match = FindNext(text, "two", 4, false, true, Exact());
    REQUIRE(match);
    CHECK(match->offset == 12);
    CHECK_FALSE(FindNext(text, "two", 4, false, false, Exact()));
}

TEST_CASE("search: backward needs the match to end at or before the start", "[editor][search]")
{
    const std::string text = "ab ab ab";
    auto match = FindNext(text, "ab", 8, false, false, Exact());
    REQUIRE(match);
    CHECK(match->offset == 6);
    match = FindNext(text, "ab", 6, false, false, Exact());
    CHECK(match->offset == 3);
    match = FindNext(text, "ab", 5, false, false, Exact());
    CHECK(match->offset == 3);
    match = FindNext(text, "ab", 4, false, false, Exact());
    CHECK(match->offset == 0);
    CHECK_FALSE(FindNext(text, "ab", 1, false, false, Exact()));
}

TEST_CASE("search: case folding is for ASCII letters", "[editor][search]")
{
    SearchOptions loose;
    CHECK(FindNext("Hello WORLD", "world", 0, true, false, loose));
    CHECK_FALSE(FindNext("Hello WORLD", "world", 0, true, false, Exact()));
    CHECK_FALSE(FindNext("\xC3\x84", "\xC3\xA4", 0, true, false, loose));
}

TEST_CASE("search: whole word refuses a match inside a word", "[editor][search]")
{
    SearchOptions words = Exact();
    words.whole_word = true;
    const std::string text = "int printint(int x); int_t";
    const auto all = FindAll(text, "int", words);
    REQUIRE(all.size() == 2);
    CHECK(all[0].offset == 0);
    CHECK(all[1].offset == 13);
    CHECK_FALSE(FindNext("foo_bar", "foo", 0, true, false, words));
    CHECK(FindNext("(foo)", "foo", 0, true, false, words));
}

TEST_CASE("search: matches do not overlap and an empty needle finds nothing", "[editor][search]")
{
    CHECK(FindAll("aaaa", "aa", Exact()).size() == 2);
    CHECK(FindAll("aaaa", "", Exact()).empty());
    CHECK_FALSE(FindNext("aaaa", "", 0, true, true, Exact()));
    CHECK(FindAll("abababab", "ab", Exact(), 3).size() == 3);
}

TEST_CASE("search: the regex hook finds nothing yet", "[editor][search]")
{
    SearchOptions options;
    options.regex = true;
    CHECK_FALSE(FindNext("abc", "b", 0, true, true, options));
    CHECK(FindAll("abc", "b", options).empty());
}

TEST_CASE("search: replace all is one undo group", "[editor][search]")
{
    Document document;
    document.Load("foo bar foo\nfoo\n");
    CHECK(ReplaceAll(document, "foo", "quux", Exact()) == 3);
    CHECK(document.Text() == "quux bar quux\nquux\n");
    CHECK(document.Dirty());
    document.Undo();
    CHECK(document.Text() == "foo bar foo\nfoo\n");
    CHECK_FALSE(document.CanUndo());
    document.Redo();
    CHECK(document.Text() == "quux bar quux\nquux\n");
    CHECK(ReplaceAll(document, "nothing", "x", Exact()) == 0);
}

TEST_CASE("search: replace all with a longer and an empty replacement", "[editor][search]")
{
    Document document;
    document.Load("a.b.c");
    CHECK(ReplaceAll(document, ".", "--", Exact()) == 2);
    CHECK(document.Text() == "a--b--c");
    CHECK(ReplaceAll(document, "--", "", Exact()) == 2);
    CHECK(document.Text() == "abc");
}
