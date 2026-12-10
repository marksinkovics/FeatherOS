#include "scene/golden.h"
#include "scene/shell_fixture.h"

#include "user/desktop/session/session_wire.h"
#include "user/ui/gallery.h"
#include "user/ui/window.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
namespace Session = FeatherOS::Desktop::Session;
using FeatherOS::Testing::ExpectNoElement;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

void InstallElements(ShellScene& desk)
{
    desk.desktop.Install("elements",
                         [](UI::Application& application)
                         {
                             application.SetStill(true);
                             UI::Window* window =
                                 application.OpenWindow("UI Elements", UI::GalleryWindowSize);
                             REQUIRE(window != nullptr);
                             UI::BuildGallery(*window, {});
                         });
}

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

} // namespace

TEST_CASE("harness: the dock starts an app, brings it back and quits it", "[harness]")
{
    ShellScene desk(Width, Height);
    InstallElements(desk);
    Click(desk, "shell/Button:UI Elements");
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "elements");
    CHECK(desk.desktop.Launches()[0].note.empty());
    CHECK(desk.scene.Exists("elements/Button:Primary"));
    REQUIRE(desk.scene.Describe().windows.size() == 1);

    Key(desk, "Super+M");
    REQUIRE(desk.scene.Describe().windows.at(0).minimized);
    Click(desk, "shell/Button:UI Elements");
    CHECK_FALSE(desk.scene.Describe().windows.at(0).minimized);
    CHECK(desk.desktop.Launches().size() == 1);

    desk.scene.RightClick(desk.scene.Find("shell/Button:UI Elements"));
    REQUIRE(desk.scene.WaitIdle());
    Click(desk, "shell/Menu/MenuItem:Quit");
    CHECK(desk.scene.Describe().windows.empty());
    ExpectNoElement(desk.scene, "elements/Button:Primary");
}

TEST_CASE("harness: a launch that fails is said in a notification", "[harness]")
{
    ShellScene desk(Width, Height);
    InstallElements(desk);
    desk.desktop.Answer(Session::LaunchStatus::CannotStart);
    Click(desk, "shell/Button:UI Elements");
    CHECK(desk.desktop.Launches().size() == 1);
    CHECK(desk.scene.Describe().windows.empty());
    Click(desk, "shell/MenuItem:Notifications");
    CHECK(desk.scene.Exists("shell/Group:Notifications/Label:Could not open UI Elements"));
    CHECK(desk.scene.Exists("shell/Group:Notifications/Label:cannot start"));
}

TEST_CASE("harness: the Feather menu asks before it ends the session", "[harness]")
{
    ShellScene desk(Width, Height);
    Click(desk, "shell/MenuItem:Feather menu");
    Click(desk, "shell/Menu/MenuItem:Restart…");
    CHECK(desk.desktop.EndRequests().empty());
    Click(desk, "shell/Button:Cancel");
    CHECK(desk.desktop.EndRequests().empty());
    ExpectNoElement(desk.scene, "shell/Button:Cancel");

    Click(desk, "shell/MenuItem:Feather menu");
    Click(desk, "shell/Menu/MenuItem:Log Out…");
    Click(desk, "shell/Button:Log Out");
    REQUIRE(desk.desktop.EndRequests().size() == 1);
    CHECK(desk.desktop.EndRequests()[0] == Session::EndLogOut);

    Click(desk, "shell/MenuItem:Feather menu");
    Click(desk, "shell/Menu/MenuItem:System Settings…");
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "settings");
}

TEST_CASE("harness: Quill finds an app and starts it", "[harness]")
{
    ShellScene desk(Width, Height);
    InstallElements(desk);
    Key(desk, "Super+Space");
    for (const char* letter : {"E", "L", "E", "M"})
    {
        Key(desk, letter);
    }
    CHECK(desk.scene.Exists("shell/Dialog:Quill command center/Label:UI Elements"));
    Key(desk, "Enter");
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "elements");
    CHECK(desk.scene.Exists("elements/Button:Primary"));
    ExpectNoElement(desk.scene, "shell/Dialog:Quill command center");
}

TEST_CASE("harness: the shell in the harness reads nothing of the host's", "[harness]")
{
    const std::filesystem::path home =
        std::filesystem::temp_directory_path() / "featheros-shell-home";
    std::filesystem::create_directories(home / ".config");
    std::ofstream(home / ".config/desktop.conf") << "dock.items=calculator\n";
    const char* before = std::getenv("HOME");
    const std::string real = before != nullptr ? before : "";
    setenv("HOME", home.c_str(), 1);
    {
        ShellScene desk(Width, Height);
        CHECK(desk.scene.Exists("shell/Button:Terminal"));
        ExpectNoElement(desk.scene, "shell/Button:Calculator");
        CHECK(desk.scene.Exists("shell/Button:Mon 30 Nov  09:41"));
    }
    if (before != nullptr)
    {
        setenv("HOME", real.c_str(), 1);
    }
    else
    {
        unsetenv("HOME");
    }
    std::filesystem::remove_all(home);
}
