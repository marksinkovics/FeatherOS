#include <catch2/catch_test_macros.hpp>

#include "files_fake.h"
#include "scene/golden.h"
#include "user/apps/files/format.h"
#include "user/apps/files/model.h"
#include "user/apps/files/operations.h"
#include "user/apps/files/folder_watch.h"
#include "user/apps/files/properties.h"
#include "user/apps/files/view.h"
#include "user/ui/clipboard.h"
#include "user/ui/file_list.h"
#include "user/ui/art.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <algorithm>
#include <memory>
#include <optional>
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
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;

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

    std::string Partitions() override
    {
        return partitions;
    }

    bool MayEject() override
    {
        return may_eject;
    }

    int Eject(const std::string& disk) override
    {
        ejected.push_back(disk);
        if (on_eject)
        {
            on_eject();
        }
        return eject_result;
    }

    int Mount(const std::string& volume) override
    {
        mounted.push_back(volume);
        return EBUSY;
    }

    uint64_t NowMs() override
    {
        return now_ms;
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

    uint32_t UserId() override
    {
        return user;
    }

    std::string OwnerName(uint32_t id) override
    {
        return "user" + std::to_string(id);
    }

    std::string GroupName(uint32_t id) override
    {
        return "group" + std::to_string(id);
    }

    std::string mounts;
    std::string partitions;
    std::vector<std::string> mounted;
    bool may_eject = false;
    int eject_result = 0;
    std::function<void()> on_eject;
    uint64_t now_ms = 0;
    std::vector<std::string> ejected;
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
    uint32_t user = 1000;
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
        view = std::make_unique<View>(window, *model, *operations, files, services, "/home",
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
    const size_t go_items = rig.view->Menus().MenuAt(3).Count();

    rig.services.mounts = "stick /media/stick fat16 ro 0 0\n";
    rig.services.free = 5 * 1024 * 1024;
    rig.services.free_known = true;
    rig.driver.Advance(PlacesPollMs);
    rig.driver.Settle();
    REQUIRE(rig.view->Places().size() == 7);
    REQUIRE(rig.view->PlaceList().ItemCount() == 7);
    CHECK(rig.view->PlaceList().ItemText(6) == "stick (ro)");
    CHECK(rig.view->Menus().MenuAt(3).Count() == go_items + 1);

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

namespace
{

constexpr char StickMounts[] = "sda1 /tmp/usb vfat rw 0 0\n";
constexpr char StickDisks[] = "sda 4096 512 usb removable rw\nsda1 4096 512 vfat\n";

void PlugStick(Rig& rig, bool may_eject)
{
    rig.services.mounts = StickMounts;
    rig.services.partitions = StickDisks;
    rig.services.may_eject = may_eject;
}

void FillStick(FakeFiles& files)
{
    files.AddDir("/tmp/usb/x");
}

void FillBigStick(FakeFiles& files)
{
    for (int index = 0; index < 2000; ++index)
    {
        files.AddFile("/tmp/usb/f" + std::to_string(10000 + index), "");
    }
}

UI::Point InWindow(const UI::Widget& widget, UI::Point at)
{
    for (const UI::Widget* up = &widget; up != nullptr; up = up->Parent())
    {
        at.x += up->Bounds().x;
        at.y += up->Bounds().y;
    }
    return at;
}

void RightClickRow(Rig& rig, size_t row)
{
    const UI::Rectangle rectangle = rig.view->PlaceList().RowRectangle(row);
    const UI::Point at = InWindow(rig.view->PlaceList(),
                                  {rectangle.x + rectangle.width / 2, rectangle.y + rectangle.height / 2});
    for (const bool pressed : {true, false})
    {
        UI::HostEvent event = Driver::Pointer(UI::HostEventKind::PointerButton, at.x, at.y);
        event.button = UI::Button::Right;
        event.pressed = pressed;
        rig.driver.Send(event);
    }
    rig.driver.Settle();
}

std::vector<std::string> OpenMenuTexts(Rig& rig)
{
    std::vector<std::string> texts;
    const UI::Menu* menu = rig.window.OpenedMenu();
    if (menu != nullptr)
    {
        for (size_t index = 0; index < menu->Model().Count(); ++index)
        {
            texts.push_back(menu->Model().At(index).text);
        }
    }
    return texts;
}

} // namespace

TEST_CASE("files E3: without the right nothing is ejected and the alert names the disk",
          "[files][eject][ui]")
{
    Rig rig(FillStick);
    PlugStick(rig, false);
    rig.Start("/tmp/usb/x");
    REQUIRE(rig.view->Places().size() == 7);
    rig.view->EjectCurrent();
    rig.driver.Run(40, 4);
    CHECK(rig.services.ejected.empty());
    CHECK(rig.window.DialogOpen());
    CHECK(rig.view->AlertTitle() == "Ejecting needs the administrator");
    CHECK(rig.view->AlertBody() == "In Terminal: sudo eject sda");
    CHECK(rig.model->Path() == "/tmp/usb/x");
}

TEST_CASE("files E5: a listing on the disk is closed before the call; success ends at Home",
          "[files][eject][ui]")
{
    Rig rig(FillBigStick);
    PlugStick(rig, true);
    rig.view->Start("/tmp/usb");
    rig.driver.Settle();
    REQUIRE(rig.view->Reading());
    std::vector<Listing> states;
    rig.services.on_eject = [&]
    {
        states.push_back(rig.model->State());
        rig.services.mounts.clear();
        rig.services.partitions.clear();
    };
    rig.view->EjectCurrent();
    CHECK(rig.view->Message() == "Ejecting...");
    CHECK(rig.services.ejected.empty());
    rig.driver.Run(400, 4);
    REQUIRE(rig.services.ejected.size() == 1);
    CHECK(rig.services.ejected[0] == "sda");
    REQUIRE(states.size() == 1);
    CHECK(states[0] != Listing::Reading);
    CHECK(rig.model->Path() == "/home");
    CHECK(rig.view->Message() == "usb can be unplugged");
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.view->Places().size() == 6);
}

TEST_CASE("files E6: each errno has its own result and the folder stays", "[files][eject][ui]")
{
    struct Case
    {
        int error;
        const char* body;
    };
    const Case cases[] = {
        {EBUSY, "It is in use by another program"},
        {EINVAL, "The disk did not answer"},
        {EPERM, "In Terminal: sudo eject sda"},
    };
    for (const Case& entry : cases)
    {
        Rig rig(FillStick);
        PlugStick(rig, true);
        rig.services.eject_result = entry.error;
        rig.Start("/tmp/usb/x");
        rig.view->EjectCurrent();
        rig.driver.Run(40, 4);
        REQUIRE(rig.services.ejected.size() == 1);
        CHECK(rig.window.DialogOpen());
        CHECK(rig.view->AlertBody() == entry.body);
        CHECK(rig.view->AlertTitle() == (entry.error == EPERM ? "Ejecting needs the administrator"
                                                              : "The disk was not ejected"));
        CHECK(rig.model->Path() == "/tmp/usb/x");
        CHECK(rig.view->Message() == "This folder is empty");
    }

    Rig busy(FillBigStick);
    PlugStick(busy, true);
    busy.services.eject_result = EBUSY;
    busy.view->Start("/tmp/usb");
    busy.driver.Settle();
    busy.view->EjectCurrent();
    busy.driver.Run(400, 4);
    CHECK(busy.model->Path() == "/tmp/usb");
    CHECK_FALSE(busy.view->Reading());
    CHECK(busy.view->Grid().ItemCount() == 2000);

    Rig gone(FillStick);
    PlugStick(gone, true);
    gone.services.eject_result = ENOENT;
    gone.Start("/home");
    gone.view->EjectVolume("/tmp/usb");
    gone.driver.Run(40, 4);
    CHECK_FALSE(gone.window.DialogOpen());
    CHECK(gone.model->Path() == "/home");

    Rig flush(FillStick);
    PlugStick(flush, true);
    flush.services.eject_result = EIO;
    flush.services.on_eject = [&] { flush.services.mounts.clear(); };
    flush.Start("/tmp/usb/x");
    flush.view->EjectCurrent();
    flush.driver.Run(40, 4);
    CHECK(flush.window.DialogOpen());
    CHECK(flush.view->AlertBody() ==
          "Its last changes could not be written. Do not unplug it yet.");
    CHECK(flush.model->Path() == "/home");
}

TEST_CASE("files E7: a volume that vanishes under the folder sends the window Home",
          "[files][eject][ui]")
{
    Rig rig(FillStick);
    PlugStick(rig, true);
    rig.Start("/tmp/usb/x");
    rig.driver.Advance(PlacesPollMs);
    CHECK(rig.model->Path() == "/tmp/usb/x");
    rig.services.mounts.clear();
    rig.driver.Advance(PlacesPollMs);
    rig.driver.Run(40, 4);
    CHECK(rig.model->Path() == "/home");
    CHECK(rig.view->Message() == "The disk was removed");
    CHECK(rig.services.ejected.empty());
}

TEST_CASE("files E2: the volume row's menu offers Eject for a removable disk and selects nothing",
          "[files][eject][ui]")
{
    Rig rig(FillStick);
    PlugStick(rig, true);
    rig.Start("/home");
    const size_t before = rig.view->PlaceList().Selected();
    RightClickRow(rig, 6);
    REQUIRE(rig.window.MenuOpen());
    CHECK(OpenMenuTexts(rig) == std::vector<std::string>{"Open", "Eject"});
    CHECK(rig.view->PlaceList().Selected() == before);
    CHECK(rig.model->Path() == "/home");
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(40, 4);
    CHECK(rig.services.ejected.size() == 1);

    Rig fixed(FillStick);
    fixed.services.mounts = StickMounts;
    fixed.services.partitions = "vda 4096 512 virtio\nvda1 4096 512 vfat\n";
    fixed.Start("/home");
    RightClickRow(fixed, 6);
    REQUIRE(fixed.window.MenuOpen());
    CHECK(OpenMenuTexts(fixed) == std::vector<std::string>{"Open"});
}

TEST_CASE("files E8: a removable volume's row button ejects without selecting the row",
          "[files][eject][ui]")
{
    Rig rig(FillStick);
    PlugStick(rig, true);
    rig.Start("/home");
    UI::ListView& places = rig.view->PlaceList();
    const size_t before = places.Selected();
    CHECK(places.TrailingRectangle(0).width == 0);
    const UI::Rectangle button = places.TrailingRectangle(6);
    REQUIRE(button.width > 0);
    Dump(rig.driver, rig.host, "files-usb-row-button.png");
    FeatherOS::Testing::ExpectTree(rig.window, "files_eject_button");

    const auto click = [&](const UI::Rectangle& down, const UI::Rectangle& up)
    {
        for (const bool pressed : {true, false})
        {
            const UI::Rectangle& area = pressed ? down : up;
            const UI::Point at = InWindow(places, {area.x + area.width / 2,
                                                   area.y + area.height / 2});
            UI::HostEvent event = Driver::Pointer(UI::HostEventKind::PointerButton, at.x, at.y);
            event.button = UI::Button::Left;
            event.pressed = pressed;
            rig.driver.Send(event);
        }
        rig.driver.Run(40, 4);
    };
    click(button, places.RowRectangle(0));
    CHECK(rig.services.ejected.empty());
    CHECK(places.Selected() == before);
    click(button, button);
    CHECK(rig.services.ejected == std::vector<std::string>{"sda"});
    CHECK(rig.model->Path() == "/home");
}

TEST_CASE("files: the keyboard moving onto an unmounted row does not mount it", "[files][ui]")
{
    Rig rig(FillStick);
    rig.services.partitions = StickDisks;
    rig.Start("/home");
    UI::ListView& places = rig.view->PlaceList();
    REQUIRE(places.RowRectangle(6).width > 0);
    REQUIRE(rig.window.SetFocus(&places));
    rig.driver.Tap(KeyEnd);
    CHECK(places.Selected() == 6);
    CHECK(rig.services.mounted.empty());
    rig.driver.Tap(KeyEnter);
    CHECK(rig.services.mounted == std::vector<std::string>{"sda1"});
}

TEST_CASE("files E2: File > Eject and Super+E follow the volume of the folder", "[files][eject][ui]")
{
    constexpr uint16_t KeyE = 18;
    Rig rig(FillStick);
    PlugStick(rig, true);
    rig.Start("/home");
    const auto eject_item = [&rig]() -> const UI::MenuItem&
    {
        const UI::MenuModel& file = rig.view->Menus().MenuAt(0);
        for (size_t index = 0; index < file.Count(); ++index)
        {
            if (file.At(index).text == "Eject")
            {
                return file.At(index);
            }
        }
        FAIL("no Eject item");
        return file.At(0);
    };
    CHECK_FALSE(eject_item().enabled);
    rig.driver.Tap(KeyE, UI::Mask(UI::Modifier::Super));
    rig.driver.Run(40, 4);
    CHECK(rig.services.ejected.empty());

    rig.view->GoTo("/tmp/usb/x");
    rig.driver.Run(40, 4);
    CHECK(eject_item().enabled);
    rig.driver.Tap(KeyE, UI::Mask(UI::Modifier::Super));
    rig.driver.Run(40, 4);
    CHECK(rig.services.ejected == std::vector<std::string>{"sda"});
}

namespace
{

constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyA = 30;

uint8_t SuperKey()
{
    return UI::Mask(UI::Modifier::Super);
}

uint8_t ControlKey()
{
    return UI::Mask(UI::Modifier::Control);
}

void FillCopyable(FakeFiles& files)
{
    files.AddDir("/home/sub");
    files.AddFile("/home/a.txt", "hello");
}

std::optional<UI::ClipboardContent> Held()
{
    return UI::Clipboard::AskContent(nullptr, {});
}

void Drain(Rig& rig)
{
    rig.driver.Run(2000, 4);
    REQUIRE_FALSE(rig.view->Copying());
}

} // namespace

TEST_CASE("files T16: Super+C and Super+V copy the selected item into the folder",
          "[files][paste][ui]")
{
    UI::Clipboard::Clear();
    Rig rig(FillCopyable);
    rig.Start();
    REQUIRE(rig.Shown() == std::vector<std::string>{"sub", "a.txt"});
    rig.Pick(1);
    rig.driver.Tap(KeyC, SuperKey());
    const auto held = Held();
    REQUIRE(held);
    CHECK(held->kind == FeatherOS::Desktop::Wire::ClipboardKind::Files);
    std::vector<UI::FileListEntry> entries;
    REQUIRE(UI::DecodeFileList(held->bytes, &entries));
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].path == "/home/a.txt");
    CHECK(entries[0].node == rig.files.InfoOf("/home/a.txt").node);
    CHECK(entries[0].volume == rig.files.InfoOf("/home/a.txt").volume);

    rig.view->GoTo("/home/sub");
    rig.driver.Run(40, 4);
    rig.driver.Tap(KeyV, SuperKey());
    CHECK(rig.view->Copying());
    Drain(rig);
    CHECK(rig.files.Data("/home/sub/a.txt") == "hello");
    CHECK(rig.files.Data("/home/a.txt") == "hello");
    CHECK(rig.view->Message() == "Copied 1 item");
    REQUIRE(rig.model->Selected() != nullptr);
    CHECK(rig.model->Selected()->name == "a.txt");
    CHECK_FALSE(rig.window.DialogOpen());
    UI::Clipboard::Clear();
}

