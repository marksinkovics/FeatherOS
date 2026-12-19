#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/color.h"
#include "user/graphics/surface.h"
#include "user/ui/animation.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/fonts.h"
#include "user/ui/gallery.h"
#include "user/ui/layout.h"
#include "user/ui/menu.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/popup_surface.h"
#include "user/ui/tooltip.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using UITest::Driver;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeySpace = 57;
constexpr uint16_t KeyKeypadEnter = 96;
constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;

constexpr UI::Size WindowSize{320, 260};

void LoadTestArt()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

std::vector<int32_t> Sides(const UI::Rectangle& rectangle)
{
    return {rectangle.x, rectangle.y, rectangle.width, rectangle.height};
}

int32_t BodyLine()
{
    UITest::UseSystemFonts();
    return UI::FontOf(UI::TypeRole::Body).LineHeight();
}

// A window with two buttons in a column at (20, 20), over an off-screen host that makes popups.
class Rig
{
public:
    // Still: reduce motion, so a popup is whole as soon as it opens.
    explicit Rig(UI::Size size = WindowSize, UI::Size output = {0, 0},
                 UI::ThemeId theme = UI::ThemeId::Dusk, bool still = true)
        : host(size, output.width > 0 ? output : size), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(UI::BaseTheme(theme));
        window.SetReduceMotion(still);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({20, 20, 20, 20});
        column->SetSpacing(40);
        UI::LayoutParams params;
        params.align = UI::Align::Start;
        auto first = std::make_unique<UI::PushButton>("Open");
        first->SetLayout(params);
        first->SetOnActivated([this] { ++open_activated; });
        button = first.get();
        column->Add(std::move(first));
        auto next = std::make_unique<UI::PushButton>("Other");
        next->SetLayout(params);
        next->SetOnActivated([this] { ++other_activated; });
        second = next.get();
        column->Add(std::move(next));
        window.GetRoot().SetContent(std::move(column));
        driver.Settle();
        driver.KeyFocus(true);
    }

    UI::Point Center(const UI::Widget& widget) const
    {
        const UI::Rectangle bounds = widget.Bounds();
        return {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2};
    }

    const UI::OffscreenHost::PopupView& Popup(size_t index = 0) const
    {
        const auto popups = host.Popups();
        REQUIRE(index < popups.size());
        return *popups[index];
    }

    size_t PopupCount() const
    {
        return host.Popups().size();
    }

    // The top-left of the popup's content (the menu or the tip) in the output's pixels.
    UI::Point ContentOrigin(size_t index = 0) const
    {
        return {Popup(index).Position().x + Popup(index).Placement().margin.left,
                Popup(index).Position().y + Popup(index).Placement().margin.top};
    }

    // A row's centre in the popup's own pixels.
    UI::Point RowPoint(size_t row) const
    {
        const UI::Menu* menu = window.OpenedMenu();
        REQUIRE(menu != nullptr);
        const UI::Rectangle rectangle = menu->RowRectangle(row);
        return {Popup().Placement().margin.left + rectangle.x + rectangle.width / 2,
                Popup().Placement().margin.top + rectangle.y + rectangle.height / 2};
    }

    void PopupEvent(UI::HostEventKind kind, UI::Point at, bool pressed = false,
                    UI::Button which = UI::Button::Left)
    {
        UI::HostEvent event = Driver::Pointer(kind, at.x, at.y);
        event.surface = &Popup().Handle();
        event.pressed = pressed;
        event.button = which;
        driver.Send(event);
    }

    void PopupMove(UI::Point at)
    {
        PopupEvent(UI::HostEventKind::PointerMove, at);
    }

    void PopupPress(UI::Point at, UI::Button which = UI::Button::Left)
    {
        PopupEvent(UI::HostEventKind::PointerButton, at, true, which);
    }

    void PopupRelease(UI::Point at, UI::Button which = UI::Button::Left)
    {
        PopupEvent(UI::HostEventKind::PointerButton, at, false, which);
    }

    void PopupDone()
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::PopupDone;
        event.surface = &Popup().Handle();
        driver.Send(event);
    }

    std::function<void()> Say(const char* name)
    {
        return [this, name] { log.emplace_back(name); };
    }

    // Header, Alpha, Beta (off), separator, Gamma, header, Delta (off).
    UI::MenuModel Sample()
    {
        UI::MenuModel model;
        model.AddHeader("Group");
        model.AddItem("Alpha", Say("alpha"));
        model.AddItem("Beta", Say("beta")).enabled = false;
        model.AddSeparator();
        model.AddItem("Gamma", Say("gamma"));
        model.AddHeader("More");
        model.AddItem("Delta", Say("delta")).enabled = false;
        return model;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::PushButton* button = nullptr;
    UI::PushButton* second = nullptr;
    int open_activated = 0;
    int other_activated = 0;
    std::vector<std::string> log;
};

} // namespace

TEST_CASE("ui menu: the arrow keys skip disabled rows, headers and separators and wrap",
          "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    UI::Menu* menu = rig.window.OpenedMenu();
    REQUIRE(menu != nullptr);
    CHECK(menu->ActiveRow() == UI::Menu::None);
    rig.driver.Tap(KeyDown);
    CHECK(menu->ActiveRow() == 1);
    rig.driver.Tap(KeyDown);
    CHECK(menu->ActiveRow() == 4);
    rig.driver.Tap(KeyDown);
    CHECK(menu->ActiveRow() == 1);
    rig.driver.Tap(KeyUp);
    CHECK(menu->ActiveRow() == 4);
    rig.driver.Tap(KeyHome);
    CHECK(menu->ActiveRow() == 1);
    rig.driver.Tap(KeyEnd);
    CHECK(menu->ActiveRow() == 4);
    rig.driver.Tap(KeyUp);
    CHECK(menu->ActiveRow() == 1);
    CHECK(rig.window.MenuOpen());
    CHECK(rig.log.empty());
}

TEST_CASE("ui menu: Up from no row goes to the last one, and a menu with nothing to pick has no row",
          "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    rig.driver.Tap(KeyUp);
    CHECK(rig.window.OpenedMenu()->ActiveRow() == 4);

    UI::MenuModel dead;
    dead.AddHeader("Nothing");
    dead.AddItem("Off").enabled = false;
    dead.AddSeparator();
    REQUIRE(rig.window.OpenMenu(std::move(dead), *rig.button));
    for (const uint16_t key : {KeyDown, KeyUp, KeyHome, KeyEnd})
    {
        rig.driver.Tap(key);
        CHECK(rig.window.OpenedMenu()->ActiveRow() == UI::Menu::None);
    }
    rig.driver.Tap(KeyEnter);
    CHECK(rig.window.MenuOpen());
}

TEST_CASE("ui menu: Enter, Space and the keypad's Enter choose, close, then run the action",
          "[ui][menu]")
{
    for (const uint16_t key : {KeyEnter, KeySpace, KeyKeypadEnter})
    {
        CAPTURE(key);
        Rig rig;
        bool open_in_action = true;
        UI::MenuModel model;
        model.AddItem("Gamma",
                      [&]
                      {
                          open_in_action = rig.window.MenuOpen();
                          rig.log.emplace_back("gamma");
                      });
        REQUIRE(rig.window.OpenMenu(std::move(model), *rig.button));
        rig.driver.Tap(KeyDown);
        rig.driver.Tap(key);
        CHECK(rig.log == std::vector<std::string>{"gamma"});
        CHECK_FALSE(open_in_action);
        CHECK_FALSE(rig.window.MenuOpen());
        CHECK(rig.PopupCount() == 0);
        // The key chose the row; it was not the button's.
        CHECK(rig.open_activated == 0);
    }
}

