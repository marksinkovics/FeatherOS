#include <catch2/catch_test_macros.hpp>

#include "user/apps/terminal/emulator.h"
#include "user/vt/scrollback.h"
#include "user/vt/selection.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vt = FeatherOS::Vt;
using FeatherOS::Apps::Terminal::Emulator;

namespace
{

std::vector<Vt::Cell> Row(const std::string& text, uint32_t columns)
{
    std::vector<Vt::Cell> cells(columns, Vt::BlankCell);
    for (size_t index = 0; index < text.size() && index < columns; ++index)
    {
        cells[index] = static_cast<unsigned char>(text[index]);
    }
    return cells;
}

void Push(Vt::Scrollback& history, const std::string& text, uint32_t columns = 10)
{
    const std::vector<Vt::Cell> cells = Row(text, columns);
    history.Push(cells.data(), columns);
}

std::string Line(const Vt::LineSource& source, uint64_t line)
{
    uint32_t length = 0;
    const Vt::Cell* cells = source.Cells(line, &length);
    std::string text;
    for (uint32_t column = 0; cells != nullptr && column < length; ++column)
    {
        text += static_cast<char>(cells[column] & Vt::CodePointMask);
    }
    return text;
}

void Lines(Emulator& emulator, uint32_t count)
{
    for (uint32_t index = 0; index < count; ++index)
    {
        const std::string text = "line " + std::to_string(index) + "\r\n";
        emulator.Feed(text.data(), text.size());
    }
}

} // namespace

TEST_CASE("the ring keeps the newest rows within both limits and numbers every row", "[vt]")
{
    Vt::Scrollback history(3, 1000);
    for (int index = 0; index < 5; ++index)
    {
        Push(history, "row" + std::to_string(index));
    }
    CHECK(history.Rows() == 3);
    CHECK(history.FirstLine() == 2);
    CHECK(history.EndLine() == 5);
    CHECK(Line(history, 2) == "row2");
    CHECK(Line(history, 4) == "row4");
    uint32_t length = 0;
    CHECK(history.Cells(5, &length) == nullptr);
    CHECK(history.Cells(1, &length) == nullptr);

    Vt::Scrollback small(100, 40);
    for (int index = 0; index < 6; ++index)
    {
        Push(small, "abcd");
    }
    CHECK(small.Bytes() == 32);
    CHECK(small.Rows() == 2);
    CHECK(small.FirstLine() == 4);
    Push(small, "abcdefghijk", 11);
    CHECK(small.Rows() == 0);
    CHECK(small.EndLine() == 7);

    Vt::Scrollback defaults;
    CHECK(Vt::Scrollback::DefaultRows == 5000);
    CHECK(Vt::Scrollback::DefaultBytes == 4U * 1024 * 1024);
    for (uint32_t index = 0; index < 6000; ++index)
    {
        Push(defaults, "x", 1);
    }
    CHECK(defaults.Rows() == 5000);
    Vt::Scrollback wide;
    for (uint32_t index = 0; index < 4000; ++index)
    {
        Push(wide, std::string(320, 'w'), 320);
    }
    CHECK(wide.Bytes() <= Vt::Scrollback::DefaultBytes);
    CHECK(wide.Rows() == Vt::Scrollback::DefaultBytes / (320 * sizeof(Vt::Cell)));
}

TEST_CASE("a row is cut at its last cell that is not a plain blank", "[vt]")
{
    Vt::Scrollback history;
    std::vector<Vt::Cell> cells = Row("ab", 8);
    cells[5] = Vt::BlankCell | (3U << Vt::BackgroundShift);
    history.Push(cells.data(), 8);
    uint32_t length = 0;
    history.Cells(0, &length);
    CHECK(length == 6);
    Push(history, "", 8);
    history.Cells(1, &length);
    CHECK(length == 0);
    history.Clear();
    CHECK(history.Rows() == 0);
    CHECK(history.FirstLine() == 2);
    Push(history, "z");
    CHECK(Line(history, 2) == "z");
}

TEST_CASE("only full-screen scrolls of the main screen reach the scrollback", "[vt]")
{
    Emulator emulator(5, 20);
    Lines(emulator, 10);
    CHECK(emulator.History().Rows() == 6);
    CHECK(Line(emulator.History(), 0) == "line 0");
    CHECK(Line(emulator.History(), 5) == "line 5");

    Emulator alternate(5, 20);
    alternate.Feed("\x1b[?1049h", 8);
    Lines(alternate, 20);
    CHECK(alternate.History().Rows() == 0);
    alternate.Feed("\x1b[?1049l", 8);
    CHECK(alternate.History().Rows() == 0);

    Emulator region(5, 20);
    region.Feed("\x1b[2;4r\x1b[4;1H", 12);
    Lines(region, 20);
    CHECK(region.History().Rows() == 0);
}

