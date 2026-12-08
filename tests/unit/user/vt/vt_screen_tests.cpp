#include <catch2/catch_test_macros.hpp>

#include "user/vt/screen.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Vt = FeatherOS::Vt;

namespace
{

struct Rows : Vt::Host
{
    void ScrolledOut(const Vt::Cell* row, uint32_t columns) override
    {
        std::string text;
        for (uint32_t column = 0; column < columns; ++column)
        {
            text += static_cast<char>(row[column] & Vt::CodePointMask);
        }
        scrolled.push_back(text);
    }
    void Reply(const char* /*bytes*/, uint32_t /*length*/) override {}
    void TitleChanged(const char* /*utf8*/, uint32_t /*length*/) override {}

    std::vector<std::string> scrolled;
};

struct Grid
{
    static constexpr uint32_t Stride = 8;

    explicit Grid(Vt::Host* host = nullptr)
        : screen(main.data(), alternate.data(), Stride, Vt::Features::Console, host)
    {
        screen.Resize(4, 6);
    }

    void Feed(const std::string& bytes)
    {
        screen.Feed(bytes.data(), bytes.size());
    }

    std::string Row(uint32_t row) const
    {
        std::string text;
        for (uint32_t column = 0; screen.At(row, column) != 0; ++column)
        {
            text += static_cast<char>(screen.At(row, column) & Vt::CodePointMask);
        }
        return text;
    }

    // The damaged rows as a bit mask, and the scroll count.
    std::array<uint32_t, 2> Damage()
    {
        Vt::DamageSet rows;
        int32_t scrolled = 0;
        screen.TakeDamage(&rows, &scrolled);
        return {rows.words[0], static_cast<uint32_t>(scrolled)};
    }

    std::array<Vt::Cell, Stride * 4> main{};
    std::array<Vt::Cell, Stride * 4> alternate{};
    Vt::Screen screen;
};

using Damage = std::array<uint32_t, 2>;

} // namespace

TEST_CASE("a screen without storage or size ignores what it is fed", "[vt]")
{
    Vt::Screen screen;
    screen.Resize(4, 4);
    screen.Feed("abc\n", 4);
    REQUIRE(screen.At(0, 0) == 0);
    REQUIRE(screen.CursorRow() == 0);
    REQUIRE_FALSE(screen.EraseCharacter());
    REQUIRE_FALSE(screen.Alternate());
}

TEST_CASE("resizing a screen cuts or pads without reflow", "[vt]")
{
    Grid grid;
    grid.Feed("abcde\r\nfg\x1b[4;5Hz");
    grid.screen.Resize(2, 3);
    REQUIRE(grid.Row(0) == "abc");
    REQUIRE(grid.Row(1) == "fg ");
    REQUIRE(grid.screen.CursorRow() == 1);
    REQUIRE(grid.screen.CursorColumn() == 2);
    grid.screen.Resize(3, 100);
    REQUIRE(grid.Row(0) == "abc     ");
    REQUIRE(grid.Row(2) == "        ");
    REQUIRE(grid.Row(3).empty());
}

TEST_CASE("a screen reports the rows that changed and how far it scrolled", "[vt]")
{
    Grid grid;
    REQUIRE(grid.Damage() == Damage{0b1111, 0});
    REQUIRE(grid.Damage() == Damage{0, 0});
    grid.Feed("\x1b[2;1Hx\x1b[4;1H\x1b[K");
    REQUIRE(grid.Damage() == Damage{0b1010, 0});
    // The damage of a row follows it up.
    grid.Feed("\x1b[3;1Hy\x1b[4;1H\n");
    REQUIRE(grid.Damage() == Damage{0b1010, 1});
    grid.Feed("\n\n\n\n\n\n\n");
    REQUIRE(grid.Damage()[1] == 4);
    grid.Feed("\x1b[1;2H");
    REQUIRE(grid.screen.EraseCharacter());
    REQUIRE(grid.Damage() == Damage{0b0001, 0});
    grid.Feed("\x1b[?1049h");
    REQUIRE(grid.Damage() == Damage{0b1111, 0});
    grid.Feed("\x1b[?1049l");
    REQUIRE(grid.Damage() == Damage{0b1111, 0});
}

TEST_CASE("only rows leaving the main screen reach the host", "[vt]")
{
    Rows host;
    Grid grid(&host);
    grid.Feed("one\n\n\n\n");
    REQUIRE(host.scrolled == std::vector<std::string>{"one   "});
    grid.Feed("\x1b[?1049htwo\n\n\n\n\n\x1b[?1049l");
    REQUIRE(host.scrolled.size() == 1);
}
