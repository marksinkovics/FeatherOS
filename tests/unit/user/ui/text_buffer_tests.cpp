#include <catch2/catch_test_macros.hpp>

#include "user/text/utf8.h"
#include "user/ui/text_buffer.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace Text = FeatherOS::Text;
namespace UI = FeatherOS::UI;
using UI::TextBuffer;

namespace
{

constexpr char Replacement[] = "\xEF\xBF\xBD";

// The text with the caret as '|' (and the other end of a selection as '['), for readable checks.
std::string Show(const TextBuffer& buffer)
{
    std::string text = buffer.Text();
    if (buffer.HasSelection())
    {
        text.insert(buffer.Anchor(), "[");
        text.insert(buffer.Caret() + (buffer.Anchor() <= buffer.Caret() ? 1 : 0), "|");
    }
    else
    {
        text.insert(buffer.Caret(), "|");
    }
    return text;
}

TextBuffer Make(std::string_view text, size_t caret, bool multiline = false,
                size_t limit = TextBuffer::FieldLimit)
{
    TextBuffer buffer(limit, multiline);
    REQUIRE(buffer.SetText(text));
    buffer.MoveTo(caret, false);
    return buffer;
}

void CheckInvariant(const TextBuffer& buffer)
{
    const std::string& text = buffer.Text();
    REQUIRE(Text::IsValidUtf8(text.data(), text.size()));
    REQUIRE(buffer.Caret() <= text.size());
    REQUIRE(buffer.Anchor() <= text.size());
    REQUIRE(text.size() <= buffer.Limit());
    for (const size_t offset : {buffer.Caret(), buffer.Anchor()})
    {
        REQUIRE(Text::FloorBoundary(text.data(), text.size(), offset) == offset);
    }
}

// The kinds of the alphabet the random test uses, written down again here so that it checks the
// buffer's table and not a copy of it.
enum class Kind
{
    Blank,
    Newline,
    Word,
    Mark,
};

Kind ModelKind(char32_t code_point)
{
    switch (code_point)
    {
    case U'\n':
        return Kind::Newline;
    case U' ':
    case U'\t':
    case 0xA0:
        return Kind::Blank;
    case U'.':
    case U',':
    case U'-':
    case 0x2014:
    case 0x1F600:
    case 0xFFFD:
        return Kind::Mark;
    default:
        return Kind::Word;
    }
}

struct Model
{
    std::string text;
    size_t caret = 0;
    size_t anchor = 0;
    size_t limit;
    bool multiline;

    Model(size_t limit_, bool multiline_) : limit(limit_), multiline(multiline_) {}

    size_t Begin() const
    {
        return std::min(caret, anchor);
    }
    size_t End() const
    {
        return std::max(caret, anchor);
    }
    bool Selecting() const
    {
        return caret != anchor;
    }
    size_t Previous(size_t position) const
    {
        return Text::PreviousBoundary(text.data(), text.size(), position);
    }
    size_t Next(size_t position) const
    {
        return position >= text.size() ? text.size()
                                       : Text::NextBoundary(text.data(), text.size(), position);
    }

    // Code points with the byte offset each starts at; one more entry for the end.
    std::vector<std::pair<size_t, char32_t>> Points() const
    {
        std::vector<std::pair<size_t, char32_t>> points;
        size_t offset = 0;
        while (offset < text.size())
        {
            size_t used = 0;
            const char32_t code_point =
                Text::DecodeNext(text.data() + offset, text.size() - offset, &used);
            points.emplace_back(offset, code_point);
            offset += used;
        }
        points.emplace_back(text.size(), 0);
        return points;
    }

    static size_t IndexOf(const std::vector<std::pair<size_t, char32_t>>& points, size_t offset)
    {
        for (size_t index = 0; index < points.size(); ++index)
        {
            if (points[index].first == offset)
            {
                return index;
            }
        }
        FAIL("offset not on a boundary");
        return 0;
    }

    size_t WordLeft(size_t position) const
    {
        const auto points = Points();
        size_t index = IndexOf(points, position);
        while (index > 0 && (ModelKind(points[index - 1].second) == Kind::Blank ||
                             ModelKind(points[index - 1].second) == Kind::Newline))
        {
            --index;
        }
        if (index == 0)
        {
            return 0;
        }
        const Kind kind = ModelKind(points[index - 1].second);
        while (index > 0 && ModelKind(points[index - 1].second) == kind)
        {
            --index;
        }
        return points[index].first;
    }

