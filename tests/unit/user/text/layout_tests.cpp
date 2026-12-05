#include <catch2/catch_test_macros.hpp>

#include "text_support.h"
#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/surface.h"
#include "user/text/foreign.h"
#include "user/text/layout.h"
#include "user/text/segment.h"
#include "user/text/utf8.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace Text = FeatherOS::Text;
using Graphics::Rectangle;

namespace
{

constexpr int32_t Widths[] = {0, 3, 9, 20, 41, 60, 100, 160, 400};

Text::Layout Make(std::string_view text, const Graphics::Font& font, int32_t width, bool wrap,
                  Text::Overflow overflow = Text::Overflow::Clip,
                  Text::Policy policy = Text::Policy::Own)
{
    Text::Layout::Options options;
    options.width = width;
    options.wrap = wrap;
    options.overflow = overflow;
    options.policy = policy;
    Text::Layout layout;
    layout.Set(text, Text::FontSet(font.View()), Text::Style{}, options);
    return layout;
}

std::vector<size_t> Starts(const Text::Lines& lines)
{
    std::vector<size_t> starts;
    for (size_t line = 0; line < lines.LineCount(); ++line)
    {
        starts.push_back(lines.LineBegin(line));
    }
    return starts;
}

// The wrapping Label has always had, on the font's advances.
struct Piece
{
    size_t begin;
    size_t end;

    bool operator==(const Piece&) const = default;
};

void WrapParagraph(const Graphics::Font& font, const std::string& text, size_t begin, size_t end,
                   int32_t width, std::vector<Piece>& lines)
{
    const int32_t space = font.Advance(U' ');
    size_t line_begin = begin;
    size_t line_end = begin;
    int64_t used = 0;
    bool has_word = false;
    size_t offset = begin;
    while (true)
    {
        const size_t spaces_begin = offset;
        while (offset < end && text[offset] == ' ')
        {
            ++offset;
        }
        const int64_t gap = static_cast<int64_t>(offset - spaces_begin) * space;
        if (offset >= end)
        {
            break;
        }
        const size_t word_begin = offset;
        int64_t word_width = 0;
        while (offset < end && text[offset] != ' ')
        {
            size_t size = 0;
            word_width +=
                font.Advance(Text::DecodeNext(text.data() + offset, end - offset, &size)) +
                TextTest::KerningAfter(font, text, offset);
            offset += size;
        }
        if (!has_word)
        {
            used = gap;
        }
        else if (used + gap + word_width <= width)
        {
            used += gap + word_width;
            line_end = offset;
            continue;
        }
        else
        {
            lines.push_back({line_begin, line_end});
            line_begin = word_begin;
            used = 0;
        }
        has_word = true;
        if (used + word_width <= width)
        {
            used += word_width;
            line_end = offset;
            continue;
        }
        for (size_t at = word_begin; at < offset;)
        {
            size_t size = 0;
            const int32_t advance =
                font.Advance(Text::DecodeNext(text.data() + at, end - at, &size));
            if (used + advance > width && at > line_begin)
            {
                lines.push_back({line_begin, at});
                line_begin = at;
                used = 0;
            }
            used += advance + TextTest::KerningAfter(font, text, at);
            at += size;
        }
        line_end = offset;
    }
    lines.push_back({line_begin, has_word ? line_end : line_begin});
}

std::vector<Piece> LabelLines(const Graphics::Font& font, const std::string& text, int32_t width)
{
    std::vector<Piece> lines;
    size_t begin = 0;
    while (true)
    {
        size_t end = text.find('\n', begin);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        WrapParagraph(font, text, begin, end, width, lines);
        if (end >= text.size())
        {
            break;
        }
        begin = end + 1;
    }
    return lines;
}

int32_t Fill(Graphics::Surface& surface)
{
    surface.Fill(0x203050);
    return 0;
}

} // namespace

TEST_CASE("text layout wraps as TextArea always has, at every width", "[text]")
{
    std::mt19937 random(3);
    for (const Graphics::Font* font : {&TextTest::Sans(), &TextTest::Mono()})
    {
        for (int round = 0; round < 3000; ++round)
        {
            const std::string text =
                TextTest::RandomText(random, TextTest::WrapAlphabet(), random() % 50);
            const int32_t width = round % 7 == 0 ? Text::Unbounded : Widths[random() % 9];
            const Text::Layout layout = Make(text, *font, width, true);
            INFO("text of " << text.size() << " bytes at " << width);
            REQUIRE(Starts(layout) == TextTest::NaiveLineStarts(*font, text, width));
            // Lines tile the text.
            REQUIRE(layout.LineBegin(0) == 0);
            for (size_t line = 0; line < layout.LineCount(); ++line)
            {
                REQUIRE(layout.LineStop(line) ==
                        (line + 1 < layout.LineCount() ? layout.LineBegin(line + 1) : text.size()));
                REQUIRE(layout.LineEnd(line) <= layout.LineStop(line));
            }
        }
    }
}

