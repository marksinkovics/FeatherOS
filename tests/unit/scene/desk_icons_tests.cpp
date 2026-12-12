#include "scene/golden.h"
#include "scene/shell_fixture.h"

#include "user/desktop/shell/icons_view.h"
#include "user/desktop/wire/messages.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace
{

namespace UI = FeatherOS::UI;
namespace W = FeatherOS::Desktop::Wire;
using FeatherOS::Desktop::Shell::DockPosition;
using FeatherOS::Testing::ExpectNoElement;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

std::string Ask(ShellScene& desk, const char* text)
{
    W::SettingSet body = {};
    W::CopyString(body.text, W::SettingTextLength, text);
    desk.shell->OnAppSetting(1, body);
    REQUIRE(desk.scene.WaitIdle());
    return text;
}

void DoubleClick(ShellScene& desk, const char* path)
{
    const auto element = desk.scene.Find(path);
    desk.scene.Click(element);
    desk.scene.Click(element);
    REQUIRE(desk.scene.WaitIdle());
}

} // namespace

TEST_CASE("desk icons T19: three icons at the right, 76 wide, 84 apart", "[harness][desk]")
{
    ShellScene desk(Width, Height, {}, DockPosition::Bottom, true);
    const UI::Rectangle home = desk.scene.Find("shell/#desk-Home").screen;
    const UI::Rectangle system = desk.scene.Find("shell/#desk-System").screen;
    const UI::Rectangle trash = desk.scene.Find("shell/#desk-Trash").screen;
    CHECK(home.x + home.width == Width - 14);
    CHECK(home.width == 76);
    CHECK(home.y == 40);
    CHECK(system.y - home.y == 84);
    CHECK(trash.y - system.y == 84);
}

TEST_CASE("desk icons T19: below 720 px, with the setting off or without the option: none",
          "[harness][desk]")
{
    {
        ShellScene desk(640, 480, {}, DockPosition::Bottom, true);
        ExpectNoElement(desk.scene, "shell/#desk-Home");
    }
    {
        ShellScene desk(Width, Height);
        ExpectNoElement(desk.scene, "shell/#desk-Home");
    }
    ShellScene desk(Width, Height, {}, DockPosition::Bottom, true);
    REQUIRE(desk.scene.Exists("shell/#desk-Home"));
    Ask(desk, "desktop.icons=off");
    ExpectNoElement(desk.scene, "shell/#desk-Home");
    Ask(desk, "desktop.icons=on");
    CHECK(desk.scene.Exists("shell/#desk-Home"));
}

TEST_CASE("desk icons T29: a double click opens Files, Settings and the Trash", "[harness][desk]")
{
    ShellScene desk(Width, Height, {}, DockPosition::Bottom, true);
    desk.scene.Click(desk.scene.Find("shell/#desk-Home"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(desk.desktop.Launches().empty());
    DoubleClick(desk, "shell/#desk-System");
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "settings");
    DoubleClick(desk, "shell/#desk-Trash");
    REQUIRE(desk.desktop.Launches().size() == 2);
    CHECK(desk.desktop.Launches()[1].app == "files");
}

TEST_CASE("desk icons T29: a right press on the desk opens the root menu", "[harness][desk]")
{
    ShellScene desk(Width, Height, {}, DockPosition::Bottom, true);
    desk.scene.RightClick(300, 300);
    REQUIRE(desk.scene.WaitIdle());
    REQUIRE(desk.scene.Exists("shell/Menu/MenuItem:Show Desktop"));
    desk.scene.Click(desk.scene.Find("shell/Menu/MenuItem:System Settings…"));
    REQUIRE(desk.scene.WaitIdle());
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "settings");

    Ask(desk, "desktop.menu=off");
    desk.scene.RightClick(300, 300);
    REQUIRE(desk.scene.WaitIdle());
    CHECK(desk.scene.OpenPopups().empty());
}
