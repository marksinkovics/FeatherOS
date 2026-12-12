#include <catch2/catch_test_macros.hpp>

#include "files_fake.h"
#include "user/apps/files/model.h"
#include "user/apps/files/operations.h"
#include "user/apps/files/view.h"
#include "user/ui/art.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using namespace FeatherOS::FilesApp;
using namespace FeatherOS::FilesApp::Testing;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyEnter = 28;

void Dump(Driver& driver, UI::OffscreenHost& host, const char* name)
{
    const char* directory = std::getenv("FEATHEROS_UI_DUMP");
    if (directory != nullptr && directory[0] != '\0')
    {
        driver.Settle();
        UITest::WritePng(std::filesystem::path(directory) / name, host.Compose());
    }
}

class FakeServices final : public Services
{
public:
    std::string Mounts() override
    {
        return mounts;
    }

    bool FreeSpace(const std::string&, uint64_t* free_bytes) override
    {
        *free_bytes = free;
        return free_known;
    }

    bool ReadHead(const std::string& path, std::string* head) override
    {
        read.push_back(path);
        *head = heads.count(path) != 0 ? heads[path] : "";
        return readable;
    }

    bool IsFolder(const std::string&) override
    {
        return false;
    }

    bool OpenIn(const std::string& app, const std::string& path) override
    {
        opened.push_back(path);
        apps.push_back(app);
        return notes_ok;
    }

    bool NewWindow() override
    {
        ++windows;
        return true;
    }

    std::string TrashDate() override
    {
        return "2026-12-06T10:00:00";
    }

    bool StartEmptyTrash() override
    {
        ++empties;
        return true;
    }

    EmptyState PollEmptyTrash() override
    {
        return state;
    }

    std::string mounts;
    uint64_t free = 0;
    bool free_known = false;
    std::map<std::string, std::string> heads;
    std::vector<std::string> read;
    std::vector<std::string> opened;
    std::vector<std::string> apps;
    bool readable = true;
    bool notes_ok = true;
    int windows = 0;
    int empties = 0;
    EmptyState state = EmptyState::Running;
};

class Rig
{
public:
    Rig(std::function<void(FakeFiles&)> fill = {})
        : host(WindowSize), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
        files.AddDir("/home");
        if (fill)
        {
            fill(files);
        }
        model = std::make_unique<Model>(files, "/home");
        operations = std::make_unique<Operations>(files, "/home");
        view = std::make_unique<View>(window, *model, *operations, services, "/home",
                                      [this] { ++finished; });
        view->SetOnListed([this](const Model&) { ++listings; });
    }

    ~Rig()
    {
        view.reset();
    }

    void Start(const std::string& folder = "")
    {
        view->Start(folder);
        driver.Settle();
        driver.KeyFocus(true);
        driver.Run(40, 4);
    }

    void Pick(size_t index)
    {
        view->Grid().SetSelected(index);
        model->Select(model->At(index).name);
    }

    std::vector<std::string> Shown()
    {
        std::vector<std::string> names;
        for (size_t index = 0; index < view->Grid().ItemCount(); ++index)
        {
            names.push_back(view->Grid().ItemText(index));
        }
        return names;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    FakeFiles files;
    FakeServices services;
    std::unique_ptr<Model> model;
    std::unique_ptr<Operations> operations;
    std::unique_ptr<View> view;
    int finished = 0;
    int listings = 0;
};

} // namespace

TEST_CASE("files T42: a folder of 2000 names fills over timer steps without blocking",
          "[files][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            for (int index = 0; index < 2000; ++index)
            {
                files.AddFile("/home/f" + std::to_string(10000 + index), "");
            }
        });
    rig.view->Start("");
    rig.driver.Settle();
    CHECK(rig.view->Reading());
    CHECK(rig.view->Grid().ItemCount() <= NamesPerStep);
    rig.driver.Run(200, 4);
    CHECK_FALSE(rig.view->Reading());
    CHECK(rig.view->Grid().ItemCount() == 2000);
    CHECK(rig.listings == 1);
}