TEST_CASE("text layout: lines, spaces and widths are Label's", "[text]")
{
    std::mt19937 random(7);
    const Graphics::Font& font = TextTest::Sans();
    const std::vector<std::string> alphabet = {"a", "b", "c", "d", "e",  "m",
                                               "W", " ", " ", " ", "\n", "\xC3\xA9"};
    for (int round = 0; round < 4000; ++round)
    {
        const std::string text = TextTest::RandomText(random, alphabet, random() % 40);
        const int32_t width = Widths[random() % 9];
        // One known difference: after the leading spaces of a paragraph, Label breaks a first word
        // that is too wide inside the word, TextArea's rule puts the spaces on a line of their own.
        // Layout has TextArea's, so texts with such paragraphs are left out.
        if (text.starts_with(' ') || text.find("\n ") != std::string::npos)
        {
            continue;
        }
        const Text::Layout layout = Make(text, font, width, true);
        // Label keeps the spaces of a line that is nothing else (a word wider than the line
        // after leading spaces); a layout lets every line's spaces hang, so both are trimmed.
        std::vector<Piece> expected = LabelLines(font, text, width);
        for (Piece& piece : expected)
        {
            while (piece.end > piece.begin && text[piece.end - 1] == ' ')
            {
                --piece.end;
            }
        }
        std::vector<Piece> lines;
        int32_t widest = 0;
        for (size_t line = 0; line < layout.LineCount(); ++line)
        {
            size_t end = layout.LineEnd(line);
            while (end > layout.LineBegin(line) && text[end - 1] == ' ')
            {
                --end;
            }
            lines.push_back({layout.LineBegin(line), end});
            widest = std::max(
                widest,
                font.MeasureText(
                    text.substr(layout.LineBegin(line), end - layout.LineBegin(line)).c_str()));
        }
        INFO("text '" << text << "' at " << width);
        std::string dump;
        for (const Piece& piece : lines)
        {
            dump += "(" + std::to_string(piece.begin) + "," + std::to_string(piece.end) + ")";
        }
        dump += " against label";
        for (const Piece& piece : expected)
        {
            dump += "(" + std::to_string(piece.begin) + "," + std::to_string(piece.end) + ")";
        }
        std::string shown;
        for (const char byte : text)
        {
            shown += byte == '\n' ? std::string("|") : std::string(1, byte);
        }
        INFO(dump << " " << shown << " space " << font.Advance(U' '));
        REQUIRE(lines == expected);
        const Text::Size extent = layout.Extent();
        REQUIRE(extent.width == widest);
        REQUIRE(extent.height == static_cast<int32_t>(lines.size()) * font.LineHeight());
    }
}

TEST_CASE("text layout: unbounded wrapping breaks at newlines only and keeps every space", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const std::string text = "abcdefgh  \n  cd\n\n";
    const Text::Layout layout = Make(text, font, Text::Unbounded, true);
    CHECK(Starts(layout) == std::vector<size_t>{0, 11, 16, 17});
    CHECK(layout.LineEnd(0) == 10);
    CHECK(layout.LineEndsHard(0));
    CHECK_FALSE(layout.LineEndsHard(3));
    CHECK(layout.Extent().width == font.MeasureText("abcdefgh  "));
    CHECK(layout.Extent().height == 4 * font.LineHeight());
    CHECK(Make("", font, Text::Unbounded, true).LineCount() == 1);
    // Without wrapping a newline is a control: one line, no width.
    const Text::Layout flat = Make(text, font, Text::Unbounded, false);
    CHECK(flat.LineCount() == 1);
    CHECK(flat.Extent().width == font.MeasureText(text.c_str()));
}

TEST_CASE("text layout: trailing spaces hang at a wrap and count where nothing wraps", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::Layout layout = Make("alpha   beta", font, font.MeasureText("alpha") + 1, true);
    REQUIRE(layout.LineCount() == 2);
    CHECK(layout.LineStop(0) == 8);
    CHECK(layout.LineWidth(0, false) == font.MeasureText("alpha"));
    CHECK(layout.LineWidth(0, true) == font.MeasureText("alpha   "));
    CHECK(layout.Extent().width == font.MeasureText("alpha"));
    const Text::Layout single = Make("alpha   ", font, Text::Unbounded, false);
    CHECK(single.Extent().width == font.MeasureText("alpha   "));
}

