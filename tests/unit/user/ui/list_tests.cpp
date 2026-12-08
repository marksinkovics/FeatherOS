#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/fonts.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;
constexpr uint16_t KeyKeypadEnter = 96;

constexpr int32_t Origin = 20;

uint32_t Rgb(Graphics::Color color)
{
    return color & Graphics::ColorMask;
}

void LoadTestArt()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

// A window holding a list at (20, 20), as wide as the window less the margins.
class Rig
{
public:
    explicit Rig(UI::ThemeId id = UI::ThemeId::Dusk, UI::Size size = {220, 220})
        : host(size), window(host), driver(host, window), theme(UI::BaseTheme(id))
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Origin, Origin, Origin, Origin});
        auto list = std::make_unique<UI::ListView>(window);
        view = list.get();
        column->Add(std::move(list));
        window.GetRoot().SetContent(std::move(column));
    }

    void Fill(std::initializer_list<const char*> names = {"home", "system", "notes.txt", "tmp"})
    {
        for (const char* name : names)
        {
            view->AddItem(name);
        }
        driver.Settle();
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    uint32_t Surface() const
    {
        return Rgb(theme.surface);
    }

    // A row's rectangle in window coordinates.
    Rectangle Row(size_t index) const
    {
        const Rectangle bounds = view->Bounds();
        const Rectangle row = view->RowRectangle(index);
        return {bounds.x + row.x, bounds.y + row.y, row.width, row.height};
    }

    void ClickRow(size_t index)
    {
        const Rectangle row = Row(index);
        driver.Click(row.x + 20, row.y + 12);
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::ListView* view = nullptr;
};

bool HasColor(const Rig& rig, const Rectangle& area, uint32_t color)
{
    for (int32_t y = area.y; y < area.y + area.height; ++y)
    {
        for (int32_t x = area.x; x < area.x + area.width; ++x)
        {
            if (rig.Pixel(x, y) == color)
            {
                return true;
            }
        }
    }
    return false;
}

int32_t Distance(uint32_t a, uint32_t b)
{
    int32_t sum = 0;
    for (const int shift : {0, 8, 16})
    {
        sum += std::abs(static_cast<int32_t>((a >> shift) & 0xFF) - static_cast<int32_t>((b >> shift) & 0xFF));
    }
    return sum;
}

// Whether some pixel of `area` is nearer to `ink` than `background` is: something was drawn there
// in that colour, anti-aliased or not.
bool Inked(const Rig& rig, const Rectangle& area, uint32_t ink, uint32_t background)
{
    for (int32_t y = area.y; y < area.y + area.height; ++y)
    {
        for (int32_t x = area.x; x < area.x + area.width; ++x)
        {
            if (Distance(rig.Pixel(x, y), ink) < Distance(background, ink) / 2)
            {
                return true;
            }
        }
    }
    return false;
}

// A list in a scroll view of its own, in a window of the same margins.
class ScrollRig
{
public:
    explicit ScrollRig(UI::Size view_size = {180, 120})
        : host({220, 220}), window(host), driver(host, window),
          theme(UI::BaseTheme(UI::ThemeId::Dusk))
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Origin, Origin, Origin, Origin});
        auto scroll = std::make_unique<UI::ScrollView>();
        UI::LayoutParams params;
        params.align = UI::Align::Start;
        scroll->SetLayout(params);
        scroll->SetPreferredSize(view_size);
        auto list = std::make_unique<UI::ListView>(window);
        view = list.get();
        scroll->SetContent(std::move(list));
        scroll_view = scroll.get();
        column->Add(std::move(scroll));
        window.GetRoot().SetContent(std::move(column));
    }

    void Fill(size_t count)
    {
        for (size_t index = 0; index < count; ++index)
        {
            view->AddItem("Row " + std::to_string(index));
        }
        driver.Settle();
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::ListView* view = nullptr;
    UI::ScrollView* scroll_view = nullptr;
};

} // namespace

TEST_CASE("ui list size: 24 px rows in a 4 px inset", "[ui]")
{
    Rig rig;
    CHECK(rig.view->Measure(UI::Unbounded).height == 8);
    CHECK(rig.view->Measure(100) == UI::Size{100, 8});
    rig.Fill({"one", "two", "three"});
    CHECK(rig.view->Measure(UI::Unbounded).height == 8 + 3 * 24);
    CHECK(rig.view->Bounds().height == 8 + 3 * 24);
    CHECK(rig.view->Bounds().width == 220 - 2 * Origin);
    for (size_t index = 0; index < 3; ++index)
    {
        const Rectangle row = rig.view->RowRectangle(index);
        CHECK(row.x == 4);
        CHECK(row.y == 4 + 24 * static_cast<int32_t>(index));
        CHECK(row.width == rig.view->Bounds().width - 8);
        CHECK(row.height == 24);
    }
    // The natural width is the widest text plus the row's and the box's padding.
    const int32_t widest = UI::FontOf(UI::TypeRole::Body).MeasureText("three");
    CHECK(rig.view->Measure(UI::Unbounded).width == 8 + 16 + widest);
    CHECK(rig.view->GetRole() == UI::Role::List);
    static_assert(UI::ListView::MaximumItems * 24 + 8 <= static_cast<size_t>(INT32_MAX));
}

TEST_CASE("ui list rows are found by y", "[ui]")
{
    Rig rig;
    rig.Fill({"a", "b", "c"});
    CHECK(rig.view->RowAt(0) == UI::ListView::None);
    CHECK(rig.view->RowAt(3) == UI::ListView::None);
    CHECK(rig.view->RowAt(4) == 0);
    CHECK(rig.view->RowAt(27) == 0);
    CHECK(rig.view->RowAt(28) == 1);
    CHECK(rig.view->RowAt(75) == 2);
    CHECK(rig.view->RowAt(76) == UI::ListView::None);
    CHECK(rig.view->RowAt(-5) == UI::ListView::None);
    CHECK(rig.view->RowAt(INT32_MAX) == UI::ListView::None);
}

