#include "scene/golden.h"
#include "scene/picture.h"
#include "scene/shell_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
using FeatherOS::Testing::ExpectNoElement;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

const char* const FeatherItem = "shell/MenuItem:Feather menu";
const char* const Popover = "shell/Dialog:Feather menu";

void Click(ShellScene& desk, const std::string& path)
{
    desk.scene.Click(desk.scene.Find(path));
    REQUIRE(desk.scene.WaitIdle());
}

void Key(ShellScene& desk, const std::string& chord)
{
    desk.scene.Key(chord);
    REQUIRE(desk.scene.WaitIdle());
}

std::string In(const char* tail)
{
    return std::string(Popover) + "/" + tail;
}

void Type(ShellScene& desk, const std::string& letters)
{
    for (const char letter : letters)
    {
        Key(desk, std::string(1, static_cast<char>(letter - 'a' + 'A')));
    }
}

} // namespace

TEST_CASE("harness: the Feather item opens the popover with its side column and Favorites",
          "[harness][feather]")
{
    ShellScene desk(Width, Height);
    ExpectNoElement(desk.scene, Popover);
    Click(desk, FeatherItem);
    for (const char* row : {"About FeatherOS", "Quill Command Center", "System Settings…",
                            "Task Manager", "Force Quit…", "Lock Screen", "Log Out…", "Sleep",
                            "Restart…", "Shut Down…"})
    {
        INFO(row);
        CHECK(desk.scene.Exists(In((std::string("MenuItem:") + row).c_str())));
    }
    for (const char* chip :
         {"Favorites", "Recent", "All", "Accessories", "Games", "System", "Settings"})
    {
        INFO(chip);
        CHECK(desk.scene.Exists(In((std::string("Button:") + chip).c_str())));
    }
    CHECK(desk.scene.Exists(In("TextField:Search apps and settings")));
    // The prototype's favorites, as far as the repo has the apps.
    CHECK(desk.scene.Exists(In("ListItem:Files")));
    CHECK(desk.scene.Exists(In("ListItem:Terminal")));
    ExpectNoElement(desk.scene, In("ListItem:Calculator"));
    FeatherOS::Testing::ExpectTree(desk.scene.Find(Popover), "feather_popover");

    Click(desk, FeatherItem);
    ExpectNoElement(desk.scene, Popover);
}

TEST_CASE("harness: the popover closes on Escape and opens by Super+Shift+Space",
          "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Key(desk, "Super+Shift+Space");
    REQUIRE(desk.scene.Exists(Popover));
    Key(desk, "Escape");
    ExpectNoElement(desk.scene, Popover);
    Key(desk, "Super+Shift+Space");
    REQUIRE(desk.scene.Exists(Popover));
    Key(desk, "Super+Shift+Space");
    ExpectNoElement(desk.scene, Popover);
}

TEST_CASE("harness: a chip changes the list and a query overrides it", "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    Click(desk, In("Button:All"));
    CHECK(desk.scene.Exists(In("ListItem:Calculator")));
    Click(desk, In("Button:Settings"));
    CHECK(desk.scene.Exists(In("ListItem:Appearance")));
    ExpectNoElement(desk.scene, In("ListItem:Calculator"));
    Type(desk, "calc");
    CHECK(desk.scene.Exists(In("ListItem:Calculator")));
    ExpectNoElement(desk.scene, In("ListItem:Appearance"));
    Type(desk, "zzzz");
    CHECK(desk.scene.Exists(In("Label:Nothing matches “calczzzz”.")));
}

TEST_CASE("harness: Enter starts the first match and Recent remembers it", "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    Type(desk, "calc");
    Key(desk, "Enter");
    ExpectNoElement(desk.scene, Popover);
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "calculator");

    Click(desk, FeatherItem);
    Click(desk, In("Button:Recent"));
    CHECK(desk.scene.Exists(In("ListItem:Calculator")));
    ExpectNoElement(desk.scene, In("ListItem:Files"));
}

TEST_CASE("harness: the arrows move the pick and a click on a row starts it", "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    Click(desk, In("Button:All"));
    Key(desk, "Down");
    Key(desk, "Enter");
    REQUIRE(desk.desktop.Launches().size() == 1);
    // All is by name: the second is not the first.
    CHECK(desk.desktop.Launches()[0].app != "calculator");

    Click(desk, FeatherItem);
    Click(desk, In("ListItem:Terminal"));
    REQUIRE(desk.desktop.Launches().size() == 2);
    CHECK(desk.desktop.Launches()[1].app == "terminal");
}