TEST_CASE("text layout: a caret stop hits itself, and a selection covers what it selects", "[text]")
{
    std::mt19937 random(13);
    const std::vector<std::string> alphabet = {"a", "b",  "c",        "m",        "W", "i", " ",
                                               " ", "\n", "\xC3\xA9", "\xC5\x91", "T", "."};
    for (const Graphics::Font* font : {&TextTest::Sans(), &TextTest::Mono()})
    {
        for (int round = 0; round < 3000; ++round)
        {
            const std::string text = TextTest::RandomText(random, alphabet, random() % 40);
            const int32_t width = Widths[random() % 9];
            const Text::Layout layout = Make(text, *font, width, true);
            INFO("text of " << text.size() << " bytes at " << width);
            std::vector<Text::Caret> stops;
            for (size_t line = 0; line < layout.LineCount(); ++line)
            {
                for (size_t at = layout.LineBegin(line); at < layout.LineEnd(line);
                     at = Text::NextCluster(text, at))
                {
                    stops.push_back({static_cast<uint32_t>(at), false});
                }
                const bool soft = !layout.LineEndsHard(line) && line + 1 < layout.LineCount();
                stops.push_back({static_cast<uint32_t>(layout.LineEnd(line)), soft});
            }
            for (const Text::Caret stop : stops)
            {
                const Rectangle box = layout.CaretRectangle(stop);
                REQUIRE(box.height == font->LineHeight());
                const Text::Caret hit = layout.HitTest({box.x, box.y + box.height / 2});
                REQUIRE(hit == stop);
            }
            // The selection of any two stops: one rectangle a line, together as wide as the
            // selected clusters.
            for (int pick = 0; pick < 6 && !stops.empty(); ++pick)
            {
                size_t from = stops[random() % stops.size()].offset;
                size_t to = stops[random() % stops.size()].offset;
                if (from > to)
                {
                    std::swap(from, to);
                }
                Rectangle rectangles[64];
                const size_t count = layout.SelectionRectangles(from, to, rectangles, 64);
                int64_t covered = 0;
                for (size_t index = 0; index < count; ++index)
                {
                    covered += rectangles[index].width;
                    REQUIRE(rectangles[index].height == font->LineHeight());
                }
                // Kerning belongs to the left cluster's advance, except on a line's last cluster.
                int64_t expected = 0;
                for (size_t line = 0; line < layout.LineCount(); ++line)
                {
                    const size_t end = std::min(to, layout.LineEnd(line));
                    for (size_t at = std::max(from, layout.LineBegin(line)); at < end;)
                    {
                        size_t used = 0;
                        const char32_t code_point =
                            Text::DecodeNext(text.data() + at, text.size() - at, &used);
                        expected += font->Advance(code_point);
                        if (at + used < layout.LineEnd(line))
                        {
                            expected += TextTest::KerningAfter(*font, text, at);
                        }
                        at += used;
                    }
                }
                REQUIRE(covered == expected);
                REQUIRE((count == 0) == (from == to));
            }
        }
    }
}

TEST_CASE("text layout: a click goes to the nearer edge of the cluster it lands in", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const std::string text = "Wimax\xC3\xA9 mW";
    const Text::Layout layout = Make(text, font, Text::Unbounded, false);
    int32_t pen = 0;
    for (size_t at = 0; at < text.size();)
    {
        size_t used = 0;
        const int32_t base =
            font.Advance(Text::DecodeNext(text.data() + at, text.size() - at, &used));
        REQUIRE(base >= 2);
        const int32_t advance = base + TextTest::KerningAfter(font, text, at);
        const Text::Caret before{static_cast<uint32_t>(at), false};
        const Text::Caret after{static_cast<uint32_t>(at + used), false};
        // Left of the middle is this edge; the middle and right of it is the next.
        CHECK(layout.HitTest({pen + (advance - 1) / 2, 0}) == before);
        CHECK(layout.HitTest({pen + (advance + 1) / 2, 0}) ==
              (at + used == text.size() ? Text::Caret{static_cast<uint32_t>(text.size()), false}
                                        : after));
        pen += advance;
        at += used;
    }
}

TEST_CASE("text layout: a caret after a soft wrap is drawn at either end", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::Layout layout = Make("alpha beta", font, font.MeasureText("alpha") + 2, true);
    REQUIRE(layout.LineCount() == 2);
    CHECK(layout.LineStop(0) == 6);
    const Rectangle after = layout.CaretRectangle({6, true});
    const Rectangle before = layout.CaretRectangle({6, false});
    CHECK(after.y == 0);
    CHECK(after.x == font.MeasureText("alpha "));
    CHECK(before.y == font.LineHeight());
    CHECK(before.x == 0);
    CHECK(layout.LineOf({6, true}) == 0);
    CHECK(layout.LineOf({6, false}) == 1);
    CHECK(layout.LineHolding(6) == 1);
    // After a newline there is nothing upstream to draw at.
    const Text::Layout hard = Make("ab\ncd", font, Text::Unbounded, true);
    CHECK(hard.LineOf({3, true}) == 1);
    // The ends of the text, and points outside it.
    CHECK(layout.HitTest({-50, -50}) == Text::Caret{0, false});
    CHECK(layout.HitTest({5000, 5000}) == Text::Caret{10, false});
    CHECK(layout.HitTest({5000, 0}) == Text::Caret{6, true});
}