TEST_CASE("ui menu: Enter with no row chooses nothing, Escape closes, Left and Right call OnEdge",
          "[ui][menu]")
{
    Rig rig;
    std::vector<bool> edges;
    UI::MenuModel model = rig.Sample();
    model.SetOnEdge([&edges](bool right) { edges.push_back(right); });
    REQUIRE(rig.window.OpenMenu(std::move(model), *rig.button));
    rig.driver.Tap(KeyEnter);
    CHECK(rig.window.MenuOpen());
    CHECK(rig.log.empty());
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyRight);
    rig.driver.Tap(KeyRight);
    CHECK(edges == std::vector<bool>{false, true, true});
    CHECK(rig.window.MenuOpen());
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.log.empty());
    CHECK(rig.PopupCount() == 0);
}

TEST_CASE("ui menu: every other key is taken: the focus and the widgets stay as they were",
          "[ui][menu]")
{
    Rig rig;
    rig.window.SetFocus(rig.button, UI::FocusSource::Keyboard);
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeyTab, UI::Mask(UI::Modifier::Shift));
    rig.driver.Tap(KeyA);
    rig.driver.Tap(KeyEnter, UI::Mask(UI::Modifier::Control));
    CHECK(rig.window.Focus() == rig.button);
    CHECK(rig.open_activated == 0);
    CHECK(rig.window.MenuOpen());
    CHECK(rig.window.OpenedMenu()->ActiveRow() == UI::Menu::None);
}

TEST_CASE("ui menu: a menu opened after a key starts on its first row, after a pointer it does not",
          "[ui][menu]")
{
    Rig rig;
    rig.driver.Tap(KeyA);
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    CHECK(rig.window.OpenedMenu()->ActiveRow() == 1);

    Rig by_pointer;
    const UI::Point at = by_pointer.Center(*by_pointer.second);
    by_pointer.driver.Click(at.x, at.y);
    REQUIRE(by_pointer.window.OpenMenu(by_pointer.Sample(), *by_pointer.button));
    CHECK(by_pointer.window.OpenedMenu()->ActiveRow() == UI::Menu::None);
}

TEST_CASE("ui menu: Enter on a button can open the menu, and its release and repeats choose nothing",
          "[ui][menu]")
{
    Rig rig;
    rig.button->SetOnActivated([&rig] { REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button)); });
    rig.window.SetFocus(rig.button, UI::FocusSource::Keyboard);
    rig.driver.Key(KeyEnter, UI::KeyAction::Press);
    REQUIRE(rig.window.MenuOpen());
    rig.driver.Key(KeyEnter, UI::KeyAction::Release);
    CHECK(rig.window.MenuOpen());
    CHECK(rig.log.empty());
    // A menu opened by a key starts on its first row.
    rig.driver.Key(KeyEnter, UI::KeyAction::Press);
    rig.driver.Key(KeyEnter, UI::KeyAction::Repeat);
    rig.driver.Key(KeyEnter, UI::KeyAction::Release);
    CHECK(rig.log == std::vector<std::string>{"alpha"});
    CHECK_FALSE(rig.window.MenuOpen());
}

TEST_CASE("ui menu: an action may open another menu or quit the window", "[ui][menu]")
{
    Rig rig;
    UI::MenuModel model;
    model.AddItem("Again",
                  [&rig] { REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.second)); });
    REQUIRE(rig.window.OpenMenu(std::move(model), *rig.button));
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyEnter);
    REQUIRE(rig.window.MenuOpen());
    CHECK(rig.window.OpenedMenu()->Model().Count() == 7);
    CHECK(rig.PopupCount() == 1);

    UI::MenuModel quitting;
    quitting.AddItem("Quit", [&rig] { rig.window.Quit(); });
    REQUIRE(rig.window.OpenMenu(std::move(quitting), *rig.button));
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyEnter);
    CHECK(rig.window.Quitting());
    CHECK(rig.PopupCount() == 0);
}

TEST_CASE("ui menu: opening one closes the one before, and the host's refusal opens none",
          "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.second));
    CHECK(rig.PopupCount() == 1);
    CHECK(rig.host.PopupsOpened() == 2);
    rig.host.SetPopupsRefused(true);
    CHECK_FALSE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.PopupCount() == 0);
    rig.host.SetPopupsRefused(false);
}

TEST_CASE("ui menu: placement: below the anchor, at a point, clamped inside the output",
          "[ui][menu]")
{
    Rig rig;
    const int32_t line = BodyLine();
    // Two headers, four rows, a separator and the padding.
    const int32_t box_height = 10 + 2 * (8 + line) + 4 * 24 + 9;

    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    {
        const auto& popup = rig.Popup();
        CHECK(popup.Kind() == UI::PopupKind::Popup);
        CHECK(popup.Placement().side == UI::PopupSide::Below);
        CHECK(Sides(popup.Placement().anchor) == Sides(rig.button->Bounds()));
        const UI::Insets margin = popup.Placement().margin;
        CHECK(margin.left > 0);
        CHECK(margin.bottom > margin.top);
        CHECK(popup.Pixels().Width() == 190 + margin.left + margin.right);
        CHECK(popup.Pixels().Height() == box_height + margin.top + margin.bottom);
        // The box, not the shadow, is 3 px below the anchor and as left as it.
        CHECK(rig.ContentOrigin().x == rig.button->Bounds().x);
        CHECK(rig.ContentOrigin().y == rig.button->Bounds().y + rig.button->Bounds().height + 3);
        CHECK(rig.window.OpenedMenu()->Bounds().width == 190);
        CHECK(rig.window.OpenedMenu()->Bounds().height == box_height);
    }

    REQUIRE(rig.window.OpenMenuAt(rig.Sample(), {100, 90}));
    {
        const auto& popup = rig.Popup();
        CHECK(popup.Placement().side == UI::PopupSide::Corner);
        CHECK(Sides(popup.Placement().anchor) == std::vector<int32_t>{100, 90, 0, 0});
        CHECK(rig.ContentOrigin().x == 100);
        CHECK(rig.ContentOrigin().y == 90);
    }

    // At the output's bottom-right corner it is held 6 px inside it.
    REQUIRE(rig.window.OpenMenuAt(rig.Sample(), {319, 259}));
    CHECK(rig.ContentOrigin().x == 320 - 6 - 190);
    CHECK(rig.ContentOrigin().y == 260 - 6 - box_height);
    REQUIRE(rig.window.OpenMenuAt(rig.Sample(), {0, 0}));
    CHECK(rig.ContentOrigin().x == 6);
    CHECK(rig.ContentOrigin().y == 6);
}

TEST_CASE("ui menu: a wide row widens the menu, a shortcut and a glyph and the check column count",
          "[ui][menu]")
{
    Rig rig;
    UITest::UseSystemFonts();
    const Graphics::Font& body = UI::FontOf(UI::TypeRole::Body);
    const Graphics::Font& mono = UI::FontOf(UI::TypeRole::Mono);
    const std::string text = "A fairly long menu entry that needs room";
    UI::MenuModel plain;
    plain.AddItem(text);
    UI::MenuModel with_more;
    UI::MenuItem& item = with_more.AddItem(text);
    item.shortcut = "Ctrl+Shift+P";
    item.glyph = UI::GlyphId::File;
    UI::MenuModel checks = with_more;
    checks.AddCheckItem("x", true);

    const int32_t base = 2 * 5 + 2 * 8 + body.MeasureText(text.c_str());
    REQUIRE(base > 190);
    REQUIRE(rig.window.OpenMenu(std::move(plain), *rig.button));
    CHECK(rig.window.OpenedMenu()->Bounds().width == base);
    REQUIRE(rig.window.OpenMenu(std::move(with_more), *rig.button));
    CHECK(rig.window.OpenedMenu()->Bounds().width ==
          base + 14 + 8 + 18 + mono.MeasureText("Ctrl+Shift+P"));
    REQUIRE(rig.window.OpenMenu(std::move(checks), *rig.button));
    CHECK(rig.window.OpenedMenu()->Bounds().width ==
          base + 14 + 8 + 18 + mono.MeasureText("Ctrl+Shift+P") + 12 + 8);
}