    size_t WordRight(size_t position) const
    {
        const auto points = Points();
        size_t index = IndexOf(points, position);
        const size_t last = points.size() - 1;
        while (index < last && (ModelKind(points[index].second) == Kind::Blank ||
                                ModelKind(points[index].second) == Kind::Newline))
        {
            ++index;
        }
        if (index == last)
        {
            return text.size();
        }
        const Kind kind = ModelKind(points[index].second);
        while (index < last && ModelKind(points[index].second) == kind)
        {
            ++index;
        }
        return points[index].first;
    }

    size_t LineStart(size_t position) const
    {
        const size_t newline = position == 0 ? std::string::npos : text.rfind('\n', position - 1);
        return newline == std::string::npos ? 0 : newline + 1;
    }

    size_t LineEnd(size_t position) const
    {
        const size_t newline = text.find('\n', position);
        return newline == std::string::npos ? text.size() : newline;
    }

    std::string Clean(std::string_view input) const
    {
        std::string out;
        size_t offset = 0;
        while (offset < input.size())
        {
            size_t used = 0;
            Text::DecodeNext(input.data() + offset, input.size() - offset, &used);
            const bool valid = Text::IsValidUtf8(input.data() + offset, used);
            const char first = input[offset];
            if (!valid)
            {
                out += Replacement;
            }
            else if (used == 1 && first == '\n')
            {
                if (!multiline)
                {
                    break;
                }
                out += first;
            }
            else if (used == 1 && (static_cast<unsigned char>(first) < 0x20 || first == 0x7F))
            {
            }
            else
            {
                out.append(input.data() + offset, used);
            }
            offset += used;
        }
        return out;
    }

    bool Replace(std::string_view piece)
    {
        if (text.size() - (End() - Begin()) + piece.size() > limit)
        {
            return false;
        }
        text.replace(Begin(), End() - Begin(), piece);
        caret = anchor = Begin() + piece.size();
        return true;
    }

    bool Erase(size_t begin, size_t end)
    {
        if (begin >= end)
        {
            return false;
        }
        text.erase(begin, end - begin);
        caret = anchor = begin;
        return true;
    }

