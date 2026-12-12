#include "scene/golden.h"
#include "scene/shell_fixture.h"

#include "user/desktop/session/session_wire.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/gallery.h"
#include "user/ui/window.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <string>

#include <unistd.h>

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
    Click(desk, "shell/Dialog:Feather menu/MenuItem:Restart…");
    CHECK(desk.desktop.EndRequests().empty());
    Click(desk, "shell/Button:Cancel");
    CHECK(desk.desktop.EndRequests().empty());
    ExpectNoElement(desk.scene, "shell/Button:Cancel");

    Click(desk, "shell/MenuItem:Feather menu");
    Click(desk, "shell/Dialog:Feather menu/MenuItem:Log Out…");
    Click(desk, "shell/Button:Log Out");
    REQUIRE(desk.desktop.EndRequests().size() == 1);
    CHECK(desk.desktop.EndRequests()[0] == Session::EndLogOut);

    Click(desk, "shell/MenuItem:Feather menu");
    Click(desk, "shell/Dialog:Feather menu/MenuItem:System Settings…");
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

namespace
{

class ScreenshotHome
{
public:
    ScreenshotHome()
        : m_root(std::filesystem::temp_directory_path() /
                ("featheros-shell-shots-" + std::to_string(getpid()))),
          m_folder(m_root / "Screenshots")
    {
        const char* before = std::getenv("HOME");
        m_before = before != nullptr ? before : "";
        m_had_home = before != nullptr;
        std::filesystem::remove_all(m_root);
        std::filesystem::create_directories(m_folder);
        setenv("HOME", m_root.c_str(), 1);
    }

    ~ScreenshotHome()
    {
        if (m_had_home)
        {
            setenv("HOME", m_before.c_str(), 1);
        }
        else
        {
            unsetenv("HOME");
        }
        std::filesystem::remove_all(m_root);
    }

    ScreenshotHome(const ScreenshotHome&) = delete;
    ScreenshotHome& operator=(const ScreenshotHome&) = delete;

    const std::filesystem::path& Folder() const { return m_folder; }

private:
    std::filesystem::path m_root;
    std::filesystem::path m_folder;
    std::string m_before;
    bool m_had_home = false;
};

const char* const ShotName = "Screenshot 2026-01-01 at 00.00.00.png";

void PressShow(ShellScene& desk, const std::string& text, uint32_t flags)
{
    namespace W = FeatherOS::Desktop::Wire;
    W::Notify notify = {};
    notify.id = 1;
    notify.flags = flags;
    std::memcpy(notify.text, text.data(), text.size());
    desk.shell->OnNotification(7, notify);
    REQUIRE(desk.scene.WaitIdle());
    // A press on a toast younger than ToastPressGuardMs does nothing.
    desk.scene.Advance(500);
    Click(desk, "shell/MenuItem:Notifications");
    Click(desk, "shell/Group:Notifications/Button:Show");
}

constexpr uint32_t ShowBoth = FeatherOS::Desktop::Wire::NoticeShowFolder |
                              FeatherOS::Desktop::Wire::NoticeShowFile;

} // namespace

TEST_CASE("harness: Show opens the saved screenshot in the viewer", "[harness][notices]")
{
    ShellScene desk(Width, Height);
    const ScreenshotHome home;
    const std::filesystem::path file = home.Folder() / ShotName;
    std::ofstream(file) << "png";
    PressShow(desk, std::string("Screenshot saved\n") + ShotName, ShowBoth);
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "viewer");
    CHECK(desk.desktop.Launches()[0].documents == std::vector<std::string>{file.string()});
    CHECK(desk.desktop.Launches()[0].note.empty());
}

TEST_CASE("harness: Show falls back to the folder in Files", "[harness][notices]")
{
    ShellScene desk(Width, Height);
    const ScreenshotHome home;
    std::string text = std::string("Screenshot saved\n") + ShotName;
    uint32_t flags = ShowBoth;
    SECTION("the file is gone")
    {
    }
    SECTION("the name is a folder")
    {
        std::filesystem::create_directory(home.Folder() / ShotName);
    }
    SECTION("the name is a link to a file")
    {
        std::ofstream(home.Folder() / "other") << "png";
        std::filesystem::create_symlink(home.Folder() / "other", home.Folder() / ShotName);
    }
    SECTION("the name is a dangling link")
    {
        std::filesystem::create_symlink(home.Folder() / "nothing", home.Folder() / ShotName);
    }
    SECTION("the name is not a screenshot's")
    {
        std::ofstream(home.Folder() / "photo.png") << "png";
        text = "Screenshot saved\nphoto.png";
    }
    SECTION("the name climbs out of the folder")
    {
        std::ofstream(home.Folder().parent_path() / ShotName) << "png";
        text = std::string("Screenshot saved\n../") + ShotName;
    }
    SECTION("the flag is not set")
    {
        std::ofstream(home.Folder() / ShotName) << "png";
        flags = FeatherOS::Desktop::Wire::NoticeShowFolder;
    }
    PressShow(desk, text, flags);
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "files");
    CHECK(desk.desktop.Launches()[0].note == home.Folder().string());
    CHECK(desk.desktop.Launches()[0].documents.empty());
}