TEST_CASE("ui menu: a menu taller than the output less 34 scrolls, by wheel and to the active row",
          "[ui][menu]")
{
    Rig rig(WindowSize, {320, 200});
    UI::MenuModel model;
    for (int index = 0; index < 12; ++index)
    {
        model.AddItem("Row " + std::to_string(index), rig.Say("row"));
    }
    REQUIRE(rig.window.OpenMenuAt(std::move(model), {20, 20}));
    UI::Menu* menu = rig.window.OpenedMenu();
    CHECK(menu->Bounds().height == 200 - 34);
    CHECK(menu->MaximumScroll() == 10 + 12 * 24 - (200 - 34));
    CHECK(menu->Scroll() == 0);

    // The wheel moves it 48 px a notch and stops at the ends.
    const UI::Point over = rig.RowPoint(2);
    UI::HostEvent wheel = Driver::Pointer(UI::HostEventKind::PointerScroll, over.x, over.y);
    wheel.surface = &rig.Popup().Handle();
    wheel.scroll_y = 1;
    rig.driver.Send(wheel);
    CHECK(menu->Scroll() == 48);
    wheel.scroll_y = 100;
    rig.driver.Send(wheel);
    CHECK(menu->Scroll() == menu->MaximumScroll());
    wheel.scroll_y = -100;
    rig.driver.Send(wheel);
    CHECK(menu->Scroll() == 0);

    // The keys keep the active row in view, the first and the last ones included.
    rig.driver.Tap(KeyEnd);
    CHECK(menu->ActiveRow() == 11);
    CHECK(menu->Scroll() == menu->MaximumScroll());
    const UI::Rectangle last = menu->RowRectangle(11);
    CHECK(last.y + last.height <= menu->Bounds().height - UI::Menu::Inset);
    for (int step = 0; step < 6; ++step)
    {
        rig.driver.Tap(KeyUp);
        const UI::Rectangle row = menu->RowRectangle(menu->ActiveRow());
        CHECK(row.y >= UI::Menu::Inset);
        CHECK(row.y + row.height <= menu->Bounds().height - UI::Menu::Inset);
    }
    rig.driver.Tap(KeyHome);
    CHECK(menu->Scroll() == 0);
    rig.driver.Tap(KeyUp);
    CHECK(menu->ActiveRow() == 11);
    CHECK(menu->Scroll() == menu->MaximumScroll());

    // A row in view is found by its place, whatever the scroll.
    const UI::Rectangle row = menu->RowRectangle(8);
    CHECK(menu->RowAt({row.x + 4, row.y + 4}) == 8);
}

TEST_CASE("ui menu: a menu that fits has nothing to scroll", "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenuAt(rig.Sample(), {20, 20}));
    const UI::Point over = rig.RowPoint(1);
    UI::HostEvent wheel = Driver::Pointer(UI::HostEventKind::PointerScroll, over.x, over.y);
    wheel.surface = &rig.Popup().Handle();
    wheel.scroll_y = 3;
    rig.driver.Send(wheel);
    CHECK(rig.window.OpenedMenu()->Scroll() == 0);
    CHECK(rig.window.OpenedMenu()->MaximumScroll() == 0);
}

TEST_CASE("ui menu: a press on the window closes the menu and goes nowhere, nor does its release",
          "[ui][menu]")
{
    for (const bool on_anchor : {false, true})
    {
        CAPTURE(on_anchor);
        Rig rig;
        REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
        const UI::Point at = rig.Center(on_anchor ? *rig.button : *rig.second);
        rig.driver.Press(at.x, at.y);
        CHECK_FALSE(rig.window.MenuOpen());
        CHECK(rig.PopupCount() == 0);
        rig.driver.Release(at.x, at.y);
        CHECK(rig.open_activated == 0);
        CHECK(rig.other_activated == 0);
        CHECK(rig.log.empty());
        // The next press is the window's again.
        rig.driver.Click(rig.Center(*rig.second).x, rig.Center(*rig.second).y);
        CHECK(rig.other_activated == 1);
    }
}

TEST_CASE("ui menu: a right press that closes the menu swallows the right release only",
          "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    const UI::Point at = rig.Center(*rig.second);
    UI::HostEvent right = Driver::Pointer(UI::HostEventKind::PointerButton, at.x, at.y);
    right.button = UI::Button::Right;
    right.pressed = true;
    rig.driver.Send(right);
    CHECK_FALSE(rig.window.MenuOpen());
    // A left click while the right button is still down is the window's.
    rig.driver.Click(at.x, at.y);
    CHECK(rig.other_activated == 1);
    right.pressed = false;
    rig.driver.Send(right);
    CHECK(rig.other_activated == 1);
}

TEST_CASE("ui menu: a row is chosen by a release over the row that was pressed", "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    // Pressing alone chooses nothing, nor does a release on another row, a disabled row, a
    // header, or one with no press.
    rig.PopupPress(rig.RowPoint(1));
    CHECK(rig.window.OpenedMenu()->ActiveRow() == 1);
    CHECK(rig.log.empty());
    rig.PopupRelease(rig.RowPoint(4));
    CHECK(rig.log.empty());
    CHECK(rig.window.MenuOpen());
    rig.PopupRelease(rig.RowPoint(1));
    CHECK(rig.log.empty());
    rig.PopupPress(rig.RowPoint(2));
    rig.PopupRelease(rig.RowPoint(2));
    rig.PopupPress(rig.RowPoint(0));
    rig.PopupRelease(rig.RowPoint(0));
    rig.PopupPress(rig.RowPoint(3));
    rig.PopupRelease(rig.RowPoint(3));
    rig.PopupPress(rig.RowPoint(1), UI::Button::Right);
    rig.PopupRelease(rig.RowPoint(1), UI::Button::Right);
    CHECK(rig.log.empty());
    CHECK(rig.window.MenuOpen());

    rig.PopupPress(rig.RowPoint(4));
    rig.PopupRelease(rig.RowPoint(4));
    CHECK(rig.log == std::vector<std::string>{"gamma"});
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.PopupCount() == 0);
}

TEST_CASE("ui menu: the pointer's row is the active one, and only an enabled item can be",
          "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    UI::Menu* menu = rig.window.OpenedMenu();
    rig.PopupMove(rig.RowPoint(1));
    CHECK(menu->ActiveRow() == 1);
    for (const size_t row : {size_t{0}, size_t{2}, size_t{3}, size_t{5}, size_t{6}})
    {
        rig.PopupMove(rig.RowPoint(row));
        CHECK(menu->ActiveRow() == UI::Menu::None);
        rig.PopupMove(rig.RowPoint(4));
        CHECK(menu->ActiveRow() == 4);
    }
    rig.PopupEvent(UI::HostEventKind::PointerLeave, {0, 0});
    CHECK(menu->ActiveRow() == UI::Menu::None);
    // A row picked by the keyboard stays when the pointer leaves.
    rig.driver.Tap(KeyDown);
    rig.PopupEvent(UI::HostEventKind::PointerLeave, {0, 0});
    CHECK(menu->ActiveRow() == 1);
}

TEST_CASE("ui menu: PopupDone from the compositor closes the menu without running anything",
          "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    rig.driver.Tap(KeyDown);
    rig.PopupDone();
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.PopupCount() == 0);
    CHECK(rig.log.empty());
    // A late event for the surface that is gone is ignored.
    rig.driver.Tap(KeyEnter);
    CHECK(rig.log.empty());
}