    void Move(size_t to, bool extend)
    {
        caret = to;
        if (!extend)
        {
            anchor = to;
        }
    }
};

constexpr const char* Pieces[] = {"a",  "b",  "0",         "_",         " ",         ".",
                                  ",",  "-",  "\xC3\xA9",  "\xE6\x97\xA5", "\xF0\x9F\x98\x80",
                                  "\xE2\x80\x94", "\xC2\xA0", "\n",        "\t"};

std::string RandomText(std::mt19937& random, size_t count, bool garbage)
{
    std::string text;
    for (size_t index = 0; index < count; ++index)
    {
        if (garbage && random() % 6 == 0)
        {
            static constexpr const char* Bad[] = {"\xFF", "\x80", "\xE6\x97", "\xC0\x80", "\x01",
                                                  "\r",   "\x7F", "\xF0\x9F", "\xED\xA0\x80",
                                                  "\xF4\x90\x80\x80", "\r\n"};
            text += Bad[random() % std::size(Bad)];
            continue;
        }
        text += Pieces[random() % std::size(Pieces)];
    }
    return text;
}

void RunRandom(bool multiline, size_t limit, uint32_t seed, size_t operations)
{
    std::mt19937 random(seed);
    TextBuffer buffer(limit, multiline);
    Model model(limit, multiline);
    for (size_t step = 0; step < operations; ++step)
    {
        const uint32_t operation = random() % 24;
        const bool extend = random() % 2 == 0;
        INFO("seed " << seed << " step " << step << " op " << operation);
        switch (operation)
        {
        case 0:
        case 1:
        case 2:
        {
            static constexpr char32_t Characters[] = {U'a', U' ', U'.', 0xE9, 0x65E5, 0x1F600,
                                                      U'\n', U'\t', 0x7F, 0xD800, 0x110000, 0};
            const char32_t code_point = Characters[random() % std::size(Characters)];
            std::string encoded;
            if (code_point < 0x80)
            {
                encoded = std::string(1, static_cast<char>(code_point));
            }
            else if (code_point == 0x65E5)
            {
                encoded = "\xE6\x97\xA5";
            }
            else if (code_point == 0xE9)
            {
                encoded = "\xC3\xA9";
            }
            else if (code_point == 0x1F600)
            {
                encoded = "\xF0\x9F\x98\x80";
            }
            const bool allowed = !encoded.empty() && (code_point >= 0x20 && code_point != 0x7F
                                                          ? true
                                                          : (code_point == '\n' && multiline));
            const bool expected = allowed && model.Replace(encoded);
            REQUIRE(buffer.Insert(code_point) == expected);
            break;
        }
        case 3:
        case 4:
        {
            const std::string input = RandomText(random, random() % 8, true);
            const std::string clean = model.Clean(input);
            const bool expected = !clean.empty() && model.Replace(clean);
            REQUIRE(buffer.Paste(input) == expected);
            break;
        }
        case 5:
            REQUIRE(buffer.Backspace() ==
                    (model.Selecting() ? model.Erase(model.Begin(), model.End())
                                       : model.Erase(model.Previous(model.caret), model.caret)));
            break;
        case 6:
            REQUIRE(buffer.Delete() ==
                    (model.Selecting() ? model.Erase(model.Begin(), model.End())
                                       : model.Erase(model.caret, model.Next(model.caret))));
            break;
        case 7:
            REQUIRE(buffer.BackspaceWord() ==
                    (model.Selecting() ? model.Erase(model.Begin(), model.End())
                                       : model.Erase(model.WordLeft(model.caret), model.caret)));
            break;
        case 8:
            REQUIRE(buffer.DeleteWord() ==
                    (model.Selecting() ? model.Erase(model.Begin(), model.End())
                                       : model.Erase(model.caret, model.WordRight(model.caret))));
            break;
        case 9:
            buffer.MoveLeft(extend);
            model.Move(!extend && model.Selecting() ? model.Begin() : model.Previous(model.caret),
                       extend);
            break;
        case 10:
            buffer.MoveRight(extend);
            model.Move(!extend && model.Selecting() ? model.End() : model.Next(model.caret),
                       extend);
            break;
        case 11:
            buffer.MoveWordLeft(extend);
            model.Move(model.WordLeft(model.caret), extend);
            break;
        case 12:
            buffer.MoveWordRight(extend);
            model.Move(model.WordRight(model.caret), extend);
            break;
        case 13:
            buffer.MoveHome(extend);
            model.Move(model.LineStart(model.caret), extend);
            break;
        case 14:
            buffer.MoveEnd(extend);
            model.Move(model.LineEnd(model.caret), extend);
            break;
        case 15:
        {
            const size_t offset = random() % (model.text.size() + 3);
            buffer.MoveTo(offset, extend);
            const size_t clamped = std::min(offset, model.text.size());
            model.Move(clamped >= model.text.size()
                           ? model.text.size()
                           : Text::FloorBoundary(model.text.data(), model.text.size(), clamped),
                       extend);
            break;
        }
        case 16:
            buffer.SelectAll();
            model.anchor = 0;
            model.caret = model.text.size();
            break;
        case 17:
        {
            const size_t offset = random() % (model.text.size() + 2);
            buffer.SelectWordAt(offset);
            if (model.text.empty())
            {
                model.caret = model.anchor = 0;
                break;
            }
            const auto points = model.Points();
            const size_t clamped = std::min(offset, model.text.size());
            size_t begin = clamped >= model.text.size()
                               ? model.Previous(model.text.size())
                               : Text::FloorBoundary(model.text.data(), model.text.size(), clamped);
            size_t index = Model::IndexOf(points, begin);
            const Kind kind = ModelKind(points[index].second);
            size_t first = index;
            size_t last = index + 1;
            if (kind != Kind::Newline)
            {
                while (first > 0 && ModelKind(points[first - 1].second) == kind)
                {
                    --first;
                }
                while (last + 1 < points.size() && ModelKind(points[last].second) == kind)
                {
                    ++last;
                }
            }
            model.anchor = points[first].first;
            model.caret = points[last].first;
            break;
        }
        case 18:
            if (random() % 8 == 0)
            {
                const std::string input = RandomText(random, random() % 12, true);
                const std::string clean = model.Clean(input);
                const bool fits = clean.size() <= limit;
                REQUIRE(buffer.SetText(input) == fits);
                if (fits)
                {
                    model.text = clean;
                    model.caret = model.anchor = clean.size();
                }
            }
            break;
        default:
            buffer.MoveTo(model.caret, extend);
            model.Move(model.caret, extend);
            break;
        }
        REQUIRE(buffer.Text() == model.text);
        REQUIRE(buffer.Caret() == model.caret);
        REQUIRE(buffer.Anchor() == model.anchor);
        CheckInvariant(buffer);
    }
}

} // namespace