TEST_CASE("text layout: moves go where TextArea's went", "[text]")
{
    std::mt19937 random(19);
    const Graphics::Font& font = TextTest::Sans();
    const std::vector<std::string> alphabet = {"a", "b", "m", "W", "i", " ", " ", "\n", "\xC3\xA9"};
    for (int round = 0; round < 1500; ++round)
    {
        const std::string text = TextTest::RandomText(random, alphabet, 1 + random() % 40);
        const int32_t width = Widths[1 + random() % 8];
        const Text::Layout layout = Make(text, font, width, true);
        const std::vector<size_t> starts = TextTest::NaiveLineStarts(font, text, width);
        const auto line_of = [&](size_t offset)
        {
            return static_cast<size_t>(std::upper_bound(starts.begin(), starts.end(), offset) -
                                       starts.begin()) -
                   1;
        };
        const auto content_end = [&](size_t line)
        {
            const size_t end = line + 1 < starts.size() ? starts[line + 1] : text.size();
            return end > starts[line] && text[end - 1] == '\n' ? end - 1 : end;
        };
        const auto hard = [&](size_t line)
        {
            const size_t end = line + 1 < starts.size() ? starts[line + 1] : text.size();
            return end > starts[line] && text[end - 1] == '\n';
        };
        // A cluster's advance carries its kerning to the next, except at the end of the line.
        const auto step = [&](size_t line, size_t at, size_t* used)
        {
            const char32_t code_point = Text::DecodeNext(text.data() + at, text.size() - at, used);
            return font.Advance(code_point) +
                   (at + *used < content_end(line) ? TextTest::KerningAfter(font, text, at) : 0);
        };
        // TextArea's OffsetAtX, written out over the naive index.
        const auto offset_at = [&](size_t line, int64_t x)
        {
            int64_t pen = 0;
            for (size_t at = starts[line]; at < content_end(line);)
            {
                size_t used = 0;
                const int32_t advance = step(line, at, &used);
                if (2 * x < 2 * pen + advance)
                {
                    return Text::Caret{static_cast<uint32_t>(at), false};
                }
                pen += advance;
                at += used;
            }
            return Text::Caret{static_cast<uint32_t>(content_end(line)),
                               line + 1 < starts.size() && !hard(line)};
        };
        for (size_t at = 0; at <= text.size();
             at = Text::NextCluster(text, at) + (at == text.size()))
        {
            const Text::Caret from{static_cast<uint32_t>(at), false};
            const size_t line = line_of(at);
            int32_t goal = -1;
            CHECK(layout.Move(from, Text::Motion::Left, &goal) ==
                  Text::Caret{static_cast<uint32_t>(Text::PreviousCluster(text, at)), false});
            CHECK(layout.Move(from, Text::Motion::Right, &goal) ==
                  Text::Caret{static_cast<uint32_t>(Text::NextCluster(text, at)), false});
            CHECK(layout.Move(from, Text::Motion::LineStart, &goal) ==
                  Text::Caret{static_cast<uint32_t>(starts[line]), false});
            CHECK(layout.Move(from, Text::Motion::LineEnd, &goal) ==
                  Text::Caret{static_cast<uint32_t>(content_end(line)),
                              line + 1 < starts.size() && !hard(line)});
            CHECK(goal == -1);
            int64_t x = 0;
            for (size_t scan = starts[line]; scan < at;)
            {
                size_t used = 0;
                x += step(line, scan, &used);
                scan += used;
            }
            goal = -1;
            const Text::Caret down = layout.Move(from, Text::Motion::Down, &goal);
            CHECK(goal == x);
            CHECK(down == (line + 1 < starts.size()
                               ? offset_at(line + 1, x)
                               : Text::Caret{static_cast<uint32_t>(text.size()), false}));
            int32_t kept = 5;
            const Text::Caret up = layout.Move(from, Text::Motion::Up, &kept);
            CHECK(kept == 5);
            CHECK(up == (line > 0 ? offset_at(line - 1, 5) : Text::Caret{0, false}));
        }
    }
}

TEST_CASE("text layout: units are the cluster, the word, the line and the paragraph", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::Layout layout = Make("one two\nthree four five", font, 60, true);
    REQUIRE(layout.LineCount() >= 3);
    size_t end = 0;
    CHECK(layout.Range(1, Text::Unit::Cluster, &end) == 1);
    CHECK(end == 2);
    CHECK(layout.Range(5, Text::Unit::Word, &end) == 4);
    CHECK(end == 7);
    CHECK(layout.Range(10, Text::Unit::Paragraph, &end) == 8);
    CHECK(end == layout.Text().size());
    CHECK(layout.Range(2, Text::Unit::Paragraph, &end) == 0);
    CHECK(end == 8);
    const size_t line = layout.LineHolding(10);
    CHECK(layout.Range(10, Text::Unit::Line, &end) == layout.LineBegin(line));
    CHECK(end == layout.LineStop(line));
}