TEST_CASE("ui list look: the box, the selected row and the text from the tokens, every theme",
          "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        Rig rig(static_cast<UI::ThemeId>(index));
        rig.Fill({"home", "system", "notes.txt"});
        rig.view->SetSelected(1);
        rig.driver.Settle();
        const UI::Theme& theme = rig.theme;
        const Rectangle bounds = rig.view->Bounds();
        const int32_t border = theme.family == UI::Family::HighContrast ? UI::ContrastBorderWidth : 1;
        const int32_t middle = bounds.y + bounds.height / 2;
        // The border, then `sunken` inside it, in the padding.
        for (int32_t step = 0; step < border; ++step)
        {
            CHECK(rig.Pixel(bounds.x + step, middle) == Rgb(theme.line));
            CHECK(rig.Pixel(bounds.x + bounds.width - 1 - step, middle) == Rgb(theme.line));
            CHECK(rig.Pixel(bounds.x + bounds.width / 2, bounds.y + step) == Rgb(theme.line));
            CHECK(rig.Pixel(bounds.x + bounds.width / 2, bounds.y + bounds.height - 1 - step) ==
                  Rgb(theme.line));
        }
        CHECK(rig.Pixel(bounds.x + border, middle) == Rgb(theme.sunken));
        CHECK(rig.Pixel(bounds.x + 3, bounds.y + 30) == Rgb(theme.sunken));
        // The rounded outer corner shows the surface.
        CHECK(rig.Pixel(bounds.x, bounds.y) == rig.Surface());
        // The selected row is `accent` with `on_accent` text, and only it.
        const Rectangle selected = rig.Row(1);
        CHECK(rig.Pixel(selected.x + 2, selected.y + 12) == Rgb(theme.accent));
        CHECK(rig.Pixel(selected.x + selected.width - 3, selected.y + 12) == Rgb(theme.accent));
        CHECK(rig.Pixel(selected.x + selected.width / 2, selected.y) == Rgb(theme.accent));
        CHECK(rig.Pixel(selected.x + selected.width / 2, selected.y + 23) == Rgb(theme.accent));
        CHECK(HasColor(rig, selected, Rgb(theme.on_accent)));
        for (const size_t other : {size_t{0}, size_t{2}})
        {
            const Rectangle row = rig.Row(other);
            CHECK(rig.Pixel(row.x + 2, row.y + 12) == Rgb(theme.sunken));
            CHECK(HasColor(rig, row, Rgb(theme.text)));
            CHECK_FALSE(HasColor(rig, row, Rgb(theme.accent)));
            if (Rgb(theme.on_accent) != Rgb(theme.text) && Rgb(theme.on_accent) != Rgb(theme.sunken))
            {
                CHECK_FALSE(HasColor(rig, row, Rgb(theme.on_accent)));
            }
        }
        if (Rgb(theme.on_accent) != Rgb(theme.text))
        {
            CHECK_FALSE(HasColor(rig, selected, Rgb(theme.text)));
        }
        // Rows at the ends keep the 4 px inset: nothing of the selection reaches the border.
        rig.view->SetSelected(0);
        rig.driver.Settle();
        const Rectangle first = rig.Row(0);
        CHECK(first.x - bounds.x == 4);
        CHECK(first.y - bounds.y == 4);
        CHECK(rig.Pixel(bounds.x + 3, first.y + 12) == Rgb(theme.sunken));
        CHECK(rig.Pixel(first.x + 20, bounds.y + 3) == Rgb(theme.sunken));
    }
}

TEST_CASE("ui list hover highlights the row under the pointer as the selection is", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        Rig rig(static_cast<UI::ThemeId>(index));
        rig.Fill();
        rig.view->SetSelected(0);
        rig.driver.Settle();
        const UI::Theme& theme = rig.theme;
        const Rectangle row = rig.Row(2);
        const Rectangle middle = rig.Row(1);
        const std::vector<uint32_t> before = rig.driver.Pixels();
        CHECK(rig.Pixel(row.x + 4, row.y + 12) == Rgb(theme.sunken));
        rig.driver.Enter(row.x + 20, row.y + 12);
        rig.driver.Move(row.x + 20, row.y + 12);
        rig.driver.Settle();
        CHECK(rig.Pixel(row.x + row.width / 2, row.y + 12) != Rgb(theme.sunken));
        CHECK(rig.Pixel(row.x + 4, row.y + 12) == Rgb(theme.accent));
        // The selection stays, a row between is untouched, and nothing is selected by it.
        CHECK(rig.Pixel(rig.Row(0).x + 4, rig.Row(0).y + 12) == Rgb(theme.accent));
        CHECK(rig.Pixel(middle.x + 4, middle.y + 12) == Rgb(theme.sunken));
        CHECK(rig.view->Selected() == 0);
        // Moving to another row moves it; leaving the list ends it.
        rig.driver.Move(middle.x + 20, middle.y + 12);
        rig.driver.Settle();
        CHECK(rig.Pixel(middle.x + 4, middle.y + 12) == Rgb(theme.accent));
        CHECK(rig.Pixel(row.x + 4, row.y + 12) == Rgb(theme.sunken));
        rig.driver.Leave();
        rig.driver.Settle();
        CHECK(rig.driver.Pixels() == before);
    }
}