TEST_CASE("ui text buffer: 50000 random edits against a naive model, in a field", "[ui]")
{
    RunRandom(false, 48, 1, 50000);
    RunRandom(false, TextBuffer::FieldLimit, 2, 20000);
}

TEST_CASE("ui text buffer: 50000 random edits against a naive model, in an area", "[ui]")
{
    RunRandom(true, 120, 3, 50000);
    RunRandom(true, 4000, 4, 20000);
}

TEST_CASE("ui text buffer: the limits are 1024 bytes for a field and 256 KiB for an area", "[ui]")
{
    CHECK(TextBuffer::FieldLimit == 1024);
    CHECK(TextBuffer::AreaLimit == 256 * 1024);
    CHECK(TextBuffer().Limit() == 1024);
    CHECK_FALSE(TextBuffer().Multiline());
    CHECK(TextBuffer(TextBuffer::AreaLimit, true).Limit() == 256 * 1024);
}

TEST_CASE("ui text buffer: input past the limit is refused whole", "[ui]")
{
    TextBuffer buffer(10, false);
    REQUIRE(buffer.SetText("abcdefgh"));
    CHECK_FALSE(buffer.Paste("xyz"));
    CHECK(buffer.Text() == "abcdefgh");
    CHECK(buffer.Paste("xy"));
    CHECK(buffer.Text() == "abcdefghxy");
    CHECK_FALSE(buffer.Insert(U'z'));
    CHECK_FALSE(buffer.Insert(0xE9));
    CHECK(buffer.Text() == "abcdefghxy");
    CHECK_FALSE(buffer.SetText("abcdefghijk"));
    CHECK(buffer.Text() == "abcdefghxy");
    CHECK(buffer.Caret() == 10);
    // A two-byte character with one byte left.
    buffer.Backspace();
    CHECK_FALSE(buffer.Insert(0xE9));
    CHECK(buffer.Insert(U'z'));
    CHECK(buffer.Text() == "abcdefghxz");
}

TEST_CASE("ui text buffer: a replaced selection frees its bytes for the limit", "[ui]")
{
    TextBuffer buffer(10, false);
    REQUIRE(buffer.SetText("0123456789"));
    buffer.MoveTo(2, false);
    buffer.MoveTo(6, true);
    CHECK(buffer.Paste("abcd"));
    CHECK(buffer.Text() == "01abcd6789");
    buffer.MoveTo(2, false);
    buffer.MoveTo(6, true);
    CHECK_FALSE(buffer.Paste("abcde"));
    CHECK(buffer.Text() == "01abcd6789");
    CHECK(buffer.Caret() == 6);
    CHECK(buffer.Anchor() == 2);
    CHECK(buffer.Insert(U'Z'));
    CHECK(buffer.Text() == "01Z6789");
}

TEST_CASE("ui text buffer: an area filled to its limit refuses the next character", "[ui]")
{
    TextBuffer buffer(TextBuffer::AreaLimit, true);
    const std::string line(1023, 'x');
    for (size_t index = 0; index < TextBuffer::AreaLimit / 1024 - 1; ++index)
    {
        REQUIRE(buffer.Paste(line + "\n"));
    }
    REQUIRE(buffer.Size() == TextBuffer::AreaLimit - 1024);
    REQUIRE(buffer.Paste(std::string(1023, 'y')));
    CHECK(buffer.Size() == TextBuffer::AreaLimit - 1);
    CHECK_FALSE(buffer.Insert(0xE9));
    CHECK_FALSE(buffer.Paste("ab"));
    CHECK(buffer.Size() == TextBuffer::AreaLimit - 1);
    CHECK(buffer.Insert(U'\n'));
    CHECK(buffer.Size() == TextBuffer::AreaLimit);
    CHECK_FALSE(buffer.Insert(U'z'));
    CHECK_FALSE(buffer.Insert(U'\n'));
    CHECK(buffer.Size() == TextBuffer::AreaLimit);
    CheckInvariant(buffer);
}

