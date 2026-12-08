#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/simple.h"
#include "user/ui/controls/tab_view.h"
#include "user/ui/dialog.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <cstdint>
#include <memory>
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
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyTab = 15;
constexpr UI::Size WindowSize{300, 200};

bool Same(const Rectangle& a, const Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

class ViewRig
{
public:
    ViewRig() : host(WindowSize), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        auto view = std::make_unique<UI::TabView>();
        tabs = view.get();
        for (const char* name : {"General", "Sharing", "Details"})
        {
            auto button = std::make_unique<UI::PushButton>(std::string(name) + " button");
            buttons.push_back(button.get());
            tabs->AddTab(name, std::move(button));
        }
        window.GetRoot().SetContent(std::move(view));
        driver.Settle();
    }

    size_t VisiblePages() const
    {
        size_t count = 0;
        for (size_t index = 0; index < tabs->TabCount(); ++index)
        {
            count += tabs->PageAt(index)->Active() ? 1 : 0;
        }
        return count;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::TabView* tabs = nullptr;
    std::vector<UI::PushButton*> buttons;
};

} // namespace

TEST_CASE("ui tab view: exactly the selected page is shown", "[ui][tabview]")
{
    ViewRig rig;
    CHECK(rig.tabs->TabCount() == 3);
    CHECK(rig.tabs->Selected() == 0);
    CHECK(rig.VisiblePages() == 1);
    CHECK(rig.buttons[0]->Active());
    rig.tabs->SetSelected(2);
    rig.driver.Settle();
    CHECK(rig.VisiblePages() == 1);
    CHECK(rig.buttons[2]->Active());
    CHECK_FALSE(rig.buttons[0]->Active());
    rig.tabs->SetSelected(9);
    CHECK(rig.tabs->Selected() == 2);
    CHECK(rig.tabs->PageAt(3) == nullptr);
}

TEST_CASE("ui tab view: a click on a tab shows its page and calls back once", "[ui][tabview]")
{
    ViewRig rig;
    std::vector<size_t> changed;
    rig.tabs->SetOnChanged([&](size_t index) { changed.push_back(index); });
    const Rectangle bar = rig.tabs->Bar().Bounds();
    const Rectangle tab = rig.tabs->Bar().TabRectangle(1);
    rig.driver.Click(bar.x + tab.x + 12, bar.y + 10);
    CHECK(rig.tabs->Selected() == 1);
    CHECK(rig.VisiblePages() == 1);
    CHECK(rig.buttons[1]->Active());
    CHECK(changed == std::vector<size_t>{1});
    rig.tabs->SetSelected(0);
    CHECK(changed.size() == 1);
}

TEST_CASE("ui tab view: a hidden page is not in the focus order", "[ui][tabview]")
{
    ViewRig rig;
    rig.tabs->SetSelected(1);
    rig.driver.Settle();
    std::vector<UI::Widget*> order;
    for (int step = 0; step < 6; ++step)
    {
        rig.driver.Tap(KeyTab);
        order.push_back(rig.window.Focus());
    }
    CHECK(order[0] == &rig.tabs->Bar());
    CHECK(order[1] == rig.buttons[1]);
    for (UI::Widget* focus : order)
    {
        CHECK(focus != rig.buttons[0]);
        CHECK(focus != rig.buttons[2]);
    }
}

TEST_CASE("ui tab view: each position lays the bar and the pages out", "[ui][tabview]")
{
    ViewRig rig;
    const UI::Size bar_size = rig.tabs->Bar().Measure(UI::Unbounded);
    struct Case
    {
        UI::TabPosition position;
        Rectangle bar;
        Rectangle pages;
    };
    const int32_t width = WindowSize.width;
    const int32_t height = WindowSize.height;
    const Case cases[] = {
        {UI::TabPosition::Top,
         {0, 0, width, bar_size.height},
         {0, bar_size.height, width, height - bar_size.height}},
        {UI::TabPosition::Bottom,
         {0, height - bar_size.height, width, bar_size.height},
         {0, 0, width, height - bar_size.height}},
    };
    for (const Case& test : cases)
    {
        rig.tabs->SetPosition(test.position);
        rig.driver.Settle();
        CHECK(Same(rig.tabs->Bar().Bounds(), test.bar));
        CHECK(Same(rig.tabs->PageAt(0)->Parent()->Bounds(), test.pages));
    }
    rig.tabs->SetPosition(UI::TabPosition::Left);
    rig.driver.Settle();
    const UI::Size column = rig.tabs->Bar().Measure(UI::Unbounded);
    CHECK(Same(rig.tabs->Bar().Bounds(), {0, 0, column.width, height}));
    CHECK(Same(rig.tabs->PageAt(0)->Parent()->Bounds(),
               {column.width, 0, width - column.width, height}));
    rig.tabs->SetPosition(UI::TabPosition::Right);
    rig.driver.Settle();
    CHECK(Same(rig.tabs->Bar().Bounds(), {width - column.width, 0, column.width, height}));
    CHECK(Same(rig.tabs->PageAt(0)->Parent()->Bounds(), {0, 0, width - column.width, height}));
    CHECK(rig.tabs->Position() == UI::TabPosition::Right);
}