TEST_CASE("ui list rows carry a 14 px glyph before the text, in the text's colour", "[ui]")
{
    Rig rig;
    rig.view->AddItem("folder", UI::GlyphId::Folder);
    rig.view->AddItem("plain");
    rig.driver.Settle();
    rig.view->SetSelected(0);
    rig.driver.Settle();
    const Rectangle first = rig.Row(0);
    const Rectangle second = rig.Row(1);
    // The glyph occupies x = 8 .. 22 of the row; the text starts at 30. The plain row's text
    // starts at 8.
    const Rectangle glyph_area{first.x + 8, first.y + 5, 14, 14};
    CHECK(Inked(rig, glyph_area, Rgb(rig.theme.on_accent), Rgb(rig.theme.accent)));
    CHECK(HasColor(rig, {first.x + 30, first.y, 40, 24}, Rgb(rig.theme.on_accent)));
    CHECK_FALSE(HasColor(rig, {first.x, first.y, 8, 24}, Rgb(rig.theme.on_accent)));
    CHECK(HasColor(rig, {second.x + 8, second.y + 2, 20, 20}, Rgb(rig.theme.text)));
    rig.view->SetSelected(1);
    rig.driver.Settle();
    CHECK(Inked(rig, glyph_area, Rgb(rig.theme.text), Rgb(rig.theme.sunken)));
    const int32_t plain = UI::FontOf(UI::TypeRole::Body).MeasureText("plain");
    const int32_t folder = UI::FontOf(UI::TypeRole::Body).MeasureText("folder");
    CHECK(rig.view->Measure(UI::Unbounded).width == 24 + std::max(plain, folder + 22));
}

TEST_CASE("ui list text is cut with an ellipsis inside the row's padding", "[ui]")
{
    Rig rig(UI::ThemeId::Dusk, {120, 120});
    rig.view->AddItem("a very long file name that does not fit.txt");
    rig.driver.Settle();
    const Rectangle row = rig.Row(0);
    for (int32_t y = row.y; y < row.y + row.height; ++y)
    {
        for (int32_t x = row.x + row.width - 8; x < row.x + row.width; ++x)
        {
            CHECK(rig.Pixel(x, y) == Rgb(rig.theme.sunken));
        }
    }
    CHECK(HasColor(rig, {row.x + row.width - 30, row.y, 22, 24}, Rgb(rig.theme.text)));
}

TEST_CASE("ui list: a click selects the row, tells the callback and takes the focus", "[ui]")
{
    Rig rig;
    rig.Fill();
    std::vector<size_t> changes;
    rig.view->SetOnChanged([&changes](size_t index) { changes.push_back(index); });
    rig.ClickRow(2);
    CHECK(rig.view->Selected() == 2);
    CHECK(changes == std::vector<size_t>{2});
    CHECK(rig.window.Focus() == rig.view);
    CHECK_FALSE(rig.window.FocusRingShown());
    rig.ClickRow(2);
    CHECK(changes.size() == 1);
    rig.ClickRow(0);
    CHECK(rig.view->Selected() == 0);
    CHECK(changes == std::vector<size_t>{2, 0});
    // The right and middle buttons select nothing.
    const Rectangle row = rig.Row(3);
    for (const UI::Button button : {UI::Button::Right, UI::Button::Middle})
    {
        UI::HostEvent press =
            Driver::Pointer(UI::HostEventKind::PointerButton, row.x + 20, row.y + 12);
        press.button = button;
        press.pressed = true;
        rig.driver.Send(press);
        press.pressed = false;
        rig.driver.Send(press);
    }
    CHECK(rig.view->Selected() == 0);
}

TEST_CASE("ui list: a click on empty space keeps the selection and takes the focus", "[ui]")
{
    Rig rig(UI::ThemeId::Dusk, {220, 260});
    rig.Fill({"one", "two"});
    UI::LayoutParams params;
    params.stretch = 1;
    rig.view->SetLayout(params);
    rig.driver.Settle();
    REQUIRE(rig.view->Bounds().height > 8 + 2 * 24 + 30);
    rig.view->SetSelected(1);
    std::vector<size_t> changes;
    rig.view->SetOnChanged([&changes](size_t index) { changes.push_back(index); });
    const Rectangle bounds = rig.view->Bounds();
    // Below the last row, in the left padding, on the border, and right of the rows' end.
    for (const UI::Point point :
         {UI::Point{bounds.x + 40, bounds.y + 8 + 2 * 24 + 10}, UI::Point{bounds.x + 2, bounds.y + 30},
          UI::Point{bounds.x, bounds.y + 30}, UI::Point{bounds.x + bounds.width - 2, bounds.y + 30},
          UI::Point{bounds.x + 40, bounds.y + 1}})
    {
        rig.window.SetFocus(nullptr);
        rig.driver.Click(point.x, point.y);
        CHECK(rig.view->Selected() == 1);
        CHECK(rig.window.Focus() == rig.view);
    }
    CHECK(changes.empty());
}

TEST_CASE("ui list keys: arrows, Home and End, from none and at the ends", "[ui]")
{
    Rig rig;
    rig.Fill();
    std::vector<size_t> changes;
    rig.view->SetOnChanged([&changes](size_t index) { changes.push_back(index); });
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() == rig.view);
    CHECK(rig.window.FocusRingShown());
    CHECK(rig.view->Selected() == UI::ListView::None);
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->Selected() == 0);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->Selected() == 3);
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->Selected() == 3);
    rig.driver.Tap(KeyUp);
    CHECK(rig.view->Selected() == 2);
    rig.driver.Tap(KeyHome);
    CHECK(rig.view->Selected() == 0);
    rig.driver.Tap(KeyUp);
    CHECK(rig.view->Selected() == 0);
    rig.driver.Tap(KeyEnd);
    CHECK(rig.view->Selected() == 3);
    CHECK(changes == std::vector<size_t>{0, 1, 2, 3, 2, 0, 3});
    // From none, Up starts at the end.
    rig.view->SetSelected(UI::ListView::None);
    rig.driver.Tap(KeyUp);
    CHECK(rig.view->Selected() == 3);
    // A held key repeats.
    rig.driver.Key(KeyUp, UI::KeyAction::Press);
    rig.driver.Key(KeyUp, UI::KeyAction::Repeat);
    rig.driver.Key(KeyUp, UI::KeyAction::Release);
    CHECK(rig.view->Selected() == 1);
    // Control, Alt and Super are something else; Page Down is not the list's.
    rig.driver.Tap(KeyDown, UI::Mask(UI::Modifier::Control));
    rig.driver.Tap(KeyHome, UI::Mask(UI::Modifier::Alt));
    rig.driver.Tap(KeyPageDown);
    CHECK(rig.view->Selected() == 1);
    // The list is one Tab stop and keeps the focus on arrows.
    CHECK(rig.window.Focus() == rig.view);
}