TEST_CASE("files T16: Ctrl+C and Ctrl+V act in the grid and the places list, not in the path field",
          "[files][paste][ui]")
{
    UI::Clipboard::Clear();
    Rig rig(FillCopyable);
    rig.Start();
    rig.Pick(1);
    REQUIRE(rig.window.SetFocus(&rig.view->Grid()));
    rig.driver.Tap(KeyC, ControlKey());
    REQUIRE(Held());
    CHECK(Held()->kind == FeatherOS::Desktop::Wire::ClipboardKind::Files);
    rig.view->GoTo("/home/sub");
    rig.driver.Run(40, 4);
    REQUIRE(rig.window.SetFocus(&rig.view->PlaceList()));
    rig.driver.Tap(KeyV, ControlKey());
    CHECK(rig.view->Copying());
    Drain(rig);
    CHECK(rig.files.Has("/home/sub/a.txt"));

    UI::Clipboard::Clear();
    Rig typing(FillCopyable);
    typing.Start();
    typing.Pick(1);
    typing.driver.Tap(KeyC, SuperKey());
    REQUIRE(typing.window.SetFocus(&typing.view->PathField()));
    UI::Clipboard::Set("keep");
    typing.driver.Tap(KeyA, ControlKey());
    typing.driver.Tap(KeyC, ControlKey());
    typing.driver.Tap(KeyC, SuperKey());
    typing.driver.Tap(KeyV, SuperKey());
    typing.driver.Run(40, 4);
    REQUIRE(Held());
    CHECK(Held()->kind == FeatherOS::Desktop::Wire::ClipboardKind::Text);
    CHECK(Held()->bytes == "/home");
    CHECK_FALSE(typing.view->Copying());
    UI::Clipboard::Clear();
}

