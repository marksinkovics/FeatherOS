// Host twins of the ELEMENTS sessions of tools/smoke/cases/elements.py: the same steps and the
// same log lines, through the compositor's core. The smoke case stays; it keeps the screen, the
// real timing and the pictures. Not twinned: the themes' pictures (a guirender comparison of the
// first frame, in scene_tests.cpp for dusk) and the "elements without a compositor" run.

#include "scene/scene.h"

#include "scene/golden.h"

#include "user/ui/controls/button.h"
#include "user/ui/gallery.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace UI = FeatherOS::UI;
using FeatherOS::Testing::ExpectNoElement;
using FeatherOS::Testing::ExpectState;
using FeatherOS::Testing::ExpectTree;
using FeatherOS::Testing::Scene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

// The cascade and the frame of the compositor's windows (tools/smoke/cases/compositor.py).
constexpr int32_t Border = 1;
constexpr int32_t TitleBar = 32;
constexpr int32_t CascadeX = 24;
constexpr int32_t CascadeY = 12;
constexpr int32_t CascadeStepX = 26;
constexpr int32_t CascadeStepY = 22;
// What the gallery's menu measures (design 1.6) and the margin its shadow needs in the popup's
// buffer; the compositor holds the box this far inside the screen.
constexpr int32_t MenuBoxWidth = 190;
constexpr int32_t MenuBoxHeight = 139;
constexpr int32_t MenuMarginLeft = 33;
constexpr int32_t MenuMarginTop = 25;
constexpr int32_t MenuMarginBottom = 41;
constexpr int32_t MenuGap = 3;
constexpr int32_t MenuClamp = 6;
constexpr int32_t TabsToMenu = 20;
constexpr int32_t TabsToDialog = 22;
// A press on the page's padding, which no control takes, gives the window the keyboard.
constexpr int32_t PageX = 4;
constexpr int32_t PageY = 4;
// How far inside the screen's corner the context menu's press lands.
constexpr int32_t FarInsetX = 24;
constexpr int32_t FarInsetY = 5;
constexpr int32_t BystanderPressX = 6;
// Inside the bystander's button, whose hit area is one control high.
constexpr int32_t BystanderPressY = 10;
constexpr int64_t ToastMs = 4500;
constexpr int WalkBack = 7;

class Session
{
public:
    Scene scene;
    std::vector<std::string> log;
    UI::Window* window = nullptr;

    Session() : scene(Width, Height) {}

    void Open(UI::Size size)
    {
        UI::Application& application = scene.Launch("elements");
        application.SetStill(true);
        window = application.OpenWindow("UI Elements", size);
        REQUIRE(window != nullptr);
        UI::GalleryOptions options;
        options.log = [this](const std::string& line) { log.push_back(line); };
        UI::BuildGallery(*window, options);
        REQUIRE(scene.WaitIdle());
    }

    UI::Application& OpenBystander(int* heard)
    {
        UI::Application& application = scene.Launch("b");
        application.SetStill(true);
        UI::Window* other = application.OpenWindow("b", {150, 90});
        REQUIRE(other != nullptr);
        auto button = std::make_unique<UI::PushButton>("Bystander");
        button->SetOnActivated([heard] { ++*heard; });
        other->GetRoot().SetContent(std::move(button));
        REQUIRE(scene.WaitIdle());
        return application;
    }

    // The page's padding gets the keyboard for the window, and the pointer leaves.
    void GiveKeyboard()
    {
        const UI::Rectangle content = scene.Find("elements").screen;
        scene.Click(content.x + PageX, content.y + PageY);
        REQUIRE(scene.WaitIdle());
        scene.MovePointer(Width - 1, Height - 1);
        REQUIRE(scene.WaitIdle());
    }

    void Key(const std::string& chord)
    {
        scene.Key(chord);
        REQUIRE(scene.WaitIdle());
    }

    void Tabs(int count)
    {
        for (int tab = 0; tab < count; ++tab)
        {
            Key("Tab");
        }
    }

    bool Said(const std::string& line, size_t from = 0) const
    {
        for (size_t at = from; at < log.size(); ++at)
        {
            if (log[at] == line)
            {
                return true;
            }
        }
        return false;
    }

    std::string Tree() const
    {
        return UI::DumpTree(*window, false);
    }
};