TEST_CASE("ui list: Enter and a double click activate", "[ui]")
{
    Rig rig;
    rig.Fill();
    std::vector<size_t> activated;
    std::vector<size_t> changes;
    rig.view->SetOnActivated([&activated](size_t index) { activated.push_back(index); });
    rig.view->SetOnChanged([&changes](size_t index) { changes.push_back(index); });
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Tap(UI::KeyEnter);
    CHECK(activated.empty());
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(UI::KeyEnter);
    CHECK(activated == std::vector<size_t>{1});
    // A held Enter activates once; the keypad's too; the release does nothing.
    rig.driver.Key(UI::KeyEnter, UI::KeyAction::Press);
    rig.driver.Key(UI::KeyEnter, UI::KeyAction::Repeat);
    rig.driver.Key(UI::KeyEnter, UI::KeyAction::Release);
    CHECK(activated.size() == 2);
    rig.driver.Tap(KeyKeypadEnter);
    CHECK(activated.size() == 3);
    rig.driver.Tap(UI::KeyEnter, UI::Mask(UI::Modifier::Control));
    CHECK(activated.size() == 3);
    // One click selects, two activate; the second press is the one that counts.
    activated.clear();
    changes.clear();
    rig.ClickRow(3);
    CHECK(activated.empty());
    rig.ClickRow(3);
    CHECK(activated == std::vector<size_t>{3});
    CHECK(changes == std::vector<size_t>{3});
    // A double click on a row not selected before selects it and then activates it.
    rig.ClickRow(0);
    rig.ClickRow(0);
    CHECK(activated == std::vector<size_t>{3, 0});
    // A double click on the empty padding activates nothing.
    const Rectangle bounds = rig.view->Bounds();
    rig.driver.Click(bounds.x + 1, bounds.y + 30);
    rig.driver.Click(bounds.x + 1, bounds.y + 30);
    CHECK(activated.size() == 2);
}

TEST_CASE("ui list: SetSelected is quiet, out of range clears", "[ui]")
{
    Rig rig;
    rig.Fill();
    int calls = 0;
    rig.view->SetOnChanged([&calls](size_t) { ++calls; });
    rig.view->SetOnActivated([&calls](size_t) { ++calls; });
    rig.view->SetSelected(2);
    CHECK(rig.view->Selected() == 2);
    rig.view->SetSelected(2);
    rig.view->SetSelected(1);
    CHECK(rig.view->Selected() == 1);
    rig.view->SetSelected(4);
    CHECK(rig.view->Selected() == UI::ListView::None);
    rig.view->SetSelected(UI::ListView::None);
    rig.view->SetSelected(100);
    CHECK(rig.view->Selected() == UI::ListView::None);
    CHECK(calls == 0);
}

TEST_CASE("ui list type-ahead: a letter picks the next row that starts with it", "[ui]")
{
    Rig rig;
    rig.Fill({"Apple", "apricot", "Banana", "blueberry", "Cherry", "avocado"});
    std::vector<size_t> changes;
    rig.view->SetOnChanged([&changes](size_t index) { changes.push_back(index); });
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Type("b");
    CHECK(rig.view->Selected() == 2);
    // The same letter again goes on, wrapping round.
    rig.driver.Advance(1500);
    rig.driver.Type("b");
    CHECK(rig.view->Selected() == 3);
    rig.driver.Advance(1500);
    rig.driver.Type("B");
    CHECK(rig.view->Selected() == 2);
    rig.driver.Advance(1500);
    rig.driver.Type("c");
    CHECK(rig.view->Selected() == 4);
    // Quickly repeated: the buffer is "bb", which means the same as one letter again.
    rig.driver.Advance(1500);
    rig.driver.Type("bb");
    CHECK(rig.view->Selected() == 3);
    CHECK(changes == std::vector<size_t>{2, 3, 2, 4, 2, 3});
    // A letter with no row leaves the selection and is taken.
    rig.driver.Advance(1500);
    rig.driver.Type("z");
    CHECK(rig.view->Selected() == 3);
    // The row after the selection wraps to the front for a letter only the front has.
    rig.view->SetSelected(5);
    rig.driver.Advance(1500);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 0);
    rig.driver.Advance(1500);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 1);
    rig.driver.Advance(1500);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 5);
}

TEST_CASE("ui list type-ahead: more letters make a prefix, a second after the last ends it", "[ui]")
{
    Rig rig;
    rig.Fill({"Apple", "apricot", "Banana", "blueberry", "bluff", "Cherry", "avocado"});
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 0);
    rig.driver.Advance(600);
    rig.driver.Type("p");
    CHECK(rig.view->Selected() == 0);
    // 600 ms after the last letter, 1200 after the first: still one search.
    rig.driver.Advance(600);
    rig.driver.Type("r");
    CHECK(rig.view->Selected() == 1);
    rig.driver.Advance(999);
    rig.driver.Type("i");
    CHECK(rig.view->Selected() == 1);
    rig.driver.Advance(999);
    rig.driver.Type("x");
    CHECK(rig.view->Selected() == 1);
    // A second of quiet: a new search, from the selection.
    rig.driver.Advance(1000);
    rig.driver.Type("b");
    CHECK(rig.view->Selected() == 2);
    rig.driver.Advance(500);
    rig.driver.Type("l");
    CHECK(rig.view->Selected() == 3);
    rig.driver.Advance(500);
    rig.driver.Type("u");
    CHECK(rig.view->Selected() == 3);
    rig.driver.Advance(500);
    rig.driver.Type("f");
    CHECK(rig.view->Selected() == 4);
    // The current row is kept while it still matches the longer prefix.
    rig.driver.Advance(2000);
    rig.driver.Type("blu");
    CHECK(rig.view->Selected() == 3);
    rig.driver.Advance(1000);
    rig.driver.Type("c");
    CHECK(rig.view->Selected() == 5);
    rig.driver.Advance(1000);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 6);
}