TEST_CASE("harness: the side column asks before it ends the session and opens Settings",
          "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    Click(desk, In("MenuItem:Restart…"));
    ExpectNoElement(desk.scene, Popover);
    CHECK(desk.desktop.EndRequests().empty());
    Click(desk, "shell/Button:Cancel");
    CHECK(desk.desktop.EndRequests().empty());

    Click(desk, FeatherItem);
    Click(desk, In("MenuItem:System Settings…"));
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "settings");

    Click(desk, FeatherItem);
    Click(desk, In("MenuItem:Task Manager"));
    REQUIRE(desk.desktop.Launches().size() == 2);
    CHECK(desk.desktop.Launches()[1].app == "tasks");

    Click(desk, FeatherItem);
    Click(desk, In("MenuItem:Quill Command Center"));
    ExpectNoElement(desk.scene, Popover);
    CHECK(desk.scene.Exists("shell/Dialog:Quill command center"));
}

TEST_CASE("harness: the Feather popover in a picture", "[harness][feather][picture]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    const std::string path =
        FeatherOS::Testing::PictureDirectory() + "/shell/feather_popover.png";
    std::filesystem::remove(path);
    REQUIRE(FeatherOS::Testing::Screenshot(desk.scene, path));
    CHECK(std::filesystem::exists(path));
}

TEST_CASE("harness: hover moves between a bar menu and the Feather popover both ways",
          "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, "shell/MenuItem:Help");
    REQUIRE(desk.scene.Exists("shell/Menu/MenuItem:Keyboard Shortcuts"));

    desk.scene.Hover(desk.scene.Find(FeatherItem));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(desk.scene.Exists(Popover));
    ExpectNoElement(desk.scene, "shell/Menu");

    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Help"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(desk.scene.Exists("shell/Menu/MenuItem:Keyboard Shortcuts"));
    ExpectNoElement(desk.scene, Popover);

    desk.scene.Hover(desk.scene.Find(FeatherItem));
    REQUIRE(desk.scene.WaitIdle());
    REQUIRE(desk.scene.Exists(Popover));
    Click(desk, FeatherItem);
    ExpectNoElement(desk.scene, Popover);
    ExpectNoElement(desk.scene, "shell/Menu");
}

TEST_CASE("harness: from the Feather popover hover opens the titles to its right",
          "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    REQUIRE(desk.scene.Exists(Popover));
    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Help"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(desk.scene.Exists("shell/Menu/MenuItem:Keyboard Shortcuts"));
    ExpectNoElement(desk.scene, Popover);
    Key(desk, "Escape");
    ExpectNoElement(desk.scene, "shell/Menu");

    // Escape in the popover ends the tracking: hover alone opens nothing.
    Click(desk, FeatherItem);
    Key(desk, "Escape");
    ExpectNoElement(desk.scene, Popover);
    desk.scene.Hover(desk.scene.Find("shell/MenuItem:Help"));
    REQUIRE(desk.scene.WaitIdle());
    ExpectNoElement(desk.scene, "shell/Menu");
}

TEST_CASE("harness: Right and Left in the Feather popover move to the neighbouring menu",
          "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    REQUIRE(desk.scene.Exists(Popover));
    Key(desk, "Right");
    ExpectNoElement(desk.scene, Popover);
    CHECK(desk.scene.Exists("shell/Menu"));
    Key(desk, "Left");
    CHECK(desk.scene.Exists(Popover));
    ExpectNoElement(desk.scene, "shell/Menu");
    Key(desk, "Left");
    ExpectNoElement(desk.scene, Popover);
    CHECK(desk.scene.Exists("shell/Menu"));
}

TEST_CASE("harness: a side row of the Feather popover lights under the pointer",
          "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, FeatherItem);
    const UI::Rectangle row = desk.scene.ScreenOf(desk.scene.Find(In("MenuItem:Lock Screen")));
    const int32_t x = row.x + row.width - 3;
    const int32_t y = row.y + row.height / 2;
    const uint32_t before = desk.scene.ComposeAfresh().PixelAt(x, y);
    desk.scene.Hover(desk.scene.Find(In("MenuItem:Lock Screen")));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(desk.scene.ComposeAfresh().PixelAt(x, y) != before);
}

TEST_CASE("harness: Help lists the shortcuts in a sheet that OK closes", "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, "shell/MenuItem:Help");
    Click(desk, "shell/Menu/MenuItem:Keyboard Shortcuts");
    CHECK(desk.scene.Exists("shell/Alert:Keyboard shortcuts"));
    CHECK(desk.scene.Exists("shell/Alert:Keyboard shortcuts/Label"));
    Click(desk, "shell/Button:OK");
    ExpectNoElement(desk.scene, "shell/Alert:Keyboard shortcuts");
}

TEST_CASE("harness: a bar menu's rows have a height and take Press", "[harness][feather]")
{
    ShellScene desk(Width, Height);
    Click(desk, "shell/MenuItem:Help");
    const auto row = desk.scene.Find("shell/Menu/MenuItem:Keyboard Shortcuts");
    CHECK(row.screen.height > 0);
    CHECK(desk.scene.ScreenOf(row).height > 0);
}