TEST_CASE("text layout: an ellipsis draws what DrawTextEllipsis drew before", "[text]")
{
    std::mt19937 random(37);
    const std::vector<std::string> alphabet = {
        "a", "b", "m", "W", "i", "T", ".", " ", "\xC3\xA9", "\xE4\xB8\xAD", "\t", "\xE2\x80\xA6"};
    for (const Graphics::Font* font : {&TextTest::Sans(), &TextTest::Mono()})
    {
        const bool dots = font->HasGlyph(0x2026);
        const std::string ellipsis = dots ? "\xE2\x80\xA6" : "...";
        for (int round = 0; round < 800; ++round)
        {
            const std::string text = TextTest::RandomText(random, alphabet, random() % 16);
            const int32_t width = static_cast<int32_t>(random() % 130);
            const int32_t x = static_cast<int32_t>(random() % 10);
            const Rectangle box{x, 3, width, font->LineHeight()};

            Graphics::Surface expected(200, 40);
            Graphics::Surface actual(200, 40);
            Fill(expected);
            Fill(actual);
            {
                // The algorithm as it was: the longest prefix that leaves room for the dots.
                Graphics::Canvas canvas(expected);
                canvas.ClipTo(box);
                const int64_t dots_width = font->MeasureText(ellipsis.c_str());
                // The cluster before the dots carries no kerning, so the prefix is measured
                // without the kerning of its last cluster.
                int64_t used = 0;
                int64_t last_kerning = 0;
                int64_t prefix_width = 0;
                size_t prefix_end = 0;
                bool has_prefix = false;
                bool fits = true;
                for (size_t offset = 0; offset < text.size();)
                {
                    if (used - last_kerning + dots_width <= width)
                    {
                        prefix_end = offset;
                        prefix_width = used - last_kerning;
                        has_prefix = true;
                    }
                    size_t step = 0;
                    used += font->Advance(
                        Text::DecodeNext(text.data() + offset, text.size() - offset, &step));
                    if (used > width)
                    {
                        fits = false;
                        break;
                    }
                    last_kerning = TextTest::KerningAfter(*font, text, offset);
                    used += last_kerning;
                    offset += step;
                }
                if (fits)
                {
                    canvas.DrawText(*font, x, 3, text.c_str(), 0xFFF0E0C0);
                }
                else if (has_prefix)
                {
                    canvas.DrawText(*font, x, 3, text.substr(0, prefix_end).c_str(), 0xFFF0E0C0);
                    canvas.DrawText(*font, x + static_cast<int32_t>(prefix_width), 3,
                                    ellipsis.c_str(), 0xFFF0E0C0);
                }
            }
            {
                Graphics::Canvas canvas(actual);
                if (width > 0)
                {
                    canvas.DrawTextEllipsis(*font, box, text.c_str(), 0xFFF0E0C0);
                }
            }
            INFO("round " << round << " width " << width);
            if (width > 0)
            {
                REQUIRE(actual.Checksum() == expected.Checksum());
            }
        }
    }
}

TEST_CASE("text layout: a middle ellipsis keeps the last eight clusters when they fit", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const std::string name = "quarterly-report-final-version-3.txt";
    const std::string ellipsis = font.HasGlyph(0x2026) ? "\xE2\x80\xA6" : "...";
    const int32_t dots = font.MeasureText(ellipsis.c_str());
    for (int32_t width = 0; width <= font.MeasureText(name.c_str()) + 4; width += 3)
    {
        const Text::Layout layout = Make(name, font, width, false, Text::Overflow::EllipsisMiddle);
        const Text::Size extent = layout.Extent();
        INFO("width " << width);
        if (width >= font.MeasureText(name.c_str()))
        {
            CHECK(extent.width == font.MeasureText(name.c_str()));
            continue;
        }
        CHECK(extent.width <= width);
        // The cut text, as the brute force of the rule says it is.
        size_t keep = std::min<size_t>(8, name.size());
        while (keep > 0 && dots + font.MeasureText(name.substr(name.size() - keep).c_str()) > width)
        {
            --keep;
        }
        if (dots + font.MeasureText(name.substr(name.size() - keep).c_str()) > width)
        {
            CHECK(extent.width == 0);
            continue;
        }
        size_t prefix = 0;
        while (prefix + keep < name.size() &&
               font.MeasureText(name.substr(0, prefix + 1).c_str()) + dots +
                       font.MeasureText(name.substr(name.size() - keep).c_str()) <=
                   width)
        {
            ++prefix;
        }
        // The dots are shaped alone: the cluster before them and the dots carry no kerning.
        const std::string head = name.substr(0, prefix);
        const std::string tail = name.substr(name.size() - keep);
        const int32_t head_width = font.MeasureText(head.c_str());
        CHECK(extent.width == head_width + dots + font.MeasureText(tail.c_str()));
        Graphics::Surface expected(260, 24);
        Graphics::Surface actual(260, 24);
        Fill(expected);
        Fill(actual);
        Graphics::Canvas pieces(expected);
        pieces.DrawText(font, 2, 2, head.c_str(), 0xFFFFFFFF);
        pieces.DrawText(font, 2 + head_width, 2, ellipsis.c_str(), 0xFFFFFFFF);
        pieces.DrawText(font, 2 + head_width + dots, 2, tail.c_str(), 0xFFFFFFFF);
        Graphics::Canvas canvas(actual);
        layout.Draw(canvas, {2, 2}, 0xFFFFFFFF);
        CHECK(actual.Checksum() == expected.Checksum());
        // Every point of the cut line hits a cluster boundary of the name.
        for (int32_t x = -2; x < width + 3; ++x)
        {
            const Text::Caret caret = layout.HitTest({x, 0});
            REQUIRE(Text::ClusterStart(name, caret.offset) == caret.offset);
            REQUIRE(caret.offset <= name.size());
        }
    }
}

