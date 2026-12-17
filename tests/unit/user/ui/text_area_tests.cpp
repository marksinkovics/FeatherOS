#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/surface.h"
#include "user/text/utf8.h"
#include "user/ui/clipboard.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/text_area.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/fonts.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyX = 45;
constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;
constexpr uint16_t KeyDelete = 111;
constexpr uint16_t KeyF5 = 63;
constexpr uint8_t Shift = UI::Mask(UI::Modifier::Shift);
constexpr uint8_t Control = UI::Mask(UI::Modifier::Control);
constexpr uint8_t Alt = UI::Mask(UI::Modifier::Alt);
constexpr uint8_t Super = UI::Mask(UI::Modifier::Super);

constexpr int32_t Origin = 20;
constexpr int32_t InsetX = 9;
constexpr int32_t InsetY = 4;
constexpr int32_t LineHeight = 16;

uint32_t Rgb(Graphics::Color color)
{
    return color & Graphics::ColorMask;
}

const Graphics::Font& FontFor(UI::TypeRole role)
{
    return UI::FontOf(role);
}

int32_t WidthOfText(const std::string& text, UI::TypeRole role = UI::TypeRole::Body)
{
    return FontFor(role).MeasureText(text.c_str());
}

// Wrapping done the other way round from the widget: for each line, the longest prefix whose width
// without its trailing spaces fits (at least one character), cut after its last space if the
// paragraph goes on.
std::vector<size_t> NaiveLines(const std::string& text, UI::TypeRole role, int64_t width)
{
    const Graphics::Font& font = FontFor(role);
    std::vector<size_t> starts{0};
    size_t paragraph = 0;
    for (;;)
    {
        size_t end = text.find('\n', paragraph);
        const bool newline = end != std::string::npos;
        if (!newline)
        {
            end = text.size();
        }
        std::vector<size_t> offsets;
        std::vector<int32_t> advances;
        std::vector<bool> spaces;
        for (size_t at = paragraph; at < end;)
        {
            size_t used = 0;
            const char32_t code_point =
                FeatherOS::Text::DecodeNext(text.data() + at, text.size() - at, &used);
            offsets.push_back(at);
            advances.push_back(font.Advance(code_point));
            spaces.push_back(code_point == U' ');
            at += used;
        }
        offsets.push_back(end);
        const size_t count = advances.size();
        size_t first = 0;
        while (first < count)
        {
            int64_t pen = 0;
            int64_t trimmed = 0;
            size_t last = first;
            while (last < count)
            {
                const int64_t next_pen = pen + advances[last];
                const int64_t next_trimmed = spaces[last] ? trimmed : next_pen;
                if (!spaces[last] && next_trimmed > width && last > first)
                {
                    break;
                }
                pen = next_pen;
                trimmed = next_trimmed;
                ++last;
            }
            if (last == count)
            {
                break;
            }
            size_t cut = last;
            for (size_t index = last; index > first; --index)
            {
                if (spaces[index - 1])
                {
                    cut = index;
                    break;
                }
            }
            starts.push_back(offsets[cut]);
            first = cut;
        }
        if (!newline)
        {
            break;
        }
        paragraph = end + 1;
        starts.push_back(paragraph);
    }
    return starts;
}

// A window with one text area, alone in a column at (20, 20) or inside a scroll view of its own.
class Rig
{
public:
    // `wrap` is the text column's width; `scroll_height` > 0 puts the area in a scroll view of that
    // height (and `wrap` plus the padding wide, before any bar).
    explicit Rig(int32_t wrap = 200, int32_t scroll_height = 0,
                 UI::ThemeId id = UI::ThemeId::Dusk, int32_t window_height = 0,
                 bool fill_width = false)
        : host({wrap + 2 * InsetX + 2 * Origin,
                window_height != 0 ? window_height
                                   : (scroll_height != 0 ? scroll_height + 2 * Origin : 300)}),
          window(host), driver(host, window), theme(UI::BaseTheme(id))
    {
        UITest::UseSystemFonts();
        UI::Clipboard::Clear();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Origin, Origin, Origin, Origin});
        column->SetSpacing(10);
        box = column.get();
        auto made = std::make_unique<UI::TextArea>(window);
        area = made.get();
        if (scroll_height != 0)
        {
            auto scroll = std::make_unique<UI::ScrollView>();
            scroll->SetScrollAxes(false, true);
            scroll->SetPreferredSize({wrap + 2 * InsetX, scroll_height});
            UI::LayoutParams params;
            params.align = fill_width ? UI::Align::Fill : UI::Align::Start;
            scroll->SetLayout(params);
            scroll->SetContent(std::move(made));
            view = scroll.get();
            column->Add(std::move(scroll));
        }
        else
        {
            column->Add(std::move(made));
        }
        window.GetRoot().SetContent(std::move(column));
        driver.Settle();
    }

    void Fill(const std::string& text)
    {
        REQUIRE(area->SetText(text));
        driver.Settle();
    }

    void Focus()
    {
        REQUIRE(window.SetFocus(area, UI::FocusSource::Keyboard));
        driver.Settle();
    }

    // The window position of a point in the area (its coordinates).
    UI::Point At(int32_t x, int32_t y) const
    {
        int32_t left = 0;
        int32_t top = 0;
        for (const UI::Widget* widget = area; widget != nullptr; widget = widget->Parent())
        {
            left += widget->Bounds().x;
            top += widget->Bounds().y;
        }
        return {left + x, top + y};
    }

    // The window position of the middle of the line at the boundary `offset`, on the line the
    // caret is drawn on when `upstream` and the offset starts a line.
    UI::Point BoundaryAt(size_t offset, bool upstream = false) const
    {
        const std::vector<size_t>& starts = area->LineStarts();
        size_t line = area->LineOf(offset);
        if (upstream && line > 0 && offset == starts[line])
        {
            --line;
        }
        return At(InsetX + WidthOfText(area->Text().substr(starts[line], offset - starts[line]),
                                       area->GetTypeRole()),
                  InsetY + static_cast<int32_t>(line) * LineHeight + LineHeight / 2);
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    // I2: what the damage painted equals a repaint of everything.
    void ExpectCleanPaint()
    {
        driver.Settle();
        const std::vector<uint32_t> incremental = driver.Pixels();
        window.GetRoot().InvalidateAll();
        driver.Settle();
        REQUIRE(driver.Pixels() == incremental);
    }

    void ExpectNaiveLayout()
    {
        REQUIRE(area->LineStarts() ==
                NaiveLines(area->Text(), area->GetTypeRole(), area->WrapWidth()));
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::Box* box = nullptr;
    UI::TextArea* area = nullptr;
    UI::ScrollView* view = nullptr;
};

std::string Words(std::mt19937& random, size_t count)
{
    static const char* const pieces[] = {"alpha", "be", "gamma", "d", "epsilon", "zeta", "ii",
                                         "oo", "extraordinarily", "x"};
    std::string text;
    for (size_t index = 0; index < count; ++index)
    {
        if (index != 0)
        {
            text += random() % 9 == 0 ? "\n" : (random() % 7 == 0 ? "   " : " ");
        }
        text += pieces[random() % 10];
    }
    return text;
}

} // namespace

TEST_CASE("ui text area size: a field's padding, as tall as its lines but not under its rows",
          "[ui]")
{
    Rig rig;
    CHECK(rig.area->GetRole() == UI::Role::TextArea);
    // 4 rows by default: 4 * 16 + 2 * 4.
    CHECK(rig.area->Bounds().height == 4 * LineHeight + 2 * InsetY);
    CHECK(rig.area->Bounds().width == 200 + 2 * InsetX);
    CHECK(rig.area->WrapWidth() == 200);
    rig.area->SetRows(1);
    rig.driver.Settle();
    CHECK(rig.area->Bounds().height == LineHeight + 2 * InsetY);
    rig.Fill("one\ntwo\nthree\nfour\nfive\nsix");
    CHECK(rig.area->LineCount() == 6);
    CHECK(rig.area->Bounds().height == 6 * LineHeight + 2 * InsetY);
    // Unbounded, the preferred width.
    CHECK(rig.area->Measure(UI::Unbounded).width == UI::TextArea::DefaultWidth);
    rig.area->SetPreferredWidth(300);
    CHECK(rig.area->Measure(UI::Unbounded).width == 300);
    CHECK(rig.area->Measure(100).width == 100);
}

