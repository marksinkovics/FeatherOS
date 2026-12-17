#include "scene/shell_fixture.h"

#include "user/ui/gallery.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace
{

namespace UI = FeatherOS::UI;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

void InstallMenus(ShellScene& desk)
{
    desk.desktop.Install("elements",
                         [](UI::Application& application)
                         {
                             application.SetStill(true);
                             UI::Window* window =
                                 application.OpenWindow("UI Elements", UI::GalleryWindowSize);
                             REQUIRE(window != nullptr);
                             UI::BuildGallery(*window, {});
                             UI::MenuBarModel menus;
                             for (const char* title : {"File", "Edit", "View"})
                             {
                                 UI::MenuModel* menu = menus.AddMenu(title);
                                 REQUIRE(menu != nullptr);
                                 menu->AddItem(std::string(title) + " item", [] {});
                             }
                             application.SetMenus(menus);
                         });
}

void Click(ShellScene& desk, const std::string& path)
{
    desk.scene.Click(desk.scene.Find(path));
    REQUIRE(desk.scene.WaitIdle());
}

bool Open(ShellScene& desk, const char* title)
{
    return desk.scene.Exists(std::string("shell/Menu/MenuItem:") + title + " item");
}

} // namespace

// The open menu's popup surface, shadow margin included, lies over the titles to its right; its
// margin takes no input.
TEST_CASE("harness: another menu title switches menus on either side of the open one",
          "[harness][bar]")
{
    ShellScene desk(Width, Height);
    InstallMenus(desk);
    Click(desk, "shell/Button:UI Elements");
    Click(desk, "shell/MenuItem:Edit");
    REQUIRE(Open(desk, "Edit"));

    for (const char* title : {"View", "File", "View", "Edit", "File"})
    {
        desk.scene.Hover(desk.scene.Find(std::string("shell/MenuItem:") + title));
        REQUIRE(desk.scene.WaitIdle());
        CHECK(Open(desk, title));
    }
}

TEST_CASE("harness: a pointer walked along the bar opens each title it enters",
          "[harness][bar]")
{
    ShellScene desk(Width, Height);
    InstallMenus(desk);
    Click(desk, "shell/Button:UI Elements");
    Click(desk, "shell/MenuItem:File");
    REQUIRE(Open(desk, "File"));

    const UI::Rectangle from = desk.scene.ScreenOf(desk.scene.Find("shell/MenuItem:File"));
    const UI::Rectangle to = desk.scene.ScreenOf(desk.scene.Find("shell/MenuItem:View"));
    const int32_t y = from.y + from.height / 2;
    for (int32_t x = from.x + from.width / 2; x <= to.x + to.width / 2; x += 3)
    {
        desk.scene.MovePointer(x, y);
    }
    REQUIRE(desk.scene.WaitIdle());
    CHECK(Open(desk, "View"));
    CHECK_FALSE(Open(desk, "File"));
}

TEST_CASE("harness: coming up from the open menu onto another title opens that title's menu",
          "[harness][bar]")
{
    ShellScene desk(Width, Height);
    InstallMenus(desk);
    Click(desk, "shell/Button:UI Elements");
    Click(desk, "shell/MenuItem:File");
    REQUIRE(Open(desk, "File"));

    const UI::Rectangle row = desk.scene.ScreenOf(desk.scene.Find("shell/Menu/MenuItem:File item"));
    const UI::Rectangle edit = desk.scene.ScreenOf(desk.scene.Find("shell/MenuItem:Edit"));
    const int32_t x = row.x + row.width / 2;
    desk.scene.MovePointer(x, row.y + row.height / 2);
    REQUIRE(desk.scene.WaitIdle());
    for (int32_t y = row.y; y >= edit.y + edit.height / 2; y -= 3)
    {
        desk.scene.MovePointer(x, y);
        REQUIRE(desk.scene.WaitIdle());
    }
    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Edit"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(Open(desk, "Edit"));
    CHECK_FALSE(Open(desk, "File"));
}

