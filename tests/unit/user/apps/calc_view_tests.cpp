#include <catch2/catch_test_macros.hpp>

#include "user/apps/calc/view.h"
#include "user/ui/art.h"
#include "user/ui/clipboard.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <memory>
#include <string>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using namespace FeatherOS::CalcApp;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyEqual = 13;
constexpr uint16_t KeyFive = 6;
constexpr uint16_t KeyTwo = 3;

class Rig
{
public:
    Rig() : host(WindowSize), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        view = std::make_unique<View>(window, [this] { ++finished; });
        driver.Settle();
        driver.KeyFocus(true);
    }

    void Type(const std::string& text)
    {
        driver.Type(text);
        driver.Settle();
    }

    void Click(Key key)
    {
        const UI::Widget& button = view->ButtonFor(key);
        int32_t x = 0;
        int32_t y = 0;
        for (const UI::Widget* widget = &button; widget != nullptr; widget = widget->Parent())
        {
            x += widget->Bounds().x;
            y += widget->Bounds().y;
        }
        driver.Click(x + button.Bounds().width / 2, y + button.Bounds().height / 2);
        driver.Settle();
    }

    const std::string& Shown() const
    {
        return view->DisplayLabel().Text();
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    std::unique_ptr<View> view;
    int finished = 0;
};

} // namespace

TEST_CASE("calculator: 12 x 12 = shows 144 by keys", "[keypad][ui]")
{
    Rig rig;
    CHECK(rig.Shown() == "0");
    rig.Type("12*12=");
    CHECK(rig.Shown() == "144");
}

TEST_CASE("calculator: 12 x 12 = shows 144 by clicks", "[keypad][ui]")
{
    Rig rig;
    for (const Key key : {Key::Digit1, Key::Digit2, Key::Multiply, Key::Digit1, Key::Digit2})
    {
        rig.Click(key);
    }
    CHECK(rig.Shown() == "12");
    rig.Click(Key::Equals);
    CHECK(rig.Shown() == "144");
    CHECK(rig.window.Focus() == nullptr);
}

TEST_CASE("calculator: Enter is = after a click on another key", "[keypad][ui]")
{
    Rig rig;
    rig.Type("2+3");
    rig.Click(Key::Digit4);
    CHECK(rig.Shown() == "34");
    rig.driver.Tap(KeyEnter);
    CHECK(rig.Shown() == "36");
    rig.driver.Tap(KeyEnter);
    CHECK(rig.Shown() == "36");
}

TEST_CASE("calculator: Escape clears, Backspace erases, the shifted keys type", "[keypad][ui]")
{
    Rig rig;
    rig.Type("123");
    rig.driver.Tap(KeyBackspace);
    CHECK(rig.Shown() == "12");
    rig.driver.Tap(KeyEscape);
    CHECK(rig.Shown() == "0");
    rig.driver.Tap(KeyFive);
    rig.driver.Tap(KeyEqual, UI::Mask(UI::Modifier::Shift));
    rig.driver.Tap(KeyTwo);
    rig.driver.Tap(KeyEnter);
    CHECK(rig.Shown() == "7");
    rig.driver.Tap(KeyFive, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.Shown() == "0.07");
}

TEST_CASE("calculator: Super+C and Ctrl+C copy the display", "[keypad][ui]")
{
    Rig rig;
    rig.Type("0.1+0.2=");
    UI::Clipboard::Clear();
    rig.driver.Tap(KeyC, UI::Mask(UI::Modifier::Super));
    CHECK(UI::Clipboard::Get() == "0.3");
    UI::Clipboard::Clear();
    rig.driver.Tap(KeyC, UI::Mask(UI::Modifier::Control));
    CHECK(UI::Clipboard::Get() == "0.3");
}

TEST_CASE("calculator: division by zero shows Error until C", "[keypad][ui]")
{
    Rig rig;
    rig.Type("1/0=");
    CHECK(rig.Shown() == "Error");
    rig.Type("5");
    CHECK(rig.Shown() == "Error");
    rig.Click(Key::Clear);
    CHECK(rig.Shown() == "0");
}

TEST_CASE("calculator: the bar has File and Edit", "[keypad][ui]")
{
    Rig rig;
    REQUIRE(rig.view->Menus().MenuCount() == 2);
    CHECK(rig.view->Menus().Title(0) == "File");
    CHECK(rig.view->Menus().Title(1) == "Edit");
}

TEST_CASE("calculator: KeyFor maps the keyboard", "[keypad]")
{
    Key key;
    CHECK(View::KeyFor(KeyEnter, 0, &key));
    CHECK(key == Key::Equals);
    CHECK(View::KeyFor(96, 0, &key));
    CHECK(key == Key::Equals);
    CHECK(View::KeyFor(KeyEscape, 0, &key));
    CHECK(key == Key::Clear);
    CHECK(View::KeyFor(11, 0, &key));
    CHECK(key == Key::Digit0);
    CHECK(View::KeyFor(82, 0, &key));
    CHECK(key == Key::Digit0);
    CHECK(View::KeyFor(52, 0, &key));
    CHECK(key == Key::Point);
    CHECK(View::KeyFor(9, UI::Mask(UI::Modifier::Shift), &key));
    CHECK(key == Key::Multiply);
    CHECK_FALSE(View::KeyFor(KeyC, 0, &key));
    CHECK_FALSE(View::KeyFor(11, UI::Mask(UI::Modifier::Control), &key));
}
