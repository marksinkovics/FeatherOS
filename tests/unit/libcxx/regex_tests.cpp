#include <catch2/catch_test_macros.hpp>

#include "libcxx/include/regex"
#include "libcxx/include/vector"

namespace
{
namespace fstd = featheros_std;

bool Matches(const char* pattern, const char* text,
             fstd::regex_constants::syntax_option_type flags = fstd::regex_constants::ECMAScript)
{
    const fstd::regex re(pattern, flags);
    return fstd::regex_match(text, re);
}

bool Finds(const char* pattern, const char* text)
{
    const fstd::regex re(pattern);
    return fstd::regex_search(text, re);
}
} // namespace

TEST_CASE("regex matches whole strings", "[libcxx][regex]")
{
    CHECK(Matches("abc", "abc"));
    CHECK_FALSE(Matches("abc", "abcd"));
    CHECK(Matches("a.c", "axc"));
    CHECK(Matches("a*b+c?", "aabbb"));
    CHECK(Matches("(ab|cd)+", "abcdab"));
    CHECK(Matches("[a-c]{2,3}", "abc"));
    CHECK_FALSE(Matches("[a-c]{2,3}", "abca"));
    CHECK(Matches("[^0-9]+", "abc"));
    CHECK(Matches("\\d+\\.\\d+", "3.14"));
    CHECK(Matches("[[:alpha:]_][[:alnum:]_]*", "name_1"));
    CHECK(Matches("", ""));
    CHECK(Matches("(a*)*b", "aaab"));
    CHECK(Matches("(a?)*b", "b"));
}

TEST_CASE("regex flags and anchors", "[libcxx][regex]")
{
    CHECK(Matches("HeLLo", "hello", fstd::regex_constants::icase));
    CHECK(Matches("[a-z]+", "HELLO", fstd::regex_constants::icase));
    CHECK(Finds("^abc", "abcdef"));
    CHECK_FALSE(Finds("^bcd", "abcdef"));
    CHECK(Finds("def$", "abcdef"));
    CHECK(Finds("\\bfoo\\b", "a foo b"));
    CHECK_FALSE(Finds("\\bfoo\\b", "afoob"));
    CHECK(Finds("foo(?=bar)", "foobar"));
    CHECK_FALSE(Finds("foo(?!bar)", "foobar"));
    CHECK(Finds("(a)\\1", "xaay"));
}

TEST_CASE("regex captures", "[libcxx][regex]")
{
    const fstd::regex re("(\\w+)@(\\w+)\\.com");
    fstd::smatch m;
    const fstd::string text = "mail bob@example.com now";
    REQUIRE(fstd::regex_search(text, m, re));
    CHECK(m.size() == 2);
    CHECK(m.str(0) == "bob@example.com");
    CHECK(m[1] == "bob");
    CHECK(m[2].str() == "example");
    CHECK(m.prefix().str() == "mail ");
    CHECK(m.suffix().str() == " now");
    CHECK(m.position(1) == 5);
    CHECK(m.length(2) == 7);
}

TEST_CASE("regex greedy and lazy", "[libcxx][regex]")
{
    fstd::cmatch m;
    REQUIRE(fstd::regex_search("<a><b>", m, fstd::regex("<.+>")));
    CHECK(m.str() == "<a><b>");
    REQUIRE(fstd::regex_search("<a><b>", m, fstd::regex("<.+?>")));
    CHECK(m.str() == "<a>");
}

TEST_CASE("regex replace and iterate", "[libcxx][regex]")
{
    const fstd::regex digits("\\d+");
    CHECK(fstd::regex_replace(fstd::string("a1b22c"), digits, "<$&>") == "a<1>b<22>c");
    CHECK(fstd::regex_replace(fstd::string("john smith"), fstd::regex("(\\w+) (\\w+)"), "$2, $1") ==
          "smith, john");
    CHECK(fstd::regex_replace(fstd::string("a1b2"), digits, "X",
                              fstd::regex_constants::format_first_only) == "aXb2");

    const fstd::string text = "x1 y22 z333";
    fstd::vector<fstd::string> found;
    for (fstd::sregex_iterator it(text.begin(), text.end(), digits), end; it != end; ++it)
    {
        found.push_back(it->str());
    }
    REQUIRE(found.size() == 3);
    CHECK(found[2] == "333");

    const fstd::regex comma(",");
    const fstd::string list = "a,b,,c";
    fstd::vector<fstd::string> parts;
    for (fstd::sregex_token_iterator it(list.begin(), list.end(), comma, -1), end; it != end; ++it)
    {
        parts.push_back(it->str());
    }
    REQUIRE(parts.size() == 4);
    CHECK(parts[2].empty());
    CHECK(parts[3] == "c");
}

TEST_CASE("regex empty matches advance", "[libcxx][regex]")
{
    const fstd::string text = "abc";
    const fstd::regex star("x*");
    size_t count = 0;
    for (fstd::sregex_iterator it(text.begin(), text.end(), star), end; it != end; ++it)
    {
        count++;
    }
    CHECK(count == 4);
}