TEST_CASE("files T8: an item that cannot be encoded leaves the clipboard unchanged",
          "[files][paste][ui]")
{
    UI::Clipboard::Clear();
    UI::Clipboard::Set("before");
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a\nb", "x"); });
    rig.Start();
    REQUIRE(rig.Shown().size() == 1);
    rig.Pick(0);
    rig.driver.Tap(KeyC, SuperKey());
    rig.driver.Settle();
    CHECK(rig.window.DialogOpen());
    CHECK(rig.view->AlertBody() == Describe(Failure::BadName));
    REQUIRE(Held());
    CHECK(Held()->kind == FeatherOS::Desktop::Wire::ClipboardKind::Text);
    CHECK(Held()->bytes == "before");
    UI::Clipboard::Clear();
}

TEST_CASE("files T9: a changed node is not copied; a text clipboard starts no job",
          "[files][paste][ui]")
{
    UI::Clipboard::Clear();
    Rig rig(FillCopyable);
    rig.Start();
    rig.Pick(1);
    rig.driver.Tap(KeyC, SuperKey());
    rig.files.Swap("/home/a.txt");
    rig.view->GoTo("/home/sub");
    rig.driver.Run(40, 4);
    rig.driver.Tap(KeyV, SuperKey());
    rig.driver.Settle();
    CHECK_FALSE(rig.view->Copying());
    CHECK(rig.window.DialogOpen());
    CHECK(rig.view->AlertBody() == Describe(Failure::Changed));
    CHECK_FALSE(rig.files.Has("/home/sub/a.txt"));

    UI::Clipboard::Set("just text");
    Rig text(FillCopyable);
    text.Start("/home/sub");
    text.driver.Tap(KeyV, SuperKey());
    text.driver.Settle();
    CHECK_FALSE(text.view->Copying());
    CHECK(text.view->Message() == "The clipboard holds no files");
    CHECK_FALSE(text.window.DialogOpen());
    UI::Clipboard::Clear();
}

TEST_CASE("files T9: a second paste while a job runs makes no second job", "[files][paste][ui]")
{
    UI::Clipboard::Clear();
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddDir("/home/sub");
            files.AddFile("/home/a.txt", std::string(1024 * 1024, 'z'));
        });
    rig.Start();
    rig.Pick(1);
    rig.driver.Tap(KeyC, SuperKey());
    rig.view->GoTo("/home/sub");
    rig.driver.Run(40, 4);
    rig.driver.Tap(KeyV, SuperKey());
    REQUIRE(rig.view->Copying());
    rig.driver.Tap(KeyV, SuperKey());
    rig.driver.Tap(KeyV, ControlKey());
    Drain(rig);
    CHECK(rig.files.Has("/home/sub/a.txt"));
    CHECK_FALSE(rig.files.Has("/home/sub/a copy.txt"));
    UI::Clipboard::Clear();
}

TEST_CASE("files T9: Paste is refused in the Trash and on a read-only volume",
          "[files][paste][ui]")
{
    UI::Clipboard::Clear();
    Rig rig(
        [](FakeFiles& files)
        {
            FillCopyable(files);
            files.AddDir("/home/.local/share/Trash/files");
            files.AddDir("/tmp/usb/x");
        });
    rig.services.mounts = "sda1 /tmp/usb vfat ro 0 0\n";
    rig.services.partitions = StickDisks;
    rig.Start();
    rig.Pick(1);
    rig.driver.Tap(KeyC, SuperKey());

    rig.view->GoTo(TrashFolder("/home"));
    rig.driver.Run(40, 4);
    REQUIRE(rig.model->InTrash());
    rig.driver.Tap(KeyV, SuperKey());
    CHECK_FALSE(rig.view->Copying());
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.files.Has(TrashFolder("/home") + "/a.txt"));

    rig.view->GoTo("/tmp/usb/x");
    rig.driver.Run(40, 4);
    rig.driver.Tap(KeyV, SuperKey());
    CHECK_FALSE(rig.view->Copying());
    CHECK_FALSE(rig.files.Has("/tmp/usb/x/a.txt"));
    UI::Clipboard::Clear();
}

TEST_CASE("files T10: a tick runs copy steps for about SliceMs and then yields",
          "[files][paste][ui]")
{
    UI::Clipboard::Clear();
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddDir("/home/sub");
            files.AddFile("/home/a.bin", std::string(1024 * 1024, 'q'));
        });
    rig.files.after_call = [&rig](const std::string&, const std::string&) { ++rig.services.now_ms; };
    rig.Start();
    rig.Pick(1);
    rig.driver.Tap(KeyC, SuperKey());
    rig.view->GoTo("/home/sub");
    rig.driver.Run(40, 4);
    rig.driver.Tap(KeyV, SuperKey());
    REQUIRE(rig.view->Copying());
    size_t ticks = 0;
    uint64_t worst = 0;
    while (rig.view->Copying() && ticks < 2000)
    {
        const uint64_t before = rig.services.now_ms;
        rig.driver.Advance(1);
        worst = std::max(worst, rig.services.now_ms - before);
        ++ticks;
    }
    CHECK_FALSE(rig.view->Copying());
    CHECK(ticks > 4);
    CHECK(worst <= SliceMs + 8);
    CHECK(rig.files.Data("/home/sub/a.bin").size() == 1024 * 1024);
    UI::Clipboard::Clear();
}