TEST_CASE("text layout: drawing a wrapped layout is drawing its lines", "[text]")
{
    std::mt19937 random(53);
    const Graphics::Font& font = TextTest::Sans();
    for (int round = 0; round < 200; ++round)
    {
        const std::string text =
            TextTest::RandomText(random, TextTest::WrapAlphabet(), random() % 40);
        const int32_t width = 30 + static_cast<int32_t>(random() % 100);
        const Text::Layout layout = Make(text, font, width, true);
        Graphics::Surface expected(200, 200);
        Graphics::Surface actual(200, 200);
        Fill(expected);
        Fill(actual);
        Graphics::Canvas canvas(expected);
        for (size_t line = 0; line < layout.LineCount(); ++line)
        {
            canvas.DrawText(
                font, 5, 4 + static_cast<int32_t>(line) * font.LineHeight(),
                text.substr(layout.LineBegin(line), layout.LineEnd(line) - layout.LineBegin(line))
                    .c_str(),
                0xFFF0E0C0);
        }
        Graphics::Canvas other(actual);
        layout.Draw(other, {5, 4}, 0xFFF0E0C0);
        REQUIRE(actual.Checksum() == expected.Checksum());
    }
}

TEST_CASE("text layout: a clipped canvas skips the lines it cannot show", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    std::string text;
    for (int line = 0; line < 50; ++line)
    {
        text += "line " + std::to_string(line) + "\n";
    }
    const Text::Layout layout = Make(text, font, Text::Unbounded, true);
    Graphics::Surface expected(100, 60);
    Graphics::Surface actual(100, 60);
    Fill(expected);
    Fill(actual);
    {
        Graphics::Canvas canvas(expected);
        canvas.Translate(0, -20 * font.LineHeight());
        for (size_t line = 20; line < 24; ++line)
        {
            canvas.DrawText(font, 2, static_cast<int32_t>(line) * font.LineHeight(),
                            ("line " + std::to_string(line)).c_str(), 0xFFFFFFFF);
        }
    }
    Graphics::Canvas canvas(actual);
    canvas.Translate(0, -20 * font.LineHeight());
    layout.Draw(canvas, {2, 0}, 0xFFFFFFFF);
    CHECK(actual.Checksum() == expected.Checksum());
}

TEST_CASE("text layout: foreign text is drawn by its own policy", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    const int32_t replacement = font.Advance(0xFFFD);
    const int32_t box = font.View().GlyphAt(0).advance;
    Text::Layout layout;
    Text::Layout::Options options;
    options.wrap = true;
    layout.Set(Text::Foreign("a\x1B[2J\n\xE2\x80\xAE"
                             "b"),
               fonts, {}, options);
    // No newline acts and no control is skipped: the text is one line of drawn clusters.
    CHECK(layout.LineCount() == 1);
    CHECK(layout.Extent().width == font.Advance('a') + replacement + font.Advance('[') +
                                       font.Advance('2') + font.Advance('J') + replacement + box +
                                       font.Advance('b'));
    // The same bytes as the program's own text break at the newline and skip the escape.
    options.policy = Text::Policy::Own;
    layout.Set(std::string_view("a\x1B[2J\n\xE2\x80\xAE"
                                "b"),
               fonts, {}, options);
    CHECK(layout.LineCount() == 2);
    // A title of 127 bytes of U+202E is 42 boxes, cut to its rectangle.
    std::string title;
    while (title.size() + 3 <= 127)
    {
        title += "\xE2\x80\xAE";
    }
    Text::Layout cut;
    Text::Layout::Options cutting;
    cutting.width = 100;
    cutting.overflow = Text::Overflow::EllipsisEnd;
    cut.Set(Text::Foreign(title, 127), fonts, {}, cutting);
    CHECK(title.size() == 126);
    CHECK(cut.Extent().width <= 100);
    CHECK(cut.Extent().width > 0);
    Graphics::Surface surface(200, 30);
    Fill(surface);
    Graphics::Canvas canvas(surface);
    cut.Draw(canvas, {10, 5}, 0xFFFFFFFF);
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            if (surface.PixelAt(x, y) != 0x203050)
            {
                REQUIRE(x >= 10);
                REQUIRE(x < 10 + 100);
            }
        }
    }
}

