#include <catch2/catch_test_macros.hpp>

#include "user/text/utf8.h"
#include "user/vt/screen.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vt = FeatherOS::Vt;

namespace
{

struct Recorder : Vt::Host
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
    void Reply(const char* bytes, uint32_t length) override
    {
        replies.emplace_back(bytes, length);
    }
    void TitleChanged(const char* utf8, uint32_t length) override
    {
        titles.emplace_back(utf8, length);
    }

    std::vector<std::string> scrolled;
    std::vector<std::string> replies;
    std::vector<std::string> titles;
};

struct Terminal
{
    explicit Terminal(Vt::Features features = Vt::Features::Window, uint32_t rows = 5,
                      uint32_t columns = 20)
        : main(static_cast<size_t>(rows) * columns), alternate(main.size()),
          screen(main.data(), alternate.data(), columns, features, &host), rows(rows),
          columns(columns)
    {
        screen.Resize(rows, columns);
    }

    void Feed(const std::string& bytes)
    {
        screen.Feed(bytes.data(), bytes.size());
    }

    // The row's characters without trailing blanks.
    std::string Row(uint32_t row) const
    {
        std::string text;
        for (uint32_t column = 0; column < columns; ++column)
        {
            text += static_cast<char>(screen.At(row, column) & Vt::CodePointMask);
        }
        return text.substr(0, text.find_last_not_of(' ') + 1);
    }

    std::string State() const
    {
        std::string state = std::to_string(screen.CursorRow()) + "," +
                            std::to_string(screen.CursorColumn()) + "," +
                            std::to_string(screen.RegionTop()) + "-" +
                            std::to_string(screen.RegionBottom()) +
                            (screen.CursorShown() ? " shown" : "") +
                            (screen.Alternate() ? " alternate" : "") +
                            (screen.BracketedPaste() ? " paste" : "");
        for (uint32_t row = 0; row < rows; ++row)
        {
            for (uint32_t column = 0; column < columns; ++column)
            {
                state += " " + std::to_string(screen.At(row, column));
            }
        }
        for (const auto* list : {&host.scrolled, &host.replies, &host.titles})
        {
            for (const std::string& entry : *list)
            {
                state += "|" + entry;
            }
        }
        return state;
    }

    Recorder host;
    std::vector<Vt::Cell> main;
    std::vector<Vt::Cell> alternate;
    Vt::Screen screen;
    uint32_t rows;
    uint32_t columns;
};

std::string Parameters(uint32_t count, const std::string& value)
{
    std::string out;
    for (uint32_t index = 0; index < count; ++index)
    {
        out += value + ";";
    }
    return out;
}

} // namespace

TEST_CASE("parameters past the sixteenth are dropped", "[vt]")
{
    Terminal terminal;
    terminal.Feed("\x1b[" + Parameters(15, "0") + "7;1ma");
    CHECK((terminal.screen.At(0, 0) & Vt::ReverseBit) != 0);
    terminal.Feed("\x1b[0m\x1b[" + Parameters(16, "0") + "7mb");
    CHECK(terminal.screen.At(0, 1) == 'b');
    // Neither a thousand of them nor their digits reach the sixteenth.
    terminal.Feed("\x1b[" + Parameters(1000, "") + "7mc");
    CHECK(terminal.screen.At(0, 2) == 'c');
}

TEST_CASE("a parameter is clamped rather than wrapped around", "[vt]")
{
    for (const char* value : {"65535", "65536", "4294967297", "99999999999999999999"})
    {
        INFO(value);
        Terminal terminal;
        terminal.Feed(std::string("\x1b[") + value + ";" + value + "H");
        CHECK(terminal.screen.CursorRow() == 4);
        CHECK(terminal.screen.CursorColumn() == 19);
        terminal.Feed(std::string("\x1b[H\x1b[") + value + "C");
        CHECK(terminal.screen.CursorColumn() == 19);
    }
}