TEST_CASE("ui menu: losing the key focus, a resize, or the window's end close the menu",
          "[ui][menu]")
{
    {
        Rig rig;
        REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
        rig.driver.KeyFocus(false);
        CHECK_FALSE(rig.window.MenuOpen());
        CHECK(rig.PopupCount() == 0);
    }
    {
        Rig rig;
        REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
        rig.window.Resized();
        CHECK_FALSE(rig.window.MenuOpen());
    }
    {
        UI::OffscreenHost host(WindowSize);
        {
            UI::Window window(host);
            UI::MenuModel model;
            model.AddItem("One");
            window.GetRoot().SetContent(std::make_unique<UI::Label>("x"));
            window.Frame(0);
            REQUIRE(window.OpenMenuAt(std::move(model), {10, 10}));
            REQUIRE(host.Popups().size() == 1);
        }
        CHECK(host.Popups().empty());
    }
}

TEST_CASE("ui menu: the popup is drawn when it opens, then only what changes, and follows the "
          "theme",
          "[ui][menu]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    const auto& popup = rig.Popup();
    REQUIRE(popup.Frames().size() == 1);
    CHECK(Sides(popup.Frames()[0].Bounds()) ==
          std::vector<int32_t>{0, 0, popup.Pixels().Width(), popup.Pixels().Height()});
    const UI::Theme& dusk = UI::BaseTheme(UI::ThemeId::Dusk);
    const UI::Point inside = rig.RowPoint(3);
    // The box is opaque `raised`; the far corner of the shadow is nearly clear.
    CHECK(popup.Pixels().PixelAt(inside.x, inside.y - 6) == (0xFF000000U | (dusk.raised & 0xFFFFFF)));
    CHECK((popup.Pixels().PixelAt(0, 0) >> 24) < 0x10);

    rig.PopupMove(rig.RowPoint(1));
    rig.driver.Frame();
    REQUIRE(popup.Frames().size() == 2);
    const UI::Rectangle row = rig.window.OpenedMenu()->RowRectangle(1);
    CHECK(Sides(popup.Frames()[1].Bounds()) ==
          std::vector<int32_t>{popup.Placement().margin.left + row.x,
                               popup.Placement().margin.top + row.y, row.width, row.height});
    CHECK((popup.Pixels().PixelAt(rig.RowPoint(1).x, rig.RowPoint(1).y - 8) & 0xFFFFFF) ==
          (dusk.accent & 0xFFFFFF));

    UI::HostEvent change;
    change.kind = UI::HostEventKind::ThemeChanged;
    change.theme = UI::ThemeId::Paper;
    rig.driver.Send(change);
    rig.driver.Frame();
    CHECK(popup.Frames().size() == 3);
    const UI::Theme& paper = UI::BaseTheme(UI::ThemeId::Paper);
    CHECK((popup.Pixels().PixelAt(inside.x, inside.y - 6) & 0xFFFFFF) == (paper.raised & 0xFFFFFF));
}

namespace
{

// A tooltip's size: the text and 7 px either side, a line and 3 px above and below.
UI::Size TipSize(const std::string& text)
{
    UITest::UseSystemFonts();
    const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body);
    return {font.MeasureText(text.c_str()) + 14, font.LineHeight() + 6};
}

} // namespace

TEST_CASE("ui tooltip: it shows after 500 ms of hover, below the anchor when there is no room above",
          "[ui][menu][tooltip]")
{
    Rig rig;
    rig.button->SetTip("Opens the menu");
    const UI::Point at = rig.Center(*rig.button);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(499);
    CHECK(rig.PopupCount() == 0);
    CHECK_FALSE(rig.window.TooltipShown());
    rig.driver.Advance(1);
    REQUIRE(rig.PopupCount() == 1);
    CHECK(rig.window.TooltipShown());
    CHECK(rig.window.TooltipTarget() == rig.button);

    const auto& popup = rig.Popup();
    const UI::Size size = TipSize("Opens the menu");
    CHECK(popup.Kind() == UI::PopupKind::Tooltip);
    CHECK(popup.Placement().side == UI::PopupSide::Above);
    CHECK(Sides(popup.Placement().anchor) == Sides(rig.button->Bounds()));
    CHECK(popup.Pixels().Width() == size.width);
    CHECK(popup.Pixels().Height() == size.height);
    // No 6 px room above a button at y = 20: it goes 6 px below it, centred.
    const UI::Rectangle anchor = rig.button->Bounds();
    CHECK(popup.Position().y == anchor.y + anchor.height + 6);
    CHECK(popup.Position().x == std::max(4, anchor.x + (anchor.width - size.width) / 2));
    // The `text` box with `surface` letters, drawn once.
    CHECK(popup.Frames().size() == 1);
    const UI::Theme& dusk = UI::BaseTheme(UI::ThemeId::Dusk);
    CHECK((popup.Pixels().PixelAt(size.width / 2, 1) & 0xFFFFFF) == (dusk.text & 0xFFFFFF));
    CHECK((popup.Pixels().PixelAt(size.width / 2, 1) >> 24) == 0xFF);
}

TEST_CASE("ui tooltip: with room it sits 6 px above the anchor, centred", "[ui][menu][tooltip]")
{
    Rig rig;
    rig.second->SetTip("Hint");
    const UI::Point at = rig.Center(*rig.second);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    REQUIRE(rig.PopupCount() == 1);
    const UI::Size size = TipSize("Hint");
    const UI::Rectangle anchor = rig.second->Bounds();
    const auto& popup = rig.Popup();
    CHECK(popup.Position().y == anchor.y - 6 - size.height);
    CHECK(popup.Position().x == std::max(4, anchor.x + (anchor.width - size.width) / 2));
}

TEST_CASE("ui tooltip: an ancestor's tip serves its children, the nearest tip wins",
          "[ui][menu][tooltip]")
{
    Rig rig;
    rig.window.GetRoot().Content()->SetTip("Outer");
    const UI::Point at = rig.Center(*rig.button);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    REQUIRE(rig.PopupCount() == 1);
    CHECK(rig.window.TooltipTarget() == rig.window.GetRoot().Content());
    CHECK(rig.Popup().Pixels().Width() == TipSize("Outer").width);
    rig.driver.Leave();
    rig.button->SetTip("Inner");
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    REQUIRE(rig.PopupCount() == 1);
    CHECK(rig.window.TooltipTarget() == rig.button);
}

TEST_CASE("ui tooltip: it goes at the pointer's leaving and shows again at the next visit",
          "[ui][menu][tooltip]")
{
    Rig rig;
    rig.button->SetTip("Opens the menu");
    const UI::Point at = rig.Center(*rig.button);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    REQUIRE(rig.PopupCount() == 1);
    // Moving inside the widget changes nothing, and the tip stays once shown.
    rig.driver.Move(at.x + 2, at.y);
    rig.driver.Advance(2000);
    CHECK(rig.PopupCount() == 1);
    CHECK(rig.host.PopupsOpened() == 1);
    rig.driver.Leave();
    CHECK(rig.PopupCount() == 0);
    rig.driver.Advance(2000);
    CHECK(rig.host.PopupsOpened() == 1);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    CHECK(rig.PopupCount() == 1);
    CHECK(rig.host.PopupsOpened() == 2);
    // Onto a widget with no tip ends it as well.
    rig.driver.Move(rig.Center(*rig.second).x, rig.Center(*rig.second).y);
    CHECK(rig.PopupCount() == 0);
}

TEST_CASE("ui tooltip: a visit shorter than 500 ms shows nothing", "[ui][menu][tooltip]")
{
    Rig rig;
    rig.button->SetTip("Opens the menu");
    const UI::Point at = rig.Center(*rig.button);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(300);
    rig.driver.Leave();
    rig.driver.Advance(2000);
    CHECK(rig.host.PopupsOpened() == 0);
    // The delay counts from the visit, not from the first one.
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(300);
    CHECK(rig.host.PopupsOpened() == 0);
    rig.driver.Advance(200);
    CHECK(rig.host.PopupsOpened() == 1);
}