TEST_CASE("ui text buffer: paste is repaired and the limit counts the repair", "[ui]")
{
    TextBuffer buffer(4, false);
    CHECK(buffer.Paste("a\xFF"));
    CHECK(buffer.Text() == std::string("a") + Replacement);
    CHECK(buffer.Size() == 4);
    CHECK_FALSE(buffer.Paste("\xFF"));
    CHECK(buffer.Size() == 4);

    TextBuffer wide;
    CHECK(wide.Paste("x\xE6\x97y\x80z\xC0\xAF"));
    CHECK(wide.Text() == std::string("x") + Replacement + "y" + Replacement + "z" + Replacement +
                             Replacement);
    CHECK(TextBuffer::Sanitize("\xED\xA0\x80", false) == std::string(Replacement) + Replacement +
                                                             Replacement);
    CHECK(TextBuffer::Sanitize("\xF0\x9F\x98", false) == Replacement);
}

TEST_CASE("ui text buffer: a field's paste ends at the first newline, C0 controls are dropped",
          "[ui]")
{
    TextBuffer field;
    CHECK(field.Paste("one\ntwo"));
    CHECK(field.Text() == "one");
    CHECK_FALSE(field.Paste("\nafter"));
    CHECK(field.Text() == "one");
    CHECK(field.Paste("\x01" "a\tb\x7F" "c\r\x1B" "d"));
    CHECK(field.Text() == "oneabcd");
    CHECK_FALSE(field.Insert(U'\n'));
    CHECK_FALSE(field.Insert(U'\t'));
    CHECK_FALSE(field.Insert(U'\r'));
    CHECK_FALSE(field.Insert(0));
    CHECK_FALSE(field.Insert(0x7F));
    CHECK_FALSE(field.Insert(0xD800));
    CHECK_FALSE(field.Insert(0x110000));
    CHECK(field.Insert(0x10FFFF));
    CHECK(field.Text() == "oneabcd\xF4\x8F\xBF\xBF");

    TextBuffer area(TextBuffer::AreaLimit, true);
    CHECK(area.Paste("one\r\ntwo\n\x02three"));
    CHECK(area.Text() == "one\ntwo\nthree");
    CHECK(area.Insert(U'\n'));
    CHECK(area.Text() == "one\ntwo\nthree\n");
    CHECK_FALSE(area.Insert(U'\t'));
}

TEST_CASE("ui text buffer: a newline in a field's paste keeps the invalid bytes before it", "[ui]")
{
    CHECK(TextBuffer::Sanitize("ab\xE6\x97\ncd", false) == std::string("ab") + Replacement);
    CHECK(TextBuffer::Sanitize("ab\xE6\x97\ncd", true) ==
          std::string("ab") + Replacement + "\ncd");
}

TEST_CASE("ui text buffer: moves by character step over multi-byte sequences", "[ui]")
{
    TextBuffer buffer;
    REQUIRE(buffer.SetText("a\xC3\xA9\xE6\x97\xA5\xF0\x9F\x98\x80z"));
    REQUIRE(buffer.Caret() == 11);
    const size_t expected[] = {10, 6, 3, 1, 0, 0};
    for (const size_t offset : expected)
    {
        buffer.MoveLeft(false);
        CHECK(buffer.Caret() == offset);
        CheckInvariant(buffer);
    }
    const size_t forward[] = {1, 3, 6, 10, 11, 11};
    for (const size_t offset : forward)
    {
        buffer.MoveRight(false);
        CHECK(buffer.Caret() == offset);
    }
    buffer.MoveTo(4, false);
    CHECK(buffer.Caret() == 3);
    buffer.MoveTo(8, false);
    CHECK(buffer.Caret() == 6);
    buffer.MoveTo(1000, false);
    CHECK(buffer.Caret() == 11);
    buffer.MoveTo(2, true);
    CHECK(buffer.Anchor() == 11);
    CHECK(buffer.Caret() == 1);
}

TEST_CASE("ui text buffer: deleting a character deletes the whole sequence", "[ui]")
{
    TextBuffer buffer;
    REQUIRE(buffer.SetText("a\xC3\xA9\xE6\x97\xA5\xF0\x9F\x98\x80"));
    CHECK(buffer.Backspace());
    CHECK(buffer.Text() == "a\xC3\xA9\xE6\x97\xA5");
    buffer.MoveLeft(false);
    CHECK(buffer.Delete());
    CHECK(buffer.Text() == "a\xC3\xA9");
    buffer.MoveToStart(false);
    CHECK_FALSE(buffer.Backspace());
    CHECK(buffer.Delete());
    CHECK(buffer.Text() == "\xC3\xA9");
    CHECK(buffer.Delete());
    CHECK_FALSE(buffer.Delete());
    CHECK(buffer.Text().empty());
}