TEST_CASE("counts are clamped to the grid", "[vt]")
{
    Terminal terminal;
    terminal.Feed("one\ntwo\nthree\x1b[65535S");
    CHECK(terminal.host.scrolled.size() == 5);
    for (uint32_t row = 0; row < 5; ++row)
    {
        CHECK(terminal.Row(row).empty());
    }
    terminal.Feed("\x1b[Habc\x1b[H\x1b[65535@\x1b[65535P\x1b[65535X\x1b[65535L\x1b[65535M"
                  "\x1b[65535T\x1b[65535A\x1b[65535B");
    CHECK(terminal.screen.CursorRow() == 4);
    CHECK(terminal.Row(0).empty());
}

TEST_CASE("intermediate bytes make a sequence that does nothing", "[vt]")
{
    for (const char* sequence : {"\x1b[1 qX", "\x1b[1 !\"JX", "\x1b[1 !\"#$%2JX", "\x1b[ 2JX",
                                 "\x1b[1:2JX", "\x1b[1?JX", "\x1b(BX", "\x1b(((BX", "\x1b#8X"})
    {
        INFO(sequence + 1);
        Terminal terminal;
        terminal.Feed("ab");
        terminal.Feed(sequence);
        CHECK(terminal.Row(0) == "abX");
    }
}

TEST_CASE("a title is bounded and valid UTF-8", "[vt]")
{
    Terminal terminal;
    terminal.Feed("\x1b]0;" + std::string(1 << 20, 'a') + "\x07z");
    REQUIRE(terminal.host.titles == std::vector<std::string>{std::string(127, 'a')});
    CHECK(terminal.Row(0) == "z");

    terminal.host.titles.clear();
    std::string accents;
    for (uint32_t index = 0; index < 100; ++index)
    {
        accents += "\xc3\xa9";
    }
    // The 127th byte would split a character, so the title ends before it, for good.
    terminal.Feed("\x1b]2;" + accents + "x\x1b\\");
    REQUIRE(terminal.host.titles == std::vector<std::string>{accents.substr(0, 126)});

    terminal.host.titles.clear();
    terminal.Feed("\x1b]2;a\nb\tc\x7f\xff\x1b\\\x1b]0;\x07");
    REQUIRE(terminal.host.titles == std::vector<std::string>{"abc\xef\xbf\xbd", ""});
    CHECK(FeatherOS::Text::IsValidUtf8(terminal.host.titles[0].data(), 6));

    terminal.host.titles.clear();
    terminal.Feed("\x1b]1;icon\x07\x1b]52;c;aGk=\x07\x1b]2\x07\x1b]x;y\x07\x1b];y\x07\x1b]2x;y\x07"
                  "\x1b]65538;y\x07\x1b]4294967298;y\x07\x1b]2;cancelled\x18\x1b]2;cancelled\x1a");
    CHECK(terminal.host.titles.empty());
    CHECK(terminal.Row(0) == "z");
}

TEST_CASE("strings the screen does not act on store and show nothing", "[vt]")
{
    for (const char* opening : {"\x1bP", "\x1bX", "\x1b^", "\x1b_"})
    {
        Terminal terminal;
        terminal.Feed(std::string(opening) + "1$qm text\r\n\x01 more");
        CHECK(terminal.Row(0).empty());
        CHECK(terminal.screen.CursorRow() == 0);
        for (const char* end : {"\x07", "\x1b\\", "\x18", "\x1a", "\x1b[m"})
        {
            Terminal ended;
            ended.Feed(std::string(opening) + "text" + end + "ok");
            CHECK(ended.Row(0) == "ok");
        }
    }
}

TEST_CASE("on the console an unfinished string ends at a line feed or after 256 code points",
          "[vt]")
{
    for (const char* opening : {"\x1b]", "\x1bP", "\x1bX", "\x1b^", "\x1b_"})
    {
        Terminal line(Vt::Features::Console);
        line.Feed(std::string(opening) + "hidden\nshown");
        CHECK(line.Row(0).empty());
        CHECK(line.Row(1) == "shown");

        Terminal full(Vt::Features::Console);
        full.Feed(std::string(opening) + std::string(256, 'x') + "shown");
        CHECK(full.Row(0) == "shown");

        Terminal inside(Vt::Features::Console);
        inside.Feed(std::string(opening) + std::string(255, 'x') + "shown");
        CHECK(inside.Row(0) == "hown");

        Terminal window;
        window.Feed(std::string(opening) + std::string(300, 'x') + "\nshown");
        CHECK(window.Row(0).empty());
        CHECK(window.Row(1).empty());
    }

    Terminal title(Vt::Features::Console);
    title.Feed("\x1b]0;hidden\nshown");
    CHECK(title.Row(0).empty());
    CHECK(title.Row(1) == "shown");
}

