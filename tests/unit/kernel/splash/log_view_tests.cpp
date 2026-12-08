#include <catch2/catch_test_macros.hpp>

#include "kernel/splash/log_view.h"

#include <cstdint>
#include <string>
#include <vector>

using FeatherOS::Splash::LogRow;
using FeatherOS::Splash::WrapLogTail;

namespace
{

std::vector<std::string> Rows(const std::string& text, uint32_t columns, uint32_t capacity)
{
    std::vector<LogRow> rows(capacity == 0 ? 1 : capacity);
    const uint32_t count =
        WrapLogTail(text.data(), text.size(), columns, rows.data(), capacity);
    REQUIRE(count <= capacity);
    std::vector<std::string> result;
    for (uint32_t index = 0; index < count; ++index)
    {
        result.push_back(text.substr(rows[index].offset, rows[index].length));
    }
    return result;
}

using Strings = std::vector<std::string>;

} // namespace

TEST_CASE("splash log view: lines become rows, the last ones kept", "[splash][log]")
{
    CHECK(Rows("one\ntwo\nthree\n", 10, 8) == Strings{"one", "two", "three"});
    CHECK(Rows("one\ntwo\nthree\n", 10, 2) == Strings{"two", "three"});
    CHECK(Rows("one\ntwo\nthree", 10, 2) == Strings{"two", "three"});
    CHECK(Rows("one\ntwo\nthree\n", 10, 1) == Strings{"three"});
}

TEST_CASE("splash log view: long lines wrap at the width", "[splash][log]")
{
    CHECK(Rows("abcdefgh\nxy\n", 3, 8) == Strings{"abc", "def", "gh", "xy"});
    CHECK(Rows("abcdefgh\nxy\n", 3, 2) == Strings{"gh", "xy"});
    // A line of exactly the width is one row, not a row and an empty one.
    CHECK(Rows("abc\ndef\n", 3, 8) == Strings{"abc", "def"});
}

TEST_CASE("splash log view: empty lines are rows, an empty log has none", "[splash][log]")
{
    CHECK(Rows("a\n\nb\n", 4, 8) == Strings{"a", "", "b"});
    CHECK(Rows("", 4, 8).empty());
    CHECK(Rows("\n", 4, 8) == Strings{""});
}

TEST_CASE("splash log view: degenerate sizes give nothing and never overrun", "[splash][log]")
{
    CHECK(Rows("abc\n", 0, 4).empty());
    CHECK(Rows("abc\n", 4, 0).empty());
    CHECK(Rows("abc\n", 1, 2) == Strings{"b", "c"});
    const std::string big(70000, 'x');
    LogRow row;
    CHECK(WrapLogTail(big.data(), big.size(), 80, &row, 1) == 0);
}