TEST_CASE("ui text area wraps after a space, lets spaces hang and breaks long words", "[ui]")
{
    Rig rig(100);
    const std::string first = "alpha beta ";
    // "alpha beta" fits in 100 px (the space after it hangs), "gamma" does not follow it.
    REQUIRE(WidthOfText("alpha beta") <= 100);
    REQUIRE(WidthOfText("alpha beta gamma") > 100);
    rig.Fill("alpha beta gamma delta");
    const std::vector<size_t> starts = rig.area->LineStarts();
    REQUIRE(starts.size() >= 2);
    CHECK(starts[0] == 0);
    CHECK(starts[1] == first.size());
    rig.ExpectNaiveLayout();

    // Spaces past the edge do not wrap.
    rig.Fill("ab                                          cd");
    CHECK(rig.area->LineStarts().size() <= 2);
    rig.ExpectNaiveLayout();

    // A word wider than the line breaks between characters, each line within the width.
    rig.Fill("abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz");
    const std::vector<size_t> pieces = rig.area->LineStarts();
    REQUIRE(pieces.size() > 2);
    for (size_t line = 0; line < pieces.size(); ++line)
    {
        const size_t end = line + 1 < pieces.size() ? pieces[line + 1] : rig.area->Text().size();
        CHECK(WidthOfText(rig.area->Text().substr(pieces[line], end - pieces[line])) <= 100);
    }
    rig.ExpectNaiveLayout();

    // A hard newline ends a line, and a text ending in one has an empty last line.
    rig.Fill("a\n\nb\n");
    CHECK(rig.area->LineStarts() == std::vector<size_t>{0, 2, 3, 5});
    rig.Fill("");
    CHECK(rig.area->LineStarts() == std::vector<size_t>{0});
    rig.Fill("\n");
    CHECK(rig.area->LineStarts() == std::vector<size_t>{0, 1});
}

TEST_CASE("ui text area with no room puts one character on a line", "[ui]")
{
    Rig rig(0);
    CHECK(rig.area->WrapWidth() == 0);
    rig.Fill("ab cd\nef");
    CHECK(rig.area->LineStarts() == std::vector<size_t>{0, 1, 3, 4, 6, 7});
    rig.ExpectNaiveLayout();
    rig.Fill("h\xC3\xA9llo \xE2\x9C\x93");
    rig.ExpectNaiveLayout();
}

TEST_CASE("ui text area line index equals a naive relayout, at every width, over random edits",
          "[ui]")
{
    std::mt19937 random(5);
    for (const int32_t wrap : {0, 9, 24, 60, 100, 220})
    {
        Rig rig(wrap);
        rig.Fill(Words(random, 40));
        rig.ExpectNaiveLayout();
        rig.Focus();
        for (int round = 0; round < 150; ++round)
        {
            switch (random() % 9)
            {
            case 0:
            case 1:
                rig.driver.Type(random() % 2 == 0 ? "a" : (random() % 2 == 0 ? " " : "wide"));
                break;
            case 2:
                rig.driver.Tap(UI::KeyEnter);
                break;
            case 3:
                rig.driver.Tap(KeyBackspace);
                break;
            case 4:
                rig.driver.Tap(KeyDelete);
                break;
            case 5:
                rig.area->SetCaret(random() % (rig.area->Text().size() + 1));
                break;
            case 6:
                rig.area->SetCaret(random() % (rig.area->Text().size() + 1), true);
                rig.driver.Tap(KeyBackspace);
                break;
            case 7:
                UI::Clipboard::Set(Words(random, 1 + random() % 12));
                rig.driver.Tap(KeyV, Control);
                break;
            default:
                rig.driver.Tap(KeyBackspace, Control);
                break;
            }
            rig.driver.Settle();
            rig.ExpectNaiveLayout();
        }
    }
}

TEST_CASE("ui text area line index: an edit costs the lines it changes, counted in glyphs measured",
          "[ui]")
{
    std::mt19937 random(11);
    std::string text;
    for (int line = 0; line < 3000; ++line)
    {
        text += (line == 0 ? "" : "\n") + Words(random, 6);
    }
    // Words() adds newlines of its own; the text is some 3300 lines of a dozen words at most.
    Rig rig(200, 100);
    rig.Fill(text);
    rig.Focus();
    const uint64_t built = rig.area->LayoutWork();
    CHECK(built >= text.size() * 8 / 10);
    CHECK(rig.area->LineCount() > 3000);
    rig.ExpectNaiveLayout();
    uint64_t worst = 0;
    for (int round = 0; round < 400; ++round)
    {
        rig.area->SetCaret(random() % (rig.area->Text().size() + 1));
        const uint64_t before = rig.area->LayoutWork();
        switch (random() % 4)
        {
        case 0:
            rig.driver.Type("a");
            break;
        case 1:
            rig.driver.Tap(UI::KeyEnter);
            break;
        case 2:
            rig.driver.Tap(KeyBackspace);
            break;
        default:
            rig.driver.Tap(KeyDelete);
            break;
        }
        rig.driver.Settle();
        worst = std::max(worst, rig.area->LayoutWork() - before);
        if (round % 40 == 0)
        {
            rig.ExpectNaiveLayout();
        }
    }
    INFO("worst edit measured " << worst << " glyphs of " << rig.area->Text().size());
    CHECK(worst <= 400);
    // A new text is a new index: everything measured again, once.
    const uint64_t before = rig.area->LayoutWork();
    rig.Fill(text);
    CHECK(rig.area->LayoutWork() - before >= text.size() * 8 / 10);
    CHECK(rig.area->LayoutWork() - before <= text.size() * 3);
    rig.ExpectNaiveLayout();
}

TEST_CASE("ui text area holds 256 KiB, wraps it and refuses what does not fit, whole", "[ui]")
{
    constexpr size_t Limit = UI::TextBuffer::AreaLimit;
    std::mt19937 random(2);
    std::string text;
    while (text.size() < Limit)
    {
        text += Words(random, 5);
        text += "\n";
    }
    text.resize(Limit);
    // The cut may split a multi-byte sequence only if the text had one; it is ASCII.
    Rig rig(200, 100);
    rig.Fill(text);
    rig.Focus();
    CHECK(rig.area->Text().size() == Limit);
    CHECK(rig.area->LayoutWork() <= Limit * 3);
    rig.ExpectNaiveLayout();
    // One byte more is refused, nothing changes.
    CHECK_FALSE(rig.area->SetText(text + "x"));
    CHECK(rig.area->Text().size() == Limit);
    // Typing, Enter and a paste at the limit are refused whole.
    rig.area->SetCaret(100);
    rig.driver.Type("q");
    rig.driver.Tap(UI::KeyEnter);
    UI::Clipboard::Set("pasted");
    rig.driver.Tap(KeyV, Control);
    CHECK(rig.area->Text() == text);
    // Room for two bytes: a paste of two fits, one of three does not.
    rig.area->SetCaret(100);
    rig.area->SetCaret(103, true);
    rig.driver.Tap(KeyBackspace);
    REQUIRE(rig.area->Text().size() == Limit - 3);
    UI::Clipboard::Set("abcd");
    rig.driver.Tap(KeyV, Control);
    CHECK(rig.area->Text().size() == Limit - 3);
    UI::Clipboard::Set("abc");
    rig.driver.Tap(KeyV, Control);
    CHECK(rig.area->Text().size() == Limit);
    rig.ExpectNaiveLayout();
    // Edits in the big text keep costing a few lines.
    uint64_t worst = 0;
    for (int round = 0; round < 60; ++round)
    {
        rig.area->SetCaret(random() % (rig.area->Text().size() + 1));
        rig.driver.Tap(KeyBackspace);
        const uint64_t before = rig.area->LayoutWork();
        rig.driver.Type("b");
        rig.driver.Settle();
        worst = std::max(worst, rig.area->LayoutWork() - before);
    }
    CHECK(worst <= 400);
    rig.ExpectNaiveLayout();
}