// What differs from a quick click on a small screen: a press held for a while, the shadow margin
// at 200%, and the pointer resting on each title long enough for a tooltip.
TEST_CASE("harness: hover switches menus at 200% after a slow click", "[harness][bar]")
{
    constexpr uint16_t LeftButton = 0x110;
    for (const int32_t scale : {1000, 2000})
    {
        INFO("scale " << scale);
        ShellScene desk(1920, 1080, {}, FeatherOS::Desktop::Shell::DockPosition::Bottom, false, {},
                        scale);
        InstallMenus(desk);
        Click(desk, "shell/Button:UI Elements");
        const UI::Rectangle file = desk.scene.ScreenOf(desk.scene.Find("shell/MenuItem:File"));
        desk.scene.MovePointer(file.x + file.width / 2, file.y + file.height / 2);
        REQUIRE(desk.scene.WaitIdle());
        desk.scene.Press(LeftButton, true);
        REQUIRE(desk.scene.WaitIdle());
        desk.scene.Advance(120);
        desk.scene.Press(LeftButton, false);
        REQUIRE(desk.scene.WaitIdle());
        REQUIRE(Open(desk, "File"));

        for (const char* title : {"Edit", "View", "File", "Edit"})
        {
            desk.scene.Advance(700);
            desk.scene.Hover(desk.scene.Find(std::string("shell/MenuItem:") + title));
            REQUIRE(desk.scene.WaitIdle());
            CHECK(Open(desk, title));
        }
    }
}

TEST_CASE("harness: a menu left open for minutes still switches on hover", "[harness][bar]")
{
    ShellScene desk(Width, Height);
    InstallMenus(desk);
    Click(desk, "shell/Button:UI Elements");
    Click(desk, "shell/MenuItem:File");
    REQUIRE(Open(desk, "File"));
    for (int step = 0; step < 130; ++step)
    {
        desk.scene.Advance(1000);
    }
    CHECK(Open(desk, "File"));
    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Edit"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(Open(desk, "Edit"));
    CHECK_FALSE(Open(desk, "File"));
}

TEST_CASE("harness: a click on the open title and Escape close the menu after a hover switch",
          "[harness][bar]")
{
    ShellScene desk(Width, Height);
    InstallMenus(desk);
    Click(desk, "shell/Button:UI Elements");
    Click(desk, "shell/MenuItem:File");
    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Edit"));
    REQUIRE(desk.scene.WaitIdle());
    REQUIRE(Open(desk, "Edit"));

    Click(desk, "shell/MenuItem:Edit");
    CHECK_FALSE(Open(desk, "Edit"));

    Click(desk, "shell/MenuItem:View");
    REQUIRE(Open(desk, "View"));
    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Edit"));
    REQUIRE(desk.scene.WaitIdle());
    REQUIRE(Open(desk, "Edit"));
    desk.scene.Key("Escape");
    REQUIRE(desk.scene.WaitIdle());
    CHECK_FALSE(Open(desk, "Edit"));
    CHECK_FALSE(Open(desk, "View"));
}

// With the app focused, the compositor runs between the destroy of the open menu's popup and the
// create of the next: the keyboard goes back to the app, and the bar's loss of it arrives after the
// new menu opened.
TEST_CASE("harness: hover and Right switch menus when the compositor runs between messages",
          "[harness][bar]")
{
    ShellScene desk(Width, Height);
    InstallMenus(desk);
    Click(desk, "shell/Button:UI Elements");
    Click(desk, "elements/Button:Primary");
    desk.scene.InterleaveWrites(true);
    Click(desk, "shell/MenuItem:File");
    REQUIRE(Open(desk, "File"));

    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Edit"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(Open(desk, "Edit"));
    CHECK_FALSE(Open(desk, "File"));

    desk.scene.Hover(desk.scene.Find("shell/MenuItem:File"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(Open(desk, "File"));

    desk.scene.Key("Right");
    REQUIRE(desk.scene.WaitIdle());
    CHECK(Open(desk, "Edit"));
    CHECK_FALSE(Open(desk, "File"));
}