TEST_CASE("text layout: a protected layout shows one bullet a cluster over the real text", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    Text::Layout::Options options;
    options.protect = true;
    options.wrap = true;
    Text::Layout layout;
    const std::string secret = "p\xC3\xA4ss\nword";
    layout.Set(secret, fonts, {}, options);
    CHECK(layout.LineCount() == 1);
    const int32_t bullet = font.Advance(0x2022);
    // p, a-umlaut, s, s, newline, w, o, r, d: nine clusters, one bullet each.
    CHECK(layout.Extent().width == 9 * bullet);
    const Rectangle box = layout.CaretRectangle({3, false});
    CHECK(box.x == 2 * bullet);
    REQUIRE(bullet >= 4);
    CHECK(layout.HitTest({2 * bullet + 1, 0}) == Text::Caret{3, false});
    Graphics::Surface bullets(100, 24);
    Graphics::Surface reference(100, 24);
    Fill(bullets);
    Fill(reference);
    Graphics::Canvas first(bullets);
    layout.Draw(first, {2, 2}, 0xFFFFFFFF);
    Graphics::Canvas second(reference);
    second.DrawText(font, 2, 2,
                    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"
                    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2",
                    0xFFFFFFFF);
    CHECK(bullets.Checksum() == reference.Checksum());
}

TEST_CASE("text layout: decorations are stored and draw nothing yet", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    Text::Layout::Options plain;
    Text::Layout::Options marked;
    marked.decorations[0] = {1, 3, Text::DecorationKind::Preedit};
    marked.decorations[1] = {2, 3, Text::DecorationKind::Segment};
    Text::Layout first;
    Text::Layout second;
    first.Set("abcd", fonts, {}, plain);
    second.Set("abcd", fonts, {}, marked);
    CHECK(second.GetOptions().decorations[0].kind == Text::DecorationKind::Preedit);
    CHECK(second.GetOptions().decorations[1].end == 3);
    Graphics::Surface a(60, 24);
    Graphics::Surface b(60, 24);
    Fill(a);
    Fill(b);
    Graphics::Canvas canvas_a(a);
    Graphics::Canvas canvas_b(b);
    first.Draw(canvas_a, {2, 2}, 0xFFFFFFFF);
    second.Draw(canvas_b, {2, 2}, 0xFFFFFFFF);
    CHECK(a.Checksum() == b.Checksum());
}

TEST_CASE("text layout: empty and invalid fonts give an empty layout", "[text]")
{
    Text::Layout layout;
    layout.Set("abc", Text::FontSet(), {}, {});
    CHECK(layout.LineCount() == 1);
    CHECK(layout.Extent() == Text::Size{0, 0});
    CHECK(layout.HitTest({10, 10}).offset == 3);
    Graphics::Surface surface(10, 10);
    Graphics::Canvas canvas(surface);
    layout.Draw(canvas, {0, 0}, 0xFFFFFFFF);
}

namespace
{

struct Probe : Text::Layout
{
    using Text::Layout::Hidden;
    using Text::Layout::LineClusters;
};

Probe MakeProbe(std::string_view text, const Graphics::Font& font, int32_t width, bool wrap,
                Text::Overflow overflow = Text::Overflow::Clip)
{
    Text::Layout::Options options;
    options.width = width;
    options.wrap = wrap;
    options.overflow = overflow;
    Probe layout;
    layout.Set(text, Text::FontSet(font.View()), Text::Style{}, options);
    return layout;
}

int64_t ShapedWidth(const Text::FontSet& fonts, std::string_view text)
{
    std::vector<Text::Cluster> clusters(text.size() + 1);
    clusters.resize(Text::Shape(text, 0, fonts, {}, clusters.data(), clusters.size()));
    return Text::TotalAdvance(clusters.data(), clusters.size());
}

int64_t Advances(const Probe& lines, size_t line)
{
    size_t count = 0;
    const Text::Cluster* clusters = lines.LineClusters(line, &count);
    return Text::TotalAdvance(clusters, count);
}

} // namespace

TEST_CASE("text layout: wrapping with kerning is the naive rule, and a line is what Shape gives it",
          "[text]")
{
    std::mt19937 random(53);
    int strings = 0;
    for (const Graphics::Font* font : {&TextTest::Kerned(), &TextTest::KernedPositive()})
    {
        const Text::FontSet fonts(font->View());
        for (int round = 0; round < 5000; ++round, ++strings)
        {
            const std::string text =
                TextTest::RandomText(random, TextTest::KernAlphabet(), random() % 30);
            const int32_t width = static_cast<int32_t>(random() % 90);
            const Probe layout = MakeProbe(text, *font, width, true);
            INFO("text " << text << " width " << width);
            REQUIRE(Starts(layout) == TextTest::NaiveKernedLineStarts(*font, text, width));
            int64_t travel = 0;
            for (size_t line = 0; line < layout.LineCount(); ++line)
            {
                const std::string_view piece = std::string_view(text).substr(
                    layout.LineBegin(line), layout.LineEnd(line) - layout.LineBegin(line));
                size_t count = 0;
                const Text::Cluster* clusters = layout.LineClusters(line, &count);
                std::vector<Text::Cluster> expected(piece.size() + 1);
                expected.resize(Text::Shape(piece, 0, fonts, {}, expected.data(), expected.size()));
                INFO("line " << line << " [" << layout.LineBegin(line) << ","
                             << layout.LineStop(line) << ")");
                REQUIRE(count == expected.size());
                for (size_t index = 0; index < count; ++index)
                {
                    REQUIRE(clusters[index].advance == expected[index].advance);
                    REQUIRE(clusters[index].glyph == expected[index].glyph);
                }
                if (count > 0)
                {
                    CHECK(Text::KerningOf(fonts, clusters[count - 1]) == 0);
                }
                REQUIRE(layout.LineWidth(line, true) == Advances(layout, line));
                travel += Advances(layout, line);
            }
            REQUIRE(layout.Extent().width <= std::max<int64_t>(width, travel));
        }
    }
    CHECK(strings == 10000);
}