TEST_CASE("ui tab view: a vertical bar stacks equal tabs as wide as the bar", "[ui][tabview]")
{
    ViewRig rig;
    rig.tabs->SetPosition(UI::TabPosition::Left);
    rig.driver.Settle();
    UI::TabBar& bar = rig.tabs->Bar();
    const Rectangle first = bar.TabRectangle(0);
    const Rectangle second = bar.TabRectangle(1);
    CHECK(first.x == 0);
    CHECK(first.y == 0);
    CHECK(first.width == bar.Bounds().width);
    CHECK(second.y == first.height + UI::TabBar::TabGap);
    CHECK(second.height == first.height);
    CHECK(bar.Measure(UI::Unbounded).height ==
          3 * first.height + 2 * UI::TabBar::TabGap);
}

TEST_CASE("ui tab view: a vertical bar takes Up and Down and wraps", "[ui][tabview]")
{
    ViewRig rig;
    rig.tabs->SetPosition(UI::TabPosition::Left);
    rig.driver.Settle();
    rig.driver.Tap(KeyTab);
    REQUIRE(rig.window.Focus() == &rig.tabs->Bar());
    rig.driver.Tap(KeyDown);
    CHECK(rig.tabs->Selected() == 1);
    CHECK(rig.buttons[1]->Active());
    rig.driver.Tap(KeyRight);
    CHECK(rig.tabs->Selected() == 1);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.tabs->Selected() == 1);
    rig.driver.Tap(KeyUp);
    rig.driver.Tap(KeyUp);
    CHECK(rig.tabs->Selected() == 2);
    rig.driver.Tap(KeyDown);
    CHECK(rig.tabs->Selected() == 0);
    rig.driver.Tap(KeyEnd);
    CHECK(rig.tabs->Selected() == 2);
    rig.driver.Tap(KeyHome);
    CHECK(rig.tabs->Selected() == 0);
}

TEST_CASE("ui tab view: a horizontal bar takes Left and Right", "[ui][tabview]")
{
    ViewRig rig;
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeyRight);
    CHECK(rig.tabs->Selected() == 1);
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.tabs->Selected() == 2);
}

TEST_CASE("ui tab view: changing the position changes the layout at run time", "[ui][tabview]")
{
    ViewRig rig;
    const Rectangle top = rig.tabs->PageAt(0)->Parent()->Bounds();
    rig.tabs->SetPosition(UI::TabPosition::Left);
    rig.driver.Settle();
    const Rectangle left = rig.tabs->PageAt(0)->Parent()->Bounds();
    CHECK(left.x > top.x);
    CHECK(left.y == 0);
    rig.tabs->SetPosition(UI::TabPosition::Top);
    rig.driver.Settle();
    CHECK(Same(rig.tabs->PageAt(0)->Parent()->Bounds(), top));
}

TEST_CASE("ui tab view: the tree has a tab list, its tabs and the selected panel",
          "[ui][tabview]")
{
    ViewRig rig;
    rig.tabs->Bar().SetLabel("Settings");
    const std::string tree = UI::DumpTree(rig.window, false);
    CHECK(tree.find("TabList \"Settings\"") != std::string::npos);
    CHECK(tree.find("Tab \"Sharing\"") != std::string::npos);
    CHECK(tree.find("TabPanel \"General\"") != std::string::npos);
    CHECK(tree.find("TabPanel \"Sharing\"") == std::string::npos);
    rig.tabs->SetSelected(1);
    const std::string next = UI::DumpTree(rig.window, false);
    CHECK(next.find("TabPanel \"Sharing\"") != std::string::npos);
    CHECK(next.find("TabPanel \"General\"") == std::string::npos);
}