int32_t Clamped(int32_t wanted, int32_t screen, int32_t box)
{
    return std::max(std::min(wanted, screen - MenuClamp - box), MenuClamp);
}

std::vector<uint8_t> Rgb(const FeatherOS::Graphics::Surface& surface)
{
    std::vector<uint8_t> bytes;
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            const uint32_t pixel = surface.PixelAt(x, y);
            bytes.push_back(static_cast<uint8_t>(pixel >> 16));
            bytes.push_back(static_cast<uint8_t>(pixel >> 8));
            bytes.push_back(static_cast<uint8_t>(pixel));
        }
    }
    return bytes;
}

std::string PathOf(const std::string& focus)
{
    const size_t space = focus.find(' ');
    return "elements/" + focus.substr(0, space) + ":" + focus.substr(space + 1);
}

} // namespace

TEST_CASE("elements twin (run 1): a click on Primary prints its line and leaves the window as it was",
          "[harness]")
{
    Session session;
    session.Open(UI::GalleryWindowSize);
    // Pointer focus draws no ring, so the picture is the first frame's again once the pointer left.
    session.scene.MovePointer(Width - 1, Height - 1);
    REQUIRE(session.scene.WaitIdle());
    const std::vector<uint8_t> first = Rgb(session.scene.Screen());
    session.scene.Click(session.scene.Find("elements/Button:Primary"));
    REQUIRE(session.scene.WaitIdle());
    CHECK(session.Said("activated Primary"));
    ExpectState(session.scene, "elements/Button:Primary", UI::State::Focused);
    session.scene.MovePointer(Width - 1, Height - 1);
    REQUIRE(session.scene.WaitIdle());
    CHECK((Rgb(session.scene.Screen()) == first));
}

TEST_CASE("elements twin (run 3): menus and the presses that close them", "[harness]")
{
    Session session;
    int heard = 0;
    session.OpenBystander(&heard);
    const int32_t content_width = Width - CascadeX - CascadeStepX - 2 * Border;
    const int32_t content_height = Height - CascadeY - CascadeStepY - TitleBar - 2 * Border;
    session.Open({content_width, content_height});
    REQUIRE(session.scene.Windows().size() == 2);
    const Scene::Mapped bystander = session.scene.Windows()[0];
    const Scene::Mapped elements = session.scene.Windows()[1];
    REQUIRE(elements.x == bystander.x + CascadeStepX);
    REQUIRE(elements.y == bystander.y + CascadeStepY);
    REQUIRE(elements.x + content_width == Width - Border);
    REQUIRE(elements.y + content_height == Height - Border);

    const auto expect_popup = [&](int32_t wanted_x, int32_t wanted_y)
    {
        REQUIRE(session.scene.OpenPopups().size() == 1);
        const Scene::Popup popup = session.scene.OpenPopups().back();
        CHECK(popup.width == MenuBoxWidth + 2 * MenuMarginLeft);
        CHECK(popup.height == MenuBoxHeight + MenuMarginTop + MenuMarginBottom);
        CHECK(popup.x == Clamped(wanted_x, Width, MenuBoxWidth) - MenuMarginLeft);
        CHECK(popup.y == Clamped(wanted_y, Height, MenuBoxHeight) - MenuMarginTop);
    };

    session.GiveKeyboard();
    session.Tabs(TabsToMenu);
    REQUIRE(session.log.back() == "focus Button Open menu");
    ExpectState(session.scene, "elements/Button:Open menu", UI::State::Focused);
    session.Key("Enter");
    REQUIRE(session.Said("menu opened"));
    const UI::Rectangle opener = session.scene.Find("elements/Button:Open menu").screen;
    expect_popup(opener.x, opener.y + opener.height + MenuGap);
    ExpectState(session.scene, "elements/MenuItem:Open", UI::State::Selected);
    session.Key("Down");
    ExpectState(session.scene, "elements/MenuItem:Open", UI::State::Selected, false);
    ExpectState(session.scene, "elements/MenuItem:Rename", UI::State::Selected);
    session.Key("Enter");
    CHECK(session.Said("chose Rename"));
    ExpectNoElement(session.scene, "elements/Menu");
    CHECK(session.scene.OpenPopups().empty());
    const std::string chosen = session.Tree();

    const int32_t far_x = Width - FarInsetX;
    const int32_t far_y = Height - FarInsetY;
    size_t mark = session.log.size();
    session.scene.RightClick(far_x, far_y);
    REQUIRE(session.scene.WaitIdle());
    REQUIRE(session.Said("context menu opened", mark));
    expect_popup(far_x, far_y);

    // A press on a control of the window closes the menu and the control does not hear it.
    mark = session.log.size();
    session.scene.Click(session.scene.Find("elements/Button:Delete"));
    REQUIRE(session.scene.WaitIdle());
    ExpectNoElement(session.scene, "elements/Menu");
    CHECK(session.scene.OpenPopups().empty());
    CHECK_FALSE(session.Said("activated Delete", mark));
    CHECK(session.Tree() == chosen);

    session.scene.RightClick(far_x, far_y);
    REQUIRE(session.scene.WaitIdle());
    REQUIRE(session.Said("context menu opened", mark));
    expect_popup(far_x, far_y);

    // A press on the bystander closes it, goes nowhere and does not raise the window.
    const FeatherOS::Desktop::SceneFile before = session.scene.Describe();
    session.scene.Click(bystander.x + BystanderPressX, bystander.y + BystanderPressY);
    REQUIRE(session.scene.WaitIdle());
    ExpectNoElement(session.scene, "elements/Menu");
    CHECK(session.scene.OpenPopups().empty());
    CHECK(heard == 0);
    ExpectState(session.scene, "b/Button:Bystander", UI::State::Focused, false);
    ExpectState(session.scene, "b/Button:Bystander", UI::State::Pressed, false);
    CHECK(session.Tree() == chosen);
    const FeatherOS::Desktop::SceneFile after = session.scene.Describe();
    REQUIRE(after.windows.size() == before.windows.size());
    for (size_t at = 0; at < after.windows.size(); ++at)
    {
        CHECK(after.windows[at].id == before.windows[at].id);
        CHECK(after.windows[at].focused == before.windows[at].focused);
    }
    // The same press with no menu open is heard, so that the one above was withheld and not lost.
    session.scene.Click(bystander.x + BystanderPressX, bystander.y + BystanderPressY);
    REQUIRE(session.scene.WaitIdle());
    CHECK(heard == 1);
}