TEST_CASE("ui text area holds 256 KiB of one paragraph", "[ui]")
{
    constexpr size_t Limit = UI::TextBuffer::AreaLimit;
    std::mt19937 random(8);
    std::string text;
    while (text.size() < Limit)
    {
        std::string piece = Words(random, 20);
        std::replace(piece.begin(), piece.end(), '\n', ' ');
        text += piece + " ";
    }
    text.resize(Limit);
    Rig rig(200, 100);
    rig.Fill(text);
    rig.Focus();
    CHECK(rig.area->LayoutWork() <= Limit * 3);
    rig.ExpectNaiveLayout();
    const size_t lines = rig.area->LineCount();
    CHECK(lines > 5000);
    // An edit never costs more than a new index, and the index stays right.
    for (const size_t offset : {size_t{0}, Limit / 2, Limit - 10})
    {
        rig.area->SetCaret(offset);
        rig.driver.Tap(KeyBackspace);
        const uint64_t before = rig.area->LayoutWork();
        rig.driver.Type("z");
        rig.driver.Settle();
        CHECK(rig.area->LayoutWork() - before <= Limit);
        rig.ExpectNaiveLayout();
    }
    rig.Fill(text);
    rig.area->SetCaret(Limit);
    rig.driver.Settle();
    CHECK(rig.area->CaretRectangle().y == InsetY + static_cast<int32_t>(rig.area->LineCount() - 1) * LineHeight);
}

namespace
{

// The boundary x positions of a line, relative to the text column.
std::vector<int32_t> BoundaryXs(const UI::TextArea& area, size_t line)
{
    const std::vector<size_t>& starts = area.LineStarts();
    size_t end = line + 1 < starts.size() ? starts[line + 1] : area.Text().size();
    if (end > starts[line] && area.Text()[end - 1] == '\n')
    {
        --end;
    }
    std::vector<int32_t> xs;
    for (size_t offset = starts[line]; offset <= end; ++offset)
    {
        if (offset < area.Text().size() &&
            (static_cast<uint8_t>(area.Text()[offset]) & 0xC0) == 0x80)
        {
            continue;
        }
        xs.push_back(WidthOfText(area.Text().substr(starts[line], offset - starts[line]),
                                 area.GetTypeRole()));
    }
    return xs;
}

int32_t CaretColumn(const UI::TextArea& area)
{
    return area.CaretRectangle().x - InsetX;
}

} // namespace

TEST_CASE("ui text area Up and Down keep the column through short lines", "[ui]")
{
    Rig rig(150);
    rig.Fill("abcdefghij\nab\nabcdefghij");
    rig.Focus();
    rig.area->SetCaret(8);
    const int32_t column = CaretColumn(*rig.area);
    REQUIRE(column > 0);
    rig.driver.Tap(KeyDown);
    CHECK(rig.area->Buffer().Caret() == 13);
    rig.driver.Tap(KeyDown);
    CHECK(rig.area->Buffer().Caret() == 14 + 8);
    CHECK(CaretColumn(*rig.area) == column);
    rig.driver.Tap(KeyUp);
    CHECK(rig.area->Buffer().Caret() == 13);
    rig.driver.Tap(KeyUp);
    CHECK(rig.area->Buffer().Caret() == 8);
    // Any other move forgets the column: from the short line, Down lands where Left put it.
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyDown);
    CHECK(rig.area->Buffer().Caret() == 14 + 1);
    // The first line's Up goes to the start, the last line's Down to the end.
    rig.driver.Tap(KeyUp);
    rig.driver.Tap(KeyUp);
    rig.driver.Tap(KeyUp);
    CHECK(rig.area->Buffer().Caret() == 0);
    for (int count = 0; count < 4; ++count)
    {
        rig.driver.Tap(KeyDown);
    }
    CHECK(rig.area->Buffer().Caret() == rig.area->Text().size());
    CHECK(rig.area->Buffer().Anchor() == rig.area->Text().size());
}

TEST_CASE("ui text area Up and Down pick the nearest boundary across wrapped lines", "[ui]")
{
    std::mt19937 random(31);
    Rig rig(90);
    rig.Fill(Words(random, 60));
    rig.Focus();
    const size_t lines = rig.area->LineCount();
    REQUIRE(lines > 8);
    for (int round = 0; round < 120; ++round)
    {
        rig.area->SetCaret(random() % (rig.area->Text().size() + 1));
        const size_t line = rig.area->CaretLine();
        const int32_t column = CaretColumn(*rig.area);
        const bool down = random() % 2 == 0;
        rig.driver.Tap(down ? KeyDown : KeyUp);
        if (down ? line + 1 >= lines : line == 0)
        {
            CHECK(rig.area->Buffer().Caret() == (down ? rig.area->Text().size() : 0));
            continue;
        }
        const size_t target = down ? line + 1 : line - 1;
        CHECK(rig.area->CaretLine() == target);
        int32_t best = INT32_MAX;
        for (const int32_t x : BoundaryXs(*rig.area, target))
        {
            best = std::min(best, std::abs(x - column));
        }
        CHECK(std::abs(CaretColumn(*rig.area) - column) == best);
    }
}

TEST_CASE("ui text area Home and End go to the visual line's ends, Control to the text's", "[ui]")
{
    Rig rig(100);
    rig.Fill("alpha beta gamma delta\nab\ncd");
    rig.Focus();
    const std::vector<size_t> starts = rig.area->LineStarts();
    REQUIRE(starts.size() >= 4);
    rig.area->SetCaret(3);
    // End on a wrapped line stays on it, after its trailing space: the next line's first offset.
    rig.driver.Tap(KeyEnd);
    CHECK(rig.area->Buffer().Caret() == starts[1]);
    CHECK(rig.area->CaretLine() == 0);
    CHECK(rig.area->CaretRectangle().y == InsetY);
    CHECK(rig.area->CaretRectangle().x == InsetX + WidthOfText("alpha beta "));
    // Home goes back to the line's start.
    rig.driver.Tap(KeyHome);
    CHECK(rig.area->Buffer().Caret() == 0);
    // Typing at the end of a wrapped line inserts before the next line's first character, and the
    // caret then shows where it is.
    rig.driver.Tap(KeyEnd);
    rig.driver.Type("X");
    CHECK(rig.area->Text().substr(starts[1], 1) == "X");
    rig.driver.Tap(KeyBackspace);
    // On the next line Home is the start of that line.
    rig.area->SetCaret(starts[1] + 2);
    CHECK(rig.area->CaretLine() == 1);
    rig.driver.Tap(KeyHome);
    CHECK(rig.area->Buffer().Caret() == starts[1]);
    CHECK(rig.area->CaretLine() == 1);
    // End on the line that ends at a newline goes before it.
    rig.area->SetCaret(rig.area->Text().find("ab"));
    rig.driver.Tap(KeyEnd);
    CHECK(rig.area->Buffer().Caret() == rig.area->Text().find("ab") + 2);
    // Control+Home and Control+End, and with Shift they select to there.
    rig.driver.Tap(KeyEnd, Control);
    CHECK(rig.area->Buffer().Caret() == rig.area->Text().size());
    rig.driver.Tap(KeyHome, Control);
    CHECK(rig.area->Buffer().Caret() == 0);
    rig.driver.Tap(KeyEnd, Control | Shift);
    CHECK(rig.area->Buffer().SelectionBegin() == 0);
    CHECK(rig.area->Buffer().SelectionEnd() == rig.area->Text().size());
    rig.driver.Tap(KeyHome, Shift);
    CHECK(rig.area->Buffer().SelectionBegin() == 0);
    CHECK(rig.area->Buffer().SelectionEnd() == starts[rig.area->LineCount() - 1]);
}