TEST_CASE("ui dialog: an alert's type gives it a glyph in the badge's tone", "[ui][dialog]")
{
    struct Case
    {
        UI::AlertType type;
        UI::GlyphId glyph;
        UI::Tone tone;
    };
    const Case cases[] = {
        {UI::AlertType::Ok, UI::GlyphId::Check, UI::Tone::Ok},
        {UI::AlertType::Warning, UI::GlyphId::Warning, UI::Tone::Warn},
        {UI::AlertType::Error, UI::GlyphId::Error, UI::Tone::Bad},
        {UI::AlertType::Info, UI::GlyphId::Info, UI::Tone::Info},
    };
    UITest::UseSystemFonts();
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    for (const Case& test : cases)
    {
        UI::OffscreenHost host({320, 260});
        UI::Window window(host);
        Driver driver(host, window);
        window.SetReduceMotion(true);
        window.GetRoot().SetContent(std::make_unique<UI::Widget>());
        window.ShowAlert("Disk full", "Free some space.",
                         {{"OK", UI::ButtonKind::Primary, {}}}, test.type);
        driver.Settle();
        UI::DialogBox* box = window.OpenDialog();
        REQUIRE(box != nullptr);
        CHECK(box->Type() == test.type);
        REQUIRE(box->Icon() != nullptr);
        CHECK(box->Icon()->Glyph() == test.glyph);
        CHECK(box->Icon()->GetTone() == test.tone);
        CHECK(box->Icon()->Bounds().x < box->Box().x + box->Box().width / 2);
    }
    UI::OffscreenHost host({320, 260});
    UI::Window window(host);
    Driver driver(host, window);
    window.SetReduceMotion(true);
    window.GetRoot().SetContent(std::make_unique<UI::Widget>());
    window.ShowAlert("Disk full", "", {});
    driver.Settle();
    CHECK(window.OpenDialog()->Type() == UI::AlertType::None);
    CHECK(window.OpenDialog()->Icon() == nullptr);
}

TEST_CASE("ui tab view: the line and the accent mark lie on the pages' side", "[ui][tabview]")
{
    ViewRig rig;
    const UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    rig.window.SetTheme(theme);
    rig.tabs->SetSelected(1);
    const auto pixel = [&](int32_t x, int32_t y)
    { return rig.host.Compose().PixelAt(x, y) & 0xFFFFFFU; };
    const uint32_t accent = theme.accent & 0xFFFFFFU;
    const uint32_t line = theme.line & 0xFFFFFFU;
    for (const UI::TabPosition position :
         {UI::TabPosition::Top, UI::TabPosition::Bottom, UI::TabPosition::Left,
          UI::TabPosition::Right})
    {
        rig.tabs->SetPosition(position);
        rig.driver.Settle();
        const Rectangle bar = rig.tabs->Bar().Bounds();
        const Rectangle selected = rig.tabs->Bar().TabRectangle(1);
        const Rectangle other = rig.tabs->Bar().TabRectangle(0);
        const int32_t sx = bar.x + selected.x + selected.width / 2;
        const int32_t sy = bar.y + selected.y + selected.height / 2;
        const int32_t ox = bar.x + other.x + other.width / 2;
        const int32_t oy = bar.y + other.y + other.height / 2;
        // The pages' side of the bar, as the coordinate along the cross axis.
        const bool vertical = position == UI::TabPosition::Left || position == UI::TabPosition::Right;
        const int32_t edge = position == UI::TabPosition::Top      ? bar.y + bar.height - 1
                             : position == UI::TabPosition::Bottom ? bar.y
                             : position == UI::TabPosition::Left   ? bar.x + bar.width - 1
                                                                    : bar.x;
        const int32_t inward = position == UI::TabPosition::Top || position == UI::TabPosition::Left
                                   ? -1
                                   : 1;
        INFO("position " << static_cast<int>(position));
        CHECK(pixel(vertical ? edge : ox, vertical ? oy : edge) == line);
        CHECK(pixel(vertical ? edge : sx, vertical ? sy : edge) == accent);
        CHECK(pixel(vertical ? edge + inward : sx, vertical ? sy : edge + inward) == accent);
        CHECK(pixel(vertical ? edge + 2 * inward : sx, vertical ? sy : edge + 2 * inward) !=
              accent);
    }
}