TEST_CASE("files T15: the menus are rebuilt only when their state changes", "[files][paste][ui]")
{
    Rig rig(FillCopyable);
    int changes = 0;
    rig.view->SetOnMenusChanged([&changes] { ++changes; });
    rig.Start();
    const auto edit_item = [&rig](const char* text) -> const UI::MenuItem&
    {
        const UI::MenuModel& edit = rig.view->Menus().MenuAt(1);
        for (size_t index = 0; index < edit.Count(); ++index)
        {
            if (edit.At(index).text == text)
            {
                return edit.At(index);
            }
        }
        FAIL("no such item");
        return edit.At(0);
    };
    REQUIRE(rig.view->Menus().MenuAt(1).Count() == 2);
    CHECK_FALSE(edit_item("Copy").enabled);
    CHECK(edit_item("Paste").enabled);
    const int base = changes;
    REQUIRE(rig.window.SetFocus(&rig.view->Grid()));
    rig.driver.Tap(KeyDown);
    rig.driver.Settle();
    REQUIRE(rig.model->Selected() != nullptr);
    CHECK(changes == base + 1);
    CHECK(edit_item("Copy").enabled);
    rig.driver.Tap(KeyDown);
    rig.driver.Settle();
    CHECK(changes == base + 1);
    rig.view->GoTo(TrashFolder("/home"));
    rig.driver.Run(40, 4);
    CHECK(changes == base + 2);
    CHECK_FALSE(edit_item("Copy").enabled);
    CHECK_FALSE(edit_item("Paste").enabled);
}

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeySpace = 57;

void PickNamed(Rig& rig, const std::string& name)
{
    const std::vector<std::string> shown = rig.Shown();
    const auto found = std::find(shown.begin(), shown.end(), name);
    REQUIRE(found != shown.end());
    rig.Pick(static_cast<size_t>(found - shown.begin()));
}

// Copies `name` from Home and pastes it into `target`; the job is left running.
void StartPaste(Rig& rig, const std::string& name, const std::string& target)
{
    UI::Clipboard::Clear();
    if (!rig.files.after_call)
    {
        rig.files.after_call = [&rig](const std::string&, const std::string&)
        { ++rig.services.now_ms; };
    }
    rig.Start();
    PickNamed(rig, name);
    rig.driver.Tap(KeyC, SuperKey());
    rig.view->GoTo(target);
    rig.driver.Run(40, 4);
    rig.driver.Tap(KeyV, SuperKey());
    REQUIRE(rig.view->Copying());
}

void FillBig(FakeFiles& files)
{
    files.AddDir("/home/sub");
    files.AddFile("/home/big.bin", std::string(1024 * 1024, 'q'));
}

void FillDenied(FakeFiles& files)
{
    files.AddDir("/home/sub");
    files.AddFile("/home/d/a.txt", "aa");
    files.AddFile("/home/d/b.txt", "bb");
    files.AddFile("/home/d/c.txt", "cc");
    files.denied.insert("/home/d/b.txt");
}

void PressDialog(Rig& rig, size_t index)
{
    rig.driver.Settle();
    UI::DialogBox* dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    for (int steps = 0; steps < 8 && rig.window.Focus() != &dialog->ButtonAt(index); ++steps)
    {
        rig.driver.Tap(KeyTab);
    }
    REQUIRE(rig.window.Focus() == &dialog->ButtonAt(index));
    rig.driver.Tap(KeySpace);
    rig.driver.Settle();
}

void ChooseClose(Rig& rig)
{
    const UI::MenuModel& file = rig.view->Menus().MenuAt(0);
    for (size_t index = 0; index < file.Count(); ++index)
    {
        if (file.At(index).text == "Close")
        {
            file.At(index).action();
            return;
        }
    }
    FAIL("no Close item");
}

bool RunUntilDialog(Rig& rig)
{
    for (int ticks = 0; ticks < 2000 && !rig.window.DialogOpen(); ++ticks)
    {
        rig.driver.Advance(1);
    }
    return rig.window.DialogOpen();
}

} // namespace

TEST_CASE("files T11: the progress row shows while a job runs; the bar never goes back",
          "[files][paste][ui]")
{
    Rig rig(FillBig);
    CHECK_FALSE(rig.view->CopyRow().Visible());
    StartPaste(rig, "big.bin", "/home/sub");
    CHECK(rig.view->CopyRow().Visible());
    CHECK(rig.view->CopyLabel().Text() == "Preparing to copy...");
    CHECK(rig.view->CopyBar().Indeterminate());

    int32_t last = 0;
    bool counted = false;
    size_t ticks = 0;
    while (rig.view->Copying() && ticks < 2000)
    {
        rig.driver.Advance(1);
        ++ticks;
        if (!rig.view->Copying())
        {
            break;
        }
        CHECK(rig.view->CopyBar().Value() >= last);
        last = rig.view->CopyBar().Value();
        counted = counted || rig.view->CopyLabel().Text().rfind("Copying 0 of 1 item", 0) == 0;
    }
    CHECK(counted);
    CHECK(last > 0);
    CHECK_FALSE(rig.view->Copying());
    CHECK_FALSE(rig.view->CopyRow().Visible());
    CHECK(rig.view->CopyLabel().Text() ==
          "Copying 1 of 1 item, " + FormatSize(1024 * 1024) + " of " + FormatSize(1024 * 1024));
    rig.driver.Run(40, 4);
    CHECK(rig.view->Message() == "Copied 1 item");
    CHECK_FALSE(rig.window.DialogOpen());
    UI::Clipboard::Clear();
}

TEST_CASE("files T11: Cancel stops the job, hides the row and reports it", "[files][paste][ui]")
{
    Rig rig(FillBig);
    StartPaste(rig, "big.bin", "/home/sub");
    rig.driver.Advance(1);
    rig.view->CancelCopy();
    CHECK(rig.view->CopyLabel().Text() == "Stopping...");
    Drain(rig);
    CHECK_FALSE(rig.view->CopyRow().Visible());
    CHECK(rig.view->AlertTitle() == "The copy was cancelled");
    CHECK(rig.window.DialogOpen());
    CHECK_FALSE(rig.files.Has("/home/sub/big.bin"));
    CHECK(rig.files.OpenHandles() == 0);
    UI::Clipboard::Clear();
}