TEST_CASE("elements twin (run 4): the keyboard session of dialog, alert and toast", "[harness]")
{
    Session session;
    session.Open(UI::GalleryWindowSize);
    session.GiveKeyboard();
    session.Tabs(TabsToDialog);
    REQUIRE(session.log.back() == "focus Button Show dialog");

    session.Key("Enter");
    CHECK(session.log.back() == "dialog opened");
    REQUIRE(session.scene.Exists("elements/Dialog"));
    ExpectState(session.scene, "elements/Dialog/Button:Replace", UI::State::Focused);
    ExpectTree(*session.window, "elements_dialog_open");

    size_t mark = session.log.size();
    session.Key("Escape");
    CHECK(session.Said("dialog cancelled", mark));
    ExpectNoElement(session.scene, "elements/Dialog");
    ExpectState(session.scene, "elements/Button:Show dialog", UI::State::Focused);
    const std::string cancelled = session.Tree();

    session.Key("Enter");
    CHECK(session.log.back() == "dialog opened");
    REQUIRE(session.scene.Exists("elements/Dialog"));
    mark = session.log.size();
    session.Key("Enter");
    CHECK(session.Said("dialog chose Replace", mark));
    ExpectNoElement(session.scene, "elements/Dialog");
    CHECK(session.Tree() == cancelled);

    // The alert's and the notification's buttons are the next two stops.
    session.Key("Tab");
    CHECK(session.log.back() == "focus Button Show alert");
    session.Key("Tab");
    CHECK(session.log.back() == "focus Button Show notification");
    const std::string notified = session.Tree();
    const int64_t pressed = session.scene.Now();
    session.Key("Enter");
    CHECK(session.log.back() == "toast shown");
    REQUIRE(session.scene.Exists("elements/Toast"));
    ExpectTree(*session.window, "elements_toast");

    std::string why;
    CHECK_FALSE(session.scene.WaitFor([] { return false; }, ToastMs - 500, &why));
    CHECK(session.scene.Exists("elements/Toast"));
    REQUIRE(session.scene.WaitFor([&] { return !session.scene.Exists("elements/Toast"); }, 1000,
                                  &why));
    CHECK(session.scene.Now() - pressed >= ToastMs);
    CHECK(session.Tree() == notified);
}