TEST_CASE("ui text buffer: the selection moves and collapses", "[ui]")
{
    TextBuffer buffer = Make("hello world", 5);
    buffer.MoveRight(true);
    buffer.MoveRight(true);
    CHECK(Show(buffer) == "hello[ w|orld");
    buffer.MoveLeft(false);
    CHECK(Show(buffer) == "hello| world");
    buffer.MoveRight(true);
    buffer.MoveRight(true);
    buffer.MoveRight(false);
    CHECK(Show(buffer) == "hello w|orld");
    buffer.MoveLeft(true);
    buffer.MoveLeft(true);
    buffer.MoveLeft(true);
    CHECK(Show(buffer) == "hell|o w[orld");
    buffer.MoveToEnd(true);
    CHECK(buffer.Anchor() == 7);
    CHECK(buffer.Caret() == 11);
    buffer.SelectAll();
    CHECK(buffer.Selected() == "hello world");
    CHECK(buffer.Insert(U'x'));
    CHECK(buffer.Text() == "x");
}

TEST_CASE("ui text buffer: word moves over ASCII, punctuation, spaces and non-ASCII letters",
          "[ui]")
{
    TextBuffer buffer = Make("foo bar_baz  qux", 16);
    const size_t left[] = {13, 4, 0, 0};
    for (const size_t offset : left)
    {
        buffer.MoveWordLeft(false);
        CHECK(buffer.Caret() == offset);
    }
    const size_t right[] = {3, 11, 16, 16};
    for (const size_t offset : right)
    {
        buffer.MoveWordRight(false);
        CHECK(buffer.Caret() == offset);
    }

    TextBuffer marks = Make("a.b, (c)", 8);
    const size_t marks_left[] = {7, 6, 5, 3, 2, 1, 0};
    for (const size_t offset : marks_left)
    {
        marks.MoveWordLeft(false);
        CHECK(marks.Caret() == offset);
    }

    TextBuffer letters = Make("h\xC3\xA9llo w\xC3\xB6rld \xE6\x97\xA5\xE6\x9C\xAC", 0);
    letters.MoveWordRight(false);
    CHECK(letters.Caret() == 6);
    letters.MoveWordRight(false);
    CHECK(letters.Caret() == 13);
    letters.MoveWordRight(false);
    CHECK(letters.Caret() == 20);
    letters.MoveWordLeft(false);
    CHECK(letters.Caret() == 14);
    letters.MoveWordLeft(true);
    CHECK(letters.Caret() == 7);
    CHECK(letters.Anchor() == 14);

    TextBuffer lines = Make("ab\n  cd", 7, true);
    lines.MoveWordLeft(false);
    CHECK(lines.Caret() == 5);
    lines.MoveWordLeft(false);
    CHECK(lines.Caret() == 0);
    lines.MoveWordRight(false);
    CHECK(lines.Caret() == 2);
    lines.MoveWordRight(false);
    CHECK(lines.Caret() == 7);
}

TEST_CASE("ui text buffer: word deletion", "[ui]")
{
    TextBuffer buffer = Make("one two  three", 14);
    CHECK(buffer.BackspaceWord());
    CHECK(Show(buffer) == "one two  |");
    CHECK(buffer.BackspaceWord());
    CHECK(Show(buffer) == "one |");
    buffer.MoveToStart(false);
    CHECK_FALSE(buffer.BackspaceWord());
    CHECK(buffer.DeleteWord());
    CHECK(Show(buffer) == "| ");
    CHECK(buffer.DeleteWord());
    CHECK_FALSE(buffer.DeleteWord());
    CHECK(buffer.Text().empty());

    TextBuffer selected = Make("one two", 3);
    selected.MoveTo(6, true);
    CHECK(selected.DeleteWord());
    CHECK(selected.Text() == "oneo");
    TextBuffer accents = Make("caf\xC3\xA9 cr\xC3\xA8me", 12);
    CHECK(accents.BackspaceWord());
    CHECK(accents.Text() == "caf\xC3\xA9 ");
}