TEST_CASE("ending a sequence lets the next text show and changes nothing else", "[vt]")
{
    for (const char* unfinished : {"\x1b]0;hidden", "\x1bPhidden", "\x1b[3;4", "\x1b"})
    {
        Terminal terminal(Vt::Features::Console);
        terminal.Feed("ab\x1b[1;32m");
        terminal.Feed(unfinished);
        const uint32_t row = terminal.screen.CursorRow();
        const uint32_t column = terminal.screen.CursorColumn();
        terminal.screen.EndSequence();
        CHECK(terminal.screen.CursorRow() == row);
        CHECK(terminal.screen.CursorColumn() == column);
        terminal.Feed("KERN");
        CHECK(terminal.Row(0) == "abKERN");
    }
}

TEST_CASE("every C0 control in every state leaves a working parser", "[vt]")
{
    for (const char* prefix : {"", "\x1b", "\x1b(", "\x1b[", "\x1b[1;2", "\x1b[1 ", "\x1b[1:",
                               "\x1b]0;t", "\x1bPq", "\xe2\x82"})
    {
        for (char control = 0; control < 0x20; ++control)
        {
            for (const Vt::Features features : {Vt::Features::Window, Vt::Features::Console})
            {
                Terminal terminal(features);
                terminal.Feed(prefix);
                terminal.Feed(std::string(1, control));
                terminal.Feed("\x18\x1b[3;3HZ");
                INFO(prefix << " then " << int{control});
                CHECK(terminal.screen.At(2, 2) == 'Z');
            }
        }
    }
    // A control acts at once and the sequence goes on.
    Terminal terminal;
    terminal.Feed("ab\x1b[3\nC");
    CHECK(terminal.screen.CursorRow() == 1);
    CHECK(terminal.screen.CursorColumn() == 3);
    terminal.Feed("\x1b\r[2C");
    CHECK(terminal.screen.CursorColumn() == 2);
}

TEST_CASE("a sequence cut at any byte resumes", "[vt]")
{
    const std::string stream = "ab\x1b[2;3Hc\x1b[?2004h\x1b[1;4r\x1b[38;5;9;31;44mred\x1b]0;"
                               "t\xc3\xa9\x1b\\\x1bPx\x1b\\\x1b[6n\x1b(B\xe2\x82\xac\x1b[?25l"
                               "\x1b\x37\x1b[2L\x1b\x38\x1b[5n";
    Terminal whole;
    whole.Feed(stream);
    for (size_t cut = 0; cut <= stream.size(); ++cut)
    {
        Terminal split;
        split.Feed(stream.substr(0, cut));
        split.Feed(stream.substr(cut));
        INFO("cut at " << cut);
        CHECK(split.State() == whole.State());
    }
}

TEST_CASE("only the two status reports and the attributes are answered", "[vt]")
{
    Terminal terminal(Vt::Features::Window, 100, 320);
    terminal.Feed("\x1b[5n\x1b[6n\x1b[100;320H\x1b[6n\x1b[c\x1b[0c");
    CHECK(terminal.host.replies == std::vector<std::string>{"\x1b[0n", "\x1b[1;1R",
                                                            "\x1b[100;320R", "\x1b[?6c",
                                                            "\x1b[?6c"});
    for (const std::string& reply : terminal.host.replies)
    {
        CHECK(reply.size() <= Vt::MaximumReplyBytes);
    }

    terminal.host.replies.clear();
    terminal.Feed("\x1b]0;title\x07\x1b[n\x1b[0n\x1b[7n\x1b[?6n\x1b[?5n\x1b[>c\x1b[=c\x1b[?c\x1b[1c"
                  "\x1b[21t\x1b[20t\x1b[18t\x1b[x\x1bZ\x05\x1bP$qm\x1b\\\x1b]10;?\x07"
                  "\x1b]52;c;?\x07\x1b[?1000$p\x1b[6 n");
    CHECK(terminal.host.replies.empty());

    Terminal console(Vt::Features::Console);
    console.Feed("\x1b[5n\x1b[6n\x1b[c\x1b]0;title\x07");
    CHECK(console.host.replies.empty());
    CHECK(console.host.titles.empty());
    CHECK(console.Row(0).empty());
}