TEST_CASE("ui tooltip: a press, a key press or a menu ends it and it stays gone for the visit",
          "[ui][menu][tooltip]")
{
    for (int way = 0; way < 3; ++way)
    {
        CAPTURE(way);
        Rig rig;
        rig.button->SetTip("Opens the menu");
        const UI::Point at = rig.Center(*rig.button);
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(500);
        REQUIRE(rig.PopupCount() == 1);
        if (way == 0)
        {
            rig.driver.Press(at.x, at.y);
            rig.driver.Release(at.x, at.y);
        }
        else if (way == 1)
        {
            rig.driver.Tap(KeyA);
        }
        else
        {
            REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
            // Only the menu is left, and nothing shows while it is open.
            CHECK(rig.PopupCount() == 1);
            CHECK(rig.Popup().Kind() == UI::PopupKind::Popup);
            rig.driver.Leave();
            rig.driver.Enter(at.x, at.y);
            rig.driver.Advance(2000);
            CHECK(rig.PopupCount() == 1);
            CHECK(rig.host.PopupsOpened() == 2);
            rig.window.CloseMenu();
            continue;
        }
        CHECK(rig.PopupCount() == 0);
        rig.driver.Advance(2000);
        CHECK(rig.host.PopupsOpened() == 1);
        // Leaving and coming back shows it again.
        rig.driver.Leave();
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(500);
        CHECK(rig.host.PopupsOpened() == 2);
    }
}

TEST_CASE("ui tooltip: none without the key focus, and none if the focus goes before the delay",
          "[ui][menu][tooltip]")
{
    {
        Rig rig;
        rig.driver.KeyFocus(false);
        rig.button->SetTip("Opens the menu");
        const UI::Point at = rig.Center(*rig.button);
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(3000);
        CHECK(rig.host.PopupsOpened() == 0);
        rig.driver.Move(at.x + 1, at.y);
        rig.driver.Advance(3000);
        CHECK(rig.host.PopupsOpened() == 0);
        // With the focus back, the next movement starts the delay.
        rig.driver.KeyFocus(true);
        rig.driver.Move(at.x + 2, at.y);
        rig.driver.Advance(499);
        CHECK(rig.host.PopupsOpened() == 0);
        rig.driver.Advance(1);
        CHECK(rig.host.PopupsOpened() == 1);
    }
    {
        Rig rig;
        rig.button->SetTip("Opens the menu");
        const UI::Point at = rig.Center(*rig.button);
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(300);
        rig.driver.KeyFocus(false);
        rig.driver.Advance(1000);
        CHECK(rig.host.PopupsOpened() == 0);
    }
    {
        Rig rig;
        rig.button->SetTip("Opens the menu");
        const UI::Point at = rig.Center(*rig.button);
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(500);
        REQUIRE(rig.PopupCount() == 1);
        rig.driver.KeyFocus(false);
        CHECK(rig.PopupCount() == 0);
    }
}

TEST_CASE("ui tooltip: the compositor's PopupDone ends it for the visit, a removed widget at once",
          "[ui][menu][tooltip]")
{
    {
        Rig rig;
        rig.button->SetTip("Opens the menu");
        const UI::Point at = rig.Center(*rig.button);
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(500);
        REQUIRE(rig.PopupCount() == 1);
        rig.PopupDone();
        CHECK(rig.PopupCount() == 0);
        rig.driver.Advance(2000);
        CHECK(rig.host.PopupsOpened() == 1);
        rig.driver.Leave();
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(500);
        CHECK(rig.host.PopupsOpened() == 2);
    }
    for (const bool shown : {false, true})
    {
        CAPTURE(shown);
        Rig rig;
        rig.button->SetTip("Opens the menu");
        const UI::Point at = rig.Center(*rig.button);
        rig.driver.Enter(at.x, at.y);
        rig.driver.Advance(shown ? 500 : 200);
        CHECK(rig.PopupCount() == (shown ? 1u : 0u));
        std::unique_ptr<UI::Widget> removed = rig.window.GetRoot().Content()->Remove(*rig.button);
        CHECK(rig.PopupCount() == 0);
        CHECK(rig.window.TooltipTarget() == nullptr);
        rig.driver.Advance(2000);
        CHECK(rig.host.PopupsOpened() == (shown ? 1u : 0u));
    }
}

TEST_CASE("ui tooltip: a host that makes no popup shows none and does not try again in the visit",
          "[ui][menu][tooltip]")
{
    Rig rig;
    rig.host.SetPopupsRefused(true);
    rig.button->SetTip("Opens the menu");
    const UI::Point at = rig.Center(*rig.button);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    CHECK(rig.PopupCount() == 0);
    rig.host.SetPopupsRefused(false);
    rig.driver.Move(at.x + 1, at.y);
    rig.driver.Advance(2000);
    CHECK(rig.host.PopupsOpened() == 0);
}

TEST_CASE("ui tooltip: it follows the theme", "[ui][menu][tooltip]")
{
    Rig rig;
    rig.button->SetTip("Opens the menu");
    const UI::Point at = rig.Center(*rig.button);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    REQUIRE(rig.PopupCount() == 1);
    UI::HostEvent change;
    change.kind = UI::HostEventKind::ThemeChanged;
    change.theme = UI::ThemeId::Paper;
    rig.driver.Send(change);
    rig.driver.Frame();
    const UI::Theme& paper = UI::BaseTheme(UI::ThemeId::Paper);
    CHECK((rig.Popup().Pixels().PixelAt(rig.Popup().Pixels().Width() / 2, 1) & 0xFFFFFF) ==
          (paper.text & 0xFFFFFF));
}