TEST_CASE("ui list type-ahead ends at an arrow, a click and the loss of focus", "[ui]")
{
    Rig rig;
    rig.Fill({"alpha", "apple", "beta", "pear"});
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 0);
    // "a", an arrow, then "p": a search for "p", not for "ap".
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->Selected() == 1);
    rig.driver.Type("p");
    CHECK(rig.view->Selected() == 3);
    rig.view->SetSelected(0);
    rig.driver.Advance(2000);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 1);
    rig.ClickRow(0);
    rig.driver.Type("p");
    CHECK(rig.view->Selected() == 3);
    rig.driver.Advance(2000);
    rig.driver.Type("a");
    CHECK(rig.view->Selected() == 0);
    rig.driver.KeyFocus(false);
    rig.driver.KeyFocus(true);
    rig.driver.Type("p");
    CHECK(rig.view->Selected() == 3);
}

TEST_CASE("ui list type-ahead is by code point: non-ASCII, case folded", "[ui]")
{
    Rig rig;
    rig.Fill({"zebra", "\xC3\x89"
                       "clair",
              "\xC3\xA9"
              "clat",
              "\xC3\x9C"
              "nder",
              "\xCE\xA9"
              "mega",
              "\xD0\xAF"
              "blok",
              "\xC3\x83"
              "ngel",
              "\xC5\x81\xC3\xB3"
              "d\xC5\xBA",
              "Zulu"});
    rig.driver.Tap(UI::KeyTab);
    const auto type = [&](char32_t letter)
    {
        rig.driver.Advance(1500);
        CHECK(rig.view->OnText(letter));
    };
    // U+00C3 is the lead byte of É, é and Ü too: only a search by code point skips to row 6.
    rig.view->SetSelected(0);
    type(0xC3);
    CHECK(rig.view->Selected() == 6);
    type(0xC9);
    CHECK(rig.view->Selected() == 1);
    type(0xE9);
    CHECK(rig.view->Selected() == 2);
    type(0xC9);
    CHECK(rig.view->Selected() == 1);
    type(0xFC);
    CHECK(rig.view->Selected() == 3);
    type(0x3C9);
    CHECK(rig.view->Selected() == 4);
    type(0x44F);
    CHECK(rig.view->Selected() == 5);
    // Latin Extended-A, an odd upper case and its lower case.
    type(0x141);
    CHECK(rig.view->Selected() == 7);
    type(0x142);
    CHECK(rig.view->Selected() == 7);
    // ASCII still folds beside them.
    type('z');
    CHECK(rig.view->Selected() == 8);
    type('Z');
    CHECK(rig.view->Selected() == 0);
    // Replacement and astral characters are letters like any other, and match no plain text.
    type(0xFFFD);
    CHECK(rig.view->Selected() == 0);
    type(0x1F600);
    CHECK(rig.view->Selected() == 0);
}

TEST_CASE("ui list type-ahead takes printable text only", "[ui]")
{
    Rig rig;
    rig.Fill({"alpha", "beta"});
    CHECK_FALSE(rig.view->OnText(U' '));
    CHECK_FALSE(rig.view->OnText(U'\t'));
    CHECK_FALSE(rig.view->OnText(U'\n'));
    CHECK_FALSE(rig.view->OnText(0x7F));
    CHECK_FALSE(rig.view->OnText(0));
    CHECK(rig.view->OnText(U'b'));
    CHECK(rig.view->Selected() == 1);
    // A space in the middle of a search is part of it.
    Rig other;
    other.Fill({"new folder", "newest", "note"});
    CHECK(other.view->OnText(U'n'));
    CHECK(other.view->OnText(U'e'));
    CHECK(other.view->OnText(U'w'));
    CHECK(other.view->OnText(U' '));
    CHECK(other.view->Selected() == 0);
    CHECK(other.view->OnText(U'x'));
    CHECK(other.view->Selected() == 0);
    // An empty list takes nothing.
    Rig empty;
    CHECK_FALSE(empty.view->OnText(U'a'));
}

TEST_CASE("ui list type-ahead: a very long search stays bounded", "[ui]")
{
    Rig rig;
    rig.Fill({"alpha", "beta"});
    for (int index = 0; index < 500; ++index)
    {
        rig.view->OnText(U'a' + static_cast<char32_t>(index % 3));
    }
    CHECK(rig.view->Selected() < 2);
}

TEST_CASE("ui list removal: the selection follows its row or its place", "[ui]")
{
    Rig rig;
    rig.Fill({"a", "b", "c", "d", "e"});
    int calls = 0;
    rig.view->SetOnChanged([&calls](size_t) { ++calls; });
    rig.view->SetSelected(2);
    rig.view->RemoveItem(0);
    CHECK(rig.view->Selected() == 1);
    CHECK(rig.view->ItemText(1) == "c");
    rig.view->RemoveItem(3);
    CHECK(rig.view->Selected() == 1);
    // The selected row goes: its place is taken by the row after it.
    rig.view->RemoveItem(1);
    CHECK(rig.view->Selected() == 1);
    CHECK(rig.view->ItemText(1) == "d");
    // The last row goes while selected: the new last.
    rig.view->RemoveItem(1);
    CHECK(rig.view->Selected() == 0);
    CHECK(rig.view->ItemCount() == 1);
    rig.view->RemoveItem(0);
    CHECK(rig.view->Selected() == UI::ListView::None);
    CHECK(rig.view->ItemCount() == 0);
    // Nothing selected stays so; out of range is nothing.
    rig.Fill({"x", "y"});
    rig.view->RemoveItem(0);
    rig.view->RemoveItem(7);
    CHECK(rig.view->Selected() == UI::ListView::None);
    CHECK(rig.view->ItemCount() == 1);
    CHECK(calls == 0);
    rig.driver.Settle();
    CHECK(rig.view->Measure(UI::Unbounded).height == 8 + 24);
}