TEST_CASE("files T12: an unreadable item opens one dialog and no step runs behind it",
          "[files][paste][ui]")
{
    SECTION("Continue skips the file and reports it")
    {
        Rig rig(FillDenied);
        StartPaste(rig, "d", "/home/sub");
        REQUIRE(RunUntilDialog(rig));
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.window.OpenDialog()->Title() == "An item cannot be read");
        CHECK(rig.window.DialogsWaiting() == 0);
        const size_t calls = rig.files.calls;
        rig.driver.Run(40, 4);
        CHECK(rig.files.calls == calls);
        CHECK(rig.view->Copying());
        PressDialog(rig, 0);
        Drain(rig);
        CHECK(rig.files.Data("/home/sub/d/a.txt") == "aa");
        CHECK(rig.files.Data("/home/sub/d/c.txt") == "cc");
        CHECK_FALSE(rig.files.Has("/home/sub/d/b.txt"));
        CHECK(rig.view->AlertTitle() == "Some items were not copied");
        CHECK(rig.view->AlertBody() == "d: some files were not copied\nb.txt: " +
                                           std::string(Describe(Failure::Denied)));
    }
    SECTION("Stop ends the job and leaves no partial file")
    {
        Rig rig(FillDenied);
        StartPaste(rig, "d", "/home/sub");
        REQUIRE(RunUntilDialog(rig));
        PressDialog(rig, 1);
        Drain(rig);
        CHECK(rig.view->AlertTitle() == "The copy stopped");
        CHECK_FALSE(rig.files.Has("/home/sub/d/c.txt"));
        CHECK(rig.files.OpenHandles() == 0);
    }
    SECTION("Escape cancels the job")
    {
        Rig rig(FillDenied);
        StartPaste(rig, "d", "/home/sub");
        REQUIRE(RunUntilDialog(rig));
        rig.driver.Tap(KeyEscape);
        rig.driver.Settle();
        CHECK_FALSE(rig.window.DialogOpen());
        Drain(rig);
        CHECK(rig.view->AlertTitle() == "The copy was cancelled");
        CHECK(rig.files.OpenHandles() == 0);
    }
    UI::Clipboard::Clear();
}

TEST_CASE("files T13: a pulled source stops the copy without a question; a pulled destination "
          "names the file left",
          "[files][paste][ui]")
{
    SECTION("source")
    {
        Rig rig(
            [](FakeFiles& files)
            {
                FillBig(files);
                files.AddFile("/tmp/usb/big.bin", std::string(1024 * 1024, 'u'));
                files.SetVolume("/tmp/usb/big.bin", 2);
                files.SetVolume("/tmp/usb", 2);
            });
        rig.files.after_call = [&rig](const std::string& call, const std::string&)
        {
            ++rig.services.now_ms;
            if (call == "read_chunk" && rig.files.pull_volume == 0)
            {
                rig.files.pull_volume = 2;
                rig.files.pull_volume_at = 1;
            }
        };
        UI::Clipboard::Clear();
        rig.Start("/tmp/usb");
        PickNamed(rig, "big.bin");
        rig.driver.Tap(KeyC, SuperKey());
        rig.view->GoTo("/home/sub");
        rig.driver.Run(40, 4);
        rig.driver.Tap(KeyV, SuperKey());
        REQUIRE(rig.view->Copying());
        Drain(rig);
        CHECK(rig.view->AlertTitle() == "The copy stopped");
        CHECK(rig.view->AlertBody().rfind(Describe(Failure::DriveGone), 0) == 0);
        CHECK(rig.window.OpenDialog()->IsAlert());
        CHECK(rig.files.OpenHandles() == 0);
    }
    SECTION("destination")
    {
        Rig rig(
            [](FakeFiles& files)
            {
                FillBig(files);
                files.AddDir("/tmp/usb");
                files.SetVolume("/tmp/usb", 2);
            });
        rig.files.after_call = [&rig](const std::string& call, const std::string&)
        {
            ++rig.services.now_ms;
            if (call == "write_chunk" && rig.files.pull_volume == 0)
            {
                rig.files.pull_volume = 2;
                rig.files.pull_volume_at = 1;
            }
        };
        StartPaste(rig, "big.bin", "/tmp/usb");
        Drain(rig);
        CHECK(rig.view->AlertTitle() == "The copy stopped");
        CHECK(rig.view->AlertBody().find("was left partly written") != std::string::npos);
        CHECK(rig.window.OpenDialog()->IsAlert());
    }
    UI::Clipboard::Clear();
}

TEST_CASE("files T14: closing during a copy asks first and ends the job before finishing",
          "[files][paste][ui]")
{
    SECTION("Keep Copying lets the job go on")
    {
        Rig rig(FillBig);
        StartPaste(rig, "big.bin", "/home/sub");
        rig.driver.Advance(1);
        ChooseClose(rig);
        rig.driver.Settle();
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.window.OpenDialog()->Title() == "Stop copying?");
        CHECK(rig.finished == 0);
        PressDialog(rig, 1);
        CHECK(rig.finished == 0);
        Drain(rig);
        CHECK(rig.files.Data("/home/sub/big.bin").size() == 1024 * 1024);
        CHECK(rig.finished == 0);
    }
    SECTION("Stop Copying finishes only after the job ended with nothing open")
    {
        Rig rig(FillBig);
        size_t open_at_finish = 99;
        bool partial_at_finish = true;
        StartPaste(rig, "big.bin", "/home/sub");
        rig.driver.Advance(1);
        REQUIRE(rig.view->Copying());
        ChooseClose(rig);
        rig.driver.Settle();
        REQUIRE(rig.window.DialogOpen());
        CHECK(rig.window.OpenDialog()->Title() == "Stop copying?");
        PressDialog(rig, 0);
        CHECK(rig.finished == 1);
        open_at_finish = rig.files.OpenHandles();
        partial_at_finish = rig.files.Has("/home/sub/big.bin");
        CHECK(open_at_finish == 0);
        CHECK_FALSE(partial_at_finish);
        CHECK_FALSE(rig.view->Copying());
    }
    SECTION("the close button asks the same way")
    {
        Rig rig(FillBig);
        StartPaste(rig, "big.bin", "/home/sub");
        UI::HostEvent event;
        event.kind = UI::HostEventKind::CloseRequested;
        rig.driver.Send(event);
        rig.driver.Settle();
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.window.OpenDialog()->Title() == "Stop copying?");
        CHECK(rig.finished == 0);
    }
    SECTION("closing with no job finishes at once")
    {
        Rig rig(FillBig);
        rig.Start();
        REQUIRE(Choose(rig, "Close"));
        CHECK(rig.finished == 1);
    }
    SECTION("destroying the view mid-file leaves no handle and no partial file")
    {
        Rig rig(FillBig);
        StartPaste(rig, "big.bin", "/home/sub");
        rig.driver.Advance(1);
        REQUIRE(rig.view->Copying());
        rig.view.reset();
        CHECK(rig.files.OpenHandles() == 0);
        CHECK_FALSE(rig.files.Has("/home/sub/big.bin"));
    }
    UI::Clipboard::Clear();
}

namespace
{

constexpr uint16_t KeyDeleteForDelete = 111;
constexpr uint16_t KeyI = 23;

void CollectChecks(UI::Widget* widget, std::vector<UI::CheckBox*>* checks,
                   std::vector<std::string>* labels)
{
    if (auto* check = dynamic_cast<UI::CheckBox*>(widget))
    {
        checks->push_back(check);
    }
    else if (auto* label = dynamic_cast<UI::Label*>(widget))
    {
        labels->push_back(label->Text());
    }
    for (size_t index = 0; index < widget->ChildCount(); ++index)
    {
        CollectChecks(widget->ChildAt(index), checks, labels);
    }
}

struct InfoDialog
{
    std::vector<UI::CheckBox*> checks;
    std::vector<std::string> labels;