TEST_CASE("files U1: a plugged volume gets a row and a detail, an unplugged one loses both",
          "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddDir("/media/stick"); });
    rig.Start();
    REQUIRE(rig.view->Places().size() == 6);
    CHECK(rig.view->PlaceList().ItemCount() == 6);
    CHECK(rig.view->VolumeText().empty());
    Dump(rig.driver, rig.host, "files-usb-before.png");
    const size_t go_items = rig.view->Menus().MenuAt(2).Count();

    rig.services.mounts = "stick /media/stick fat16 ro 0 0\n";
    rig.services.free = 5 * 1024 * 1024;
    rig.services.free_known = true;
    rig.driver.Advance(PlacesPollMs);
    rig.driver.Settle();
    REQUIRE(rig.view->Places().size() == 7);
    REQUIRE(rig.view->PlaceList().ItemCount() == 7);
    CHECK(rig.view->PlaceList().ItemText(6) == "stick (ro)");
    CHECK(rig.view->Menus().MenuAt(2).Count() == go_items + 1);

    rig.view->GoTo("/media/stick");
    rig.driver.Settle();
    CHECK(rig.view->PlaceList().Selected() == 6);
    CHECK(rig.view->VolumeText() == "fat16, read-only\n5.0 MiB free");
    Dump(rig.driver, rig.host, "files-usb-plugged.png");

    rig.view->GoTo("/home");
    rig.driver.Settle();
    CHECK(rig.view->VolumeText().empty());

    rig.services.mounts.clear();
    rig.driver.Advance(PlacesPollMs);
    rig.driver.Settle();
    CHECK(rig.view->Places().size() == 6);
    CHECK(rig.view->PlaceList().ItemCount() == 6);
    Dump(rig.driver, rig.host, "files-usb-unplugged.png");
}

TEST_CASE("files U1: a listing reads the places again; a changed list calls for new menus",
          "[files][ui]")
{
    Rig rig;
    int changes = 0;
    rig.view->SetOnMenusChanged([&changes] { ++changes; });
    rig.Start();
    rig.driver.Advance(PlacesPollMs);
    CHECK(changes == 0);
    rig.services.mounts = "d /media/d ext2 rw 0 0\n";
    rig.view->Reload();
    rig.driver.Settle();
    CHECK(rig.view->Places().size() == 7);
    CHECK(changes == 1);
    rig.view->Reload();
    CHECK(changes == 1);
}

TEST_CASE("files T14: Enter on a text file asks the session to open it in Notes", "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    REQUIRE(rig.Shown().size() == 1);
    rig.Pick(0);
    rig.window.SetFocus(&rig.view->Grid());
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    REQUIRE(rig.services.opened.size() == 1);
    CHECK(rig.services.opened[0] == "/home/a.txt");
    CHECK(rig.services.apps[0] == "notes");
}

TEST_CASE("files T14: a file with no app shows the sentence and starts nothing", "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/pic.png", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.view->OpenSelected();
    rig.driver.Settle();
    CHECK(rig.services.opened.empty());
    CHECK(rig.window.DialogOpen());
}

TEST_CASE("files: a folder opens in place and Up goes back", "[files][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddDir("/home/sub");
            files.AddFile("/home/sub/in.txt", "");
        });
    rig.Start();
    rig.Pick(0);
    rig.view->OpenSelected();
    rig.driver.Run(40, 4);
    CHECK(rig.model->Path() == "/home/sub");
    CHECK(rig.Shown() == std::vector<std::string>{"in.txt"});
    CHECK(rig.view->PathField().Text() == "/home/sub");
}

TEST_CASE("files: a refused folder shows its sentence", "[files][ui]")
{
    Rig rig;
    rig.Start();
    rig.view->GoTo("/nowhere");
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.view->Message().empty());
}

TEST_CASE("files: New Folder makes one and selects it", "[files][ui]")
{
    Rig rig;
    rig.Start();
    rig.view->NewFolder();
    rig.driver.Run(40, 4);
    REQUIRE(rig.Shown().size() == 1);
    CHECK(rig.model->Selected() != nullptr);
    CHECK(rig.files.Has("/home/" + rig.model->Selected()->name));
}