TEST_CASE("ui list removal of the last row moves the focus on and repaints", "[ui]")
{
    Rig rig;
    rig.Fill({"a", "b"});
    auto after = std::make_unique<UI::PushButton>("After");
    UI::PushButton* button = after.get();
    rig.window.GetRoot().Content()->Add(std::move(after));
    rig.driver.Settle();
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() == rig.view);
    rig.view->RemoveItem(0);
    rig.view->RemoveItem(0);
    rig.driver.Settle();
    CHECK(rig.window.Focus() == button);
    CHECK_FALSE(rig.view->Focusable());
    rig.view->AddItem("c");
    CHECK(rig.view->Focusable());
    rig.view->Clear();
    CHECK(rig.view->ItemCount() == 0);
    rig.driver.Settle();
}

TEST_CASE("ui list empty: a box and nothing else", "[ui]")
{
    Rig rig;
    rig.driver.Settle();
    CHECK_FALSE(rig.view->Focusable());
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == nullptr);
    rig.driver.Click(Origin + 5, Origin + 4);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(UI::KeyEnter);
    CHECK(rig.view->Selected() == UI::ListView::None);
    CHECK(rig.view->ItemText(0).empty());
    const Rectangle bounds = rig.view->Bounds();
    CHECK(bounds.height == 8);
    CHECK(rig.Pixel(bounds.x + 20, bounds.y + 4) == Rgb(rig.theme.sunken));
}

TEST_CASE("ui list disabled is faded, takes no click, key, focus or letter", "[ui]")
{
    Rig rig;
    rig.Fill();
    rig.view->SetSelected(1);
    rig.driver.Settle();
    const Rectangle row = rig.Row(1);
    const uint32_t enabled = rig.Pixel(row.x + 3, row.y + 12);
    rig.view->SetEnabled(false);
    rig.driver.Settle();
    const uint32_t faded = rig.Pixel(row.x + 3, row.y + 12);
    CHECK(faded != enabled);
    CHECK(faded != Rgb(rig.theme.sunken));
    int calls = 0;
    rig.view->SetOnChanged([&calls](size_t) { ++calls; });
    rig.view->SetOnActivated([&calls](size_t) { ++calls; });
    rig.ClickRow(3);
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(UI::KeyEnter);
    rig.driver.Type("t");
    CHECK(rig.window.Focus() == nullptr);
    CHECK(rig.view->Selected() == 1);
    CHECK(calls == 0);
    rig.view->SetEnabled(true);
    rig.ClickRow(3);
    CHECK(rig.view->Selected() == 3);
}

TEST_CASE("ui list: a callback may remove the list", "[ui]")
{
    const auto run = [](const std::function<void(Rig&)>& act, bool on_changed)
    {
        Rig rig;
        rig.Fill();
        UI::Widget* content = rig.window.GetRoot().Content();
        UI::ListView* view = rig.view;
        const auto remove = [&](size_t) { content->Remove(*view); };
        if (on_changed)
        {
            rig.view->SetOnChanged(remove);
        }
        else
        {
            rig.view->SetOnActivated(remove);
        }
        act(rig);
        rig.driver.Settle();
        CHECK(content->ChildCount() == 0);
        // Whatever follows reaches nothing.
        rig.driver.Tap(KeyDown);
        rig.driver.Type("a");
        rig.driver.Click(40, 40);
        rig.driver.Settle();
    };
    run([](Rig& rig) { rig.ClickRow(2); }, true);
    run(
        [](Rig& rig)
        {
            rig.driver.Tap(UI::KeyTab);
            rig.driver.Tap(KeyDown);
        },
        true);
    run(
        [](Rig& rig)
        {
            rig.driver.Tap(UI::KeyTab);
            rig.driver.Type("s");
        },
        true);
    run(
        [](Rig& rig)
        {
            rig.driver.Tap(UI::KeyTab);
            rig.driver.Tap(KeyEnd);
            rig.driver.Tap(UI::KeyEnter);
        },
        false);
    run(
        [](Rig& rig)
        {
            rig.ClickRow(1);
            rig.ClickRow(1);
        },
        false);
}

TEST_CASE("ui list: a callback may change the list", "[ui]")
{
    Rig rig;
    rig.Fill({"a", "b", "c", "d"});
    rig.view->SetOnChanged(
        [&](size_t index)
        {
            rig.view->RemoveItem(index);
            rig.view->AddItem("new");
            rig.view->SetSelected(0);
        });
    rig.ClickRow(2);
    rig.driver.Settle();
    CHECK(rig.view->ItemCount() == 4);
    CHECK(rig.view->Selected() == 0);
    rig.driver.Tap(UI::KeyTab);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    rig.driver.Settle();
    CHECK(rig.view->ItemCount() == 4);
}

