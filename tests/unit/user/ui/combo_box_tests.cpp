#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/combo_box.h"
#include "user/ui/layout.h"
#include "user/ui/menu.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace UI = FeatherOS::UI;

using UITest::Driver;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeySpace = 57;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDown = 108;

struct ScaledHost
{
    explicit ScaledHost(int32_t scale) : host({320, 260}, {320, 260})
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
        host.SetScale(scale);
    }

    UI::OffscreenHost host;
};

class Rig : private ScaledHost
{
public:
    explicit Rig(int32_t scale = 1000, UI::ThemeId theme = UI::ThemeId::Dusk)
        : ScaledHost(scale), window(host), driver(host, window)
    {
        window.SetTheme(UI::BaseTheme(theme));
        window.SetReduceMotion(true);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({20, 20, 20, 20});
        UI::LayoutParams start;
        start.align = UI::Align::Start;
        auto made = std::make_unique<UI::ComboBox>(window);
        made->SetLabel("Sort order");
        for (const char* name : {"Name", "Date modified", "Size", "Kind"})
        {
            made->AddItem(name);
        }
        made->SetSelected(1);
        made->SetLayout(start);
        made->SetOnChanged([this](size_t index) { changes.push_back(index); });
        combo = made.get();
        column->Add(std::move(made));
        window.GetRoot().SetContent(std::move(column));
        driver.Settle();
        driver.KeyFocus(true);
        window.SetFocus(combo);
    }

    UI::Point Center() const
    {
        const UI::Rectangle bounds = combo->Bounds();
        return {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2};
    }

    // A row's centre in the popup's own pixels.
    UI::Point RowPoint(size_t row) const
    {
        const auto popups = host.Popups();
        REQUIRE(popups.size() == 1);
        const UI::Rectangle rectangle = window.OpenedMenu()->RowRectangle(row);
        return {popups[0]->Placement().margin.left + rectangle.x + rectangle.width / 2,
                popups[0]->Placement().margin.top + rectangle.y + rectangle.height / 2};
    }

    void PopupEvent(UI::HostEventKind kind, UI::Point at, bool pressed)
    {
        UI::HostEvent event = Driver::Pointer(kind, at.x, at.y);
        event.surface = &host.Popups()[0]->Handle();
        event.pressed = pressed;
        event.button = UI::Button::Left;
        driver.Send(event);
    }

    void ClickRow(size_t row)
    {
        const UI::Point at = RowPoint(row);
        PopupEvent(UI::HostEventKind::PointerMove, at, false);
        PopupEvent(UI::HostEventKind::PointerButton, at, true);
        PopupEvent(UI::HostEventKind::PointerButton, at, false);
    }

    UI::SemanticNode Node() const
    {
        UI::SemanticNode node;
        REQUIRE(combo->Describe(0, &node));
        return node;
    }

    using ScaledHost::host;
    UI::Window window;
    Driver driver;
    UI::ComboBox* combo = nullptr;
    std::vector<size_t> changes;
};

} // namespace

TEST_CASE("ui combo box: it names itself, shows the selection and is one Tab stop",
          "[ui][combo]")
{
    Rig rig;
    const UI::SemanticNode node = rig.Node();
    CHECK(node.role == UI::Role::Button);
    CHECK(node.name == "Sort order");
    CHECK(node.value == "Date modified");
    CHECK((node.states & UI::Mask(UI::State::HasPopup)) != 0);
    CHECK((node.states & UI::Mask(UI::State::Expanded)) == 0);
    CHECK((node.states & UI::Mask(UI::State::Focusable)) != 0);
    CHECK(rig.combo->Selected() == 1);
    CHECK(rig.combo->ItemCount() == 4);
    rig.combo->SetSelected(9);
    CHECK(rig.combo->Selected() == 4);
    CHECK(rig.Node().value.empty());
    CHECK(rig.changes.empty());
}

TEST_CASE("ui combo box: Space, Enter and Down open the list on the selected item",
          "[ui][combo]")
{
    for (const uint16_t key : {KeySpace, KeyEnter, KeyDown})
    {
        Rig rig;
        INFO("key " << key);
        rig.driver.Tap(key);
        REQUIRE(rig.window.MenuOpen());
        REQUIRE(rig.window.OpenedMenu() != nullptr);
        CHECK(rig.window.OpenedMenu()->ActiveRow() == 1);
        CHECK(rig.window.OpenedMenu()->Model().Count() == 4);
        CHECK(rig.window.OpenedMenu()->Model().At(1).checked);
        CHECK_FALSE(rig.window.OpenedMenu()->Model().At(0).checked);
        CHECK((rig.Node().states & UI::Mask(UI::State::Expanded)) != 0);
        CHECK(rig.window.OpenedMenu()->Bounds().width >= rig.combo->Bounds().width);
    }
}

