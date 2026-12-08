#include <catch2/catch_test_macros.hpp>

#include "user/vt/screen.h"
#include "user/vt/vt_fixtures.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vt = FeatherOS::Vt;

namespace
{

// Empty when the screen shows what the fixture's emulator showed.
std::string Difference(const VtFixtures::Fixture& fixture, const Vt::Screen& screen)
{
    if (screen.CursorRow() != fixture.cursor_row || screen.CursorColumn() != fixture.cursor_column)
    {
        return "cursor " + std::to_string(screen.CursorRow()) + "," +
               std::to_string(screen.CursorColumn()) + " for " +
               std::to_string(fixture.cursor_row) + "," + std::to_string(fixture.cursor_column);
    }
    std::vector<Vt::Cell> renditions(static_cast<size_t>(fixture.rows) * fixture.columns, 0);
    for (uint32_t index = 0; index < fixture.run_count; ++index)
    {
        const VtFixtures::Run& run = fixture.runs[index];
        for (uint32_t column = run.column; column < run.column + run.count; ++column)
        {
            renditions[run.row * fixture.columns + column] =
                (run.foreground << Vt::ForegroundShift) | (run.background << Vt::BackgroundShift) |
                (run.reverse != 0 ? Vt::ReverseBit : 0);
        }
    }
    for (uint32_t row = 0; row < fixture.rows; ++row)
    {
        for (uint32_t column = 0; column < fixture.columns; ++column)
        {
            const size_t index = row * fixture.columns + column;
            const Vt::Cell expected =
                static_cast<uint8_t>(fixture.text[index]) | renditions[index];
            if (screen.At(row, column) != expected)
            {
                return "cell " + std::to_string(row) + "," + std::to_string(column) + ": " +
                       std::to_string(screen.At(row, column)) + " for " + std::to_string(expected);
            }
        }
    }
    return {};
}

} // namespace

TEST_CASE("a window's screen shows what another emulator showed", "[vt]")
{
    for (const VtFixtures::Fixture& fixture : VtFixtures::All)
    {
        for (const size_t piece : {fixture.stream.size(), size_t{1}})
        {
            std::vector<Vt::Cell> main(static_cast<size_t>(fixture.rows) * fixture.columns);
            std::vector<Vt::Cell> alternate(main.size());
            Vt::Screen screen(main.data(), alternate.data(), fixture.columns, Vt::Features::Window,
                              nullptr);
            screen.Resize(fixture.rows, fixture.columns);
            for (size_t start = 0; start < fixture.stream.size(); start += piece)
            {
                const auto part = fixture.stream.substr(start, piece);
                screen.Feed(part.data(), part.size());
            }
            INFO(fixture.name << " in pieces of " << piece);
            CHECK(Difference(fixture, screen) == "");
        }
    }
}