TEST_CASE("ui list keeps its selection visible inside a scroll view", "[ui]")
{
    ScrollRig rig({180, 120});
    rig.Fill(200);
    REQUIRE(rig.scroll_view->VerticalBarShown());
    const int32_t viewport = rig.scroll_view->ViewportSize().height;
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() == rig.view);
    CHECK(rig.scroll_view->OffsetY() == 0);
    // Down through the first screen scrolls once the row passes the bottom.
    for (int index = 0; index < 10; ++index)
    {
        rig.driver.Tap(KeyDown);
        const UI::Rectangle row = rig.view->RowRectangle(rig.view->Selected());
        const int32_t offset = rig.scroll_view->OffsetY();
        CHECK(row.y - offset >= 0);
        CHECK(row.y + row.height - offset <= viewport);
    }
    // Exactly at the bottom edge once it scrolls: the row's bottom is the viewport's.
    CHECK(rig.scroll_view->OffsetY() ==
          rig.view->RowRectangle(rig.view->Selected()).y + 24 - viewport);
    // Up again scrolls only when the row passes the top.
    const int32_t at_bottom = rig.scroll_view->OffsetY();
    rig.driver.Tap(KeyUp);
    CHECK(rig.scroll_view->OffsetY() == at_bottom);
    for (int index = 0; index < 9; ++index)
    {
        rig.driver.Tap(KeyUp);
    }
    CHECK(rig.view->Selected() == 0);
    CHECK(rig.scroll_view->OffsetY() == 4);
    // End and Home jump.
    rig.driver.Tap(KeyEnd);
    CHECK(rig.view->Selected() == 199);
    CHECK(rig.scroll_view->OffsetY() == rig.view->RowRectangle(199).y + 24 - viewport);
    rig.driver.Tap(KeyHome);
    CHECK(rig.view->Selected() == 0);
    CHECK(rig.scroll_view->OffsetY() == 4);
    // By code, and by typing.
    rig.view->SetSelected(150);
    CHECK(rig.scroll_view->OffsetY() == rig.view->RowRectangle(150).y + 24 - viewport);
    rig.driver.Advance(2000);
    rig.driver.Type("row 7");
    CHECK(rig.view->Selected() == 7);
    CHECK(rig.scroll_view->OffsetY() == rig.view->RowRectangle(7).y);
}

TEST_CASE("ui list: focus by Tab does not jump away from a partly visible list", "[ui]")
{
    ScrollRig rig({180, 120});
    rig.Fill(200);
    rig.view->SetSelected(100);
    rig.scroll_view->ScrollTo(0, 3000);
    rig.driver.Settle();
    const int32_t offset = rig.scroll_view->OffsetY();
    rig.driver.Tap(UI::KeyTab);
    REQUIRE(rig.window.Focus() == rig.view);
    CHECK(rig.scroll_view->OffsetY() == offset);
    // The first arrow brings the selection into view.
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->Selected() == 101);
    const int32_t row_y = rig.view->RowRectangle(101).y;
    CHECK(rig.scroll_view->OffsetY() <= row_y);
    CHECK(rig.scroll_view->OffsetY() + rig.scroll_view->ViewportSize().height >= row_y + 24);
}

TEST_CASE("ui list of 10000 rows has no widget per row and paints the rows it shows", "[ui]")
{
    ScrollRig big({180, 120});
    big.Fill(10000);
    CHECK(big.view->ChildCount() == 0);
    CHECK(big.view->Bounds().height == 8 + 10000 * 24);
    CHECK(big.scroll_view->ContentSize().height == 8 + 10000 * 24);
    // Rows 4000 to 4011 of the big list against a list of just those rows, at the same place.
    const int32_t first = 4000;
    ScrollRig small({180, 120});
    for (int32_t index = first; index < first + 12; ++index)
    {
        small.view->AddItem("Row " + std::to_string(index));
    }
    small.driver.Settle();
    big.scroll_view->ScrollTo(0, 4 + first * 24);
    small.scroll_view->ScrollTo(0, 4);
    big.driver.Settle();
    small.driver.Settle();
    const UI::Size viewport = big.scroll_view->ViewportSize();
    REQUIRE(viewport == small.scroll_view->ViewportSize());
    for (int32_t y = 0; y < viewport.height; ++y)
    {
        for (int32_t x = 0; x < viewport.width; ++x)
        {
            REQUIRE(big.Pixel(Origin + x, Origin + y) == small.Pixel(Origin + x, Origin + y));
        }
    }
    // At the very end: the last row, selected, above the bottom border.
    big.scroll_view->ScrollTo(0, INT32_MAX);
    big.driver.Settle();
    CHECK(big.scroll_view->OffsetY() == big.scroll_view->ContentSize().height - viewport.height);
    big.view->SetSelected(9999);
    big.driver.Settle();
    const Rectangle last{Origin + 4, Origin + viewport.height - 4 - 24, viewport.width - 8, 24};
    CHECK(big.Pixel(last.x + 3, last.y + 12) == Rgb(big.theme.accent));
}

TEST_CASE("ui list of many rows scrolls, selects and paints without time proportional to them",
          "[ui]")
{
    ScrollRig rig({180, 120});
    rig.Fill(100000);
    std::mt19937 random(9);
    const auto start = std::chrono::steady_clock::now();
    for (int round = 0; round < 400; ++round)
    {
        rig.scroll_view->ScrollTo(0, static_cast<int32_t>(random() % 2400000));
        rig.view->SetSelected(random() % 100000);
        rig.driver.Settle();
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count() < 20);
    CHECK(rig.view->ChildCount() == 0);
}

