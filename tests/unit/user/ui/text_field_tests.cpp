#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/text/utf8.h"
#include "user/ui/clipboard.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/fonts.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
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
constexpr uint16_t KeyK = 37;
constexpr uint16_t KeyF5 = 63;
constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDelete = 111;
constexpr uint8_t Shift = UI::Mask(UI::Modifier::Shift);
constexpr uint8_t Control = UI::Mask(UI::Modifier::Control);
constexpr uint8_t Alt = UI::Mask(UI::Modifier::Alt);
constexpr uint8_t Super = UI::Mask(UI::Modifier::Super);

constexpr int32_t Margin = 8;
constexpr int32_t TextTop = 5;
constexpr int32_t LineHeight = 16;

uint32_t Rgb(Graphics::Color color)
{
    return color & Graphics::ColorMask;
}

int32_t TextWidth(const std::string& text)
{
    return UI::FontOf(UI::TypeRole::Body).MeasureText(text.c_str());
}

// Windows of `fields` text fields in a column, each at x = 8 and 26 + 7 + 16 high at most, at
// y = 8 + 36 * index. The first has the focus only when a test gives it.
class Rig
{
public:
    explicit Rig(UI::Size size = {200, 100}, size_t fields = 1,
                 UI::ThemeId theme = UI::ThemeId::Dusk)
        : host(size), window(host), driver(host, window), theme(UI::BaseTheme(theme))
    {
        UITest::UseSystemFonts();
        UI::Clipboard::Clear();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(this->theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Margin, Margin, Margin, Margin});
        column->SetSpacing(10);
        box = column.get();
        window.GetRoot().SetContent(std::move(column));
        for (size_t index = 0; index < fields; ++index)
        {
            auto field = std::make_unique<UI::TextField>(window);
            field->SetLabel("field " + std::to_string(index));
            this->fields.push_back(field.get());
            box->Add(std::move(field));
        }
        driver.Settle();
    }

    UI::TextField& Field(size_t index = 0)
    {
        return *fields[index];
    }

    void Focus(size_t index = 0)
    {
        REQUIRE(window.SetFocus(fields[index], UI::FocusSource::Keyboard));
        driver.Settle();
    }

    // Window coordinates of a point in a field.
    UI::Point At(size_t index, int32_t x, int32_t y) const
    {
        const Rectangle bounds = fields[index]->Bounds();
        return {bounds.x + x, bounds.y + y};
    }

    // The window x of the boundary at `offset`, with the field's present scroll.
    int32_t BoundaryX(size_t index, size_t offset)
    {
        UI::TextField& field = *fields[index];
        return field.Bounds().x + ContentLeft() - field.ScrollOffset() +
               TextWidth(field.Text().substr(0, offset));
    }

    int32_t ContentLeft() const
    {
        return BorderWidth() + UI::TextField::PaddingX;
    }

    int32_t ContentWidth(size_t index = 0) const
    {
        return fields[index]->Bounds().width - 2 * ContentLeft();
    }

    int32_t BorderWidth() const
    {
        return theme.family == UI::Family::HighContrast ? UI::ContrastBorderWidth : 1;
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return host.Compose().PixelAt(x, y);
    }

    // I2: what the damage painted equals a repaint of everything.
    void ExpectCleanPaint()
    {
        driver.Settle();
        const std::vector<uint32_t> incremental = driver.Pixels();
        window.GetRoot().InvalidateAll();
        driver.Settle();
        const std::vector<uint32_t> full = driver.Pixels();
        size_t first = 0;
        while (first < full.size() && full[first] == incremental[first])
        {
            ++first;
        }
        INFO("first difference at index " << first << " of " << full.size() << ": "
             << (first < full.size() ? incremental[first] : 0) << " vs "
             << (first < full.size() ? full[first] : 0) << " scroll "
             << fields[0]->ScrollOffset());
        CHECK(first == full.size());
    }

    // The caret inside the content box and no gap past the end (design 1.7).
    void ExpectCaretVisible(size_t index = 0)
    {
        UI::TextField& field = *fields[index];
        const Rectangle caret = field.CaretRectangle();
        const int32_t content = ContentWidth(index);
        INFO("scroll " << field.ScrollOffset() << " caret x " << caret.x << " content "
                       << ContentLeft() << "+" << content);
        CHECK(caret.x >= ContentLeft());
        CHECK(caret.x + 1 <= ContentLeft() + content);
        const int32_t most = std::max(0, TextWidth(field.Text()) + 1 - content);
        CHECK(field.ScrollOffset() >= 0);
        CHECK(field.ScrollOffset() <= most);
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::Box* box = nullptr;
    std::vector<UI::TextField*> fields;
};

const std::string LongText = "The quick brown fox jumps over the lazy dog, again and again and again";

} // namespace

TEST_CASE("ui text field is 26 high, with the error message below", "[ui]")
{
    Rig rig;
    CHECK(rig.Field().Bounds().height == 26);
    CHECK(rig.Field().Bounds().x == Margin);
    CHECK(rig.Field().Bounds().width == 200 - 2 * Margin);
    rig.Field().SetError("Names can't contain a slash.");
    rig.driver.Settle();
    const int32_t line = UI::FontOf(UI::TypeRole::Body).LineHeight();
    CHECK(rig.Field().Bounds().height == 26 + UI::TextField::MessageGap + line);
    CHECK(rig.Field().Measure(100).height == 26 + UI::TextField::MessageGap + line);
    CHECK(rig.Field().Measure(UI::Unbounded).width == UI::TextField::DefaultWidth);
    CHECK(rig.Field().Measure(77).width == 77);
    rig.Field().SetError("");
    rig.driver.Settle();
    CHECK(rig.Field().Bounds().height == 26);
}

TEST_CASE("ui text field look, from the tokens in every theme", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        const UI::ThemeId id = static_cast<UI::ThemeId>(index);
        Rig rig({200, 100}, 2, id);
        const UI::Theme& theme = rig.theme;
        const int32_t border = rig.BorderWidth();
        INFO("theme " << theme.name);
        UI::TextField& field = rig.Field(0);
        field.SetPlaceholder("Search files");
        rig.Field(1).SetError("Bad");
        rig.Field(1).SetText("x");
        rig.driver.Settle();
        const int32_t width = field.Bounds().width;
        const int32_t left = field.Bounds().x;
        const int32_t top = field.Bounds().y;

        // The unfocused field: the `line` border (2 px in high contrast), `sunken` inside.
        CHECK(rig.Pixel(left + width / 2, top) == Rgb(theme.line));
        CHECK(rig.Pixel(left + width / 2, top + border - 1) == Rgb(theme.line));
        CHECK(rig.Pixel(left + width / 2, top + border) == Rgb(theme.sunken));
        CHECK(rig.Pixel(left + width / 2, top + 25) == Rgb(theme.line));
        CHECK(rig.Pixel(left, top + 13) == Rgb(theme.line));
        CHECK(rig.Pixel(left + width - 1, top + 13) == Rgb(theme.line));
        CHECK(rig.Pixel(left + 1 + border, top + 13) == Rgb(theme.sunken));
        // The corners are rounded: the outermost pixel is not the border's.
        CHECK(rig.Pixel(left, top) != Rgb(theme.line));

        // The placeholder is `muted`: some pixel of it, and none of `text`.
        bool muted = false;
        bool text = false;
        for (int32_t y = top + border; y < top + 26 - border; ++y)
        {
            for (int32_t x = left + border; x < left + width - border; ++x)
            {
                muted |= rig.Pixel(x, y) == Rgb(theme.muted);
                text |= rig.Pixel(x, y) == Rgb(theme.text);
            }
        }
        CHECK(muted);
        CHECK_FALSE(text);

        // Focus: `accent` border and a 1 px `accent` line just inside it.
        rig.Focus(0);
        CHECK(rig.Pixel(left + width / 2, top) == Rgb(theme.accent));
        CHECK(rig.Pixel(left + width / 2, top + border) == Rgb(theme.accent));
        CHECK(rig.Pixel(left + width / 2, top + border + 1) == Rgb(theme.sunken));
        CHECK(rig.Pixel(left + width / 2, top + 25) == Rgb(theme.accent));
        CHECK(rig.Pixel(left + width / 2, top + 25 - border) == Rgb(theme.accent));

        // The error: a `bad` border and the message in `bad`, below the field's box.
        UI::TextField& bad = rig.Field(1);
        const int32_t bad_top = bad.Bounds().y;
        CHECK(rig.Pixel(left + width / 2, bad_top) == Rgb(theme.bad));
        CHECK(rig.Pixel(left + width / 2, bad_top + 25) == Rgb(theme.bad));
        bool message = false;
        for (int32_t y = bad_top + 26 + 1; y < bad_top + bad.Bounds().height; ++y)
        {
            for (int32_t x = left; x < left + 40; ++x)
            {
                message |= rig.Pixel(x, y) == Rgb(theme.bad);
            }
        }
        CHECK(message);

        // No pixel of the field's box has a colour outside the tokens used and their blends: the
        // pixel above the field is the window's `surface`.
        CHECK(rig.Pixel(left + width / 2, top - 1) == Rgb(theme.surface));
    }
}