TEST_CASE("files: Move to Trash takes the item out of the folder and Put Back returns it",
          "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.view->TrashSelected();
    rig.driver.Run(40, 4);
    CHECK(rig.Shown().empty());
    CHECK_FALSE(rig.files.Has("/home/a.txt"));
    rig.view->GoTo("/home/.trash/files");
    rig.driver.Run(40, 4);
    REQUIRE(rig.Shown().size() == 1);
    rig.Pick(0);
    rig.view->PutBackSelected();
    rig.driver.Run(40, 4);
    CHECK(rig.files.Has("/home/a.txt"));
}

TEST_CASE("files: Empty Trash asks first, then runs the program and lists again when it ends",
          "[files][ui]")
{
    Rig rig;
    rig.files.AddDir("/home/.trash");
    rig.files.AddDir("/home/.trash/files");
    rig.Start("/home/.trash/files");
    rig.view->AskEmptyTrash();
    rig.driver.Settle();
    CHECK(rig.services.empties == 0);
    CHECK(rig.window.DialogOpen());
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK(rig.services.empties == 1);
    CHECK(rig.view->Emptying());
    const int before = rig.listings;
    rig.services.state = EmptyState::Done;
    rig.driver.Run(300, 20);
    CHECK_FALSE(rig.view->Emptying());
    CHECK(rig.listings > before);
}

TEST_CASE("files: the window getting the keyboard lists the folder again", "[files][ui]")
{
    Rig rig;
    rig.Start();
    rig.files.AddFile("/home/late.txt", "");
    CHECK(rig.Shown().empty());
    rig.driver.KeyFocus(false);
    rig.driver.KeyFocus(true);
    rig.driver.Run(40, 4);
    CHECK(rig.Shown() == std::vector<std::string>{"late.txt"});
}

TEST_CASE("files: a start folder that cannot be read falls back to Home", "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/h.txt", ""); });
    rig.Start("/gone");
    CHECK(rig.model->Path() == "/home");
    CHECK(rig.Shown() == std::vector<std::string>{"h.txt"});
}

TEST_CASE("files: a refused folder says it may not be opened", "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddDir("/home/locked"); });
    rig.Start();
    bool said = false;
    for (size_t offset = 1; offset <= 4 && !said; ++offset)
    {
        rig.files.fail_error = FeatherOS::Desktop::Trash::Error::Denied;
        rig.files.fail_at = rig.files.calls + offset;
        rig.view->GoTo("/home/locked");
        rig.driver.Run(40, 4);
        said = rig.view->Message() == "You may not open this folder";
        rig.files.fail_at = 0;
    }
    CHECK(said);
}

TEST_CASE("files: F2 opens the rename dialog and Delete moves to the Trash, by key", "[files][ui]")
{
    constexpr uint16_t KeyF2 = 60;
    constexpr uint16_t KeyDelete = 111;
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.driver.Tap(KeyF2);
    rig.driver.Settle();
    CHECK(rig.window.DialogOpen());
    for (const uint16_t key : {37, 18, 18, 25})
    {
        rig.driver.Tap(key);
    }
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.files.Has("/home/keep"));
    CHECK_FALSE(rig.files.Has("/home/a.txt"));
    rig.Pick(0);
    rig.driver.Tap(KeyDelete);
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.files.Has("/home/keep"));
}