TEST_CASE("ui text area selects with Shift across lines and by word", "[ui]")
{
    Rig rig(150);
    rig.Fill("one two\nthree four\nfive");
    rig.Focus();
    rig.area->SetCaret(4);
    rig.driver.Tap(KeyDown, Shift);
    CHECK(rig.area->Buffer().Anchor() == 4);
    CHECK(rig.area->Buffer().Caret() == 8 + 4);
    rig.driver.Tap(KeyDown, Shift);
    CHECK(rig.area->Buffer().Caret() == 19 + 4);
    rig.driver.Tap(KeyUp, Shift);
    rig.driver.Tap(KeyUp, Shift);
    CHECK(rig.area->Buffer().Caret() == 4);
    CHECK_FALSE(rig.area->Buffer().HasSelection());
    rig.driver.Tap(KeyRight, Control | Shift);
    CHECK(rig.area->Buffer().Selected() == "two");
    rig.driver.Tap(KeyLeft);
    CHECK(rig.area->Buffer().Caret() == 4);
    rig.driver.Tap(KeyA, Control);
    CHECK(rig.area->Buffer().Selected() == rig.area->Text());
}

TEST_CASE("ui text area: a click puts the caret on the boundary under it", "[ui]")
{
    Rig rig(100);
    rig.area->SetRows(8);
    rig.Fill("alpha beta gamma delta\nab\ncd");
    rig.Focus();
    const std::vector<size_t> starts = rig.area->LineStarts();
    // Every boundary of every line, clicked on exactly.
    for (size_t line = 0; line < starts.size(); ++line)
    {
        const size_t end = line + 1 < starts.size() ? starts[line + 1] : rig.area->Text().size();
        for (size_t offset = starts[line]; offset < end; ++offset)
        {
            if (rig.area->Text()[offset] == '\n')
            {
                continue;
            }
            const UI::Point point = rig.BoundaryAt(offset);
            rig.driver.Advance(500);
            rig.driver.Click(point.x, point.y);
            CHECK(rig.area->Buffer().Caret() == offset);
        }
    }
    // Past the end of a wrapped line: its end, drawn on that line.
    const UI::Point past = rig.At(InsetX + 98, InsetY + 8);
    rig.driver.Advance(500);
    rig.driver.Click(past.x, past.y);
    CHECK(rig.area->Buffer().Caret() == starts[1]);
    CHECK(rig.area->CaretLine() == 0);
    // Past the end of a hard line: before its newline. Below the text: the last line. Left of
    // the first column: its start.
    const UI::Point hard = rig.At(InsetX + 98, InsetY + 8 + 16 * static_cast<int32_t>(rig.area->LineOf(rig.area->Text().find("ab"))));
    rig.driver.Advance(500);
    rig.driver.Click(hard.x, hard.y);
    CHECK(rig.area->Buffer().Caret() == rig.area->Text().find("ab") + 2);
    const UI::Point below = rig.At(InsetX + 90, rig.area->Bounds().height - 6);
    rig.driver.Advance(500);
    rig.driver.Click(below.x, below.y);
    CHECK(rig.area->Buffer().Caret() == rig.area->Text().size());
    const UI::Point left = rig.At(InsetX - 6, InsetY + 8);
    rig.driver.Advance(500);
    rig.driver.Click(left.x, left.y);
    CHECK(rig.area->Buffer().Caret() == 0);
}

TEST_CASE("ui text area: drag, double click, triple click and Shift+click select", "[ui]")
{
    Rig rig(150);
    rig.Fill("one two\nthree four\nfive");
    rig.Focus();
    const UI::Point start = rig.BoundaryAt(2);
    const UI::Point end = rig.BoundaryAt(8 + 5);
    rig.driver.Press(start.x, start.y);
    rig.driver.Move(end.x, end.y);
    CHECK(rig.area->Buffer().Anchor() == 2);
    CHECK(rig.area->Buffer().Caret() == 13);
    rig.driver.Release(end.x, end.y);
    // Moving after the release changes nothing.
    rig.driver.Move(start.x, start.y);
    CHECK(rig.area->Buffer().Caret() == 13);
    // Double click: the word. Triple: the line, without its newline.
    const UI::Point word = rig.BoundaryAt(9);
    rig.driver.Click(word.x, word.y);
    rig.driver.Click(word.x, word.y);
    CHECK(rig.area->Buffer().Selected() == "three");
    rig.driver.Click(word.x, word.y);
    CHECK(rig.area->Buffer().Selected() == "three four");
    // Shift+click extends from the anchor.
    rig.area->SetCaret(1);
    const UI::Point far = rig.BoundaryAt(20);
    rig.driver.Click(far.x, far.y, Shift);
    CHECK(rig.area->Buffer().Anchor() == 1);
    CHECK(rig.area->Buffer().Caret() == 20);
    // A right click does not move the caret.
    rig.area->SetCaret(0);
    UI::HostEvent event = Driver::Pointer(UI::HostEventKind::PointerButton, far.x, far.y);
    event.button = UI::Button::Right;
    event.pressed = true;
    rig.driver.Send(event);
    CHECK(rig.area->Buffer().Caret() == 0);
}

namespace
{

std::string Lines(int count)
{
    std::string text;
    for (int line = 0; line < count; ++line)
    {
        text += (line == 0 ? "" : "\n") + std::string("line ") + std::to_string(line);
    }
    return text;
}

// Whether the caret's rectangle lies within the scroll view's viewport, in window coordinates.
bool CaretVisible(const Rig& rig)
{
    const Rectangle caret = rig.area->CaretRectangle();
    const UI::Point top = rig.At(caret.x, caret.y);
    const Rectangle bounds = rig.view->Bounds();
    const UI::Size viewport = rig.view->ViewportSize();
    return top.y >= bounds.y + Origin * 0 && top.y + caret.height <= bounds.y + viewport.height &&
           top.x >= bounds.x && top.x <= bounds.x + viewport.width;
}

} // namespace

TEST_CASE("ui text area keeps the caret visible inside a scroll view", "[ui]")
{
    Rig rig(120, 80);
    rig.Fill(Lines(100));
    rig.area->SetCaret(0);
    rig.driver.Settle();
    rig.Focus();
    CHECK(rig.view->OffsetY() == 0);
    CHECK(CaretVisible(rig));
    // Control+End: to the bottom; Control+Home: back.
    rig.driver.Tap(KeyEnd, Control);
    CHECK(rig.view->OffsetY() == rig.view->ContentSize().height - rig.view->ViewportSize().height);
    CHECK(CaretVisible(rig));
    rig.driver.Tap(KeyHome, Control);
    CHECK(rig.view->OffsetY() == 0);
    CHECK(CaretVisible(rig));
    // Down line by line: it scrolls once the caret passes the viewport, never more than needed.
    int32_t last = 0;
    for (int step = 0; step < 30; ++step)
    {
        rig.driver.Tap(KeyDown);
        CHECK(CaretVisible(rig));
        CHECK(rig.view->OffsetY() >= last);
        CHECK(rig.view->OffsetY() - last <= LineHeight);
        last = rig.view->OffsetY();
    }
    CHECK(last > 0);
    // Page Down is the scroll view's: it moves the view, not the caret.
    const size_t caret = rig.area->Buffer().Caret();
    rig.driver.Tap(KeyPageDown);
    CHECK(rig.view->OffsetY() > last);
    CHECK(rig.area->Buffer().Caret() == caret);
    // Typing at the end, a newline at the bottom: the new line shows.
    rig.driver.Tap(KeyEnd, Control);
    for (int count = 0; count < 5; ++count)
    {
        rig.driver.Tap(UI::KeyEnter);
        rig.driver.Settle();
        CHECK(CaretVisible(rig));
        CHECK(rig.view->OffsetY() == rig.view->ContentSize().height - rig.view->ViewportSize().height);
    }
    rig.driver.Type("a long word that wraps over several lines of this narrow area, to the end");
    rig.driver.Settle();
    CHECK(CaretVisible(rig));
    CHECK(rig.area->LineCount() > 105);
}