TEST_CASE("ui text field selection is accent_soft behind the text, the caret is 1 px of text",
          "[ui]")
{
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight})
    {
        Rig rig({200, 60}, 1, id);
        const UI::Theme& theme = rig.theme;
        rig.Field().SetText("feather");
        rig.Focus();
        // The caret at the end: a column of `text` 16 high at the end of the text.
        const Rectangle caret = rig.Field().CaretRectangle();
        CHECK(caret.width == 1);
        CHECK(caret.height == LineHeight);
        const int32_t x = rig.Field().Bounds().x + caret.x;
        const int32_t y = rig.Field().Bounds().y + caret.y;
        for (int32_t row = 0; row < caret.height; ++row)
        {
            CHECK(rig.Pixel(x, y + row) == Rgb(theme.text));
        }
        CHECK(rig.Pixel(x + 1, y + 3) == Rgb(theme.sunken));
        CHECK(caret.x == rig.ContentLeft() + TextWidth("feather"));

        // A selection hides the caret and fills its span with accent_soft.
        rig.Field().SetCaret(2);
        rig.Field().SetCaret(5, true);
        rig.driver.Settle();
        const int32_t from = rig.Field().Bounds().x + rig.ContentLeft() + TextWidth("fe");
        const int32_t to = rig.Field().Bounds().x + rig.ContentLeft() + TextWidth("feath");
        const int32_t top = rig.Field().Bounds().y + TextTop;
        CHECK(rig.Pixel(from, top) == Rgb(theme.accent_soft));
        CHECK(rig.Pixel(to - 1, top + LineHeight - 1) == Rgb(theme.accent_soft));
        CHECK(rig.Pixel(from - 1, top) == Rgb(theme.sunken));
        CHECK(rig.Pixel(to, top) == Rgb(theme.sunken));
        CHECK(rig.Pixel(to, top + 3) != Rgb(theme.text));
    }
}

TEST_CASE("ui text field typing, deleting and moving", "[ui]")
{
    Rig rig;
    rig.Focus();
    UI::TextField& field = rig.Field();
    rig.driver.Type("Hello world");
    CHECK(field.Text() == "Hello world");
    CHECK(field.Buffer().Caret() == 11);
    rig.driver.Tap(KeyBackspace);
    CHECK(field.Text() == "Hello worl");
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyLeft);
    CHECK(field.Buffer().Caret() == 8);
    rig.driver.Tap(KeyDelete);
    CHECK(field.Text() == "Hello wol");
    rig.driver.Tap(KeyHome);
    CHECK(field.Buffer().Caret() == 0);
    rig.driver.Tap(KeyEnd);
    CHECK(field.Buffer().Caret() == 9);
    rig.driver.Tap(KeyLeft, Control);
    CHECK(field.Buffer().Caret() == 6);
    rig.driver.Tap(KeyRight, Control);
    CHECK(field.Buffer().Caret() == 9);
    rig.driver.Tap(KeyBackspace, Control);
    CHECK(field.Text() == "Hello ");
    rig.driver.Tap(KeyHome);
    rig.driver.Tap(KeyDelete, Control);
    CHECK(field.Text() == " ");

    // Shift selects; typing replaces the selection; Left and Right collapse it.
    field.SetText("abcdef");
    rig.driver.Tap(KeyHome);
    rig.driver.Tap(KeyRight, Shift);
    rig.driver.Tap(KeyRight, Shift);
    CHECK(field.Buffer().SelectionBegin() == 0);
    CHECK(field.Buffer().SelectionEnd() == 2);
    rig.driver.Tap(KeyRight, Control | Shift);
    CHECK(field.Buffer().SelectionEnd() == 6);
    rig.driver.Tap(KeyLeft);
    CHECK_FALSE(field.Buffer().HasSelection());
    CHECK(field.Buffer().Caret() == 0);
    rig.driver.Tap(KeyEnd, Shift);
    CHECK(field.Buffer().Selected() == "abcdef");
    rig.driver.Type("X");
    CHECK(field.Text() == "X");
    rig.driver.Tap(KeyA, Control);
    CHECK(field.Buffer().Selected() == "X");
    rig.driver.Tap(KeyBackspace);
    CHECK(field.Text().empty());
    rig.driver.Tap(KeyBackspace);
    rig.driver.Tap(KeyDelete);
    CHECK(field.Text().empty());

    // Shifted and Caps Lock characters, a multi-byte one deleted whole.
    rig.driver.Type("Ab?");
    CHECK(field.Text() == "Ab?");
    field.SetText("a\xC3\xA9\xE2\x82\xAC");
    rig.driver.Tap(KeyBackspace);
    CHECK(field.Text() == "a\xC3\xA9");
    rig.driver.Tap(KeyLeft);
    CHECK(field.Buffer().Caret() == 1);
}

TEST_CASE("ui text field Enter fires Activated, Escape and Tab are not taken", "[ui]")
{
    Rig rig({200, 100}, 2);
    rig.Focus(0);
    int activated = 0;
    int changed = 0;
    rig.Field(0).SetOnActivated([&] { ++activated; });
    rig.Field(0).SetOnChanged([&] { ++changed; });
    rig.driver.Tap(UI::KeyEnter);
    CHECK(activated == 1);
    CHECK(changed == 0);
    rig.driver.Key(96, UI::KeyAction::Press);
    CHECK(activated == 2);
    // A repeat does not activate again.
    rig.driver.Key(UI::KeyEnter, UI::KeyAction::Repeat);
    CHECK(activated == 2);
    rig.driver.Key(UI::KeyEnter, UI::KeyAction::Release);

    int escapes = 0;
    rig.window.AddShortcut(UI::KeyEscape, 0, [&] { ++escapes; });
    rig.driver.Tap(UI::KeyEscape);
    CHECK(escapes == 1);
    CHECK(rig.window.Focus() == &rig.Field(0));
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == &rig.Field(1));
    rig.driver.Tap(UI::KeyTab, Shift);
    CHECK(rig.window.Focus() == &rig.Field(0));

    rig.driver.Type("ab");
    CHECK(changed == 2);
    rig.driver.Tap(KeyLeft);
    CHECK(changed == 2);
    rig.driver.Tap(KeyBackspace);
    CHECK(changed == 3);
    rig.driver.Tap(KeyBackspace);
    CHECK(changed == 3);
}

TEST_CASE("ui text field passes on the keys it does not use", "[ui]")
{
    Rig rig;
    rig.Focus();
    std::vector<std::string> fired;
    rig.window.AddShortcut(KeyK, Control, [&] { fired.push_back("ctrl+k"); });
    rig.window.AddShortcut(KeyF5, 0, [&] { fired.push_back("f5"); });
    rig.window.AddShortcut(KeyLeft, Alt, [&] { fired.push_back("alt+left"); });
    rig.window.AddShortcut(KeyA, Super, [&] { fired.push_back("super+a"); });
    rig.window.AddShortcut(KeyA, Control | Shift, [&] { fired.push_back("ctrl+shift+a"); });
    rig.window.AddShortcut(103, 0, [&] { fired.push_back("up"); });
    rig.driver.Type("abc");
    rig.driver.Tap(KeyK, Control);
    rig.driver.Tap(KeyF5);
    rig.driver.Tap(KeyLeft, Alt);
    rig.driver.Tap(KeyA, Super);
    rig.driver.Tap(103);
    CHECK(fired == std::vector<std::string>{"ctrl+k", "f5", "alt+left", "super+a", "up"});
    // Nothing of these typed or moved.
    CHECK(rig.Field().Text() == "abc");
    CHECK(rig.Field().Buffer().Caret() == 3);
    // Control, Alt and Super never type, also when nothing takes the key.
    rig.driver.Tap(KeyA, Alt);
    rig.driver.Tap(KeyA, Super);
    rig.driver.Tap(46, Control | Shift);
    CHECK(rig.Field().Text() == "abc");
}