TEST_CASE("text layout: a line's last cluster is measured and drawn without its kerning", "[text]")
{
    const Graphics::Font& font = TextTest::Kerned();
    const Text::FontSet fonts(font.View());
    const int32_t a = font.Advance('A');
    const int32_t v = font.Advance('V');
    // A V kerns by -2, so both fit in a + v - 2, and at a + v - 3 the V wraps and the A then
    // ends its line at full width.
    const std::string_view text = "AV";
    Text::Layout fits = Make(text, font, a + v - 2, true);
    CHECK(fits.LineCount() == 1);
    CHECK(fits.LineWidth(0, true) == a + v - 2);
    Text::Layout wraps = Make(text, font, a + v - 3, true);
    REQUIRE(wraps.LineCount() == 2);
    CHECK(wraps.LineWidth(0, true) == a);
    CHECK(wraps.LineWidth(1, true) == v);
    // Without wrapping the text is one line, the last cluster of which has no kerning to give.
    Text::Layout one = Make("AVA", font, Text::Unbounded, false);
    CHECK(one.LineWidth(0, true) == 2 * a + v - 2);
    // A space ends a line with the cluster before it kerned towards nothing.
    Text::Layout spaced = Make("A V", font, 0, true);
    CHECK(spaced.LineWidth(0, true) == a + font.Advance(' '));
}

TEST_CASE("text layout: an ellipsis leaves no kerning on the cluster before it", "[text]")
{
    std::mt19937 random(61);
    for (const Graphics::Font* font : {&TextTest::Kerned(), &TextTest::KernedPositive()})
    {
        const Text::FontSet fonts(font->View());
        const std::string ellipsis = font->HasGlyph(0x2026) ? "\xE2\x80\xA6" : "...";
        const int64_t dots = ShapedWidth(fonts, ellipsis);
        for (const Text::Overflow overflow :
             {Text::Overflow::EllipsisEnd, Text::Overflow::EllipsisMiddle})
        {
            for (int round = 0; round < 3000; ++round)
            {
                const std::string text =
                    TextTest::RandomText(random, TextTest::KernAlphabet(), random() % 24);
                const int32_t width = static_cast<int32_t>(random() % 100);
                const Probe layout = MakeProbe(text, *font, width, false, overflow);
                uint32_t begin = 0;
                uint32_t end = 0;
                layout.Hidden(&begin, &end);
                size_t count = 0;
                const Text::Cluster* clusters = layout.LineClusters(0, &count);
                int64_t total = 0;
                for (size_t index = 0; index < count; ++index)
                {
                    total += clusters[index].advance;
                }
                INFO("text " << text << " width " << width << " hidden " << begin << " " << end);
                if (begin == 0 && end == 0)
                {
                    REQUIRE(total == ShapedWidth(fonts, text));
                    continue;
                }
                const std::string_view whole = text;
                const int64_t prefix = ShapedWidth(fonts, whole.substr(0, begin));
                const int64_t suffix = ShapedWidth(fonts, whole.substr(end));
                if (count == 0)
                {
                    CHECK(begin == 0);
                    CHECK(end == text.size());
                    continue;
                }
                REQUIRE(total == prefix + dots + suffix);
                REQUIRE(total <= width);
                if (begin < end)
                {
                    size_t used = 0;
                    Text::DecodeNext(text.data() + begin, text.size() - begin, &used);
                    REQUIRE(ShapedWidth(fonts, whole.substr(0, begin + used)) + dots + suffix >
                            width);
                }
                // The dots are shaped alone, and the cluster before them has no kerning.
                size_t prefix_count = 0;
                for (size_t index = 0;
                     index < count && !(clusters[index].flags & Text::ClusterFlag::Synthetic);
                     ++index)
                {
                    ++prefix_count;
                }
                if (prefix_count > 0)
                {
                    REQUIRE(Text::KerningOf(fonts, clusters[prefix_count - 1]) == 0);
                }
            }
        }
    }
}