    bool Has(const std::string& text) const
    {
        return std::find(labels.begin(), labels.end(), text) != labels.end();
    }
};

InfoDialog ReadInfo(Rig& rig)
{
    rig.driver.Settle();
    InfoDialog info;
    UI::DialogBox* dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    CollectChecks(dialog, &info.checks, &info.labels);
    return info;
}

void Confirm(Rig& rig, size_t button)
{
    PressDialog(rig, button);
    rig.driver.Run(40, 4);
}

uint8_t ShiftKey()
{
    return UI::Mask(UI::Modifier::Shift);
}

} // namespace

TEST_CASE("files I1: Delete Now asks first, Cancel has the focus, Delete removes the item",
          "[files][delete][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    rig.Pick(0);
    REQUIRE(Choose(rig, "Delete Now"));
    rig.driver.Settle();
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Delete immediately?");
    CHECK(rig.files.Has("/home/a.txt"));
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.files.Has("/home/a.txt"));
    CHECK(rig.files.unlinked.empty());

    REQUIRE(Choose(rig, "Delete Now"));
    Confirm(rig, 1);
    CHECK_FALSE(rig.files.Has("/home/a.txt"));
    CHECK(rig.files.unlinked == std::vector<std::string>{"/home/a.txt"});
    CHECK(rig.Shown().empty());
}

TEST_CASE("files I1: Escape leaves the item, a folder's question says everything in it goes",
          "[files][delete][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/d/inner", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.view->DeleteSelected();
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.files.Has("/home/d/inner"));
    rig.view->DeleteSelected();
    Confirm(rig, 1);
    CHECK_FALSE(rig.files.Has("/home/d"));
}

TEST_CASE("files I1: Shift+Delete asks, Delete alone moves to the Trash", "[files][delete][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddFile("/home/a.txt", "x");
            files.AddFile("/home/b.txt", "y");
        });
    rig.Start();
    rig.Pick(0);
    rig.driver.Tap(KeyDeleteForDelete, ShiftKey());
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->Title() == "Delete immediately?");
    CHECK(rig.files.Has("/home/a.txt"));
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(40, 4);
    CHECK(rig.files.Has("/home/a.txt"));
    rig.driver.Tap(KeyDeleteForDelete);
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK_FALSE(rig.files.Has("/home/a.txt"));
    CHECK(rig.files.Has("/home/.trash/files/a.txt"));
}

TEST_CASE("files I2: an item that cannot go to the Trash gets the question, not the sentence",
          "[files][delete][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddFile("/tmp/usb/f", "payload");
            files.SetVolume("/tmp/usb", 2);
            files.SetVolume("/tmp/usb/f", 2);
        });
    rig.Start("/tmp/usb");
    rig.Pick(0);
    rig.view->TrashSelected();
    rig.driver.Settle();
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Delete immediately?");
    CHECK_FALSE(rig.window.OpenDialog()->IsAlert());
    CHECK(rig.files.Data("/tmp/usb/f") == "payload");
    Confirm(rig, 0);
    CHECK(rig.files.Has("/tmp/usb/f"));
    rig.view->TrashSelected();
    Confirm(rig, 1);
    CHECK_FALSE(rig.files.Has("/tmp/usb/f"));
    CHECK(rig.view->AlertTitle().empty());
}

TEST_CASE("files I2: nothing is deleted in the Trash from here, nor on a disk a copy uses",
          "[files][delete][ui]")
{
    SECTION("the Trash has Empty Trash")
    {
        Rig rig([](FakeFiles& files) { files.AddFile("/home/.trash/files/t", "t"); });
        rig.Start("/home/.trash/files");
        rig.Pick(0);
        rig.view->DeleteSelected();
        rig.driver.Settle();
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.window.OpenDialog()->IsAlert());
        CHECK(rig.view->AlertBody().find("Empty Trash") != std::string::npos);
        CHECK(rig.files.Has("/home/.trash/files/t"));
    }
    SECTION("a copy that writes the disk")
    {
        Rig rig(
            [](FakeFiles& files)
            {
                FillBig(files);
                files.AddFile("/tmp/usb/victim", "v");
                files.SetVolume("/tmp/usb", 2);
                files.SetVolume("/tmp/usb/victim", 2);
            });
        PlugStick(rig, false);
        StartPaste(rig, "big.bin", "/tmp/usb");
        PickNamed(rig, "victim");
        rig.view->DeleteSelected();
        rig.driver.Settle();
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.window.OpenDialog()->IsAlert());
        CHECK(rig.view->AlertBody().find("copy") != std::string::npos);
        rig.driver.Tap(KeyEnter);
        rig.driver.Settle();
        CHECK(rig.files.Has("/tmp/usb/victim"));
        Drain(rig);
        PickNamed(rig, "victim");
        rig.view->DeleteSelected();
        rig.driver.Settle();
        CHECK_FALSE(rig.window.OpenDialog()->IsAlert());
    }
    SECTION("a read-only disk")
    {
        Rig rig(
            [](FakeFiles& files)
            {
                files.AddFile("/tmp/usb/f", "v");
                files.SetVolume("/tmp/usb", 2);
                files.SetVolume("/tmp/usb/f", 2);
            });
        rig.services.mounts = "sda1 /tmp/usb vfat ro 0 0\n";
        rig.services.partitions = StickDisks;
        rig.Start("/tmp/usb");
        rig.Pick(0);
        rig.view->DeleteSelected();
        rig.driver.Settle();
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.window.OpenDialog()->IsAlert());
        CHECK(rig.files.Has("/tmp/usb/f"));
    }
}

TEST_CASE("files I2: a delete that the system refuses says why and lists again",
          "[files][delete][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    rig.Pick(0);
    rig.view->DeleteSelected();
    rig.driver.Settle();
    rig.files.Swap("/home/a.txt");
    Confirm(rig, 1);
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.view->AlertTitle() == "The item was not deleted");
    CHECK(rig.files.Has("/home/a.txt"));
}

TEST_CASE("files I3: Info shows the facts and the nine switches of the owner", "[files][info][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddFile("/home/a.txt", std::string(1536, 'x'));
            FakeNode& node = files.nodes["/home/a.txt"];
            node.mode = 04640;
            node.owner = 1000;
            node.group = 20;
            node.changed = 86400 * 365;
        });
    rig.Start();
    rig.Pick(0);
    rig.driver.Tap(KeyI, SuperKey());
    InfoDialog info = ReadInfo(rig);
    CHECK(rig.window.OpenDialog()->Title() == "Info");
    CHECK(info.Has("Name: a.txt"));
    CHECK(info.Has("Kind: File"));
    CHECK(info.Has("Size: 1.5 KiB"));
    CHECK(info.Has("Changed: 1971-01-01 00:00"));
    CHECK(info.Has("Owner: user1000"));
    CHECK(info.Has("Group: group20"));
    CHECK(info.Has("Mode: rwSr----- (4640)"));
    REQUIRE(info.checks.size() == SwitchCount);
    for (size_t index = 0; index < SwitchCount; ++index)
    {
        CHECK(info.checks[index]->Text() == SwitchLabel(index));
        CHECK(info.checks[index]->Checked() == SwitchOn(04640, index));
        CHECK(info.checks[index]->Enabled());
    }
    CHECK(rig.window.OpenDialog()->ButtonCount() == 2);
}