TEST_CASE("ui text area drag selection scrolls the view while the pointer is held outside it",
          "[ui]")
{
    Rig rig(120, 80);
    rig.Fill(Lines(100));
    rig.area->SetCaret(0);
    rig.driver.Settle();
    const UI::Point start = rig.At(InsetX + 5, InsetY + 8);
    rig.driver.Press(start.x, start.y);
    const size_t anchor = rig.area->Buffer().Anchor();
    // Below the viewport, held still.
    const int32_t below = Origin + 80 + 40;
    rig.driver.Move(start.x, below);
    const size_t first = rig.area->Buffer().Caret();
    rig.driver.Run(500, 50);
    const size_t later = rig.area->Buffer().Caret();
    CHECK(later > first + 20);
    CHECK(rig.view->OffsetY() > 4 * LineHeight);
    CHECK(rig.area->Buffer().Anchor() == anchor);
    CHECK(CaretVisible(rig));
    // The pointer back inside the viewport stops the growth at the line it is over.
    rig.driver.Move(start.x, Origin + 40);
    const size_t held = rig.area->Buffer().Caret();
    rig.driver.Run(500, 50);
    CHECK(rig.area->Buffer().Caret() == held);
    // Released, nothing follows the clock.
    rig.driver.Move(start.x, below);
    rig.driver.Release(start.x, below);
    const size_t released = rig.area->Buffer().Caret();
    const int32_t offset = rig.view->OffsetY();
    rig.driver.Run(500, 50);
    CHECK(rig.area->Buffer().Caret() == released);
    CHECK(rig.view->OffsetY() == offset);
    // Above the viewport it goes up.
    rig.driver.Press(start.x, Origin + 40);
    rig.driver.Move(start.x, Origin - 12);
    const size_t top = rig.area->Buffer().Caret();
    rig.driver.Run(500, 50);
    CHECK(rig.area->Buffer().Caret() < top);
    rig.driver.Release(start.x, Origin - 12);
}

TEST_CASE("ui text area re-wraps on a resize and keeps the caret, in view", "[ui]")
{
    std::mt19937 random(4);
    Rig rig(250, 90, UI::ThemeId::Dusk, 130, true);
    rig.Fill(Words(random, 200));
    rig.Focus();
    rig.area->SetCaret(rig.area->Text().size() / 2);
    rig.driver.Settle();
    const size_t caret = rig.area->Buffer().Caret();
    for (const int32_t width : {200, 120, 400, 90, 300})
    {
        rig.host.Resize({width, 130});
        rig.window.Resized();
        rig.driver.Settle();
        CHECK(rig.area->WrapWidth() == rig.area->Bounds().width - 2 * InsetX);
        rig.ExpectNaiveLayout();
        CHECK(rig.area->Buffer().Caret() == caret);
        CHECK(CaretVisible(rig));
        rig.ExpectCleanPaint();
    }
}

TEST_CASE("ui text area: Enter inserts a newline, Tab leaves the area", "[ui]")
{
    Rig rig(150);
    auto next = std::make_unique<UI::PushButton>("Next");
    UI::PushButton* button = next.get();
    rig.box->Add(std::move(next));
    rig.driver.Settle();
    rig.Focus();
    rig.driver.Type("ab");
    rig.driver.Tap(UI::KeyEnter);
    rig.driver.Type("cd");
    CHECK(rig.area->Text() == "ab\ncd");
    CHECK(rig.area->LineCount() == 2);
    rig.driver.Tap(UI::KeyEnter, Shift);
    CHECK(rig.area->Text() == "ab\ncd\n");
    // Control+Enter is not taken; Tab and Shift+Tab go on to the neighbours.
    rig.driver.Tap(UI::KeyEnter, Control);
    CHECK(rig.area->Text() == "ab\ncd\n");
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == button);
    CHECK(rig.area->Text() == "ab\ncd\n");
    rig.driver.Tap(UI::KeyTab, Shift);
    CHECK(rig.window.Focus() == rig.area);
    // Alt, Super and function keys are not taken either.
    rig.driver.Tap(UI::KeyEnter, Alt);
    rig.driver.Tap(KeyF5);
    CHECK(rig.area->Text() == "ab\ncd\n");
}

TEST_CASE("ui text area shares the clipboard with the field and repairs what it pastes", "[ui]")
{
    Rig rig(150);
    auto second = std::make_unique<UI::TextArea>(rig.window);
    UI::TextArea* other = second.get();
    auto field = std::make_unique<UI::TextField>(rig.window);
    UI::TextField* line = field.get();
    rig.box->Add(std::move(second));
    rig.box->Add(std::move(field));
    rig.Fill("ab\ncd ef");
    rig.Focus();
    rig.area->SetCaret(1);
    rig.area->SetCaret(7, true);
    rig.driver.Tap(KeyC, Control);
    CHECK(UI::Clipboard::Get() == "b\ncd e");
    CHECK(rig.area->Text() == "ab\ncd ef");
    REQUIRE(rig.window.SetFocus(other, UI::FocusSource::Keyboard));
    rig.driver.Tap(KeyV, Control);
    CHECK(other->Text() == "b\ncd e");
    REQUIRE(rig.window.SetFocus(line, UI::FocusSource::Keyboard));
    rig.driver.Tap(KeyV, Control);
    CHECK(line->Text() == "b");
    // Cut takes the selection out and leaves it on the clipboard.
    REQUIRE(rig.window.SetFocus(rig.area, UI::FocusSource::Keyboard));
    rig.driver.Tap(KeyX, Control);
    CHECK(rig.area->Text() == "af");
    CHECK(UI::Clipboard::Get() == "b\ncd e");
    // Invalid UTF-8 becomes U+FFFD, controls go, CRLF is a newline.
    UI::Clipboard::Set(std::string("x\xFF y\x01z\r\nw", 10));
    rig.area->SetCaret(0);
    rig.driver.Tap(KeyV, Control);
    CHECK(rig.area->Text() == "x\xEF\xBF\xBD yz\nwaf");
    CHECK(rig.area->LineCount() == 2);
    rig.ExpectNaiveLayout();
}

TEST_CASE("ui text area read-only: moves and copies, changes nothing", "[ui]")
{
    Rig rig(150);
    rig.Fill("one\ntwo");
    rig.area->SetReadOnly(true);
    rig.Focus();
    rig.area->SetCaret(0);
    rig.driver.Type("x");
    rig.driver.Tap(UI::KeyEnter);
    rig.driver.Tap(KeyDelete);
    rig.driver.Tap(KeyBackspace);
    rig.driver.Tap(KeyDown);
    CHECK(rig.area->Buffer().Caret() == 4);
    rig.driver.Tap(KeyBackspace);
    UI::Clipboard::Set("pasted");
    rig.driver.Tap(KeyV, Control);
    rig.area->SelectAll();
    rig.driver.Tap(KeyX, Control);
    CHECK(rig.area->Text() == "one\ntwo");
    UI::Clipboard::Clear();
    rig.driver.Tap(KeyC, Control);
    CHECK(UI::Clipboard::Get() == "one\ntwo");
    rig.area->SetReadOnly(false);
    rig.area->SetCaret(0);
    rig.driver.Type("x");
    CHECK(rig.area->Text() == "xone\ntwo");
}

TEST_CASE("ui text area disabled: faded, no focus, no click, no key", "[ui]")
{
    Rig rig(150);
    rig.Fill("one\ntwo");
    rig.area->SetCaret(0);
    rig.driver.Settle();
    const std::vector<uint32_t> enabled = rig.driver.Pixels();
    rig.area->SetEnabled(false);
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() != enabled);
    CHECK_FALSE(rig.window.SetFocus(rig.area, UI::FocusSource::Keyboard));
    const UI::Point point = rig.BoundaryAt(2);
    rig.driver.Click(point.x, point.y);
    CHECK(rig.window.Focus() == nullptr);
    CHECK(rig.area->Buffer().Caret() == 0);
    rig.driver.Type("x");
    CHECK(rig.area->Text() == "one\ntwo");
    rig.ExpectCleanPaint();
    rig.area->SetEnabled(true);
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() == enabled);
}