TEST_CASE("ui text field key repeats type and move", "[ui]")
{
    Rig rig;
    rig.Focus();
    rig.driver.Tap(KeyA);
    for (int count = 0; count < 3; ++count)
    {
        rig.driver.Key(KeyA, UI::KeyAction::Repeat);
    }
    CHECK(rig.Field().Text() == "aaaa");
    for (int count = 0; count < 2; ++count)
    {
        rig.driver.Key(KeyLeft, UI::KeyAction::Repeat);
    }
    // A repeat with no press before it still acts: the press may have gone to another widget.
    CHECK(rig.Field().Buffer().Caret() == 2);
    rig.driver.Key(KeyBackspace, UI::KeyAction::Repeat);
    CHECK(rig.Field().Text() == "aaa");
}

TEST_CASE("ui text field read-only and disabled", "[ui]")
{
    Rig rig({200, 100}, 2);
    UI::TextField& field = rig.Field(0);
    field.SetText("fixed");
    field.SetReadOnly(true);
    rig.Focus(0);
    std::vector<std::string> fired;
    rig.window.AddShortcut(KeyBackspace, 0, [&] { fired.push_back("backspace"); });
    rig.driver.Type("zz");
    rig.driver.Tap(KeyBackspace);
    rig.driver.Tap(KeyDelete);
    rig.driver.Tap(KeyX, Control);
    rig.driver.Tap(KeyV, Control);
    CHECK(field.Text() == "fixed");
    // Edits are not taken, so they pass on.
    CHECK(fired == std::vector<std::string>{"backspace"});
    // Moving, selecting and copying work.
    rig.driver.Tap(KeyHome);
    rig.driver.Tap(KeyRight, Shift);
    rig.driver.Tap(KeyRight, Shift);
    rig.driver.Tap(KeyC, Control);
    CHECK(UI::Clipboard::Get() == "fi");
    CHECK(field.Text() == "fixed");
    field.SetReadOnly(false);
    rig.driver.Type("y");
    CHECK(field.Text() == "yxed");

    // A disabled field takes no focus, no key and no click.
    UI::TextField& other = rig.Field(1);
    other.SetText("off");
    other.SetEnabled(false);
    CHECK_FALSE(rig.window.SetFocus(&other));
    const UI::Point inside = rig.At(1, 20, 13);
    rig.driver.Click(inside.x, inside.y);
    CHECK(rig.window.Focus() != &other);
    CHECK(other.Buffer().Caret() == 3);
    other.SetEnabled(true);
    rig.Focus(1);
    other.SetEnabled(false);
    CHECK(rig.window.Focus() != &other);
    rig.driver.Type("q");
    CHECK(other.Text() == "off");
}

TEST_CASE("ui text field disabled is the field at 45%", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        Rig rig({200, 50}, 1, static_cast<UI::ThemeId>(index));
        const UI::Theme& theme = rig.theme;
        INFO("theme " << theme.name);
        rig.Field().SetEnabled(false);
        rig.driver.Settle();
        const auto blended = [&](Graphics::Color color, int shift)
        {
            const int32_t back = (theme.surface >> shift) & 0xFF;
            const int32_t front = (color >> shift) & 0xFF;
            return back + (front - back) * 115 / 255;
        };
        const int32_t x = rig.Field().Bounds().x + 60;
        const int32_t y = rig.Field().Bounds().y + 13;
        const uint32_t pixel = rig.Pixel(x, y);
        for (const int shift : {0, 8, 16})
        {
            CHECK(std::abs(static_cast<int32_t>((pixel >> shift) & 0xFF) -
                           blended(theme.sunken, shift)) <= 2);
        }
        const uint32_t edge = rig.Pixel(x, rig.Field().Bounds().y);
        for (const int shift : {0, 8, 16})
        {
            CHECK(std::abs(static_cast<int32_t>((edge >> shift) & 0xFF) -
                           blended(theme.line, shift)) <= 2);
        }
    }
}

TEST_CASE("ui text field scrolls to keep the caret in view", "[ui]")
{
    Rig rig;
    rig.Focus();
    UI::TextField& field = rig.Field();
    CHECK(TextWidth(LongText) > rig.ContentWidth());
    // Typing: the caret at the end stays whole, and the text never scrolls past its end.
    for (const char character : LongText)
    {
        rig.driver.Type(std::string(1, character));
        rig.ExpectCaretVisible();
    }
    const int32_t most = TextWidth(LongText) + 1 - rig.ContentWidth();
    CHECK(field.ScrollOffset() == most);
    rig.ExpectCleanPaint();

    // Moving left scrolls only when the caret reaches the edge; Home goes back to 0.
    const int32_t at_end = field.ScrollOffset();
    rig.driver.Tap(KeyLeft);
    CHECK(field.ScrollOffset() == at_end);
    for (int step = 0; step < 80; ++step)
    {
        rig.driver.Tap(KeyLeft);
        rig.ExpectCaretVisible();
    }
    CHECK(field.ScrollOffset() < at_end);
    rig.driver.Tap(KeyHome);
    CHECK(field.ScrollOffset() == 0);
    rig.ExpectCaretVisible();
    rig.ExpectCleanPaint();
    // And right again, one character at a time, then by words, then End.
    for (int step = 0; step < 80; ++step)
    {
        rig.driver.Tap(KeyRight);
        rig.ExpectCaretVisible();
    }
    rig.driver.Tap(KeyHome);
    for (int step = 0; step < 8; ++step)
    {
        rig.driver.Tap(KeyRight, Control);
        rig.ExpectCaretVisible();
    }
    rig.driver.Tap(KeyEnd);
    CHECK(field.ScrollOffset() == most);

    // Deleting at the end brings the end back: no empty space past it.
    for (int step = 0; step < 60; ++step)
    {
        rig.driver.Tap(KeyBackspace);
        rig.ExpectCaretVisible();
        const int32_t room = std::max(0, TextWidth(field.Text()) + 1 - rig.ContentWidth());
        CHECK(field.ScrollOffset() == room);
    }
    // Deleting in the middle, and everything.
    rig.driver.Tap(KeyHome);
    rig.driver.Tap(KeyRight, Control);
    rig.driver.Tap(KeyDelete, Control);
    rig.ExpectCaretVisible();
    rig.driver.Tap(KeyA, Control);
    rig.driver.Tap(KeyDelete);
    CHECK(field.ScrollOffset() == 0);
    rig.ExpectCleanPaint();
}