TEST_CASE("ui combo box: arrows move, Enter picks, Escape closes", "[ui][combo]")
{
    Rig rig;
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyEnter);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.changes == std::vector<size_t>{2});
    CHECK(rig.combo->Selected() == 2);
    CHECK(rig.Node().value == "Size");

    rig.driver.Tap(KeySpace);
    rig.driver.Tap(KeyUp);
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.combo->Selected() == 2);
    CHECK(rig.changes.size() == 1);

    rig.driver.Tap(KeySpace);
    rig.driver.Tap(KeyEnter);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.changes.size() == 1);
}

TEST_CASE("ui combo box: a click opens, hover and click pick, a second click closes",
          "[ui][combo]")
{
    Rig rig;
    const UI::Point at = rig.Center();
    rig.driver.Click(at.x, at.y);
    REQUIRE(rig.window.MenuOpen());
    CHECK(rig.window.MenuAnchorId() == rig.combo->Id());

    rig.PopupEvent(UI::HostEventKind::PointerMove, rig.RowPoint(3), false);
    CHECK(rig.window.OpenedMenu()->ActiveRow() == 3);
    CHECK(rig.changes.empty());
    rig.ClickRow(3);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.changes == std::vector<size_t>{3});
    CHECK(rig.combo->Selected() == 3);

    rig.driver.Click(at.x, at.y);
    REQUIRE(rig.window.MenuOpen());
    rig.driver.Click(at.x, at.y);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.changes.size() == 1);
}

TEST_CASE("ui combo box: a disabled or empty one does not open, Press does", "[ui][combo]")
{
    Rig rig;
    rig.combo->SetEnabled(false);
    rig.driver.Tap(KeyDown);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK_FALSE(rig.combo->Open());
    rig.combo->SetEnabled(true);
    CHECK(rig.combo->Perform(0, UI::Action::Press, 0, {}));
    CHECK(rig.window.MenuOpen());

    UI::ComboBox empty(rig.window);
    CHECK_FALSE(empty.Focusable());
    CHECK_FALSE(empty.Open());
}

TEST_CASE("ui combo box: a menu left open for a removed control does nothing", "[ui][combo]")
{
    Rig rig;
    rig.driver.Tap(KeyDown);
    REQUIRE(rig.window.MenuOpen());
    UI::Box* column = static_cast<UI::Box*>(rig.window.GetRoot().Content());
    rig.window.SetFocus(nullptr);
    static_cast<void>(column->Remove(*rig.combo));
    rig.combo = nullptr;
    if (rig.window.MenuOpen())
    {
        rig.ClickRow(0);
    }
    CHECK(rig.changes.empty());
}

TEST_CASE("ui combo box: it is 26 design pixels high at every scale", "[ui][combo][scale]")
{
    int32_t widest = 0;
    for (const int32_t scale : {1000, 1250, 1500, 1750, 2000})
    {
        Rig rig(scale);
        const UI::Rectangle bounds = rig.combo->Bounds();
        INFO("scale " << scale);
        CHECK(bounds.height == UI::ScalePx(UI::ControlHeight, scale));
        CHECK(bounds.width > widest);
        widest = bounds.width;
        rig.driver.Tap(KeyDown);
        REQUIRE(rig.window.MenuOpen());
        CHECK(rig.window.OpenedMenu()->Bounds().width >= bounds.width);
    }
}

TEST_CASE("ui combo box: the box takes the theme's raised fill and its border", "[ui][combo][theme]")
{
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::Paper})
    {
        Rig rig(1000, id);
        const UI::Theme theme = UI::BaseTheme(id);
        rig.window.Frame(0);
        const FeatherOS::Graphics::Surface& pixels = rig.host.WindowPixels();
        const UI::Rectangle bounds = rig.combo->Bounds();
        const int32_t middle = bounds.y + bounds.height / 2;
        CHECK((pixels.PixelAt(bounds.x + 4, middle) & 0xFFFFFF) == (theme.raised & 0xFFFFFF));
        CHECK((pixels.PixelAt(bounds.x, middle) & 0xFFFFFF) == (theme.line & 0xFFFFFF));
        // The chevron sits in the right padding: some pixel there is not the fill.
        bool chevron = false;
        for (int32_t x = bounds.x + bounds.width - 22; x < bounds.x + bounds.width - 10; ++x)
        {
            for (int32_t y = bounds.y + 4; y < bounds.y + bounds.height - 4; ++y)
            {
                chevron = chevron || (pixels.PixelAt(x, y) & 0xFFFFFF) != (theme.raised & 0xFFFFFF);
            }
        }
        CHECK(chevron);
    }
}