TEST_CASE("ui text area caret blinks every 500 ms, solid with reduced motion", "[ui]")
{
    Rig rig(150);
    rig.Fill("ab");
    CHECK_FALSE(rig.area->Blinking());
    rig.Focus();
    CHECK(rig.area->Blinking());
    CHECK(rig.area->CaretLit());
    const Rectangle caret = rig.area->CaretRectangle();
    const UI::Point inside = rig.At(caret.x, caret.y + 8);
    CHECK(rig.Pixel(inside.x, inside.y) == Rgb(rig.theme.text));
    rig.driver.Advance(500);
    rig.driver.Settle();
    CHECK_FALSE(rig.area->CaretLit());
    CHECK(rig.Pixel(inside.x, inside.y) != Rgb(rig.theme.text));
    rig.driver.Advance(500);
    CHECK(rig.area->CaretLit());
    // A key restarts the cycle and lights the caret.
    rig.driver.Advance(500);
    CHECK_FALSE(rig.area->CaretLit());
    rig.driver.Type("c");
    CHECK(rig.area->CaretLit());
    rig.driver.Advance(400);
    CHECK(rig.area->CaretLit());
    rig.driver.KeyFocus(false);
    CHECK_FALSE(rig.area->Blinking());
    rig.driver.KeyFocus(true);
    rig.window.SetReduceMotion(true);
    rig.window.SetFocus(nullptr);
    rig.Focus();
    CHECK_FALSE(rig.area->Blinking());
    rig.driver.Advance(2000);
    rig.driver.Settle();
    const Rectangle solid = rig.area->CaretRectangle();
    const UI::Point point = rig.At(solid.x, solid.y + 8);
    CHECK(rig.Pixel(point.x, point.y) == Rgb(rig.theme.text));
}

TEST_CASE("ui text area callbacks: on changed only after the text changed, and may remove it",
          "[ui]")
{
    Rig rig(150);
    int calls = 0;
    rig.area->SetOnChanged([&] { ++calls; });
    rig.Focus();
    rig.driver.Type("ab");
    CHECK(calls == 2);
    rig.driver.Tap(UI::KeyEnter);
    CHECK(calls == 3);
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyUp);
    rig.driver.Tap(KeyHome);
    rig.driver.Tap(KeyA, Control);
    rig.driver.Tap(KeyC, Control);
    rig.driver.Tap(KeyRight, Shift);
    CHECK(calls == 3);
    UI::Clipboard::Clear();
    rig.driver.Tap(KeyV, Control);
    CHECK(calls == 3);
    // The program's own changes call nothing.
    rig.area->SetText("zzz");
    rig.area->SetCaret(1);
    CHECK(calls == 3);
    // The callback removes the area itself: nothing touches it afterwards (under ASan).
    rig.area->SetOnChanged([&] { rig.box->Remove(*rig.area); });
    rig.driver.Type("q");
    rig.driver.Settle();
    CHECK(rig.box->ChildCount() == 0);
    rig.driver.Type("r");
    rig.driver.Settle();
}

TEST_CASE("ui text area placeholder, empty caret and type role", "[ui]")
{
    Rig rig(150);
    rig.area->SetPlaceholder("Notes");
    rig.driver.Settle();
    CHECK(rig.area->LineCount() == 1);
    const Rectangle bounds = rig.area->Bounds();
    bool muted = false;
    bool text = false;
    for (int32_t y = 0; y < 24; ++y)
    {
        for (int32_t x = 0; x < 60; ++x)
        {
            const UI::Point point = rig.At(InsetX + x, InsetY + y);
            muted = muted || rig.Pixel(point.x, point.y) == Rgb(rig.theme.muted);
            text = text || rig.Pixel(point.x, point.y) == Rgb(rig.theme.text);
        }
    }
    CHECK(muted);
    CHECK_FALSE(text);
    rig.Focus();
    const UI::Point caret = rig.At(InsetX, InsetY + 8);
    CHECK(rig.Pixel(caret.x, caret.y) == Rgb(rig.theme.text));
    // The border is accent when focused, with a 1 px accent line inside it.
    const UI::Point edge = rig.At(0, bounds.height / 2);
    CHECK(rig.Pixel(edge.x, edge.y) == Rgb(rig.theme.accent));
    const UI::Point inner = rig.At(1, bounds.height / 2);
    CHECK(rig.Pixel(inner.x, inner.y) == Rgb(rig.theme.accent));
    // Mono: each character is a cell of its own width.
    rig.area->SetTypeRole(UI::TypeRole::Mono);
    rig.Fill("abc");
    CHECK(rig.area->CaretRectangle().x == InsetX + 3 * FontFor(UI::TypeRole::Mono).Advance('a'));
    rig.ExpectNaiveLayout();
    CHECK(rig.area->Find(UI::Role::TextArea, "") == rig.area);
    rig.area->SetLabel("Notes");
    CHECK(rig.window.GetRoot().Content()->Find(UI::Role::TextArea, "Notes") == rig.area);
}

TEST_CASE("ui text area selection is painted per line in accent_soft", "[ui]")
{
    Rig rig(150);
    rig.Fill("one two\nthree\nfour five");
    rig.Focus();
    rig.area->SetCaret(4);
    rig.area->SetCaret(8 + 3 + 6 + 2, true);
    rig.driver.Settle();
    const uint32_t soft = Rgb(rig.theme.accent_soft);
    const uint32_t sunken = Rgb(rig.theme.sunken);
    // Line 0 from "two" to its end, line 1 all of it (and the newline's width), line 2 to "ou".
    const UI::Point in_first = rig.At(InsetX + WidthOfText("one ") + 2, InsetY + 1);
    const UI::Point before_first = rig.At(InsetX + 2, InsetY + 1);
    CHECK(rig.Pixel(in_first.x, in_first.y) == soft);
    CHECK(rig.Pixel(before_first.x, before_first.y) == sunken);
    const UI::Point in_second = rig.At(InsetX + 2, InsetY + LineHeight + 1);
    const UI::Point newline = rig.At(InsetX + WidthOfText("three") + 2, InsetY + LineHeight + 1);
    const UI::Point past = rig.At(InsetX + WidthOfText("three") + 12, InsetY + LineHeight + 1);
    CHECK(rig.Pixel(in_second.x, in_second.y) == soft);
    CHECK(rig.Pixel(newline.x, newline.y) == soft);
    CHECK(rig.Pixel(past.x, past.y) == sunken);
    const UI::Point in_third = rig.At(InsetX + 2, InsetY + 2 * LineHeight + 1);
    const UI::Point after_third = rig.At(InsetX + WidthOfText("four five") - 4, InsetY + 2 * LineHeight + 1);
    CHECK(rig.Pixel(in_third.x, in_third.y) == soft);
    CHECK(rig.Pixel(after_third.x, after_third.y) == sunken);
    // Unfocused: no selection shown.
    rig.window.SetFocus(nullptr);
    rig.driver.Settle();
    CHECK(rig.Pixel(in_second.x, in_second.y) == sunken);
}

namespace
{

void RandomStep(Rig& rig, std::mt19937& random)
{
    UI::TextArea& area = *rig.area;
    const UI::Rectangle bounds = area.Bounds();
    const auto point = [&]
    {
        return rig.At(static_cast<int32_t>(random() % static_cast<uint32_t>(bounds.width + 20)) - 10,
                      static_cast<int32_t>(random() % static_cast<uint32_t>(bounds.height + 20)) - 10);
    };
    switch (random() % 22)
    {
    case 0:
    case 1:
    case 2:
        rig.driver.Type(random() % 3 == 0 ? " " : (random() % 2 == 0 ? "ab" : "wide w"));
        break;
    case 3:
        rig.driver.Tap(UI::KeyEnter);
        break;
    case 4:
        rig.driver.Tap(KeyBackspace, random() % 4 == 0 ? Control : 0);
        break;
    case 5:
        rig.driver.Tap(KeyDelete);
        break;
    case 6:
        rig.driver.Tap(random() % 2 == 0 ? KeyUp : KeyDown, random() % 2 == 0 ? Shift : 0);
        break;
    case 7:
        rig.driver.Tap(random() % 2 == 0 ? KeyLeft : KeyRight, random() % 2 == 0 ? Shift : 0);
        break;
    case 8:
        rig.driver.Tap(random() % 2 == 0 ? KeyHome : KeyEnd, random() % 2 == 0 ? Shift : 0);
        break;
    case 9:
        rig.driver.Tap(random() % 2 == 0 ? KeyHome : KeyEnd, Control | (random() % 2 == 0 ? Shift : 0));
        break;
    case 10:
    {
        const UI::Point at = point();
        rig.driver.Advance(500);
        rig.driver.Click(at.x, at.y, random() % 3 == 0 ? Shift : 0);
        break;
    }
    case 11:
    {
        const UI::Point from = point();
        const UI::Point to = point();
        rig.driver.Press(from.x, from.y);
        rig.driver.Move(to.x, to.y);
        rig.driver.Run(120, 50);
        rig.driver.Release(to.x, to.y);
        break;
    }
    case 12:
        UI::Clipboard::Set(Words(random, 1 + random() % 15));
        rig.driver.Tap(KeyV, Control);
        break;
    case 13:
        rig.driver.Tap(KeyA, Control);
        break;
    case 14:
        rig.driver.Tap(KeyX, Control);
        break;
    case 15:
        rig.driver.Advance(500);
        break;
    case 16:
        area.SetEnabled(random() % 3 != 0);
        break;
    case 17:
        rig.driver.KeyFocus(random() % 3 != 0);
        break;
    case 18:
        area.SetCaret(random() % (area.Text().size() + 1), random() % 2 == 0);
        break;
    case 19:
        if (rig.view != nullptr)
        {
            rig.view->ScrollTo(0, static_cast<int32_t>(random() % 400));
        }
        break;
    case 20:
        area.SetReadOnly(random() % 4 == 0);
        break;
    default:
        if (random() % 4 == 0)
        {
            area.SetText(Words(random, random() % 60));
        }
        break;
    }
}

} // namespace