TEST_CASE("ui text buffer: a double click selects a run of one kind", "[ui]")
{
    TextBuffer buffer = Make("foo.bar  baz\nq \xC3\xA9t\xC3\xA9", 0, true);
    buffer.SelectWordAt(1);
    CHECK(buffer.Selected() == "foo");
    buffer.SelectWordAt(3);
    CHECK(buffer.Selected() == ".");
    buffer.SelectWordAt(8);
    CHECK(buffer.Selected() == "  ");
    buffer.SelectWordAt(10);
    CHECK(buffer.Selected() == "baz");
    buffer.SelectWordAt(12);
    CHECK(buffer.Selected() == "\n");
    buffer.SelectWordAt(16);
    CHECK(buffer.Selected() == "\xC3\xA9t\xC3\xA9");
    buffer.SelectWordAt(17);
    CHECK(buffer.Selected() == "\xC3\xA9t\xC3\xA9");
    buffer.SelectWordAt(buffer.Size());
    CHECK(buffer.Selected() == "\xC3\xA9t\xC3\xA9");
    buffer.SelectWordAt(1000);
    CHECK(buffer.Selected() == "\xC3\xA9t\xC3\xA9");
    CheckInvariant(buffer);
}

TEST_CASE("ui text buffer: empty text and the ends are safe", "[ui]")
{
    TextBuffer buffer;
    buffer.MoveLeft(false);
    buffer.MoveRight(true);
    buffer.MoveWordLeft(false);
    buffer.MoveWordRight(true);
    buffer.MoveHome(false);
    buffer.MoveEnd(true);
    buffer.SelectAll();
    buffer.SelectWordAt(0);
    buffer.SelectWordAt(7);
    buffer.MoveTo(9, false);
    CHECK_FALSE(buffer.Backspace());
    CHECK_FALSE(buffer.Delete());
    CHECK_FALSE(buffer.BackspaceWord());
    CHECK_FALSE(buffer.DeleteWord());
    CHECK_FALSE(buffer.DeleteSelection());
    CHECK_FALSE(buffer.Paste(""));
    CHECK_FALSE(buffer.Paste("\n"));
    CHECK(buffer.Selected().empty());
    CHECK(buffer.Caret() == 0);
    CHECK(buffer.SetText(""));
    CHECK(buffer.Insert(U'a'));
    CHECK(buffer.Text() == "a");
}

TEST_CASE("ui text buffer: Home and End use the caret's line", "[ui]")
{
    TextBuffer buffer = Make("ab\ncd\n\nef", 4, true);
    buffer.MoveHome(false);
    CHECK(buffer.Caret() == 3);
    buffer.MoveEnd(false);
    CHECK(buffer.Caret() == 5);
    buffer.MoveRight(false);
    CHECK(buffer.Caret() == 6);
    buffer.MoveHome(false);
    CHECK(buffer.Caret() == 6);
    buffer.MoveEnd(true);
    CHECK(buffer.Caret() == 6);
    buffer.MoveToEnd(false);
    buffer.MoveHome(true);
    CHECK(buffer.Caret() == 7);
    CHECK(buffer.Anchor() == 9);
}

TEST_CASE("ui text buffer: pasting over a selection replaces it", "[ui]")
{
    TextBuffer buffer = Make("abcdef", 1);
    buffer.MoveTo(4, true);
    CHECK(buffer.Paste("\xC3\xA9"));
    CHECK(buffer.Text() == "a\xC3\xA9" "ef");
    CHECK(buffer.Caret() == 3);
    CHECK_FALSE(buffer.HasSelection());
    buffer.MoveToStart(false);
    buffer.MoveToEnd(true);
    CHECK_FALSE(buffer.Paste("\n"));
    CHECK(buffer.HasSelection());
    CHECK(buffer.DeleteSelection());
    CHECK(buffer.Text().empty());
}

TEST_CASE("ui text buffer: every single-character step looks at no more than three bytes",
          "[ui]")
{
    // 4-byte characters up to the area's limit: a step costs the same at the start, the middle
    // and the end, so n edits cost O(n) however long the text is.
    TextBuffer buffer(TextBuffer::AreaLimit, true);
    const size_t count = TextBuffer::AreaLimit / 4;
    for (size_t index = 0; index < count; ++index)
    {
        const uint64_t before = buffer.Steps();
        REQUIRE(buffer.Insert(0x1F600));
        REQUIRE(buffer.Steps() - before == 0);
    }
    REQUIRE(buffer.Size() == TextBuffer::AreaLimit);
    CHECK_FALSE(buffer.Insert(U'a'));
    std::mt19937 random(7);
    uint64_t operations = 0;
    const uint64_t start = buffer.Steps();
    for (size_t index = 0; index < count; ++index)
    {
        const uint64_t before = buffer.Steps();
        switch (random() % 4)
        {
        case 0:
            buffer.MoveLeft(false);
            break;
        case 1:
            buffer.MoveRight(true);
            break;
        case 2:
            buffer.MoveTo(random() % (buffer.Size() + 1), false);
            break;
        default:
            buffer.MoveTo(buffer.Caret() / 2, false);
            break;
        }
        REQUIRE(buffer.Steps() - before <= 3);
        ++operations;
    }
    CHECK(buffer.Steps() - start <= 3 * operations);
    buffer.MoveToEnd(false);
    for (size_t index = 0; index < 1000; ++index)
    {
        const uint64_t before = buffer.Steps();
        REQUIRE(buffer.Backspace());
        REQUIRE(buffer.Steps() - before == 3);
    }
    for (size_t index = 0; index < 1000; ++index)
    {
        REQUIRE(buffer.Insert(U'\n'));
        REQUIRE(buffer.Insert(0xE9));
    }
    CheckInvariant(buffer);
}