namespace
{

// The pins are in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta,
// ContrastDark, ContrastLight.
constexpr uint32_t MenuPins[UI::ThemeCount] = {0x3a30628a, 0xd8ee13f7, 0x0b3df8a3, 0x6f9c375d, 0x01420667, 0x82c26df2, 0x48621e54, 0x882344a6};
constexpr uint32_t MenuScrollPins[UI::ThemeCount] = {0xeb1e6276, 0xc73be447, 0xe0bd0143, 0x5e444901, 0xbf01e411, 0x54aa9f61, 0x83dbf4a1, 0x05f57fd0};

// A window of `size` holding a button at (12, 12); `show` brings up the popup to be pictured.
UITest::SheetCell MenuCell(
    const std::string& name, UI::Size size,
    std::function<void(Driver&, UI::PushButton&)> show)
{
    return {name, size,
            [=](Driver& driver)
            {
                LoadTestArt();
                driver.window.SetReduceMotion(true);
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({12, 12, 12, 12});
                UI::LayoutParams params;
                params.align = UI::Align::Start;
                auto button = std::make_unique<UI::PushButton>("Open");
                button->SetLayout(params);
                UI::PushButton* raw = button.get();
                column->Add(std::move(button));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                driver.KeyFocus(true);
                show(driver, *raw);
                driver.Frame();
            }};
}

UI::MenuModel FileMenu()
{
    UI::MenuModel model;
    model.AddHeader("File");
    model.AddItem("New window", {}).shortcut = "Ctrl+N";
    UI::MenuItem& open = model.AddItem("Open...", {});
    open.shortcut = "Ctrl+O";
    open.glyph = UI::GlyphId::Folder;
    model.AddItem("Save", {}).enabled = false;
    model.AddSeparator();
    UI::MenuItem& close = model.AddItem("Close", {});
    close.shortcut = "Super+W";
    close.glyph = UI::GlyphId::Close;
    return model;
}

UI::MenuModel CheckMenu()
{
    UI::MenuModel model;
    model.AddHeader("Move to");
    model.AddCheckItem("Workspace 1", true, {}).shortcut = "Super+Shift+1";
    model.AddCheckItem("Workspace 2", false, {}).shortcut = "Super+Shift+2";
    model.AddCheckItem("Workspace 3", false, {}).enabled = false;
    return model;
}

std::vector<UITest::SheetCell> MenuCells()
{
    const UI::Size small{330, 250};
    std::vector<UITest::SheetCell> cells;
    cells.push_back(MenuCell("a menu below its button, nothing active", small,
                             [](Driver& driver, UI::PushButton& button)
                             { driver.window.OpenMenu(FileMenu(), button); }));
    cells.push_back(MenuCell("the second row active", small,
                             [](Driver& driver, UI::PushButton& button)
                             {
                                 driver.window.OpenMenu(FileMenu(), button);
                                 driver.window.OpenedMenu()->SetActive(2);
                             }));
    cells.push_back(MenuCell("check items, the checked one active", small,
                             [](Driver& driver, UI::PushButton& button)
                             {
                                 driver.window.OpenMenu(CheckMenu(), button);
                                 driver.window.OpenedMenu()->SetActive(1);
                             }));
    cells.push_back(MenuCell("check items, nothing active", small,
                             [](Driver& driver, UI::PushButton& button)
                             { driver.window.OpenMenu(CheckMenu(), button); }));
    cells.push_back(MenuCell("a context menu at a point, the last row active", small,
                             [](Driver& driver, UI::PushButton&)
                             {
                                 driver.window.OpenMenuAt(FileMenu(), {80, 90});
                                 driver.window.OpenedMenu()->MoveLast();
                             }));
    cells.push_back(MenuCell("a tooltip below its button", {200, 110},
                             [](Driver& driver, UI::PushButton& button)
                             {
                                 button.SetTip("Opens the menu");
                                 driver.Enter(button.Bounds().x + 5, button.Bounds().y + 5);
                                 driver.Advance(500);
                             }));
    return cells;
}

} // namespace

TEST_CASE("ui menu and tooltip sheets, in every theme", "[ui][menu]")
{
    UITest::CheckSheets("menu", MenuPins, MenuCells(), 2);
}

TEST_CASE("ui menu sheet: a menu that scrolls, at both ends", "[ui][menu]")
{
    const UI::Size window{250, 190};
    std::vector<UITest::SheetCell> cells;
    for (const bool end : {false, true})
    {
        cells.push_back(MenuCell(end ? "scrolled to the end" : "at the top", window,
                                 [end](Driver& driver, UI::PushButton& button)
                                 {
                                     UI::MenuModel model;
                                     for (int row = 1; row <= 12; ++row)
                                     {
                                         model.AddItem("Row " + std::to_string(row), {});
                                     }
                                     driver.window.OpenMenu(std::move(model), button);
                                     if (end)
                                     {
                                         driver.window.OpenedMenu()->MoveLast();
                                     }
                                 }));
    }
    UITest::CheckSheets("menu-scroll", MenuScrollPins, cells, 2);
}

TEST_CASE("ui gallery: the menu button opens the menu by key, a right press opens one at the pointer",
          "[ui][menu][gallery]")
{
    UITest::UseSystemFonts();
    LoadTestArt();
    UI::OffscreenHost host(UI::GalleryWindowSize);
    UI::Window window(host);
    window.SetTextSource(&UI::KeyToCodePoint);
    window.SetReduceMotion(true);
    std::vector<std::string> lines;
    UI::GalleryOptions options;
    options.log = [&lines](const std::string& line) { lines.push_back(line); };
    UI::BuildGallery(window, options);
    Driver driver(host, window);
    driver.KeyFocus(true);
    driver.Settle();

    // The 20th Tab stop is the menu button.
    for (int tab = 0; tab < 20; ++tab)
    {
        driver.Tap(KeyTab);
    }
    driver.Tap(KeyEnter);
    REQUIRE(window.MenuOpen());
    CHECK(lines.back() == "menu opened");
    const UI::Widget* anchor = window.GetRoot().Content()->Find(UI::Role::Button, "Open menu");
    REQUIRE(anchor != nullptr);
    CHECK(host.Popups()[0]->Placement().side == UI::PopupSide::Below);
    CHECK(window.OpenedMenu()->Model().Count() == 6);
    CHECK(window.OpenedMenu()->ActiveRow() == 0);
    driver.Tap(KeyDown);
    driver.Tap(KeyEnter);
    CHECK(lines.back() == "chose Rename");
    CHECK_FALSE(window.MenuOpen());

    UI::HostEvent right = Driver::Pointer(UI::HostEventKind::PointerButton, 600, 400);
    right.button = UI::Button::Right;
    right.pressed = true;
    driver.Send(right);
    REQUIRE(window.MenuOpen());
    CHECK(lines.back() == "context menu opened");
    CHECK(host.Popups()[0]->Placement().side == UI::PopupSide::Corner);
    CHECK(window.OpenedMenu()->ActiveRow() == UI::Menu::None);
    // The release of the press that opened it is nobody's.
    right.pressed = false;
    driver.Send(right);
    CHECK(window.MenuOpen());
}

namespace
{

// A widget that records the kinds of pointer event it is given.
class Probe final : public UI::Widget
{
public:
    bool OnPointer(const UI::PointerEvent& event) override
    {
        kinds.push_back(event.kind);
        return true;
    }

    std::vector<UI::PointerKind> kinds;
};

} // namespace

TEST_CASE("ui menu: the press that closed a menu and its release reach no widget at all",
          "[ui][menu]")
{
    UITest::UseSystemFonts();
    LoadTestArt();
    UI::OffscreenHost host(WindowSize);
    UI::Window window(host);
    auto probe = std::make_unique<Probe>();
    Probe* raw = probe.get();
    window.GetRoot().SetContent(std::move(probe));
    Driver driver(host, window);
    driver.KeyFocus(true);
    driver.Settle();
    UI::MenuModel model;
    model.AddItem("One");
    REQUIRE(window.OpenMenuAt(std::move(model), {200, 200}));
    driver.Press(10, 10);
    driver.Release(10, 10);
    CHECK_FALSE(window.MenuOpen());
    CHECK(std::count(raw->kinds.begin(), raw->kinds.end(), UI::PointerKind::Press) == 0);
    CHECK(std::count(raw->kinds.begin(), raw->kinds.end(), UI::PointerKind::Release) == 0);
    driver.Press(10, 10);
    driver.Release(10, 10);
    CHECK(std::count(raw->kinds.begin(), raw->kinds.end(), UI::PointerKind::Press) == 1);
    CHECK(std::count(raw->kinds.begin(), raw->kinds.end(), UI::PointerKind::Release) == 1);
}

namespace
{

// The picture of a menu as the popover motion draws it at `progress` thousandths, from the whole
// picture: faded to progress * 255 / 1000 and moved down 3 px less 3 px * progress / 1000, the
// rows that leave the buffer lost.
Graphics::Surface Popover(const Graphics::Surface& whole, int32_t progress)
{
    const int32_t rise = 3 - (3 * progress + 500) / 1000;
    const uint32_t opacity = static_cast<uint32_t>((progress * 255 + 500) / 1000);
    Graphics::Surface shown(whole.Width(), whole.Height(),
                            Graphics::PixelFormat::PremultipliedArgb);
    shown.Fill(0);
    for (int32_t y = 0; y < whole.Height(); ++y)
    {
        for (int32_t x = 0; x < whole.Width(); ++x)
        {
            if (y + rise >= 0 && y + rise < whole.Height())
            {
                shown.Pixels()[(y + rise) * whole.Width() + x] =
                    Graphics::ScalePixel(whole.PixelAt(x, y), opacity);
            }
        }
    }
    return shown;
}

bool SamePixels(const Graphics::Surface& a, const Graphics::Surface& b)
{
    return a.Width() == b.Width() && a.Height() == b.Height() &&
           std::equal(a.Pixels(), a.Pixels() + a.Width() * a.Height(), b.Pixels());
}

int32_t Progress(uint64_t ms)
{
    return UI::Ease(static_cast<int32_t>(ms * 1000 / UI::PopupSurface::PopoverMs),
                    UI::StandardEasing());
}

} // namespace