TEST_CASE("ui text area painted by damage equals a repaint, over random edits", "[ui]")
{
    std::mt19937 random(17);
    for (const int32_t scroll : {0, 90})
    {
        Rig rig(130, scroll, UI::ThemeId::Dusk, scroll != 0 ? 0 : 260);
        rig.Fill(Words(random, 50));
        rig.Focus();
        for (int round = 0; round < 250; ++round)
        {
            RandomStep(rig, random);
            rig.ExpectCleanPaint();
            rig.ExpectNaiveLayout();
        }
    }
}

TEST_CASE("ui text area damage is only what changed", "[ui]")
{
    Rig rig(150);
    rig.Fill(Lines(3));
    rig.area->SetRows(12);
    rig.Focus();
    rig.area->SetCaret(0);
    rig.driver.Settle();
    const auto damaged = [&](size_t from, int32_t x, int32_t y)
    {
        const UI::Point point = rig.At(x, y);
        for (size_t index = from; index < rig.host.Frames().size(); ++index)
        {
            if (rig.host.Frames()[index].Contains(point.x, point.y))
            {
                return true;
            }
        }
        return false;
    };
    // A character on the first line damages that line, not the two below.
    size_t frames = rig.host.Frames().size();
    rig.driver.Type("a");
    rig.driver.Settle();
    REQUIRE(rig.host.Frames().size() > frames);
    CHECK(damaged(frames, InsetX + 2, InsetY + 2));
    CHECK_FALSE(damaged(frames, InsetX + 2, InsetY + 2 * LineHeight + 2));
    // A caret move between two lines damages those lines only.
    rig.area->SetCaret(0);
    rig.driver.Settle();
    frames = rig.host.Frames().size();
    rig.driver.Tap(KeyDown);
    rig.driver.Settle();
    REQUIRE(rig.host.Frames().size() > frames);
    CHECK(damaged(frames, InsetX + 2, InsetY + 2));
    CHECK(damaged(frames, InsetX + 2, InsetY + LineHeight + 2));
    CHECK_FALSE(damaged(frames, InsetX + 2, InsetY + 5 * LineHeight));
}

// Sheets: one picture per control and theme, pinned by checksum (render_support.h). The pins are
// in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta, ContrastDark,
// ContrastLight.
namespace
{

struct AreaState
{
    std::string text;
    std::string placeholder;
    bool focus = false;
    bool disabled = false;
    bool read_only = false;
    bool mono = false;
    size_t caret = SIZE_MAX;
    size_t anchor = SIZE_MAX;
    int32_t scroll = -1;
};

UITest::SheetCell AreaCell(const std::string& name, UI::Size size, const AreaState& state)
{
    return {name, size,
            [=](Driver& driver)
            {
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Origin, Origin, Origin, Origin});
                auto made = std::make_unique<UI::TextArea>(driver.window);
                UI::TextArea* area = made.get();
                area->SetPlaceholder(state.placeholder);
                if (state.mono)
                {
                    area->SetTypeRole(UI::TypeRole::Mono);
                }
                UI::ScrollView* view = nullptr;
                if (state.scroll >= 0)
                {
                    auto scroll = std::make_unique<UI::ScrollView>();
                    scroll->SetScrollAxes(false, true);
                    scroll->SetPreferredSize({size.width - 2 * Origin, size.height - 2 * Origin});
                    scroll->SetContent(std::move(made));
                    view = scroll.get();
                    column->Add(std::move(scroll));
                }
                else
                {
                    column->Add(std::move(made));
                }
                driver.window.GetRoot().SetContent(std::move(column));
                area->SetText(state.text);
                driver.Settle();
                if (state.caret != SIZE_MAX)
                {
                    area->SetCaret(state.anchor != SIZE_MAX ? state.anchor : state.caret);
                    if (state.anchor != SIZE_MAX)
                    {
                        area->SetCaret(state.caret, true);
                    }
                }
                if (view != nullptr)
                {
                    view->ScrollTo(0, state.scroll);
                }
                driver.Settle();
                if (state.focus)
                {
                    driver.window.SetFocus(area, UI::FocusSource::Keyboard);
                    if (view != nullptr)
                    {
                        view->ScrollTo(0, state.scroll);
                    }
                }
                area->SetReadOnly(state.read_only);
                if (state.disabled)
                {
                    area->SetEnabled(false);
                }
            }};
}

std::vector<UITest::SheetCell> AreaCells()
{
    const std::string note =
        "Ideas for the desktop\n\n- feather on the boot screen\n- a clock that fits one word "
        "of status\n- Wickdeep tile as a dock icon";
    AreaState empty;
    empty.placeholder = "Write a note";
    AreaState plain;
    plain.text = note;
    AreaState focus;
    focus.text = note;
    focus.focus = true;
    focus.caret = 40;
    AreaState selection;
    selection.text = note;
    selection.focus = true;
    selection.anchor = 12;
    selection.caret = 60;
    AreaState disabled;
    disabled.text = note;
    disabled.disabled = true;
    disabled.caret = 40;
    AreaState mono;
    mono.text = "int main()\n{\n    return 0;\n}\n";
    mono.mono = true;
    mono.focus = true;
    mono.caret = 11;
    AreaState scrolled;
    scrolled.text = Lines(30);
    scrolled.scroll = 100;
    scrolled.focus = true;
    scrolled.caret = 50;
    AreaState caret_only;
    caret_only.focus = true;
    caret_only.placeholder = "Write a note";
    return {
        AreaCell("placeholder, empty", {260, 120}, empty),
        AreaCell("text, wrapped", {260, 170}, plain),
        AreaCell("focus, caret", {260, 170}, focus),
        AreaCell("selection across lines", {260, 170}, selection),
        AreaCell("disabled", {260, 170}, disabled),
        AreaCell("mono", {260, 120}, mono),
        AreaCell("in a scroll view, scrolled", {260, 130}, scrolled),
        AreaCell("empty with the focus", {260, 120}, caret_only),
    };
}

constexpr uint32_t AreaPins[UI::ThemeCount] = {0xb4dc8432, 0xdde46fa2, 0x290a3d78, 0xcaf8e98e, 0xe8808739, 0x3be6f4b5, 0x11f997f1, 0xacabab88};

} // namespace

TEST_CASE("ui text area sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("text-area", AreaPins, AreaCells(), 2);
}