TEST_CASE("an extended colour's parameters are not renditions", "[vt]")
{
    Terminal terminal;
    terminal.Feed("\x1b[38;5;31ma\x1b[48;2;31;42;7mb\x1b[38;5;1;32mc\x1b[38md\x1b[38;9;31me");
    CHECK(terminal.screen.At(0, 0) == 'a');
    CHECK(terminal.screen.At(0, 1) == 'b');
    CHECK(terminal.screen.At(0, 2) == ('c' | (3U << Vt::ForegroundShift)));
}

TEST_CASE("bracketed paste follows its mode and a reset ends every mode", "[vt]")
{
    Terminal terminal;
    terminal.Feed("\x1b[?2004;25;7h");
    CHECK(terminal.screen.BracketedPaste());
    terminal.Feed("\x1b[?2004l");
    CHECK_FALSE(terminal.screen.BracketedPaste());

    terminal.Feed("\x1b[?2004;1049h\x1b[?25;7l\x1b[2;4r\x1b[31m\x1b]0;");
    terminal.screen.ResetModes();
    CHECK(terminal.screen.CursorShown());
    CHECK_FALSE(terminal.screen.Alternate());
    CHECK_FALSE(terminal.screen.BracketedPaste());
    CHECK(terminal.screen.RegionTop() == 0);
    CHECK(terminal.screen.RegionBottom() == 4);
    terminal.Feed("\x1b[H" + std::string(21, 'x'));
    CHECK(terminal.screen.At(0, 0) == 'x');
    CHECK(terminal.Row(1) == "x");

    Terminal console(Vt::Features::Console);
    console.Feed("\x1b[?2004h");
    CHECK_FALSE(console.screen.BracketedPaste());
}

TEST_CASE("only lines leaving the whole main screen reach the host", "[vt]")
{
    Terminal terminal;
    terminal.Feed("1\n2\n3\n4\n5\x1b[2;5r\x1b[5;1H\n\n\x1b[3S\x1b[r\x1b[H\x1b[2M\x1b[3T");
    CHECK(terminal.host.scrolled.empty());
    terminal.Feed("\x1b[?1049h\x1b[3S\x1b[?1049l");
    CHECK(terminal.host.scrolled.empty());
    terminal.Feed("\x1b[Htop\x1b[S\x1b[5;1Hlast\x1b\x44\x1b\x45");
    CHECK(terminal.host.scrolled.size() == 3);
}

TEST_CASE("a scroll inside a region damages its rows and moves nothing painted", "[vt]")
{
    Terminal terminal;
    Vt::DamageSet rows;
    int32_t scrolled = 0;
    terminal.Feed("\x1b[2;4r\x1b[4;1H");
    terminal.screen.TakeDamage(&rows, &scrolled);
    terminal.Feed("\n");
    terminal.screen.TakeDamage(&rows, &scrolled);
    CHECK(rows.words[0] == 0b01110);
    CHECK(scrolled == 0);
    terminal.Feed("\x1b[T");
    terminal.screen.TakeDamage(&rows, &scrolled);
    CHECK(rows.words[0] == 0b01110);
    CHECK(scrolled == 0);
    terminal.Feed("\x1b[r\x1b[2S");
    terminal.screen.TakeDamage(&rows, &scrolled);
    CHECK(rows.words[0] == 0b11000);
    CHECK(scrolled == 2);
}