TEST_CASE("files: file shortcuts do nothing behind a dialog or while typing a path", "[files][ui]")
{
    constexpr uint16_t KeyF2 = 60;
    constexpr uint16_t KeyBackspace = 14;
    constexpr uint16_t KeyUp = 103;
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.driver.Tap(KeyF2);
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyBackspace, UI::Mask(UI::Modifier::Super));
    rig.driver.Tap(KeyUp, UI::Mask(UI::Modifier::Super));
    rig.driver.Run(40, 4);
    CHECK(rig.files.Has("/home/a.txt"));
    CHECK(rig.model->Path() == "/home");

    Rig typing([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    typing.Start();
    typing.Pick(0);
    REQUIRE(typing.window.SetFocus(&typing.view->PathField()));
    typing.driver.Tap(KeyBackspace, UI::Mask(UI::Modifier::Super));
    typing.driver.Run(40, 4);
    CHECK(typing.files.Has("/home/a.txt"));
}

TEST_CASE("files: a Trash folder that was never made is an empty Trash", "[files][ui]")
{
    Rig rig;
    rig.Start("/home/.trash/files");
    CHECK(rig.model->Path() == "/home/.trash/files");
    CHECK(rig.model->State() == Listing::Done);
    CHECK(rig.view->Message() == "The Trash is empty");
}

namespace
{

bool Choose(Rig& rig, const std::string& text)
{
    const UI::MenuModel& file = rig.view->Menus().MenuAt(0);
    for (size_t index = 0; index < file.Count(); ++index)
    {
        if (file.At(index).text == text)
        {
            file.At(index).action();
            rig.driver.Run(40, 4);
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("files: menu actions that change files do nothing behind a dialog", "[files][ui]")
{
    constexpr uint16_t KeyF2 = 60;
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.driver.Tap(KeyF2);
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    const std::vector<std::string> before = rig.Shown();
    REQUIRE(Choose(rig, "New Folder"));
    REQUIRE(Choose(rig, "Rename"));
    REQUIRE(Choose(rig, "Move to Trash"));
    CHECK(rig.files.Has("/home/a.txt"));
    CHECK(rig.Shown() == before);
    CHECK(rig.window.DialogsWaiting() == 0);

    Rig trash([](FakeFiles& files) { files.AddFile("/home/b.txt", "x"); });
    trash.Start();
    trash.Pick(0);
    REQUIRE(Choose(trash, "Move to Trash"));
    trash.view->Start("/home/.trash/files");
    trash.driver.Run(40, 4);
    trash.Pick(0);
    REQUIRE(Choose(trash, "Empty Trash"));
    REQUIRE(trash.window.DialogOpen());
    REQUIRE(Choose(trash, "Put Back"));
    REQUIRE(Choose(trash, "Empty Trash"));
    CHECK_FALSE(trash.files.Has("/home/b.txt"));
    CHECK(trash.window.DialogsWaiting() == 0);
}

TEST_CASE("files V2: Open on a picture asks the session for the Viewer", "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/pic.png", "x"); });
    rig.services.heads["/home/pic.png"] = std::string("\x89PNG\r\n\x1a\n", 8) + "rest";
    rig.Start();
    rig.Pick(0);
    rig.view->OpenSelected();
    rig.driver.Settle();
    REQUIRE(rig.services.opened.size() == 1);
    CHECK(rig.services.opened[0] == "/home/pic.png");
    CHECK(rig.services.apps[0] == "viewer");
    CHECK_FALSE(rig.window.DialogOpen());
}

TEST_CASE("files V2: Open With names the app whatever the file is", "[files][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.dat", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.view->OpenSelected();
    rig.driver.Settle();
    CHECK(rig.services.opened.empty());
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    REQUIRE(Choose(rig, "Open With Viewer"));
    REQUIRE(Choose(rig, "Open With Notes"));
    REQUIRE(rig.services.opened.size() == 2);
    CHECK(rig.services.apps[0] == "viewer");
    CHECK(rig.services.apps[1] == "notes");
    CHECK(rig.services.opened[1] == "/home/a.dat");
}

TEST_CASE("files V2: Open With on a folder starts nothing; a refusal is named", "[files][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddDir("/home/d");
            files.AddFile("/home/pic.bmp", "x");
        });
    rig.Start();
    rig.Pick(0);
    REQUIRE(Choose(rig, "Open With Viewer"));
    CHECK(rig.services.opened.empty());
    CHECK(rig.window.DialogOpen());
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    rig.services.notes_ok = false;
    rig.Pick(1);
    REQUIRE(Choose(rig, "Open With Notes"));
    CHECK(rig.services.opened.size() == 1);
    CHECK(rig.window.DialogOpen());
}
