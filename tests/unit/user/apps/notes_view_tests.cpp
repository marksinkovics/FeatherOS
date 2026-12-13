#include <catch2/catch_test_macros.hpp>

#include "user/apps/notes/view.h"
#include "user/ui/art.h"
#include "user/ui/fake_files.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <stdlib.h>
#include <unistd.h>

#include <memory>
#include <string>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using namespace FeatherOS::NotesApp;
using UI::TestFiles::FakeFiles;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeySpace = 57;
constexpr char Path[] = "/home/a.txt";

class Rig
{
public:
    Rig() : host(WindowSize), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        view = std::make_unique<View>(window, [this] { ++finished; });
        files.AddFile(Path, "old");
        view->Start(UI::DocumentFactory::FromPath(files, Path, false));
        driver.Settle();
        driver.KeyFocus(true);
    }

    void Type(const std::string& text)
    {
        driver.Type(text);
        driver.Settle();
    }

    // Moves the focus to the dialog's button `index` and presses it.
    void Press(size_t index)
    {
        driver.Settle();
        UI::DialogBox* dialog = window.OpenDialog();
        REQUIRE(dialog != nullptr);
        for (int steps = 0; steps < 8 && window.Focus() != &dialog->ButtonAt(index); ++steps)
        {
            driver.Tap(KeyTab);
        }
        REQUIRE(window.Focus() == &dialog->ButtonAt(index));
        driver.Tap(KeySpace);
        driver.Settle();
    }

    FakeFiles files;
    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    std::unique_ptr<View> view;
    int finished = 0;
};

} // namespace

TEST_CASE("notes: typing changes the text and the model", "[notes][ui]")
{
    Rig rig;
    CHECK(rig.view->GetModel().Text() == "old");
    CHECK(rig.window.Focus() == &rig.view->Area());
    rig.Type("x");
    CHECK(rig.view->GetModel().Text() == "xold");
    CHECK(rig.view->GetModel().Changed());
}

TEST_CASE("notes: closing an unchanged text asks nothing", "[notes][ui]")
{
    Rig rig;
    rig.view->RequestClose();
    rig.driver.Settle();
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.finished == 1);
}

TEST_CASE("notes: closing a changed text asks, and Cancel keeps the window and the text",
          "[notes][ui]")
{
    Rig rig;
    rig.Type("x");
    rig.view->RequestClose();
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    UI::DialogBox* dialog = rig.window.OpenDialog();
    CHECK(dialog->Title() == "Save changes to a.txt?");
    REQUIRE(dialog->ButtonCount() == 3);
    CHECK(dialog->ButtonAt(0).Text() == "Save");
    CHECK(dialog->ButtonAt(1).Text() == "Don't Save");
    CHECK(dialog->ButtonAt(2).Text() == "Cancel");
    rig.Press(2);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.finished == 0);
    CHECK(rig.view->GetModel().Changed());
    CHECK(rig.files.Data(Path) == "old");
}

TEST_CASE("notes: Escape on the question is Cancel", "[notes][ui]")
{
    Rig rig;
    rig.Type("x");
    rig.view->RequestClose();
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    rig.driver.Settle();
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.finished == 0);
    CHECK(rig.view->GetModel().Changed());
}

TEST_CASE("notes: Don't Save closes and leaves the file", "[notes][ui]")
{
    Rig rig;
    rig.Type("x");
    rig.view->RequestClose();
    rig.Press(1);
    CHECK(rig.finished == 1);
    CHECK(rig.files.Data(Path) == "old");
}

TEST_CASE("notes: Save writes the file and closes", "[notes][ui]")
{
    Rig rig;
    rig.Type("x");
    rig.view->RequestClose();
    rig.Press(0);
    CHECK(rig.finished == 1);
    CHECK(rig.files.Data(Path) == "xold");
}

TEST_CASE("notes: a save that fails says why and neither closes nor loses the text",
          "[notes][ui]")
{
    Rig rig;
    rig.Type("x");
    rig.files.read_only = true;
    rig.view->RequestClose();
    rig.Press(0);
    CHECK(rig.finished == 0);
    rig.driver.Advance(0);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->IsAlert());
    CHECK(rig.view->GetModel().Changed());
    CHECK(rig.view->GetModel().Text() == "xold");
    CHECK(rig.files.Data(Path) == "old");
}

TEST_CASE("notes: Control+S saves in place", "[notes][ui]")
{
    Rig rig;
    rig.Type("x");
    constexpr uint16_t KeyS = 31;
    rig.driver.Tap(KeyS, UI::Mask(UI::Modifier::Control));
    rig.driver.Settle();
    CHECK(rig.files.Data(Path) == "xold");
    CHECK_FALSE(rig.view->GetModel().Changed());
}

TEST_CASE("notes: a read-only document cannot be typed into and closes without a question",
          "[notes][ui]")
{
    Rig rig;
    rig.files.AddFile("/home/b.txt", "caf\xE9");
    rig.view->Start(UI::DocumentFactory::FromPath(rig.files, "/home/b.txt", false));
    rig.driver.Settle();
    CHECK(rig.view->GetModel().ReadOnly());
    CHECK(rig.view->Area().ReadOnly());
    rig.Type("x");
    CHECK_FALSE(rig.view->GetModel().Changed());
    rig.view->RequestClose();
    rig.driver.Settle();
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.finished == 1);
}

TEST_CASE("notes: a refused file opens nothing and says why", "[notes][ui]")
{
    Rig rig;
    rig.files.AddFile("/home/big.txt", std::string(TextLimit + 1, 'x'));
    rig.view->Start(UI::DocumentFactory::FromPath(rig.files, "/home/big.txt", false));
    rig.driver.Settle();
    CHECK(rig.view->GetModel().Text() == "old");
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->IsAlert());
}

TEST_CASE("notes: the bar's menus are File and Edit", "[notes][ui]")
{
    Rig rig;
    const UI::MenuBarModel& menus = rig.view->Menus();
    REQUIRE(menus.MenuCount() == 2);
    CHECK(menus.Title(0) == "File");
    CHECK(menus.Title(1) == "Edit");
    CHECK(menus.MenuAt(0).At(0).text == "New");
    CHECK(menus.MenuAt(0).At(4).kind == UI::MenuItem::Kind::Separator);
    CHECK(menus.MenuAt(0).At(5).text == "Close");
}

TEST_CASE("notes: a granted drop opens read-only and asks before losing text", "[notes][ui][drag]")
{
    Rig rig;
    rig.Type("x");
    char path[] = "/tmp/feather-notes-drop-XXXXXX";
    const int descriptor = mkstemp(path);
    REQUIRE(descriptor >= 0);
    unlink(path);
    REQUIRE(write(descriptor, "given", 5) == 5);
    REQUIRE(lseek(descriptor, 0, SEEK_SET) == 0);
    UI::DropData data;
    data.kind = FeatherOS::Desktop::Wire::ClipboardKind::Files;
    data.granted = std::make_shared<const UI::DroppedFile>(descriptor);
    CHECK(rig.view->OpenDropped(data));
    REQUIRE(rig.window.DialogOpen());
    CHECK_FALSE(rig.view->OpenDropped(data));
    rig.Press(1); // Do not save
    CHECK(rig.view->GetModel().Text() == "given");
    CHECK(rig.view->GetModel().Name() == "Untitled");
}