TEST_CASE("a selection by cell runs over the scrollback and the screen", "[vt]")
{
    Emulator emulator(3, 20);
    Lines(emulator, 6);
    const Vt::Transcript transcript(emulator.History(), emulator.Screen(), 3, 20);
    // line 0 to 3 are in the history, 4 to 6 on the screen: "line 4", "line 5", "".
    REQUIRE(transcript.EndLine() == 7);
    CHECK(Line(transcript, 3) == "line 3");
    CHECK(Line(transcript, 4) == "line 4");
    Vt::Selection selection;
    selection.Start({2, 5}, Vt::Unit::Cell, transcript);
    CHECK(selection.Empty());
    CHECK(selection.Text(transcript).empty());
    selection.Extend({4, 3}, transcript);
    CHECK_FALSE(selection.Empty());
    CHECK(selection.Text(transcript) == "2\nline 3\nline");
    CHECK(selection.Contains(3, 0));
    CHECK(selection.Contains(2, 5));
    CHECK_FALSE(selection.Contains(2, 4));
    CHECK_FALSE(selection.Contains(4, 4));
    selection.Extend({2, 5}, transcript);
    CHECK(selection.Empty());
    selection.Extend({1, 0}, transcript);
    CHECK(selection.Begin() == Vt::Position{1, 0});
    CHECK(selection.End() == Vt::Position{2, 5});
    CHECK(selection.Text(transcript) == "line 1\nline 2");
}

TEST_CASE("a selection by word and by row", "[vt]")
{
    Emulator emulator(4, 30);
    const std::string first_row = "foo_bar  baz.qux é€x\r\nsecond line  ";
    emulator.Feed(first_row.data(), first_row.size());
    const Vt::Transcript transcript(emulator.History(), emulator.Screen(), 4, 30);
    const uint64_t first = transcript.ScreenLine();
    Vt::Selection selection;
    selection.Start({first, 2}, Vt::Unit::Word, transcript);
    CHECK(selection.Text(transcript) == "foo_bar");
    selection.Start({first, 8}, Vt::Unit::Word, transcript);
    CHECK(selection.Text(transcript) == "");
    CHECK_FALSE(selection.Empty());
    selection.Start({first, 10}, Vt::Unit::Word, transcript);
    CHECK(selection.Text(transcript) == "baz");
    selection.Start({first, 12}, Vt::Unit::Word, transcript);
    CHECK(selection.Text(transcript) == ".");
    selection.Start({first, 18}, Vt::Unit::Word, transcript);
    CHECK(selection.Text(transcript) == "é€x");
    selection.Extend({first + 1, 3}, transcript);
    CHECK(selection.Text(transcript) == "é€x\nsecond");
    selection.Start({first, 1}, Vt::Unit::Word, transcript);
    selection.Extend({first, 14}, transcript);
    CHECK(selection.Text(transcript) == "foo_bar  baz.qux");

    selection.Start({first + 1, 4}, Vt::Unit::Row, transcript);
    CHECK(selection.Text(transcript) == "second line");
    selection.Extend({first, 0}, transcript);
    CHECK(selection.Text(transcript) == "foo_bar  baz.qux é€x\nsecond line");
    CHECK(selection.Contains(first + 1, 29));
    CHECK_FALSE(selection.Contains(first + 2, 0));

    selection.SelectAll(transcript);
    CHECK(selection.Text(transcript) == "foo_bar  baz.qux é€x\nsecond line");
    selection.Clear();
    CHECK(selection.Empty());
    CHECK(selection.Text(transcript).empty());
}

TEST_CASE("a selection follows lines that leave the ring", "[vt]")
{
    Vt::Scrollback history(4, 1000);
    for (int index = 0; index < 4; ++index)
    {
        Push(history, "row" + std::to_string(index));
    }
    Vt::Selection selection;
    selection.Start({1, 1}, Vt::Unit::Cell, history);
    selection.Extend({3, 2}, history);
    CHECK(selection.Text(history) == "ow1\nrow2\nrow");
    Push(history, "row4");
    Push(history, "row5");
    CHECK(history.FirstLine() == 2);
    selection.Dropped(history.FirstLine());
    CHECK(selection.Begin() == Vt::Position{2, 0});
    CHECK(selection.Text(history) == "row2\nrow");
    for (int index = 6; index < 12; ++index)
    {
        Push(history, "row" + std::to_string(index));
    }
    selection.Dropped(history.FirstLine());
    CHECK(selection.Empty());
    // Text never reads a line that is gone, even if Dropped was not told.
    Vt::Selection stale;
    stale.Start({0, 0}, Vt::Unit::Row, history);
    stale.Extend({11, 0}, history);
    CHECK(stale.Text(history).substr(0, 4) == "row8");
}
