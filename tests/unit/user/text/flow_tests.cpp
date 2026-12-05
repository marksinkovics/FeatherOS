#include <catch2/catch_test_macros.hpp>

#include "text_support.h"
#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/surface.h"
#include "user/text/flow.h"
#include "user/text/layout.h"
#include "user/text/segment.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace Text = FeatherOS::Text;
using Graphics::Rectangle;

namespace
{

constexpr int32_t Widths[] = {0, 9, 24, 60, 100, 220, Text::Unbounded};

struct LayoutProbe : Text::Layout
{
    using Text::Layout::LineClusters;
};

struct FlowProbe : Text::Flow
{
    using Text::Flow::LineClusters;
};

struct Edit
{
    size_t begin;
    size_t removed;
    std::string insert;
};

Edit RandomEdit(std::mt19937& random, const std::string& text)
{
    Edit edit;
    edit.begin = random() % (text.size() + 1);
    edit.begin = Text::ClusterStart(text, edit.begin);
    const size_t after = std::min(text.size(), edit.begin + random() % 6);
    edit.removed = Text::ClusterStart(text, after) - edit.begin;
    static const std::vector<std::string> pieces = {"a",   " ",        "\n",    "wide", "  ",
                                                    "m m", "\xC3\xA9", "x\n\n", ""};
    edit.insert = pieces[random() % pieces.size()];
    return edit;
}

} // namespace

TEST_CASE("text flow: the line index of a text is the naive one at every width", "[text]")
{
    std::mt19937 random(2);
    for (const Graphics::Font* font : {&TextTest::Sans(), &TextTest::Mono()})
    {
        const Text::FontSet fonts(font->View());
        for (const int32_t width : Widths)
        {
            for (int round = 0; round < 100; ++round)
            {
                const std::string text =
                    TextTest::RandomText(random, TextTest::WrapAlphabet(), random() % 90);
                Text::Flow flow;
                flow.SetText(text, fonts, {}, width);
                REQUIRE(flow.LineStarts() == TextTest::NaiveLineStarts(*font, text, width));
                Text::Layout::Options options;
                options.width = width;
                options.wrap = true;
                Text::Layout layout;
                layout.Set(text, fonts, {}, options);
                REQUIRE(layout.LineCount() == flow.LineCount());
                for (size_t line = 0; line < flow.LineCount(); ++line)
                {
                    REQUIRE(layout.LineBegin(line) == flow.LineBegin(line));
                    REQUIRE(layout.LineStop(line) == flow.LineStop(line));
                    REQUIRE(layout.LineEnd(line) == flow.LineEnd(line));
                    REQUIRE(layout.LineWidth(line, true) == flow.LineWidth(line, true));
                    REQUIRE(layout.LineWidth(line, false) == flow.LineWidth(line, false));
                }
            }
        }
    }
}

TEST_CASE("text flow: a patched flow equals one built from the same text", "[text]")
{
    std::mt19937 random(71);
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    int64_t edits = 0;
    while (edits < 100000)
    {
        const int32_t width = Widths[random() % 7];
        std::string text = TextTest::RandomText(random, TextTest::WrapAlphabet(), random() % 60);
        Text::Flow flow;
        flow.SetText(text, fonts, {}, width);
        for (int round = 0; round < 25; ++round, ++edits)
        {
            const Edit edit = RandomEdit(random, text);
            text.replace(edit.begin, edit.removed, edit.insert);
            const size_t old_count = flow.LineCount();
            size_t first = 0;
            size_t last = 0;
            const bool changed =
                flow.Apply(text, {edit.begin, edit.removed, edit.insert.size()}, &first, &last);
            Text::Flow fresh;
            fresh.SetText(text, fonts, {}, width);
            INFO("edit " << edits << " at width " << width);
            REQUIRE(flow.LineStarts() == fresh.LineStarts());
            REQUIRE(changed == (flow.LineCount() != old_count));
            REQUIRE(first <= last);
            REQUIRE(last < flow.LineCount());
            REQUIRE(flow.LineStarts() == TextTest::NaiveLineStarts(font, text, width));
        }
    }
}