TEST_CASE("ui menu: a menu fades in and rises 3 px over 80 ms, eased", "[ui][menu][motion]")
{
    // The finished picture, from a window that holds still.
    Rig still;
    REQUIRE(still.window.OpenMenu(still.Sample(), *still.button));
    const Graphics::Surface whole = still.Popup().Pixels();

    Rig rig(WindowSize, {0, 0}, UI::ThemeId::Dusk, false);
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    const auto& popup = rig.Popup();
    // Opened at 0 ms: committed, and nothing of it shows yet.
    REQUIRE(popup.Frames().size() == 1);
    CHECK(SamePixels(popup.Pixels(), Popover(whole, 0)));
    CHECK(Progress(0) == 0);
    for (const uint64_t ms : {uint64_t{10}, uint64_t{20}, uint64_t{40}, uint64_t{79}})
    {
        CAPTURE(ms);
        rig.driver.Advance(ms - rig.driver.now);
        rig.driver.Frame();
        CHECK(SamePixels(popup.Pixels(), Popover(whole, Progress(ms))));
    }
    // The rise is upward: at 10 ms the box's top border is below its place, by whole pixels.
    CHECK(3 - (3 * Progress(10) + 500) / 1000 >= 1);
    rig.driver.Advance(1);
    rig.driver.Frame();
    CHECK(SamePixels(popup.Pixels(), whole));
}

TEST_CASE("ui menu: the motion's frames are few, and none follow its end", "[ui][menu][motion]")
{
    Rig rig(WindowSize, {0, 0}, UI::ThemeId::Dusk, false);
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    const auto& popup = rig.Popup();
    // A frame every 4 ms, which is more than a display gives.
    for (int step = 1; step <= 20; ++step)
    {
        rig.driver.Advance(4);
        rig.driver.Frame();
    }
    const size_t frames = popup.Frames().size();
    CHECK(frames >= 3);
    CHECK(frames <= 1 + 20);
    const Graphics::Surface end = popup.Pixels();
    // The last frame is the ordinary one and nothing is drawn, or asked for, after it.
    const size_t requests = rig.host.RequestCount();
    for (int step = 0; step < 10; ++step)
    {
        rig.driver.Advance(50);
        rig.driver.Frame();
    }
    CHECK(popup.Frames().size() == frames);
    CHECK(rig.host.RequestCount() == requests);
    CHECK_FALSE(rig.window.RequestOutstanding());
    CHECK(SamePixels(popup.Pixels(), end));
}

TEST_CASE("ui menu: with reduce motion the picture is whole at once, in one frame",
          "[ui][menu][motion]")
{
    Rig rig;
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    const Graphics::Surface whole = rig.Popup().Pixels();
    for (int step = 0; step < 5; ++step)
    {
        rig.driver.Advance(20);
        rig.driver.Frame();
    }
    CHECK(rig.Popup().Frames().size() == 1);
    CHECK(SamePixels(rig.Popup().Pixels(), whole));
    // The alpha of the box is full: nothing was faded.
    const UI::Point inside = rig.RowPoint(3);
    CHECK((rig.Popup().Pixels().PixelAt(inside.x, inside.y - 6) >> 24) == 0xFF);
}

TEST_CASE("ui menu: the pointer finds the rows at their final place while the menu rises",
          "[ui][menu][motion]")
{
    Rig rig(WindowSize, {0, 0}, UI::ThemeId::Dusk, false);
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    rig.PopupMove(rig.RowPoint(4));
    CHECK(rig.window.OpenedMenu()->ActiveRow() == 4);
    rig.driver.Advance(10);
    rig.driver.Frame();
    rig.PopupPress(rig.RowPoint(1));
    rig.PopupRelease(rig.RowPoint(1));
    CHECK(rig.log == std::vector<std::string>{"alpha"});
}

TEST_CASE("ui menu: a menu closed in the middle of its motion is gone at once",
          "[ui][menu][motion]")
{
    Rig rig(WindowSize, {0, 0}, UI::ThemeId::Dusk, false);
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    rig.driver.Advance(30);
    rig.driver.Frame();
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.PopupCount() == 0);
    const size_t requests = rig.host.RequestCount();
    rig.driver.Advance(200);
    rig.driver.Frame();
    CHECK(rig.PopupCount() == 0);
    // Opening again starts a new motion.
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    CHECK(rig.Popup().Frames().size() == 1);
    CHECK(rig.host.RequestCount() >= requests);
}

TEST_CASE("ui tooltip: a tooltip fades in over 80 ms too, and ends whole", "[ui][menu][motion]")
{
    Rig still;
    still.button->SetTip("Opens the menu");
    UI::Point at = still.Center(*still.button);
    still.driver.Enter(at.x, at.y);
    still.driver.Advance(500);
    REQUIRE(still.PopupCount() == 1);
    const Graphics::Surface whole = still.Popup().Pixels();

    Rig rig(WindowSize, {0, 0}, UI::ThemeId::Dusk, false);
    rig.button->SetTip("Opens the menu");
    at = rig.Center(*rig.button);
    rig.driver.Enter(at.x, at.y);
    rig.driver.Advance(500);
    REQUIRE(rig.PopupCount() == 1);
    CHECK(SamePixels(rig.Popup().Pixels(), Popover(whole, 0)));
    rig.driver.Advance(10);
    rig.driver.Frame();
    CHECK(SamePixels(rig.Popup().Pixels(), Popover(whole, Progress(10))));
    rig.driver.Advance(70);
    rig.driver.Frame();
    CHECK(SamePixels(rig.Popup().Pixels(), whole));
}

TEST_CASE("ui menu: a window takes its host's scale and its popup menu is drawn at it",
          "[ui][menu]")
{
    UITest::UseSystemFonts();
    LoadTestArt();
    const auto menu_size = [](int32_t scale)
    {
        UI::OffscreenHost host({800, 600}, {1920, 1080});
        host.SetScale(scale);
        UI::Window window(host);
        window.SetReduceMotion(true);
        CHECK(window.GetRoot().Scale() == scale);
        auto button = std::make_unique<UI::PushButton>("Open");
        UI::PushButton* raw = button.get();
        window.GetRoot().SetContent(std::move(button));
        UI::MenuModel model;
        model.AddItem("Item");
        REQUIRE(window.OpenMenu(std::move(model), *raw));
        const UI::Menu* menu = window.OpenedMenu();
        CHECK(menu->Scale() == scale);
        return UI::Size{menu->Bounds().width, menu->Bounds().height};
    };
    const UI::Size one = menu_size(1000);
    const UI::Size two = menu_size(2000);
    CHECK(two.height >= 2 * one.height - 2);
    CHECK(two.width >= 2 * one.width - 8);
}