TEST_CASE("files I3: Apply calls chmod once, keeps the set-id bit and lists again",
          "[files][info][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddFile("/home/a.txt", "x");
            FakeNode& node = files.nodes["/home/a.txt"];
            node.mode = 04640;
            node.owner = 1000;
        });
    int chmods = 0;
    rig.files.after_call = [&chmods](const std::string& call, const std::string&)
    { chmods += call == "chmod" ? 1 : 0; };
    rig.Start();
    rig.Pick(0);
    rig.view->ShowInfo();
    InfoDialog info = ReadInfo(rig);
    REQUIRE(info.checks.size() == SwitchCount);
    // Others read on, group read off.
    info.checks[6]->Perform(0, UI::Action::Toggle, 0, {});
    info.checks[3]->Perform(0, UI::Action::Toggle, 0, {});
    Confirm(rig, 1);
    CHECK(chmods == 1);
    CHECK(rig.files.nodes["/home/a.txt"].mode == 04604);
    CHECK_FALSE(rig.window.DialogOpen());

    rig.view->ShowInfo();
    ReadInfo(rig);
    Confirm(rig, 1);
    CHECK(chmods == 1);
}

TEST_CASE("files I3: Cancel, and someone else's file, change nothing", "[files][info][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddFile("/home/a.txt", "x");
            files.nodes["/home/a.txt"].mode = 0644;
            files.nodes["/home/a.txt"].owner = 1000;
        });
    rig.Start();
    rig.Pick(0);
    rig.view->ShowInfo();
    InfoDialog info = ReadInfo(rig);
    info.checks[8]->Perform(0, UI::Action::Toggle, 0, {});
    rig.driver.Tap(KeyEscape);
    rig.driver.Settle();
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.files.nodes["/home/a.txt"].mode == 0644);

    rig.services.user = 1001;
    rig.view->ShowInfo();
    info = ReadInfo(rig);
    REQUIRE(info.checks.size() == SwitchCount);
    for (UI::CheckBox* check : info.checks)
    {
        CHECK_FALSE(check->Enabled());
    }
    CHECK(rig.window.OpenDialog()->ButtonCount() == 1);
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK_FALSE(rig.window.DialogOpen());

    rig.services.user = 0;
    rig.view->ShowInfo();
    info = ReadInfo(rig);
    CHECK(info.checks[0]->Enabled());
}

TEST_CASE("files I3: Info of a folder, a link and an item in the Trash offers no change",
          "[files][info][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddDir("/home/d");
            files.AddLink("/home/ln", "/home/d");
            files.nodes["/home/d"].owner = 1000;
            files.nodes["/home/ln"].owner = 1000;
            files.AddFile("/home/.trash/files/t", "t");
            files.nodes["/home/.trash/files/t"].owner = 1000;
        });
    rig.Start();
    PickNamed(rig, "d");
    rig.view->ShowInfo();
    InfoDialog info = ReadInfo(rig);
    CHECK(info.Has("Kind: Folder"));
    CHECK(info.Has("Size: -"));
    CHECK(info.checks[0]->Enabled());
    rig.driver.Tap(KeyEscape);
    rig.driver.Settle();
    PickNamed(rig, "ln");
    rig.view->ShowInfo();
    info = ReadInfo(rig);
    CHECK(info.Has("Kind: Link"));
    CHECK_FALSE(info.checks[0]->Enabled());
    rig.driver.Tap(KeyEscape);
    rig.driver.Settle();
    rig.view->GoTo("/home/.trash/files");
    rig.driver.Run(40, 4);
    rig.Pick(0);
    rig.view->ShowInfo();
    info = ReadInfo(rig);
    CHECK_FALSE(info.checks[0]->Enabled());
}

TEST_CASE("files I3: Info is in the File menu and the item's menu, and not behind a dialog",
          "[files][info][ui]")
{
    Rig rig([](FakeFiles& files) { files.AddFile("/home/a.txt", "x"); });
    rig.Start();
    rig.Pick(0);
    REQUIRE(Choose(rig, "Info"));
    rig.driver.Settle();
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Info");
    rig.view->ShowInfo();
    rig.view->DeleteSelected();
    rig.driver.Settle();
    CHECK(rig.window.OpenDialog()->Title() == "Info");
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK_FALSE(rig.window.DialogOpen());
    rig.view->GoTo("/home");
    rig.driver.Run(40, 4);
    rig.view->Reload();
    rig.driver.Run(40, 4);
}

TEST_CASE("files R1: the folder is listed again every 2 s when its change time moved, with one stat",
          "[files][refresh][ui]")
{
    Rig rig([](FakeFiles& files) { files.nodes["/home"].changed = 100; });
    rig.Start();
    rig.driver.Run(40, 4);
    REQUIRE(rig.Shown().empty());
    const int listed = rig.listings;

    rig.files.AddFile("/home/late.txt", "");
    // The change time has not moved: a look, no listing.
    rig.services.now_ms += WatchIntervalMs;
    size_t before = rig.files.calls;
    rig.driver.Advance(WatchIntervalMs);
    rig.driver.Run(40, 4);
    CHECK(rig.files.calls == before + 1);
    CHECK(rig.listings == listed);
    CHECK(rig.Shown().empty());

    rig.files.nodes["/home"].changed = 101;
    rig.services.now_ms += WatchIntervalMs;
    rig.driver.Advance(WatchIntervalMs);
    rig.driver.Run(40, 4);
    CHECK(rig.listings > listed);
    CHECK(rig.Shown() == std::vector<std::string>{"late.txt"});

    // The listing took the new time: the next look finds nothing.
    const int after = rig.listings;
    rig.services.now_ms += WatchIntervalMs;
    rig.driver.Advance(WatchIntervalMs);
    rig.driver.Run(40, 4);
    CHECK(rig.listings == after);
}

TEST_CASE("files R1: the clock decides, not the timer; a dialog holds the look back",
          "[files][refresh][ui]")
{
    Rig rig(
        [](FakeFiles& files)
        {
            files.AddFile("/home/a.txt", "x");
            files.nodes["/home"].changed = 100;
        });
    rig.Start();
    rig.files.AddFile("/home/late.txt", "");
    rig.files.nodes["/home"].changed = 101;
    // The timer fires but the injected clock says less than 2 s have passed.
    rig.services.now_ms += WatchIntervalMs - 1;
    rig.driver.Advance(WatchIntervalMs);
    rig.driver.Run(40, 4);
    CHECK(rig.Shown().size() == 1);

    rig.services.now_ms += 1;
    rig.Pick(0);
    rig.view->ShowInfo();
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Advance(WatchIntervalMs);
    rig.driver.Run(40, 4);
    CHECK(rig.Shown().size() == 1);

    rig.driver.Tap(KeyEscape);
    rig.driver.Settle();
    REQUIRE_FALSE(rig.window.DialogOpen());
    rig.driver.Advance(WatchIntervalMs);
    rig.driver.Run(40, 4);
    CHECK(rig.Shown().size() == 2);
}

TEST_CASE("files R1: a folder that cannot be looked at is not listed again", "[files][refresh][ui]")
{
    Rig rig([](FakeFiles& files) { files.nodes["/home"].changed = 100; });
    rig.Start();
    const int listed = rig.listings;
    rig.files.nodes["/home"].changed = 101;
    rig.files.fail_at = rig.files.calls + 1;
    rig.services.now_ms += WatchIntervalMs;
    rig.driver.Advance(WatchIntervalMs);
    rig.driver.Run(40, 4);
    CHECK(rig.listings == listed);
}