TEST_CASE("ui text buffer: 256 KiB of typing and deleting at the end", "[ui]")
{
    TextBuffer buffer(TextBuffer::AreaLimit, true);
    std::string expected;
    std::mt19937 random(11);
    while (buffer.Size() + 4 <= TextBuffer::AreaLimit)
    {
        const size_t piece = random() % std::size(Pieces);
        if (std::string_view(Pieces[piece]) == "\t")
        {
            continue;
        }
        size_t used = 0;
        const char32_t code_point =
            Text::DecodeNext(Pieces[piece], std::string_view(Pieces[piece]).size(), &used);
        REQUIRE(buffer.Insert(code_point));
        expected += Pieces[piece];
    }
    CHECK(buffer.Text() == expected);
    CheckInvariant(buffer);
    while (buffer.Size() > 0)
    {
        REQUIRE(buffer.Backspace());
    }
    CHECK(buffer.Text().empty());
}

TEST_CASE("ui text buffer: the last edit says what was replaced, in the old text's offsets", "[ui]")
{
    std::mt19937 random(3);
    TextBuffer buffer(TextBuffer::AreaLimit, true);
    REQUIRE(buffer.SetText("hello world"));
    CHECK(buffer.LastEdit().begin == 0);
    CHECK(buffer.LastEdit().removed == 0);
    CHECK(buffer.LastEdit().inserted == 11);
    buffer.MoveTo(5, false);
    REQUIRE(buffer.Insert(U'!'));
    CHECK(buffer.LastEdit().begin == 5);
    CHECK(buffer.LastEdit().removed == 0);
    CHECK(buffer.LastEdit().inserted == 1);
    buffer.MoveTo(2, false);
    buffer.MoveTo(8, true);
    REQUIRE(buffer.Paste("xy\nz"));
    CHECK(buffer.LastEdit().begin == 2);
    CHECK(buffer.LastEdit().removed == 6);
    CHECK(buffer.LastEdit().inserted == 4);
    REQUIRE(buffer.Backspace());
    CHECK(buffer.LastEdit().begin == buffer.Caret());
    CHECK(buffer.LastEdit().removed == 1);
    CHECK(buffer.LastEdit().inserted == 0);
    // An edit that changes nothing leaves the last one.
    const TextBuffer::Edit kept = buffer.LastEdit();
    buffer.MoveToStart(false);
    CHECK_FALSE(buffer.Backspace());
    CHECK(buffer.LastEdit().begin == kept.begin);
    // Applying every edit to a copy of the old text gives the new text, over random edits.
    for (int round = 0; round < 3000; ++round)
    {
        const std::string before = buffer.Text();
        bool changed = false;
        switch (random() % 6)
        {
        case 0:
            changed = buffer.Insert(static_cast<char32_t>('a' + random() % 26));
            break;
        case 1:
            changed = buffer.Insert(U'\n');
            break;
        case 2:
            changed = buffer.Backspace();
            break;
        case 3:
            changed = buffer.DeleteWord();
            break;
        case 4:
            changed = buffer.Paste("p q\r\nr\xE2\x9C\x93");
            break;
        default:
            buffer.MoveTo(random() % (buffer.Size() + 1), random() % 2 == 0);
            break;
        }
        if (changed)
        {
            const TextBuffer::Edit edit = buffer.LastEdit();
            std::string rebuilt = before;
            rebuilt.replace(edit.begin, edit.removed, buffer.Text().substr(edit.begin, edit.inserted));
            REQUIRE(rebuilt == buffer.Text());
        }
    }
}