TEST_CASE("a tooltip at 200%: its text starts at the doubled padding", "[ui][tooltip][scale]")
{
    UITest::UseSystemFonts();
    UI::OffscreenHost host({200, 80});
    host.SetScale(2000);
    UI::Window window(host);
    auto view = std::make_unique<UI::TooltipView>("HHHH");
    const UI::TooltipView& tip = *view;
    window.GetRoot().SetContent(std::move(view));
    window.Frame(0);
    const auto& pixels = host.WindowPixels();
    const UI::Rectangle bounds = tip.Bounds();
    const uint32_t fill = pixels.PixelAt(bounds.width / 2, 1);
    // Clear of the rounded corners.
    const int32_t corner = UI::ScalePx(UI::RadiusSmall, 2000);
    int32_t left = bounds.width;
    int32_t top = bounds.height;
    for (int32_t y = 0; y < bounds.height; ++y)
    {
        for (int32_t x = corner; x < bounds.width - corner; ++x)
        {
            if (pixels.PixelAt(x, y) != fill)
            {
                left = std::min(left, x);
                top = std::min(top, y);
            }
        }
    }
    CHECK(left >= UI::ScalePx(UI::TooltipView::PaddingX, 2000));
    CHECK(top >= UI::ScalePx(UI::TooltipView::PaddingY, 2000));
}

namespace
{

// Open With > {Notes, More > {Deep}}, then Plain.
UI::MenuModel Nested(Rig& rig)
{
    UI::MenuModel model;
    UI::MenuModel& with = model.AddSubmenu("Open With");
    with.AddItem("Notes", rig.Say("notes"));
    with.AddSubmenu("More").AddItem("Deep", rig.Say("deep"));
    model.AddItem("Plain", rig.Say("plain"));
    return model;
}

void Over(Rig& rig, size_t popup, size_t row, UI::HostEventKind kind = UI::HostEventKind::PointerMove,
          bool pressed = false)
{
    const UI::Menu* menu =
        popup == 0 ? rig.window.OpenedMenu() : rig.window.OpenedSubmenus().at(popup - 1);
    const UI::Rectangle box = menu->RowRectangle(row);
    UI::HostEvent event = Driver::Pointer(
        kind, rig.Popup(popup).Placement().margin.left + box.x + box.width / 2,
        rig.Popup(popup).Placement().margin.top + box.y + box.height / 2);
    event.surface = &rig.Popup(popup).Handle();
    event.pressed = pressed;
    event.button = UI::Button::Left;
    rig.driver.Send(event);
}

constexpr UI::Size Wide{900, 600};

} // namespace

TEST_CASE("ui menu: an enabled row takes Press as an action and runs like a choice",
          "[ui][menu]")
{
    Rig rig(WindowSize, Wide);
    REQUIRE(rig.window.OpenMenu(rig.Sample(), *rig.button));
    UI::Menu* menu = rig.window.OpenedMenu();
    UI::SemanticNode node;
    REQUIRE(menu->Describe(2, &node));
    CHECK((node.actions & UI::Mask(UI::Action::Press)) != 0);
    CHECK(node.bounds.height > 0);
    REQUIRE(menu->Describe(3, &node));
    CHECK((node.actions & UI::Mask(UI::Action::Press)) == 0);
    REQUIRE(menu->Describe(1, &node));
    CHECK((node.actions & UI::Mask(UI::Action::Press)) == 0);
    CHECK(menu->Perform(2, UI::Action::Press, 0, ""));
    rig.driver.Run(20, 10);
    REQUIRE(rig.log.size() == 1);
    CHECK(rig.log[0] == "alpha");
}

TEST_CASE("ui menu: Right opens a child menu, Left and Escape close one level", "[ui][menu]")
{
    Rig rig(WindowSize, Wide);
    int edges = 0;
    UI::MenuModel model = Nested(rig);
    model.SetOnEdge([&edges](bool) { ++edges; });
    rig.driver.Tap(KeyTab);
    REQUIRE(rig.window.OpenMenu(std::move(model), *rig.button));
    rig.driver.Tap(KeyRight);
    REQUIRE(rig.PopupCount() == 2);
    CHECK(rig.window.OpenedSubmenus().at(0)->ActiveRow() == 0);
    CHECK(rig.window.OpenedMenu()->ActiveRow() == 0);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyEnter);
    REQUIRE(rig.PopupCount() == 3);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.PopupCount() == 2);
    CHECK(rig.window.OpenedSubmenus().at(0)->ActiveRow() == 1);
    rig.driver.Tap(KeyEscape);
    CHECK(rig.PopupCount() == 1);
    CHECK(rig.window.MenuOpen());
    CHECK(edges == 0);
    rig.driver.Tap(KeyLeft);
    CHECK(edges == 1);
    rig.driver.Tap(KeyRight);
    rig.driver.Tap(KeyRight);
    CHECK(edges == 2);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyRight);
    rig.driver.Tap(KeyEnter);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.PopupCount() == 0);
    CHECK(rig.log == std::vector<std::string>{"deep"});
}

TEST_CASE("ui menu: a child opens after the hover delay, beside its row", "[ui][menu]")
{
    Rig rig(WindowSize, Wide);
    REQUIRE(rig.window.OpenMenu(Nested(rig), *rig.button));
    Over(rig, 0, 0);
    rig.driver.Run(UI::Window::SubmenuDelayMs - 10, 10);
    CHECK(rig.PopupCount() == 1);
    rig.driver.Run(20, 10);
    REQUIRE(rig.PopupCount() == 2);
    CHECK(rig.window.OpenedSubmenus().at(0)->ActiveRow() == UI::Menu::None);

    const UI::Point parent = rig.ContentOrigin(0);
    const UI::Point child = rig.ContentOrigin(1);
    CHECK(child.x == parent.x + rig.window.OpenedMenu()->Bounds().width + 3);
    CHECK(child.y == parent.y + rig.window.OpenedMenu()->RowRectangle(0).y - UI::Menu::Inset);

    // Out of the parent and into the child: the parent's row stays lit and nothing closes.
    rig.PopupEvent(UI::HostEventKind::PointerLeave, {0, 0});
    CHECK(rig.window.OpenedMenu()->ActiveRow() == 0);
    Over(rig, 1, 0, UI::HostEventKind::PointerEnter);
    rig.driver.Run(2 * UI::Window::SubmenuDelayMs, 10);
    CHECK(rig.PopupCount() == 2);

    // Another row of the parent closes the child after the same delay.
    Over(rig, 0, 1);
    CHECK(rig.PopupCount() == 2);
    rig.driver.Run(UI::Window::SubmenuDelayMs + 10, 10);
    CHECK(rig.PopupCount() == 1);
    CHECK(rig.log.empty());
}

TEST_CASE("ui menu: a press opens a child at once; its row's choice closes all", "[ui][menu]")
{
    Rig rig(WindowSize, Wide);
    REQUIRE(rig.window.OpenMenu(Nested(rig), *rig.button));
    Over(rig, 0, 0, UI::HostEventKind::PointerButton, true);
    Over(rig, 0, 0, UI::HostEventKind::PointerButton, false);
    REQUIRE(rig.PopupCount() == 2);
    Over(rig, 1, 0, UI::HostEventKind::PointerButton, true);
    Over(rig, 1, 0, UI::HostEventKind::PointerButton, false);
    CHECK(rig.PopupCount() == 0);
    CHECK(rig.log == std::vector<std::string>{"notes"});
}

TEST_CASE("ui menu: an ended child leaves its parent, an ended menu takes the chain", "[ui][menu]")
{
    Rig rig(WindowSize, Wide);
    rig.driver.Tap(KeyTab);
    REQUIRE(rig.window.OpenMenu(Nested(rig), *rig.button));
    rig.driver.Tap(KeyRight);
    UI::HostEvent done;
    done.kind = UI::HostEventKind::PopupDone;
    done.surface = &rig.Popup(1).Handle();
    rig.driver.Send(done);
    CHECK(rig.PopupCount() == 1);
    rig.driver.Tap(KeyRight);
    REQUIRE(rig.PopupCount() == 2);
    done.surface = &rig.Popup(0).Handle();
    rig.driver.Send(done);
    CHECK(rig.PopupCount() == 0);
    CHECK_FALSE(rig.window.MenuOpen());
}