namespace
{

struct Operation
{
    const char* key;
    // The line it must print, "" for none.
    const char* line;
};

struct Stop
{
    const char* focus;
    std::vector<Operation> operations;
};

// The order and the lines of WALK_STOPS in tools/smoke/cases/elements.py.
const std::vector<Stop>& WalkStops()
{
    static const std::vector<Stop> stops = {
        {"Button Primary", {{"Space", "activated Primary"}}},
        {"Button Default", {{"Space", "activated Default"}}},
        {"Button Quiet", {{"Space", "activated Quiet"}}},
        {"Button Delete", {{"Space", "activated Delete"}}},
        {"TextField Search files", {{"Enter", "entered Search files"}}},
        {"TextField Folder name", {{"Enter", "entered Folder name"}}},
        {"TextField Rename to", {{"Enter", "entered Rename to"}}},
        {"CheckBox Show hidden files", {{"Space", "toggled Show hidden files off"}}},
        {"CheckBox Use 24-hour clock", {{"Space", "toggled Use 24-hour clock on"}}},
        {"RadioButton Sleep", {{"Down", "selected Shut down"}}},
        {"Switch Wi-Fi", {{"Space", "toggled Wi-Fi off"}}},
        {"Switch Do Not Disturb", {{"Space", "toggled Do Not Disturb on"}}},
        {"SegmentedControl Range", {{"Right", "selected Week"}}},
        {"Button Sort order", {{"Down", ""}, {"Down", ""}, {"Enter", "chose Date modified"}}},
        {"Slider Sample slider", {{"Right", "changed Slider 63"}}},
        {"TabList Sample tabs", {{"Right", "selected tab Sharing"}}},
        {"SegmentedControl Tab position", {{"Right", "tab position 1"}}},
        {"TabList View tabs", {{"Right", "selected page Sharing"}}},
        {"List Sample list", {{"Down", "selected system"}}},
        {"Button Open menu", {{"Enter", "menu opened"}, {"Escape", ""}}},
        {"Button Hover for tip", {{"Space", ""}}},
        {"Button Show dialog", {{"Enter", "dialog opened"}, {"Escape", "dialog cancelled"}}},
        {"Button Show alert", {{"Enter", "alert opened"}, {"Enter", "alert chose OK"}}},
        {"Button Show notification", {}},
        {"SegmentedControl Alert type", {{"Right", "selected Error"}}},
        {"ScrollView Scroll bar sample", {{"Down", ""}}},
        {"Button Open file", {{"Enter", "open dialog opened"}, {"Escape", "open cancelled"}}},
        {"Button Save file", {{"Enter", "save dialog opened"}, {"Escape", "save cancelled"}}},
        {"Table Sample table", {{"Down", "selected wickdeep"}}},
        {"IconGrid Sample icons", {{"Right", "selected Files"}}},
        {"TextArea Sample text", {{"X", "edited Sample text"}}},
    };
    return stops;
}

} // namespace

TEST_CASE("elements twin (run 5): the Tab walk over every stop and the keys that work them",
          "[harness]")
{
    Session session;
    session.Open(UI::GalleryWindowSize);
    session.GiveKeyboard();
    for (const Stop& stop : WalkStops())
    {
        INFO("stop " << stop.focus);
        size_t mark = session.log.size();
        session.Key("Tab");
        REQUIRE(session.log.size() == mark + 1);
        REQUIRE(session.log.back() == std::string("focus ") + stop.focus);
        ExpectState(session.scene, PathOf(stop.focus), UI::State::Focused);
        for (const Operation& operation : stop.operations)
        {
            INFO("key " << operation.key);
            mark = session.log.size();
            session.Key(operation.key);
            if (*operation.line != '\0')
            {
                REQUIRE(session.Said(operation.line, mark));
            }
        }
    }
    // Back from the last stop to the notification's button, then Enter.
    for (int back = 0; back < WalkBack; ++back)
    {
        session.Key("Shift+Tab");
    }
    REQUIRE(session.log.back() == "focus Button Show notification");
    session.Key("Enter");
    CHECK(session.log.back() == "toast shown");
    CHECK(session.scene.Exists("elements/Toast"));
}