TEST_CASE("text flow: an edit costs the lines it changes, counted in clusters examined", "[text]")
{
    std::mt19937 random(11);
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    std::string text;
    for (int line = 0; line < 3000; ++line)
    {
        text += (line == 0 ? "" : "\n") +
                TextTest::RandomText(random, TextTest::WrapAlphabet(), 20 + random() % 60);
    }
    Text::Flow flow;
    flow.SetText(text, fonts, {}, 200);
    const uint64_t built = flow.Work();
    CHECK(built >= text.size() * 8 / 10);
    CHECK(flow.LineCount() > 3000);
    uint64_t worst = 0;
    for (int round = 0; round < 400; ++round)
    {
        const Edit edit = RandomEdit(random, text);
        text.replace(edit.begin, edit.removed, edit.insert);
        const uint64_t before = flow.Work();
        flow.Apply(text, {edit.begin, edit.removed, edit.insert.size()});
        worst = std::max(worst, flow.Work() - before);
    }
    INFO("worst edit examined " << worst << " clusters of " << text.size());
    CHECK(worst <= 800);
    Text::Flow fresh;
    fresh.SetText(text, fonts, {}, 200);
    CHECK(flow.LineStarts() == fresh.LineStarts());
}

TEST_CASE("text flow answers what a layout of the same text answers", "[text]")
{
    std::mt19937 random(97);
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    for (int round = 0; round < 400; ++round)
    {
        const std::string text =
            TextTest::RandomText(random, TextTest::WrapAlphabet(), random() % 80);
        const int32_t width = Widths[random() % 7];
        Text::Flow flow;
        flow.SetText(text, fonts, {}, width);
        Text::Layout::Options options;
        options.width = width;
        options.wrap = true;
        Text::Layout layout;
        layout.Set(text, fonts, {}, options);
        for (int probe = 0; probe < 20; ++probe)
        {
            const Text::Point point{static_cast<int32_t>(random() % 240) - 20,
                                    static_cast<int32_t>(random() % 200) - 10};
            REQUIRE(flow.HitTest(point) == layout.HitTest(point));
            const Text::Caret caret = layout.HitTest(point);
            const Rectangle a = flow.CaretRectangle(caret);
            const Rectangle b = layout.CaretRectangle(caret);
            REQUIRE((a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height));
            int32_t goal_a = -1;
            int32_t goal_b = -1;
            for (const Text::Motion motion :
                 {Text::Motion::Left, Text::Motion::Right, Text::Motion::WordLeft,
                  Text::Motion::WordRight, Text::Motion::LineStart, Text::Motion::LineEnd,
                  Text::Motion::Up, Text::Motion::Down})
            {
                REQUIRE(flow.Move(caret, motion, &goal_a) == layout.Move(caret, motion, &goal_b));
                REQUIRE(goal_a == goal_b);
            }
            const size_t from = random() % (text.size() + 1);
            const size_t to = random() % (text.size() + 1);
            Rectangle one[16];
            Rectangle two[16];
            const size_t count = flow.SelectionRectangles(from, to, one, 16);
            REQUIRE(count == layout.SelectionRectangles(from, to, two, 16));
            for (size_t index = 0; index < count; ++index)
            {
                REQUIRE((one[index].x == two[index].x && one[index].y == two[index].y &&
                         one[index].width == two[index].width));
            }
        }
        Graphics::Surface first(260, 220);
        Graphics::Surface second(260, 220);
        first.Fill(0);
        second.Fill(0);
        Graphics::Canvas canvas_a(first);
        Graphics::Canvas canvas_b(second);
        flow.Draw(canvas_a, {3, 3}, 0xFFFFFFFF);
        layout.Draw(canvas_b, {3, 3}, 0xFFFFFFFF);
        REQUIRE(first.Checksum() == second.Checksum());
    }
}