TEST_CASE("ui list painted by damage equals a repaint, in a scroll view too", "[ui]")
{
    ScrollRig rig({180, 120});
    rig.Fill(300);
    std::mt19937 random(23);
    for (int round = 0; round < 100; ++round)
    {
        switch (random() % 6)
        {
        case 0:
            rig.scroll_view->ScrollTo(0, static_cast<int32_t>(random() % 7000));
            break;
        case 1:
            rig.view->SetSelected(random() % 300);
            break;
        case 2:
            rig.driver.Tap(random() % 2 == 0 ? KeyDown : KeyUp);
            break;
        case 3:
            rig.driver.Tap(UI::KeyTab);
            break;
        case 4:
            if (rig.view->ItemCount() > 100)
            {
                rig.view->RemoveItem(random() % rig.view->ItemCount());
            }
            break;
        default:
            rig.driver.Move(Origin + static_cast<int32_t>(random() % 180),
                            Origin + static_cast<int32_t>(random() % 120));
            break;
        }
        rig.driver.Settle();
        const std::vector<uint32_t> damaged = rig.driver.Pixels();
        rig.window.GetRoot().InvalidateAll();
        rig.driver.Settle();
        REQUIRE(rig.driver.Pixels() == damaged);
    }
    // And a list with no scroll view, disabled, selected, focused.
    Rig plain;
    plain.Fill({"a", "b", "c", "d", "e"});
    for (int round = 0; round < 40; ++round)
    {
        switch (random() % 4)
        {
        case 0:
            plain.view->SetSelected(random() % 6);
            break;
        case 1:
            plain.view->SetEnabled(random() % 2 == 0);
            break;
        case 2:
            plain.driver.Tap(KeyDown);
            break;
        default:
            plain.view->AddItem("more");
            break;
        }
        plain.driver.Settle();
        const std::vector<uint32_t> damaged = plain.driver.Pixels();
        plain.window.GetRoot().InvalidateAll();
        plain.driver.Settle();
        REQUIRE(plain.driver.Pixels() == damaged);
    }
}

TEST_CASE("ui list keyboard ring: shown by keys, not by clicks", "[ui]")
{
    Rig rig;
    rig.Fill();
    rig.ClickRow(1);
    CHECK_FALSE(rig.window.FocusRingShown());
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == rig.view);
    CHECK(rig.window.FocusRingShown());
    rig.driver.Settle();
    // The ring runs outside the box: 3 px away, drawn in `focus`.
    const Rectangle bounds = rig.view->Bounds();
    CHECK(rig.Pixel(bounds.x + bounds.width / 2, bounds.y - 2) == Rgb(rig.theme.focus));
}

TEST_CASE("ui list is found by its role and label", "[ui]")
{
    Rig rig;
    rig.Fill();
    rig.view->SetLabel("Places");
    CHECK(rig.window.GetRoot().Content()->Find(UI::Role::List, "Places") == rig.view);
    CHECK(rig.view->ItemText(2) == "notes.txt");
    CHECK(rig.view->ItemText(4).empty());
}

// Sheets: one picture per control and theme, pinned by checksum (render_support.h).
namespace
{

// The pins are in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta,
// ContrastDark, ContrastLight.
constexpr uint32_t ListPins[UI::ThemeCount] = {0x3fc575aa, 0x64b7c0ca, 0x8f5b8950, 0x60282e49, 0x78961f15, 0x87282d9f, 0xf651cadb, 0x84b7354c};

struct ListState
{
    size_t selected = UI::ListView::None;
    bool focus = false;
    bool disabled = false;
};

UITest::SheetCell ListCell(const std::string& name, UI::Size size,
                           std::vector<std::pair<std::string, std::optional<UI::GlyphId>>> rows,
                           const ListState& state, bool scrolled = false)
{
    return {name, size,
            [=](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Origin, Origin, Origin, Origin});
                auto list = std::make_unique<UI::ListView>(driver.window);
                UI::ListView* raw = list.get();
                for (const auto& row : rows)
                {
                    raw->AddItem(row.first, row.second);
                }
                if (scrolled)
                {
                    auto scroll = std::make_unique<UI::ScrollView>();
                    scroll->SetPreferredSize({size.width - 2 * Origin, size.height - 2 * Origin});
                    scroll->SetContent(std::move(list));
                    UI::ScrollView* view = scroll.get();
                    column->Add(std::move(scroll));
                    driver.window.GetRoot().SetContent(std::move(column));
                    driver.Settle();
                    raw->SetSelected(state.selected);
                    view->ScrollTo(0, 70);
                }
                else
                {
                    column->Add(std::move(list));
                    driver.window.GetRoot().SetContent(std::move(column));
                    driver.Settle();
                    raw->SetSelected(state.selected);
                }
                driver.Settle();
                if (state.focus)
                {
                    driver.window.SetFocus(raw, UI::FocusSource::Keyboard);
                }
                if (state.disabled)
                {
                    raw->SetEnabled(false);
                }
            }};
}

std::vector<UITest::SheetCell> ListCells()
{
    using Rows = std::vector<std::pair<std::string, std::optional<UI::GlyphId>>>;
    const Rows files = {{"home", UI::GlyphId::Folder},
                        {"system", UI::GlyphId::Folder},
                        {"notes.txt", UI::GlyphId::File}};
    const Rows plain = {{"Small", std::nullopt}, {"Medium", std::nullopt}, {"Large", std::nullopt},
                        {"Extra large", std::nullopt}};
    ListState first;
    first.selected = 0;
    ListState second;
    second.selected = 1;
    ListState focus;
    focus.selected = 1;
    focus.focus = true;
    ListState disabled;
    disabled.selected = 1;
    disabled.disabled = true;
    Rows many;
    for (int index = 0; index < 20; ++index)
    {
        many.push_back({"Row " + std::to_string(index + 1), std::nullopt});
    }
    ListState deep;
    deep.selected = 3;
    return {
        ListCell("the prototype's three rows, the first selected", {220, 120}, files, first),
        ListCell("the second selected", {220, 120}, files, second),
        ListCell("nothing selected", {220, 140}, plain, {}),
        ListCell("focus ring", {220, 120}, files, focus),
        ListCell("disabled", {220, 120}, files, disabled),
        ListCell("a row cut by the box", {170, 80},
                 {{"a very long file name.txt", UI::GlyphId::File}}, first),
        ListCell("empty", {220, 70}, {}, {}),
        ListCell("in a scroll view, scrolled", {220, 130}, many, deep, true),
    };
}

} // namespace

TEST_CASE("ui list sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("list", ListPins, ListCells(), 2);
}