namespace
{

void FillDrag(FakeFiles& files)
{
    files.AddFile("/home/a.txt", "new");
    files.AddFile("/home/sub/a.txt", "old");
    files.AddDir("/home/empty");
}

UI::DropData Dragged(Rig& rig, const std::string& path)
{
    const FileInfo info = rig.files.InfoOf(path);
    UI::DropData data;
    data.kind = FeatherOS::Desktop::Wire::ClipboardKind::Files;
    data.files = {{info.volume, info.node, path}};
    return data;
}

constexpr uint32_t Moving = FeatherOS::Desktop::Wire::DragMove;
constexpr uint32_t Copying = FeatherOS::Desktop::Wire::DragCopy;

} // namespace

TEST_CASE("files drag: a drop on a folder moves, with Alt it copies", "[files][drag][ui]")
{
    Rig rig(FillDrag);
    rig.Start();
    rig.view->Drop(Dragged(rig, "/home/a.txt"), "/home/empty", false, Moving);
    rig.driver.Run(40, 4);
    CHECK(rig.files.Data("/home/empty/a.txt") == "new");
    CHECK_FALSE(rig.files.Has("/home/a.txt"));
    CHECK(rig.view->Message() == "Moved 1 item");

    rig.view->Drop(Dragged(rig, "/home/empty/a.txt"), "/home", false, Copying);
    Drain(rig);
    CHECK(rig.files.Data("/home/a.txt") == "new");
    CHECK(rig.files.Data("/home/empty/a.txt") == "new");
    CHECK(rig.view->Message() == "Copied 1 item");
}

TEST_CASE("files drag: a taken name asks; each answer does only what it says",
          "[files][drag][ui]")
{
    for (const size_t answer : {size_t{0}, size_t{1}, size_t{2}})
    {
        Rig rig(FillDrag);
        rig.Start();
        rig.view->Drop(Dragged(rig, "/home/a.txt"), "/home/sub", false, Moving);
        rig.driver.Settle();
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.window.OpenDialog()->Title() == "a.txt is already there");
        CHECK(rig.files.Data("/home/sub/a.txt") == "old");
        PressDialog(rig, answer);
        rig.driver.Run(40, 4);
        INFO("answer " << answer);
        CHECK(rig.files.Data("/home/sub/a.txt") == (answer == 1 ? "new" : "old"));
        CHECK(rig.files.Data("/home/sub/a copy.txt") == (answer == 0 ? "new" : "<none>"));
        CHECK(rig.files.Has("/home/a.txt") == (answer == 2));
        CHECK_FALSE(rig.view->Dropping());
    }
}

TEST_CASE("files drag: Escape at the question changes nothing", "[files][drag][ui]")
{
    Rig rig(FillDrag);
    rig.Start();
    rig.view->Drop(Dragged(rig, "/home/a.txt"), "/home/sub", false, Moving);
    rig.driver.Settle();
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.view->Dropping());
    CHECK(rig.files.Data("/home/sub/a.txt") == "old");
    CHECK(rig.files.Data("/home/a.txt") == "new");
}

TEST_CASE("files drag: another volume copies, and Replace keeps the old file until then",
          "[files][drag][ui]")
{
    for (const bool full : {false, true})
    {
        Rig rig(
            [full](FakeFiles& files)
            {
                FillDrag(files);
                files.SetVolume("/home/sub", 2);
                files.SetVolume("/home/sub/a.txt", 2);
                files.volumes[2].limited = full;
                files.volumes[2].free_bytes = 0;
            });
        rig.Start();
        rig.view->Drop(Dragged(rig, "/home/a.txt"), "/home/sub", false, Moving);
        rig.driver.Settle();
        PressDialog(rig, 1);
        Drain(rig);
        INFO("full " << full);
        CHECK(rig.files.Data("/home/a.txt") == "new");
        CHECK(rig.files.Data("/home/sub/a.txt") == (full ? "old" : "new"));
        CHECK_FALSE(rig.files.Has("/home/sub/.replacing-1"));
        CHECK(rig.window.DialogOpen() == full);
    }
}

TEST_CASE("files drag: what may not take a drop", "[files][drag][ui]")
{
    Rig rig(FillDrag);
    rig.Start();
    UI::DragInfo info;
    info.kind = FeatherOS::Desktop::Wire::ClipboardKind::Files;
    info.actions = Moving | Copying;
    CHECK(rig.view->Over("/home/sub", false, info) == Moving);
    info.modifiers = UI::Mask(UI::Modifier::Alt);
    CHECK(rig.view->Over("/home/sub", false, info) == Copying);
    CHECK(rig.view->Over("/home/.trash", true, info) == 0);
    info.modifiers = 0;
    info.kind = FeatherOS::Desktop::Wire::ClipboardKind::Text;
    CHECK(rig.view->Over("/home/sub", false, info) == 0);
}

TEST_CASE("files drag: the Trash place trashes; a changed item is left alone",
          "[files][drag][ui]")
{
    Rig rig(FillDrag);
    rig.Start();
    rig.view->Drop(Dragged(rig, "/home/a.txt"), "/home/.trash/files", true, Moving);
    rig.driver.Run(40, 4);
    CHECK_FALSE(rig.files.Has("/home/a.txt"));
    CHECK(rig.files.Has("/home/.trash/files/a.txt"));

    const UI::DropData data = Dragged(rig, "/home/sub/a.txt");
    rig.files.Swap("/home/sub/a.txt");
    rig.view->Drop(data, "/home/empty", false, Moving);
    rig.driver.Run(40, 4);
    CHECK(rig.files.Has("/home/sub/a.txt"));
    CHECK_FALSE(rig.files.Has("/home/empty/a.txt"));
    CHECK(rig.window.DialogOpen());
}

TEST_CASE("files drag: the grid offers its item and takes a drop on a folder cell",
          "[files][drag][ui]")
{
    Rig rig(FillDrag);
    rig.Start();
    REQUIRE(rig.Shown() == std::vector<std::string>{"empty", "sub", "a.txt"});
    const std::optional<UI::DragData> offered = rig.view->DragOf(2);
    REQUIRE(offered);
    std::vector<UI::FileListEntry> entries;
    REQUIRE(UI::DecodeFileList(offered->bytes, &entries));
    CHECK(entries.at(0).path == "/home/a.txt");

    const UI::Rectangle cell = rig.view->Grid().CellRectangle(0);
    const UI::Point middle{cell.x + cell.width / 2, cell.y + cell.height / 2};
    UI::DragInfo info;
    info.kind = FeatherOS::Desktop::Wire::ClipboardKind::Files;
    info.actions = Moving | Copying;
    CHECK(rig.view->Grid().OnDragOver(info, middle) == Moving);
    CHECK(rig.view->Grid().DropTarget() == 0);
    rig.view->Grid().OnDragLeave();
    CHECK(rig.view->Grid().DropTarget() == UI::IconGrid::None);
    UI::DropData data = Dragged(rig, "/home/a.txt");
    CHECK(rig.view->Grid().OnDrop(data, middle, Moving));
    rig.driver.Run(40, 4);
    CHECK(rig.files.Data("/home/empty/a.txt") == "new");
}