TEST_CASE("ui text area in a scroll view: the frame stays on the viewport while the text scrolls",
          "[ui]")
{
    Rig rig(150, 100);
    std::string text;
    for (int32_t line = 0; line < 20; ++line)
    {
        text += "line " + std::to_string(line) + "\n";
    }
    rig.Fill(text);
    rig.Focus();
    const UI::Rectangle bounds = rig.view->Bounds();
    const int32_t x = bounds.x + bounds.width / 2;
    const uint32_t accent = Rgb(rig.theme.accent);
    const uint32_t line = Rgb(rig.theme.line);

    const auto expect_frame = [&](uint32_t color)
    {
        rig.driver.Settle();
        CHECK(rig.Pixel(x, bounds.y) == color);
        CHECK(rig.Pixel(x, bounds.y + bounds.height - 1) == color);
        CHECK(rig.Pixel(bounds.x, bounds.y + bounds.height / 2) == color);
        // No row of the frame inside the viewport, in a column that holds no text.
        for (int32_t y = bounds.y + 2; y < bounds.y + bounds.height - 2; ++y)
        {
            CHECK(rig.Pixel(bounds.x + 2 + 1, y) != color);
        }
    };
    expect_frame(accent);

    rig.view->ScrollTo(0, rig.view->ContentSize().height);
    REQUIRE(rig.view->OffsetY() > 0);
    expect_frame(accent);

    // A repaint of a small part inside the viewport draws no edge of its own.
    rig.area->Invalidate({20, rig.view->OffsetY() + 20, 30, 10});
    expect_frame(accent);
    rig.ExpectCleanPaint();

    REQUIRE(rig.window.SetFocus(nullptr));
    expect_frame(line);
    rig.ExpectCleanPaint();
}

namespace
{

bool HasColorInRows(const Rig& rig, int32_t x0, int32_t x1, int32_t y0, int32_t y1, uint32_t color)
{
    for (int32_t y = y0; y < y1; ++y)
    {
        for (int32_t x = x0; x < x1; ++x)
        {
            if (rig.Pixel(x, y) == color)
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TEST_CASE("ui text area line numbers fill a gutter, one number per hard line", "[ui]")
{
    Rig rig(240, 0);
    rig.area->SetTypeRole(UI::TypeRole::Mono);
    rig.Fill("one\ntwo " + std::string(80, 'w') + "\nthree");
    const int32_t plain_width = rig.area->WrapWidth();
    CHECK(rig.area->GutterWidth() == 0);

    rig.area->SetLineNumbers(true);
    rig.driver.Settle();
    const int32_t gutter = rig.area->GutterWidth();
    REQUIRE(gutter > 0);
    CHECK(rig.area->WrapWidth() == plain_width - gutter);
    REQUIRE(rig.area->LineCount() >= 4);

    const uint32_t muted = Rgb(rig.theme.muted);
    const UI::Point origin = rig.At(0, 0);
    const auto numbered = [&](size_t line)
    {
        const int32_t top = origin.y + InsetY + static_cast<int32_t>(line) * LineHeight;
        return HasColorInRows(rig, origin.x + 2, origin.x + InsetX + gutter - 2, top,
                              top + LineHeight, muted);
    };
    CHECK(numbered(0));
    CHECK(numbered(1));
    CHECK_FALSE(numbered(2));
    CHECK(numbered(rig.area->LineCount() - 1));

    rig.ExpectCleanPaint();
    rig.area->SetLineNumbers(false);
    rig.driver.Settle();
    CHECK(rig.area->GutterWidth() == 0);
    CHECK(rig.area->WrapWidth() == plain_width);
}

TEST_CASE("ui text area gutter grows with the line count and hit-testing follows the text",
          "[ui]")
{
    Rig rig(240, 0);
    rig.area->SetLineNumbers(true);
    rig.Fill("a\nb");
    const int32_t narrow = rig.area->GutterWidth();
    std::string many;
    for (int index = 0; index < 120; ++index)
    {
        many += "x\n";
    }
    rig.Fill(many);
    CHECK(rig.area->GutterWidth() > narrow);

    rig.Fill("abc\ndef");
    const int32_t gutter = rig.area->GutterWidth();
    const UI::Point second = rig.At(InsetX + gutter + 1, InsetY + LineHeight + LineHeight / 2);
    rig.driver.Click(second.x, second.y);
    rig.driver.Settle();
    CHECK(rig.area->Buffer().Caret() == 4);
    CHECK(rig.area->CaretRectangle().x >= InsetX + gutter);
}

TEST_CASE("ui text area without wrapping scrolls sideways and keeps the caret visible", "[ui]")
{
    Rig rig(200, 120);
    rig.view->SetScrollAxes(true, true);
    rig.area->SetPreferredWidth(100);
    const std::string line(120, 'm');
    rig.Fill(line + "\nshort");
    const int32_t wrapped_lines = static_cast<int32_t>(rig.area->LineCount());
    CHECK(wrapped_lines > 2);

    rig.area->SetWrapping(false);
    rig.driver.Settle();
    CHECK(rig.area->LineCount() == 2);
    CHECK(rig.area->WrapWidth() == FeatherOS::Text::Unbounded);
    CHECK(rig.view->HorizontalBarShown());
    CHECK(rig.area->Bounds().width > rig.view->ViewportSize().width);

    rig.Focus();
    rig.area->SetCaret(line.size());
    rig.driver.Settle();
    CHECK(rig.view->OffsetX() > 0);
    const UI::Rectangle caret = rig.area->CaretRectangle();
    CHECK(caret.x - rig.view->OffsetX() < rig.view->ViewportSize().width);
    CHECK(caret.x - rig.view->OffsetX() >= 0);

    const UI::Point end_of_short =
        rig.At(rig.area->CaretRectangle().x, InsetY + LineHeight + LineHeight / 2);
    rig.driver.Click(end_of_short.x, end_of_short.y);
    rig.driver.Settle();
    CHECK(rig.area->Buffer().Caret() == rig.area->Text().size());
    rig.ExpectCleanPaint();

    rig.area->SetWrapping(true);
    rig.driver.Settle();
    CHECK(rig.area->LineCount() == static_cast<size_t>(wrapped_lines));
    CHECK(rig.area->WrapWidth() > 0);
    CHECK_FALSE(rig.view->HorizontalBarShown());
}

TEST_CASE("ui text area without wrapping edits patch the index and widen the extent", "[ui]")
{
    Rig rig(200, 120);
    rig.view->SetScrollAxes(true, true);
    rig.area->SetWrapping(false);
    rig.Fill("a\nb");
    CHECK_FALSE(rig.view->HorizontalBarShown());
    rig.Focus();
    rig.area->SetCaret(1);
    rig.driver.Type(std::string(100, 'w'));
    rig.driver.Settle();
    CHECK(rig.area->LineCount() == 2);
    CHECK(rig.view->HorizontalBarShown());
    CHECK(rig.area->Text().substr(0, 3) == "aww");
}

TEST_CASE("ui text area styler colours spans of the visible lines only", "[ui]")
{
    Rig rig(240, 0);
    std::vector<std::pair<size_t, size_t>> asked;
    rig.area->SetStyler(
        [&asked](const std::string&, size_t begin, size_t end,
                 std::vector<UI::TextArea::StyleSpan>& spans)
        {
            asked.emplace_back(begin, end);
            spans.push_back({begin, begin + 3, UI::Tone::Bad});
        });
    rig.Fill("Hello\nworld");
    const uint32_t bad = Rgb(rig.theme.bad);
    const UI::Point origin = rig.At(0, 0);
    const auto colored = [&](size_t line, int32_t x0, int32_t x1)
    {
        const int32_t top = origin.y + InsetY + static_cast<int32_t>(line) * LineHeight;
        return HasColorInRows(rig, origin.x + x0, origin.x + x1, top, top + LineHeight, bad);
    };
    const int32_t three = WidthOfText("Hel");
    CHECK(colored(0, InsetX, InsetX + three));
    CHECK_FALSE(colored(0, InsetX + WidthOfText("Hell"), InsetX + WidthOfText("Hello")));
    CHECK(colored(1, InsetX, InsetX + WidthOfText("wor")));
    CHECK(asked.size() >= 2);

    rig.area->SetStyler({});
    rig.driver.Settle();
    CHECK_FALSE(colored(0, InsetX, InsetX + three));
}

TEST_CASE("ui text area styler is not asked for lines outside the viewport", "[ui]")
{
    Rig rig(200, 100);
    size_t calls = 0;
    rig.area->SetStyler([&calls](const std::string&, size_t, size_t,
                                 std::vector<UI::TextArea::StyleSpan>&) { ++calls; });
    std::string lines;
    for (int index = 0; index < 2000; ++index)
    {
        lines += "line " + std::to_string(index) + "\n";
    }
    rig.Fill(lines);
    CHECK(calls > 0);
    CHECK(calls < 40);
}