TEST_CASE("text flow: lines are found by offset and one line is shaped for a query", "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    const std::string text = "alpha beta gamma\ndelta\n";
    Text::Flow flow;
    flow.SetText(text, fonts, {}, font.MeasureText("alpha beta"));
    REQUIRE(flow.LineCount() == 4);
    CHECK(flow.LineHolding(0) == 0);
    CHECK(flow.LineHolding(11) == 1);
    CHECK(flow.LineHolding(17) == 2);
    CHECK(flow.LineHolding(text.size()) == 3);
    CHECK(flow.LineOf({11, true}) == 0);
    CHECK(flow.LineOf({17, true}) == 2);
    CHECK(flow.LineEndsHard(1));
    CHECK(flow.LineEnd(3) == text.size());
    const uint64_t work = flow.Work();
    flow.HitTest({3, 1});
    flow.CaretRectangle({2, false});
    CHECK(flow.Work() == work);
    CHECK(flow.Width() == font.MeasureText("alpha beta"));
    flow.SetWidth(Text::Unbounded);
    CHECK(flow.LineStarts() == std::vector<size_t>{0, 17, 23});
}

TEST_CASE("text flow: an empty flow is one empty line", "[text]")
{
    Text::Flow flow;
    CHECK(flow.LineCount() == 1);
    CHECK(flow.LineStop(0) == 0);
    CHECK(flow.HitTest({4, 4}).offset == 0);
}

TEST_CASE("text flow: with kerning a patched flow equals a rebuilt one and the naive rule",
          "[text]")
{
    std::mt19937 random(73);
    int64_t edits = 0;
    for (const Graphics::Font* font : {&TextTest::Kerned(), &TextTest::KernedPositive()})
    {
        const Text::FontSet fonts(font->View());
        int64_t done = 0;
        while (done < 50000)
        {
            const int32_t width = Widths[random() % 7];
            std::string text =
                TextTest::RandomText(random, TextTest::KernAlphabet(), random() % 60);
            Text::Flow flow;
            flow.SetText(text, fonts, {}, width);
            for (int round = 0; round < 25; ++round, ++done, ++edits)
            {
                Edit edit = RandomEdit(random, text);
                static const std::vector<std::string> pieces = {"A", "V",  "AV", "TA",
                                                                " ", "\n", "a",  "AVA"};
                edit.insert = pieces[random() % pieces.size()];
                text.replace(edit.begin, edit.removed, edit.insert);
                flow.Apply(text, {edit.begin, edit.removed, edit.insert.size()});
                Text::Flow fresh;
                fresh.SetText(text, fonts, {}, width);
                INFO("edit " << edits << " at width " << width);
                REQUIRE(flow.LineStarts() == fresh.LineStarts());
                REQUIRE(flow.LineStarts() == TextTest::NaiveKernedLineStarts(*font, text, width));
            }
        }
    }
    CHECK(edits >= 100000);
}

TEST_CASE("text flow: with kerning a flow and a layout answer the same", "[text]")
{
    std::mt19937 random(79);
    const Graphics::Font& font = TextTest::Kerned();
    const Text::FontSet fonts(font.View());
    for (int round = 0; round < 3000; ++round)
    {
        const std::string text =
            TextTest::RandomText(random, TextTest::KernAlphabet(), random() % 50);
        const int32_t width = Widths[random() % 7];
        FlowProbe flow;
        flow.SetText(text, fonts, {}, width);
        Text::Layout::Options options;
        options.width = width;
        options.wrap = true;
        LayoutProbe layout;
        layout.Set(text, fonts, {}, options);
        INFO("text " << text << " width " << width);
        REQUIRE(layout.LineCount() == flow.LineCount());
        for (size_t line = 0; line < flow.LineCount(); ++line)
        {
            REQUIRE(layout.LineWidth(line, true) == flow.LineWidth(line, true));
            REQUIRE(layout.LineWidth(line, false) == flow.LineWidth(line, false));
            size_t flow_count = 0;
            size_t layout_count = 0;
            const Text::Cluster* from_flow = flow.LineClusters(line, &flow_count);
            const Text::Cluster* from_layout = layout.LineClusters(line, &layout_count);
            REQUIRE(flow_count == layout_count);
            for (size_t index = 0; index < flow_count; ++index)
            {
                REQUIRE(from_flow[index].advance == from_layout[index].advance);
            }
        }
    }
}