TEST_CASE("ui text field keeps the caret in view when the field is resized", "[ui]")
{
    Rig rig({300, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText(LongText);
    rig.driver.Settle();
    rig.ExpectCaretVisible();
    const int32_t wide = field.ScrollOffset();
    for (const int32_t width : {200, 120, 60, 40, 90, 300, 500})
    {
        rig.host.Resize({width, 60});
        rig.window.Resized();
        rig.driver.Settle();
        INFO("width " << width);
        rig.ExpectCaretVisible();
        rig.ExpectCleanPaint();
    }
    CHECK(field.ScrollOffset() <= wide);
    // Caret in the middle, field narrowed: the caret stays in view.
    rig.host.Resize({300, 60});
    rig.window.Resized();
    field.SetCaret(30);
    rig.driver.Settle();
    rig.host.Resize({100, 60});
    rig.window.Resized();
    rig.driver.Settle();
    rig.ExpectCaretVisible();
}

TEST_CASE("ui text field clips its text inside the border", "[ui]")
{
    Rig rig({140, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText(LongText);
    field.SetCaret(30);
    rig.driver.Settle();
    const int32_t left = field.Bounds().x;
    const int32_t top = field.Bounds().y;
    const int32_t width = field.Bounds().width;
    // The border ring and the focus line hold only their own colours all around.
    for (int32_t y = top; y < top + 26; ++y)
    {
        CHECK(rig.Pixel(left, y) != Rgb(rig.theme.text));
        CHECK(rig.Pixel(left + width - 1, y) != Rgb(rig.theme.text));
        CHECK(rig.Pixel(left + width - 2, y) != Rgb(rig.theme.text));
    }
    for (int32_t x = left; x < left + width; ++x)
    {
        CHECK(rig.Pixel(x, top) != Rgb(rig.theme.text));
        CHECK(rig.Pixel(x, top + 25) != Rgb(rig.theme.text));
    }
    // Nothing of the text outside the field.
    for (int32_t y = 0; y < 60; ++y)
    {
        for (int32_t x = 0; x < 140; ++x)
        {
            const bool inside = x >= left && x < left + width && y >= top && y < top + 26;
            if (!inside)
            {
                CHECK(rig.Pixel(x, y) == Rgb(rig.theme.surface));
            }
        }
    }
}

TEST_CASE("ui text field click puts the caret on the nearest boundary", "[ui]")
{
    const std::string text = "a\xC3\xB1\xE2\x82\xAC\xF0\x9D\x84\x9Ex  yz";
    Rig rig({200, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText(text);
    rig.driver.Settle();
    std::vector<size_t> boundaries;
    for (size_t offset = 0; offset <= text.size();)
    {
        boundaries.push_back(offset);
        if (offset == text.size())
        {
            break;
        }
        size_t used = 0;
        FeatherOS::Text::DecodeNext(text.data() + offset, text.size() - offset, &used);
        offset += used;
    }
    const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body);
    for (const size_t offset : boundaries)
    {
        const int32_t x = rig.BoundaryX(0, offset);
        INFO("offset " << offset);
        field.SetCaret(text.size());
        rig.driver.Advance(500);
        rig.driver.Click(x, 21);
        CHECK(field.Buffer().Caret() == offset);
        field.SetCaret(0);
        rig.driver.Advance(500);
        rig.driver.Click(x + 1, 21);
        CHECK(field.Buffer().Caret() == offset);
        if (offset > 0)
        {
            rig.driver.Advance(500);
            rig.driver.Click(x - 1, 21);
            CHECK(field.Buffer().Caret() == offset);
        }
    }
    // Halfway: a character's right half belongs to the boundary after it.
    const int32_t first = rig.BoundaryX(0, 0);
    const int32_t advance = font.Advance(U'a');
    rig.driver.Advance(500);
    rig.driver.Click(first + (advance - 1) / 2, 21);
    CHECK(field.Buffer().Caret() == 0);
    rig.driver.Advance(500);
    rig.driver.Click(first + advance / 2 + 1, 21);
    CHECK(field.Buffer().Caret() == 1);
    // Right of the text: the end. Left of the content: the start.
    rig.driver.Advance(500);
    rig.driver.Click(190, 21);
    CHECK(field.Buffer().Caret() == text.size());
    rig.driver.Advance(500);
    rig.driver.Click(9, 21);
    CHECK(field.Buffer().Caret() == 0);
}

TEST_CASE("ui text field click with a scroll offset", "[ui]")
{
    Rig rig({160, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText(LongText);
    rig.driver.Settle();
    REQUIRE(field.ScrollOffset() > 0);
    const int32_t left = field.Bounds().x + rig.ContentLeft();
    const int32_t right = left + rig.ContentWidth();
    for (size_t offset = 0; offset <= LongText.size(); ++offset)
    {
        const int32_t x = rig.BoundaryX(0, offset);
        if (x < left || x >= right)
        {
            continue;
        }
        INFO("offset " << offset << " scroll " << field.ScrollOffset());
        const int32_t scroll = field.ScrollOffset();
        rig.driver.Advance(500);
        rig.driver.Click(x, 21);
        CHECK(field.Buffer().Caret() == offset);
        CHECK(field.ScrollOffset() == scroll);
    }
}

TEST_CASE("ui text field drag selects, scrolls at the edges and ends with the button", "[ui]")
{
    Rig rig({160, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText(LongText);
    field.SetCaret(0);
    rig.driver.Settle();
    CHECK(field.ScrollOffset() == 0);
    rig.driver.Press(rig.BoundaryX(0, 2), 21);
    rig.driver.Move(rig.BoundaryX(0, 5), 21);
    CHECK(field.Buffer().Anchor() == 2);
    CHECK(field.Buffer().Caret() == 5);
    rig.driver.Move(rig.BoundaryX(0, 3), 40);
    CHECK(field.Buffer().Caret() == 3);
    CHECK(field.Buffer().Anchor() == 2);
    // The pointer may leave the field; the field keeps the drag.
    rig.driver.Move(rig.BoundaryX(0, 6), 500);
    CHECK(field.Buffer().Caret() == 6);
    rig.driver.Release(rig.BoundaryX(0, 6), 500);
    const std::string selected(field.Buffer().Selected());
    CHECK(selected == LongText.substr(2, 4));
    rig.driver.Move(rig.BoundaryX(0, 1), 21);
    CHECK(field.Buffer().Selected() == selected);

    // Held to the right of the field, the caret walks on and the text scrolls.
    field.SetCaret(0);
    rig.driver.Press(rig.BoundaryX(0, 1), 21);
    rig.driver.Move(200, 21);
    const size_t first = field.Buffer().Caret();
    rig.driver.Run(UI::TextField::AutoScrollMs * 10, UI::TextField::AutoScrollMs);
    rig.driver.Settle();
    CHECK(field.Buffer().Caret() == first + 10);
    CHECK(field.ScrollOffset() > 0);
    rig.ExpectCaretVisible();
    rig.driver.Release(200, 21);
    const size_t stopped = field.Buffer().Caret();
    rig.driver.Advance(1000);
    CHECK(field.Buffer().Caret() == stopped);
    CHECK(field.Buffer().Anchor() == 1);

    // And to the left.
    rig.driver.Press(rig.BoundaryX(0, stopped), 21);
    rig.driver.Move(0, 21);
    rig.driver.Run(UI::TextField::AutoScrollMs * 5, UI::TextField::AutoScrollMs);
    const size_t back = field.Buffer().Caret();
    CHECK(back < stopped);
    rig.driver.Release(0, 21);
    rig.driver.Advance(1000);
    CHECK(field.Buffer().Caret() == back);
    rig.ExpectCaretVisible();
    rig.ExpectCleanPaint();
}

TEST_CASE("ui text field drag back inside stops the edge scrolling", "[ui]")
{
    Rig rig({160, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText(LongText);
    field.SetCaret(0);
    rig.driver.Press(rig.BoundaryX(0, 1), 21);
    rig.driver.Move(300, 21);
    rig.driver.Run(UI::TextField::AutoScrollMs * 3, UI::TextField::AutoScrollMs);
    const size_t outside = field.Buffer().Caret();
    rig.driver.Move(rig.BoundaryX(0, 2), 21);
    CHECK(field.Buffer().Caret() == 2);
    rig.driver.Advance(1000);
    CHECK(field.Buffer().Caret() == 2);
    CHECK(outside > 2);
    rig.driver.Release(rig.BoundaryX(0, 2), 21);
}

TEST_CASE("ui text field a cancelled drag is dropped", "[ui]")
{
    Rig rig({160, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText(LongText);
    field.SetCaret(0);
    rig.driver.Press(rig.BoundaryX(0, 1), 21);
    rig.driver.Move(300, 21);
    const size_t caret = field.Buffer().Caret();
    rig.window.GetRoot().CancelCapture();
    rig.driver.Advance(2000);
    CHECK(field.Buffer().Caret() == caret);
    rig.driver.Move(rig.BoundaryX(0, 3), 21);
    CHECK(field.Buffer().Caret() == caret);
    // The window losing the keyboard drops it too.
    rig.driver.Press(rig.BoundaryX(0, 1), 21);
    rig.driver.Move(300, 21);
    const size_t again = field.Buffer().Caret();
    rig.driver.KeyFocus(false);
    rig.driver.Advance(2000);
    CHECK(field.Buffer().Caret() == again);
}

TEST_CASE("ui text field double click selects a word, Shift+click extends", "[ui]")
{
    Rig rig({200, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    field.SetText("hello brave world");
    rig.driver.Settle();
    const int32_t x = rig.BoundaryX(0, 8);
    rig.driver.Click(x, 21);
    rig.driver.Click(x, 21);
    CHECK(field.Buffer().Selected() == "brave");
    // A third click in a row selects the whole line.
    rig.driver.Click(x, 21);
    CHECK(field.Buffer().Selected() == "hello brave world");
    // A later single click collapses it.
    rig.driver.Advance(1000);
    rig.driver.Click(rig.BoundaryX(0, 2), 21);
    CHECK_FALSE(field.Buffer().HasSelection());
    CHECK(field.Buffer().Caret() == 2);
    rig.driver.Click(rig.BoundaryX(0, 9), 21, Shift);
    CHECK(field.Buffer().Anchor() == 2);
    CHECK(field.Buffer().Caret() == 9);
    rig.driver.Click(rig.BoundaryX(0, 1), 21, Shift);
    CHECK(field.Buffer().Anchor() == 2);
    CHECK(field.Buffer().Caret() == 1);
}

TEST_CASE("ui text field gives the Text pointer", "[ui]")
{
    Rig rig({200, 100}, 1);
    rig.Field().SetError("oops");
    rig.driver.Settle();
    CHECK(rig.Field().PointerShape() == UI::PointerId::Text);
    rig.driver.Enter(rig.At(0, 30, 13).x, rig.At(0, 30, 13).y);
    CHECK(rig.host.Shape() == UI::PointerId::Text);
    // Outside the field's box (the message below) the pointer finds no field.
    rig.driver.Move(40, rig.Field().Bounds().y + 26 + 9);
    CHECK(rig.host.Shape() != UI::PointerId::Text);
}

TEST_CASE("ui text field blink: 500 ms, solid on input, damage of the caret's strip only", "[ui]")
{
    Rig rig({200, 60});
    rig.Focus();
    UI::TextField& field = rig.Field();
    CHECK(field.Blinking());
    CHECK(field.CaretLit());
    const Rectangle caret = field.CaretRectangle();
    const Rectangle strip{field.Bounds().x + caret.x, field.Bounds().y + caret.y, 1, LineHeight};

    rig.driver.Advance(499);
    CHECK(field.CaretLit());
    const size_t frames = rig.host.Frames().size();
    rig.driver.Advance(1);
    CHECK_FALSE(field.CaretLit());
    rig.driver.Settle();
    REQUIRE(rig.host.Frames().size() == frames + 1);
    const Rectangle painted = rig.host.Frames().back().Bounds();
    CHECK(painted.x == strip.x);
    CHECK(painted.y == strip.y);
    CHECK(painted.width == 1);
    CHECK(painted.height == LineHeight);
    CHECK(rig.Pixel(strip.x, strip.y + 4) == Rgb(rig.theme.sunken));
    rig.driver.Advance(500);
    rig.driver.Settle();
    CHECK(field.CaretLit());
    CHECK(rig.Pixel(strip.x, strip.y + 4) == Rgb(rig.theme.text));
    rig.ExpectCleanPaint();

    // A key restarts the period, solid.
    rig.driver.Advance(500);
    CHECK_FALSE(field.CaretLit());
    rig.driver.Tap(KeyA);
    CHECK(field.CaretLit());
    rig.driver.Advance(499);
    CHECK(field.CaretLit());
    rig.driver.Advance(1);
    CHECK_FALSE(field.CaretLit());
    // So does a click, and moving the caret.
    rig.driver.Click(rig.BoundaryX(0, 0), 21);
    CHECK(field.CaretLit());
    rig.driver.Advance(300);
    rig.driver.Tap(KeyRight);
    rig.driver.Advance(499);
    CHECK(field.CaretLit());
    rig.driver.Advance(1);
    CHECK_FALSE(field.CaretLit());
    // Gaining the focus again starts it solid.
    rig.driver.Advance(10);
    rig.driver.KeyFocus(false);
    rig.driver.KeyFocus(true);
    CHECK(field.CaretLit());
    rig.driver.Advance(499);
    CHECK(field.CaretLit());
}

TEST_CASE("ui text field idle without focus costs no timer and no frame", "[ui]")
{
    Rig rig({200, 100}, 2);
    uint64_t deadline = 0;
    CHECK_FALSE(rig.window.NextTimerDeadline(&deadline));
    rig.Focus(0);
    CHECK(rig.window.NextTimerDeadline(&deadline));

    // The window loses the keyboard.
    rig.driver.KeyFocus(false);
    rig.driver.Settle();
    CHECK_FALSE(rig.Field().Blinking());
    CHECK_FALSE(rig.window.NextTimerDeadline(&deadline));
    size_t frames = rig.host.Frames().size();
    size_t requests = rig.host.RequestCount();
    rig.driver.Advance(5000);
    CHECK(rig.host.Frames().size() == frames);
    CHECK(rig.host.RequestCount() == requests);
    CHECK_FALSE(rig.window.RequestOutstanding());
    // And gets it back: the blink starts again.
    rig.driver.KeyFocus(true);
    CHECK(rig.Field().Blinking());
    rig.driver.Settle();

    // The focus moves to a field that does not blink... the other one does, the first stops.
    rig.driver.Tap(UI::KeyTab);
    CHECK_FALSE(rig.Field(0).Blinking());
    CHECK(rig.Field(1).Blinking());

}

TEST_CASE("ui text field hidden or disabled stops its blink", "[ui]")
{
    uint64_t deadline = 0;
    {
        Rig rig({200, 100});
        rig.Focus();
        CHECK(rig.Field().Blinking());
        rig.Field().SetVisible(false);
        rig.driver.Settle();
        CHECK_FALSE(rig.Field().Blinking());
        CHECK_FALSE(rig.window.NextTimerDeadline(&deadline));
        const size_t frames = rig.host.Frames().size();
        const size_t requests = rig.host.RequestCount();
        rig.driver.Advance(5000);
        CHECK(rig.host.Frames().size() == frames);
        CHECK(rig.host.RequestCount() == requests);
    }
    {
        Rig rig({200, 100});
        rig.Focus();
        rig.Field().SetEnabled(false);
        rig.driver.Settle();
        CHECK_FALSE(rig.Field().Blinking());
        CHECK_FALSE(rig.window.NextTimerDeadline(&deadline));
        const size_t frames = rig.host.Frames().size();
        const size_t requests = rig.host.RequestCount();
        rig.driver.Advance(5000);
        CHECK(rig.host.Frames().size() == frames);
        CHECK(rig.host.RequestCount() == requests);
    }
    {
        // The focus moves on to a field that blinks; the hidden one does not.
        Rig rig({200, 100}, 2);
        rig.Focus(1);
        rig.Field(1).SetVisible(false);
        rig.driver.Settle();
        CHECK_FALSE(rig.Field(1).Blinking());
        CHECK(rig.window.Focus() == &rig.Field(0));
        CHECK(rig.Field(0).Blinking());
    }
}

TEST_CASE("ui text field with reduce motion the caret stays solid", "[ui]")
{
    Rig rig({200, 60});
    rig.window.SetReduceMotion(true);
    rig.driver.Settle();
    rig.Focus();
    UI::TextField& field = rig.Field();
    CHECK_FALSE(field.Blinking());
    uint64_t deadline = 0;
    CHECK_FALSE(rig.window.NextTimerDeadline(&deadline));
    const Rectangle caret = field.CaretRectangle();
    CHECK(rig.Pixel(field.Bounds().x + caret.x, field.Bounds().y + caret.y + 4) ==
          Rgb(rig.theme.text));
    const size_t frames = rig.host.Frames().size();
    rig.driver.Advance(3000);
    CHECK(rig.host.Frames().size() == frames);
    rig.driver.Type("a");
    rig.driver.Settle();
    CHECK_FALSE(field.Blinking());
    CHECK(rig.Pixel(field.Bounds().x + field.CaretRectangle().x, field.Bounds().y + 9) ==
          Rgb(rig.theme.text));

    // Turned on while blinking: the next tick stops it, caret lit.
    Rig other({200, 60});
    other.Focus();
    other.driver.Advance(500);
    CHECK_FALSE(other.Field().CaretLit());
    other.window.SetReduceMotion(true);
    other.driver.Advance(500);
    other.driver.Settle();
    CHECK(other.Field().CaretLit());
    CHECK_FALSE(other.Field().Blinking());
}

TEST_CASE("ui text field clipboard is per process, copy and cut need a selection", "[ui]")
{
    Rig rig({200, 100}, 2);
    UI::TextField& first = rig.Field(0);
    UI::TextField& second = rig.Field(1);
    first.SetText("alpha beta");
    rig.Focus(0);
    // No selection: copy and cut do nothing.
    UI::Clipboard::Set("keep");
    rig.driver.Tap(KeyC, Control);
    rig.driver.Tap(KeyX, Control);
    CHECK(UI::Clipboard::Get() == "keep");
    CHECK(first.Text() == "alpha beta");

    rig.driver.Tap(KeyHome);
    rig.driver.Tap(KeyRight, Control | Shift);
    rig.driver.Tap(KeyC, Control);
    CHECK(UI::Clipboard::Get() == "alpha");
    CHECK(first.Text() == "alpha beta");
    rig.driver.Tap(KeyX, Control);
    CHECK(first.Text() == " beta");
    CHECK(UI::Clipboard::Get() == "alpha");

    // Another field of the process pastes it, at the caret and over a selection.
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() == &second);
    rig.driver.Tap(KeyV, Control);
    CHECK(second.Text() == "alpha");
    rig.driver.Type("-");
    rig.driver.Tap(KeyV, Control);
    CHECK(second.Text() == "alpha-alpha");
    rig.driver.Tap(KeyA, Control);
    rig.driver.Tap(KeyV, Control);
    CHECK(second.Text() == "alpha");
    CHECK(second.Buffer().Caret() == 5);

    // Empty clipboard: nothing changes, also not a selection's text.
    UI::Clipboard::Clear();
    rig.driver.Tap(KeyA, Control);
    rig.driver.Tap(KeyV, Control);
    CHECK(second.Text() == "alpha");
    CHECK(second.Buffer().HasSelection());
}

TEST_CASE("ui text field paste follows the text buffer's rules", "[ui]")
{
    Rig rig;
    rig.Focus();
    UI::TextField& field = rig.Field();
    UI::Clipboard::Set("one\ntwo");
    rig.driver.Tap(KeyV, Control);
    CHECK(field.Text() == "one");
    UI::Clipboard::Set(std::string("a\xFF") + "b\x01" + "c");
    rig.driver.Tap(KeyV, Control);
    CHECK(field.Text() == "onea\xEF\xBF\xBD" "bc");

    // A full field refuses the whole paste and keeps its text, its caret and its selection.
    field.SetText(std::string(UI::TextBuffer::FieldLimit - 2, 'x'));
    field.SetCaret(10);
    field.SetCaret(12, true);
    int changed = 0;
    field.SetOnChanged([&] { ++changed; });
    UI::Clipboard::Set("12345");
    rig.driver.Tap(KeyV, Control);
    CHECK(field.Text() == std::string(UI::TextBuffer::FieldLimit - 2, 'x'));
    CHECK(field.Buffer().Anchor() == 10);
    CHECK(field.Buffer().Caret() == 12);
    CHECK(changed == 0);
    // Typing refused too, and what fits goes in.
    rig.driver.Tap(KeyEnd);
    rig.driver.Type("ab");
    CHECK(field.Text().size() == UI::TextBuffer::FieldLimit);
    CHECK(changed == 2);
    rig.driver.Type("c");
    CHECK(field.Text().size() == UI::TextBuffer::FieldLimit);
    CHECK(changed == 2);
    rig.ExpectCaretVisible();
}

TEST_CASE("ui text field damage: typing damages the inside, the blink the caret", "[ui]")
{
    Rig rig({200, 100}, 2);
    rig.Focus(0);
    rig.Field(0).SetText("abc");
    rig.driver.Settle();
    const Rectangle bounds = rig.Field(0).Bounds();
    const int32_t border = rig.BorderWidth();
    const Rectangle inside{bounds.x + border, bounds.y + border, bounds.width - 2 * border,
                           26 - 2 * border};
    const size_t frames = rig.host.Frames().size();
    rig.driver.Type("d");
    rig.driver.Settle();
    const size_t end = rig.host.Frames().size();
    REQUIRE(end > frames);
    for (size_t index = frames; index < end; ++index)
    {
        const Rectangle painted = rig.host.Frames()[index].Bounds();
        CHECK(painted.x >= inside.x);
        CHECK(painted.y >= inside.y);
        CHECK(painted.x + painted.width <= inside.x + inside.width);
        CHECK(painted.y + painted.height <= inside.y + inside.height);
    }
    rig.ExpectCleanPaint();
    // Nothing of the other field is touched.
    const Rectangle other = rig.Field(1).Bounds();
    for (size_t index = frames; index < end; ++index)
    {
        CHECK_FALSE(rig.host.Frames()[index].Contains(other.x + 10, other.y + 10));
    }
}

TEST_CASE("ui text field random edits painted by damage equal a repaint", "[ui]")
{
    for (const UI::ThemeId theme : {UI::ThemeId::Dusk, UI::ThemeId::ContrastDark})
    {
        std::mt19937 random(theme == UI::ThemeId::Dusk ? 7 : 11);
        Rig rig({180, 100}, 2, theme);
        rig.Focus(0);
        const std::string alphabet = "abcdefg hijk,lmno XYZ_09";
        for (int step = 0; step < 400; ++step)
        {
            INFO("step " << step);
            const size_t which = random() % 2;
            UI::TextField& field = rig.Field(which);
            switch (random() % 16)
            {
            case 0:
            case 1:
            case 2:
            case 3:
                rig.driver.Type(std::string(1 + random() % 4, alphabet[random() % alphabet.size()]));
                break;
            case 4:
                rig.driver.Tap(KeyBackspace, random() % 3 == 0 ? Control : 0);
                break;
            case 5:
                rig.driver.Tap(KeyDelete, random() % 3 == 0 ? Control : 0);
                break;
            case 6:
                rig.driver.Tap(KeyLeft, (random() % 2 ? Shift : 0) | (random() % 3 == 0 ? Control : 0));
                break;
            case 7:
                rig.driver.Tap(KeyRight, (random() % 2 ? Shift : 0) | (random() % 3 == 0 ? Control : 0));
                break;
            case 8:
                rig.driver.Tap(random() % 2 ? KeyHome : KeyEnd, random() % 2 ? Shift : 0);
                break;
            case 9:
                rig.driver.Tap(KeyA, Control);
                break;
            case 10:
                rig.driver.Tap(random() % 2 ? KeyX : KeyC, Control);
                break;
            case 11:
                rig.driver.Tap(KeyV, Control);
                break;
            case 12:
            {
                const UI::Point at = rig.At(which, static_cast<int32_t>(random() % 180) - 5, 13);
                rig.driver.Click(at.x, at.y, random() % 4 == 0 ? Shift : 0);
                break;
            }
            case 13:
            {
                const UI::Point from = rig.At(which, 10 + static_cast<int32_t>(random() % 150), 13);
                rig.driver.Press(from.x, from.y);
                rig.driver.Move(static_cast<int32_t>(random() % 200) - 10, from.y);
                rig.driver.Advance(random() % 200);
                rig.driver.Release(from.x, from.y);
                break;
            }
            case 14:
                rig.driver.Advance(random() % 700);
                break;
            default:
                rig.driver.Tap(UI::KeyTab);
                break;
            }
            rig.driver.Settle();
            rig.ExpectCaretVisible(0);
            rig.ExpectCaretVisible(1);
            if (step % 7 == 0)
            {
                rig.ExpectCleanPaint();
            }
        }
        rig.ExpectCleanPaint();
    }
}

TEST_CASE("ui text field a theme change repaints it with the new tokens", "[ui]")
{
    Rig rig({200, 60});
    rig.Focus();
    rig.Field().SetText("feather");
    rig.driver.Settle();
    const UI::Theme& paper = UI::BaseTheme(UI::ThemeId::Paper);
    rig.window.SetTheme(paper);
    rig.driver.Settle();
    const int32_t x = rig.Field().Bounds().x + 60;
    const int32_t y = rig.Field().Bounds().y;
    CHECK(rig.Pixel(x, y) == Rgb(paper.accent));
    CHECK(rig.Pixel(x, y + 13) == Rgb(paper.sunken));
    rig.window.SetTheme(UI::BaseTheme(UI::ThemeId::ContrastDark));
    rig.driver.Settle();
    CHECK(rig.Pixel(x, y + 1) == Rgb(UI::BaseTheme(UI::ThemeId::ContrastDark).accent));
    // The scroll follows the border's width.
    rig.Field().SetText(LongText);
    rig.driver.Settle();
    rig.window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
    rig.driver.Settle();
    const Rectangle caret = rig.Field().CaretRectangle();
    CHECK(caret.x + 1 <= 9 + (rig.Field().Bounds().width - 18));
}

namespace
{

// A widget that, from inside its field's callbacks, removes the field from its parent.
struct Remover
{
    UI::Widget* parent = nullptr;
    UI::TextField* field = nullptr;
    std::unique_ptr<UI::Widget> held;
    int calls = 0;

    void Remove()
    {
        ++calls;
        std::unique_ptr<UI::Widget> removed = parent->Remove(*field);
        // During a dispatch the root keeps it alive and hands back nothing.
        CHECK(removed == nullptr);
    }
};

} // namespace

TEST_CASE("ui text field callbacks may remove the field", "[ui]")
{
    {
        Rig rig({200, 60});
        rig.Focus();
        Remover remover{rig.box, &rig.Field(), nullptr, 0};
        rig.Field().SetOnChanged([&] { remover.Remove(); });
        rig.driver.Type("a");
        CHECK(remover.calls == 1);
        CHECK(rig.box->ChildCount() == 0);
        CHECK(rig.window.Focus() == nullptr);
        uint64_t deadline = 0;
        CHECK_FALSE(rig.window.NextTimerDeadline(&deadline));
        rig.driver.Type("b");
        rig.driver.Advance(2000);
        rig.driver.Settle();
        CHECK(remover.calls == 1);
    }
    {
        Rig rig({200, 60});
        rig.Focus();
        Remover remover{rig.box, &rig.Field(), nullptr, 0};
        rig.Field().SetOnActivated([&] { remover.Remove(); });
        rig.driver.Type("a");
        rig.driver.Tap(UI::KeyEnter);
        CHECK(remover.calls == 1);
        CHECK(rig.box->ChildCount() == 0);
        rig.driver.Advance(2000);
        rig.driver.Settle();
    }
    {
        // A drag with its timer running when the field goes.
        Rig rig({160, 60});
        rig.Focus();
        rig.Field().SetText(LongText);
        rig.Field().SetCaret(0);
        rig.driver.Press(rig.BoundaryX(0, 1), 21);
        rig.driver.Move(300, 21);
        auto removed = rig.box->Remove(rig.Field());
        REQUIRE(removed != nullptr);
        uint64_t deadline = 0;
        CHECK_FALSE(rig.window.NextTimerDeadline(&deadline));
        rig.driver.Advance(2000);
        rig.driver.Release(300, 21);
    }
    {
        // A paste, a cut and a click that change the text each call the callback once.
        Rig rig({200, 60});
        rig.Focus();
        int changed = 0;
        rig.Field().SetOnChanged([&] { ++changed; });
        UI::Clipboard::Set("xyz");
        rig.driver.Tap(KeyV, Control);
        rig.driver.Tap(KeyA, Control);
        rig.driver.Tap(KeyX, Control);
        rig.driver.Click(30, 21);
        CHECK(changed == 2);
        rig.Field().SetText("programmatic");
        CHECK(changed == 2);
    }
}

TEST_CASE("ui text field selection and its look follow focus", "[ui]")
{
    Rig rig({200, 100}, 2);
    UI::TextField& first = rig.Field(0);
    first.SetText("select me");
    first.SelectAll();
    rig.Focus(0);
    const int32_t x = first.Bounds().x + rig.ContentLeft() + 2;
    const int32_t y = first.Bounds().y + TextTop;
    CHECK(rig.Pixel(x, y) == Rgb(rig.theme.accent_soft));
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Settle();
    // The selection is kept but not drawn in an unfocused field.
    CHECK(first.Buffer().HasSelection());
    CHECK(rig.Pixel(x, y) == Rgb(rig.theme.sunken));
    rig.ExpectCleanPaint();
}

TEST_CASE("ui label measures and draws in its type role and tone", "[ui]")
{
    UITest::UseSystemFonts();
    for (const UI::TypeRole role : {UI::TypeRole::Body, UI::TypeRole::Heading, UI::TypeRole::Title,
                                    UI::TypeRole::Display, UI::TypeRole::Mono})
    {
        UI::Label label("Quick fox", role);
        const Graphics::Font& font = UI::FontOf(role);
        CHECK(label.Measure(UI::Unbounded).width == font.MeasureText("Quick fox"));
        CHECK(label.Measure(UI::Unbounded).height == font.LineHeight());
        CHECK(label.Measure(10).height == font.LineHeight());
    }
    UI::Label label("name");
    CHECK(label.GetRole() == UI::Role::Label);
    const UI::Widget& widget = label;
    CHECK(widget.Label() == "name");
    label.SetText("other");
    CHECK(widget.Label() == "other");
    CHECK(label.Text() == "other");
    UI::Label empty;
    CHECK(empty.Measure(UI::Unbounded).width == 0);
}

namespace
{

class Backdrop : public UI::Widget
{
public:
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const Rectangle bounds = Bounds();
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, context.theme.accent);
    }
};

bool HasColor(const UITest::Driver& driver, Graphics::Color color, const Rectangle& area)
{
    for (int32_t y = area.y; y < area.y + area.height; ++y)
    {
        for (int32_t x = area.x; x < area.x + area.width; ++x)
        {
            if (driver.host.Compose().PixelAt(x, y) == (color & Graphics::ColorMask))
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TEST_CASE("ui label draws each tone from the theme and follows a theme change", "[ui]")
{
    const UI::Tone tones[] = {UI::Tone::Text, UI::Tone::Muted, UI::Tone::Accent, UI::Tone::Ok,
                              UI::Tone::Warn, UI::Tone::Bad,   UI::Tone::Info};
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        UITest::UseSystemFonts();
        UI::OffscreenHost host({120, 40});
        UI::Window window(host);
        Driver driver(host, window);
        window.SetTheme(UI::BaseTheme(static_cast<UI::ThemeId>(index)));
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        UI::Label* label = nullptr;
        {
            auto made = std::make_unique<UI::Label>("WWWW");
            label = made.get();
            column->Add(std::move(made));
        }
        window.GetRoot().SetContent(std::move(column));
        for (const UI::Tone tone : tones)
        {
            label->SetTone(tone);
            driver.Settle();
            const UI::Theme& theme = window.GetRoot().GetTheme();
            CHECK(HasColor(driver, UI::ToneColor(theme, tone), {0, 0, 120, 16}));
            CHECK(UI::ToneColor(theme, tone) != UI::ToneColor(theme, tone == UI::Tone::Text
                                                                         ? UI::Tone::Muted
                                                                         : UI::Tone::Text));
        }
        label->SetTone(UI::Tone::Bad);
        driver.Settle();
        window.SetTheme(UI::BaseTheme(static_cast<UI::ThemeId>((index + 1) % UI::ThemeCount)));
        driver.Settle();
        CHECK(HasColor(driver, window.GetRoot().GetTheme().bad, {0, 0, 120, 16}));
    }
}

TEST_CASE("ui label cuts one line with an ellipsis and wraps on request", "[ui]")
{
    UITest::UseSystemFonts();
    const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body);
    UI::Label label("The quick brown fox jumps over the lazy dog");
    label.Arrange({0, 0, 60, 16});
    CHECK(label.Lines(60).size() == 1);

    label.SetWrapping(true);
    for (const int32_t width : {40, 60, 100, 200, 400, 1000})
    {
        const std::vector<UI::Label::Line> lines = label.Lines(width);
        INFO("width " << width);
        std::string joined;
        for (const UI::Label::Line& line : lines)
        {
            const std::string piece = label.Text().substr(line.begin, line.end - line.begin);
            CHECK(font.MeasureText(piece.c_str()) <= width);
            CHECK(piece.empty() == false);
            CHECK(piece.front() != ' ');
            CHECK(piece.back() != ' ');
            joined += piece + " ";
        }
        CHECK(joined == label.Text() + " ");
        CHECK(label.Measure(width).height == static_cast<int32_t>(lines.size()) * font.LineHeight());
        CHECK(label.Measure(width).width <= width);
    }
    CHECK(label.Lines(1000).size() == 1);
    CHECK(label.Lines(40).size() > label.Lines(100).size());

    // A word longer than the line breaks anywhere; newlines break always.
    UI::Label long_word("abcdefghijklmnopqrstuvwxyz", UI::TypeRole::Body, UI::Tone::Text);
    long_word.SetWrapping(true);
    const std::vector<UI::Label::Line> pieces = long_word.Lines(50);
    CHECK(pieces.size() > 1);
    size_t at = 0;
    for (const UI::Label::Line& line : pieces)
    {
        CHECK(line.begin == at);
        CHECK(font.MeasureText(long_word.Text().substr(line.begin, line.end - line.begin).c_str()) <= 50);
        at = line.end;
    }
    CHECK(at == long_word.Text().size());
    UI::Label lines("one\ntwo\n\nfour");
    lines.SetWrapping(true);
    CHECK(lines.Lines(UI::Unbounded).size() == 4);
    CHECK(lines.Lines(500).size() == 4);
    CHECK(lines.Measure(UI::Unbounded).height == 4 * font.LineHeight());
    UI::Label one("one\ntwo");
    CHECK(one.Lines(500).size() == 1);
    CHECK(one.Measure(500).height == font.LineHeight());
    // Width 0 and a single glyph wider than the line still make progress.
    UI::Label narrow("ab cd");
    narrow.SetWrapping(true);
    CHECK(narrow.Lines(0).size() >= 2);
    CHECK(narrow.Lines(1).size() >= 2);
}

TEST_CASE("ui label ellipsis stays inside its bounds", "[ui]")
{
    UITest::UseSystemFonts();
    UI::OffscreenHost host({100, 40});
    UI::Window window(host);
    Driver driver(host, window);
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    auto made = std::make_unique<UI::Label>("A long label that does not fit in the window");
    UI::Label* label = made.get();
    column->Add(std::move(made));
    window.GetRoot().SetContent(std::move(column));
    driver.Settle();
    CHECK(label->Bounds().width == 100);
    // Narrower than the text: ends with the ellipsis glyph, and nothing is drawn below.
    for (int32_t y = 16; y < 40; ++y)
    {
        for (int32_t x = 0; x < 100; ++x)
        {
            CHECK(host.Compose().PixelAt(x, y) == (window.GetRoot().GetTheme().surface & Graphics::ColorMask));
        }
    }
    CHECK(HasColor(driver, window.GetRoot().GetTheme().text, {0, 0, 100, 16}));
}

TEST_CASE("ui clipboard holds one text for the process", "[ui]")
{
    UI::Clipboard::Clear();
    CHECK(UI::Clipboard::Empty());
    CHECK(UI::Clipboard::Get().empty());
    UI::Clipboard::Set("text");
    CHECK_FALSE(UI::Clipboard::Empty());
    CHECK(UI::Clipboard::Get() == "text");
    UI::Clipboard::Set("");
    CHECK(UI::Clipboard::Empty());
    UI::Clipboard::Set("again");
    UI::Clipboard::Clear();
    CHECK(UI::Clipboard::Empty());
}

namespace
{

// The sheets' pins, in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta,
// ContrastDark, ContrastLight.
constexpr uint32_t TextFieldPins[UI::ThemeCount] = {0x5584cbca, 0x595212ef, 0xc4bff7b9, 0x4accb826,
                                                    0x379e5feb, 0x2f1c19f1, 0xa2c07331, 0x82e49eba};
constexpr uint32_t LabelPins[UI::ThemeCount] = {0x68c9e6ac, 0x7c6f7397, 0x153804ad, 0xbbea97d9,
                                                0xab6b3406, 0x7b5382ec, 0x21b5f62d, 0xd71d07ef};

UITest::SheetCell FieldCell(const std::string& name, UI::Size size,
                            std::function<void(UI::Window&, UI::TextField&)> setup, bool focus)
{
    return {name, size,
            [setup = std::move(setup), focus](Driver& driver)
            {
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Margin, Margin, Margin, Margin});
                auto field = std::make_unique<UI::TextField>(driver.window);
                UI::TextField* raw = field.get();
                column->Add(std::move(field));
                driver.window.GetRoot().SetContent(std::move(column));
                setup(driver.window, *raw);
                driver.Settle();
                if (focus)
                {
                    driver.window.SetFocus(raw, UI::FocusSource::Keyboard);
                }
            }};
}

std::vector<UITest::SheetCell> TextFieldCells()
{
    const UI::Size plain{230, 42};
    const UI::Size tall{230, 68};
    return {
        FieldCell("placeholder", plain, [](UI::Window&, UI::TextField& f)
                  { f.SetPlaceholder("Search files"); }, false),
        FieldCell("text", plain, [](UI::Window&, UI::TextField& f) { f.SetText("feather"); }, false),
        FieldCell("focused empty", plain, [](UI::Window&, UI::TextField& f)
                  { f.SetPlaceholder("Search files"); }, true),
        FieldCell("focused caret", plain, [](UI::Window&, UI::TextField& f) { f.SetText("feather"); },
                  true),
        FieldCell("selection", plain,
                  [](UI::Window&, UI::TextField& f)
                  {
                      f.SetText("feather");
                      f.SetCaret(2);
                      f.SetCaret(5, true);
                  },
                  true),
        FieldCell("scrolled to the end", plain,
                  [](UI::Window&, UI::TextField& f) { f.SetText(LongText); }, true),
        FieldCell("scrolled in the middle", plain,
                  [](UI::Window&, UI::TextField& f)
                  {
                      f.SetText(LongText);
                      f.SetCaret(24);
                      f.SetCaret(31, true);
                  },
                  true),
        FieldCell("multi-byte", plain,
                  [](UI::Window&, UI::TextField& f) { f.SetText("a\xC3\xB1\xE2\x82\xAC x"); }, false),
        FieldCell("error", tall,
                  [](UI::Window&, UI::TextField& f)
                  {
                      f.SetText("bad name/");
                      f.SetError("Names can't contain a slash.");
                  },
                  false),
        FieldCell("error focused", tall,
                  [](UI::Window&, UI::TextField& f)
                  {
                      f.SetText("bad name/");
                      f.SetError("Names can't contain a slash.");
                  },
                  true),
        FieldCell("disabled", plain,
                  [](UI::Window&, UI::TextField& f)
                  {
                      f.SetText("feather");
                      f.SetEnabled(false);
                  },
                  false),
        FieldCell("disabled placeholder", plain,
                  [](UI::Window&, UI::TextField& f)
                  {
                      f.SetPlaceholder("Search files");
                      f.SetEnabled(false);
                  },
                  false),
        FieldCell("read-only", plain,
                  [](UI::Window&, UI::TextField& f)
                  {
                      f.SetText("/home/feather");
                      f.SetReadOnly(true);
                  },
                  true),
    };
}

UITest::SheetCell LabelCell(const std::string& name, UI::Size size,
                            std::function<void(UI::Box&)> setup)
{
    return {name, size,
            [setup = std::move(setup)](Driver& driver)
            {
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Margin, Margin, Margin, Margin});
                column->SetSpacing(4);
                setup(*column);
                driver.window.GetRoot().SetContent(std::move(column));
            }};
}

std::vector<UITest::SheetCell> LabelCells()
{
    std::vector<UITest::SheetCell> cells;
    cells.push_back(LabelCell("type roles", {230, 150},
                              [](UI::Box& box)
                              {
                                  box.Add(std::make_unique<UI::Label>("Display 32", UI::TypeRole::Display));
                                  box.Add(std::make_unique<UI::Label>("Title 24", UI::TypeRole::Title));
                                  box.Add(std::make_unique<UI::Label>("Heading 20", UI::TypeRole::Heading));
                                  box.Add(std::make_unique<UI::Label>("Body 16"));
                                  box.Add(std::make_unique<UI::Label>("mono 16 $ ls /bin", UI::TypeRole::Mono));
                              }));
    cells.push_back(LabelCell("tones", {230, 150},
                              [](UI::Box& box)
                              {
                                  box.Add(std::make_unique<UI::Label>("Text", UI::TypeRole::Body, UI::Tone::Text));
                                  box.Add(std::make_unique<UI::Label>("Muted", UI::TypeRole::Body, UI::Tone::Muted));
                                  box.Add(std::make_unique<UI::Label>("Accent", UI::TypeRole::Body, UI::Tone::Accent));
                                  box.Add(std::make_unique<UI::Label>("OK", UI::TypeRole::Body, UI::Tone::Ok));
                                  box.Add(std::make_unique<UI::Label>("Warning", UI::TypeRole::Body, UI::Tone::Warn));
                                  box.Add(std::make_unique<UI::Label>("Error", UI::TypeRole::Body, UI::Tone::Bad));
                                  box.Add(std::make_unique<UI::Label>("Info", UI::TypeRole::Body, UI::Tone::Info));
                              }));
    cells.push_back(LabelCell("on accent", {230, 40},
                              [](UI::Box& box)
                              {
                                  auto stack = std::make_unique<UI::Stack>();
                                  stack->Add(std::make_unique<Backdrop>());
                                  stack->Add(std::make_unique<UI::Label>(" On accent", UI::TypeRole::Body,
                                                                         UI::Tone::OnAccent));
                                  box.Add(std::move(stack));
                              }));
    cells.push_back(LabelCell("ellipsis", {120, 40},
                              [](UI::Box& box)
                              {
                                  box.Add(std::make_unique<UI::Label>(
                                      "A name that is much too long for its place"));
                              }));
    cells.push_back(LabelCell("wrapped", {230, 110},
                              [](UI::Box& box)
                              {
                                  auto label = std::make_unique<UI::Label>(
                                      "Each theme comes as a dark and light pair. Choose one to try "
                                      "it on the live desktop.\nSecond paragraph.",
                                      UI::TypeRole::Body, UI::Tone::Muted);
                                  label->SetWrapping(true);
                                  box.Add(std::move(label));
                              }));
    return cells;
}

} // namespace

TEST_CASE("ui text field sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("text-field", TextFieldPins, TextFieldCells());
}

TEST_CASE("ui label sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("label", LabelPins, LabelCells());
}
