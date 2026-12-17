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
#include <vector>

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
    explicit Rig(bool with_file = true) : host(WindowSize), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        view = std::make_unique<View>(window, [this] { ++finished; });
        files.AddFile(Path, "old");
        view->Start(with_file ? UI::DocumentFactory::FromPath(files, Path, false) : nullptr);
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

TEST_CASE("notes: a save that fails says why and neither closes nor loses the text", "[notes][ui]")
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

TEST_CASE("notes: the bar's menus are File, Edit and View", "[notes][ui]")
{
    Rig rig;
    const UI::MenuBarModel& menus = rig.view->Menus();
    REQUIRE(menus.MenuCount() == 3);
    CHECK(menus.Title(0) == "File");
    CHECK(menus.Title(1) == "Edit");
    CHECK(menus.Title(2) == "View");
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

TEST_CASE("notes: the View menu toggles line numbers and word wrap and sends the menus again",
          "[notes][ui]")
{
    Rig rig;
    int sent = 0;
    rig.view->SetOnMenusChanged([&sent] { ++sent; });
    const UI::MenuModel& view = rig.view->Menus().MenuAt(2);
    REQUIRE(view.Count() == 2);
    CHECK(view.At(0).text == "Line Numbers");
    CHECK(view.At(1).text == "Word Wrap");
    CHECK(view.At(0).check);
    CHECK(view.At(0).checked);
    CHECK(view.At(1).checked);
    CHECK(rig.view->Area().LineNumbers());
    CHECK(rig.view->Area().Wrapping());

    view.At(0).action();
    rig.driver.Settle();
    CHECK_FALSE(rig.view->Area().LineNumbers());
    CHECK_FALSE(rig.view->Menus().MenuAt(2).At(0).checked);
    view.At(1).action();
    rig.driver.Settle();
    CHECK_FALSE(rig.view->Area().Wrapping());
    CHECK_FALSE(rig.view->Menus().MenuAt(2).At(1).checked);
    CHECK(sent == 2);
    view.At(1).action();
    CHECK(rig.view->Area().Wrapping());
}

namespace
{

// The window position of the area's own origin.
UI::Point AreaOrigin(const UI::Widget& area)
{
    int32_t left = 0;
    int32_t top = 0;
    for (const UI::Widget* widget = &area; widget != nullptr; widget = widget->Parent())
    {
        left += widget->Bounds().x;
        top += widget->Bounds().y;
    }
    return {left, top};
}

bool HasPixelIn(const Graphics::Surface& surface, UI::Rectangle box, uint32_t color)
{
    for (int32_t y = box.y; y < box.y + box.height; ++y)
    {
        for (int32_t x = box.x; x < box.x + box.width; ++x)
        {
            if ((surface.PixelAt(x, y) & 0x00FFFFFF) == color)
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TEST_CASE("notes: a long line wraps at the window width, and Word Wrap off scrolls it sideways",
          "[notes][ui]")
{
    Rig rig;
    rig.Type(std::string(300, 'x') + " " + std::string(300, 'y'));
    const UI::Rectangle on = rig.view->Area().Bounds();
    CHECK(rig.view->Area().LineCount() > 1);
    {
        const UI::Point origin = AreaOrigin(rig.view->Area());
        const Graphics::Surface& surface = rig.host.Compose();
        const uint32_t empty = surface.PixelAt(origin.x + on.width - 4, origin.y + on.height - 4);
        int ink = 0;
        for (int32_t y = origin.y + 40; y < origin.y + 90; ++y)
        {
            for (int32_t x = origin.x + 60; x < origin.x + 300; ++x)
            {
                ink += surface.PixelAt(x, y) != empty ? 1 : 0;
            }
        }
        INFO("origin " << origin.x << "," << origin.y << " size " << on.width << "x" << on.height);
        CHECK(ink > 0);
    }

    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    CHECK_FALSE(rig.view->Area().Wrapping());
    CHECK(rig.view->Area().LineCount() == 1);
    CHECK(rig.view->Area().Bounds().width > on.width);

    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    CHECK(rig.view->Area().Wrapping());
    CHECK(rig.view->Area().LineCount() > 1);
    CHECK(rig.view->Area().Bounds().width == on.width);
}

TEST_CASE("notes: the gutter of a document opened at start paints at every scale and theme",
          "[notes][ui]")
{
    UITest::UseSystemFonts();
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    for (const int32_t scale : {1000, 1250, 1500, 2000})
    {
        for (uint32_t index = 0; index < UI::ThemeCount; ++index)
        {
            const UI::Theme& theme = UI::BaseTheme(static_cast<UI::ThemeId>(index));
            UI::OffscreenHost host(
                {UI::ScalePx(WindowSize.width, scale), UI::ScalePx(WindowSize.height, scale)});
            host.SetScale(scale);
            UI::Window window(host);
            window.SetTextSource(&UI::KeyToCodePoint);
            window.SetReduceMotion(true);
            window.SetTheme(theme);
            Driver driver(host, window);
            FakeFiles files;
            files.AddFile(Path, "one\ntwo\nthree");
            View view(window, [] {});
            view.Start(UI::DocumentFactory::FromPath(files, Path, false));
            driver.Settle();
            driver.KeyFocus(true);
            driver.Settle();
            INFO("scale " << scale << " theme " << index);
            const int32_t gutter = view.Area().GutterWidth();
            REQUIRE(gutter > 0);
            const UI::Point origin = AreaOrigin(view.Area());
            CHECK(HasPixelIn(host.Compose(), {origin.x, origin.y, gutter, 40},
                             theme.muted & Graphics::ColorMask));
        }
    }
}

TEST_CASE("notes: wrap follows a resized window and survives toggling there", "[notes][ui]")
{
    Rig rig;
    rig.Type(std::string(300, 'x') + " " + std::string(300, 'y'));
    rig.host.Resize({400, 300});
    rig.window.Resized();
    rig.driver.Settle();
    const size_t narrow = rig.view->Area().LineCount();
    CHECK(rig.view->Area().Bounds().width <= 400);
    rig.host.Resize({1000, 700});
    rig.window.Resized();
    rig.driver.Settle();
    CHECK(rig.view->Area().Bounds().width <= 1000);
    CHECK(rig.view->Area().LineCount() < narrow);
    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    CHECK(rig.view->Area().LineCount() == 1);
    rig.host.Resize({400, 300});
    rig.window.Resized();
    rig.driver.Settle();
    CHECK(rig.view->Area().LineCount() == 1);
    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    CHECK(rig.view->Area().Wrapping());
    CHECK(rig.view->Area().LineCount() == narrow);
    CHECK(rig.view->Area().Bounds().width <= 400);
}

TEST_CASE("notes: text typed while wrap is off wraps when it is switched on", "[notes][ui]")
{
    Rig rig;
    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    rig.Type(std::string(300, 'x') + " " + std::string(300, 'y'));
    CHECK(rig.view->Area().LineCount() == 1);
    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    CHECK(rig.view->Area().LineCount() > 1);
    CHECK(rig.view->Area().Bounds().width <= 640);
}

TEST_CASE("notes: a long file with a wide gutter wraps and toggles", "[notes][ui]")
{
    Rig rig(false);
    std::string text;
    for (int line = 0; line < 400; ++line)
    {
        text += std::string(120, 'a') + " " + std::string(120, 'b') + "\n";
    }
    rig.files.AddFile("/home/long.txt", text);
    rig.view->Adopt(UI::DocumentFactory::FromPath(rig.files, "/home/long.txt", false));
    rig.driver.Settle();
    CHECK(rig.view->Area().LineCount() > 800);
    CHECK(rig.view->Area().Bounds().width <= 640);
    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    CHECK(rig.view->Area().LineCount() == 401);
    rig.view->Menus().MenuAt(2).At(1).action();
    rig.driver.Settle();
    CHECK(rig.view->Area().LineCount() > 800);
    CHECK(rig.view->Area().Bounds().width <= 640);
}

TEST_CASE("notes: a file opened at start wraps at the window width at every scale", "[notes][ui]")
{
    UITest::UseSystemFonts();
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    std::string line;
    for (int word = 0; word < 80; ++word)
    {
        line += "word" + std::to_string(word) + " ";
    }
    for (const int32_t scale : {1000, 1250, 1500, 2000})
    {
        UI::OffscreenHost host(
            {UI::ScalePx(WindowSize.width, scale), UI::ScalePx(WindowSize.height, scale)});
        host.SetScale(scale);
        UI::Window window(host);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        Driver driver(host, window);
        FakeFiles files;
        files.AddFile(Path, line);
        View view(window, [] {});
        view.Start(UI::DocumentFactory::FromPath(files, Path, false));
        driver.Settle();
        driver.KeyFocus(true);
        driver.Settle();
        INFO("scale " << scale);
        CHECK(view.Area().LineCount() > 1);
        CHECK(view.Area().Bounds().width <= host.Compose().Width());
        view.Menus().MenuAt(2).At(1).action();
        driver.Settle();
        CHECK(view.Area().LineCount() == 1);
        CHECK(view.Area().Bounds().width > host.Compose().Width());
    }
}

TEST_CASE("notes: New always opens a window of its own", "[notes][ui]")
{
    Rig rig;
    int made = 0;
    bool full = false;
    rig.view->SetOpensWindow(
        [&](std::unique_ptr<UI::Document>& document)
        {
            if (full)
            {
                return false;
            }
            ++made;
            CHECK(document == nullptr);
            return true;
        });
    // A window holding a file leaves it alone.
    rig.view->Menus().MenuAt(0).At(0).action();
    CHECK(made == 1);
    CHECK(rig.view->GetModel().Name() == "a.txt");
    CHECK(rig.view->GetModel().Text() == "old");

    // Past the window limit New replaces the text, asking first when it changed.
    full = true;
    rig.Type("x");
    rig.view->Menus().MenuAt(0).At(0).action();
    CHECK(made == 1);
    REQUIRE(rig.window.DialogOpen());
    rig.Press(1);
    CHECK_FALSE(rig.view->GetModel().HasDocument());

    // Empty and untouched: New still opens a window.
    full = false;
    CHECK(rig.view->Pristine());
    rig.view->Menus().MenuAt(0).At(0).action();
    CHECK(made == 2);
}

TEST_CASE("notes: a file opened from a window that holds a text goes to a new window",
          "[notes][ui][drag]")
{
    Rig rig;
    std::unique_ptr<UI::Document> taken;
    rig.view->SetOpensWindow(
        [&](std::unique_ptr<UI::Document>& document)
        {
            taken = std::move(document);
            return true;
        });
    char path[] = "/tmp/feather-notes-new-XXXXXX";
    const int descriptor = mkstemp(path);
    REQUIRE(descriptor >= 0);
    unlink(path);
    REQUIRE(write(descriptor, "given", 5) == 5);
    REQUIRE(lseek(descriptor, 0, SEEK_SET) == 0);
    UI::DropData data;
    data.kind = FeatherOS::Desktop::Wire::ClipboardKind::Files;
    data.granted = std::make_shared<const UI::DroppedFile>(descriptor, "changes.txt");
    CHECK(rig.view->OpenDropped(data));
    REQUIRE(taken != nullptr);
    CHECK(taken->Name().Bytes() == "changes.txt");
    CHECK(rig.view->GetModel().Text() == "old");
    CHECK_FALSE(rig.window.DialogOpen());
}

TEST_CASE("notes: an empty untitled window takes the file itself", "[notes][ui]")
{
    Rig rig(false);
    rig.files.AddFile("/home/b.txt", "other");
    bool asked = false;
    rig.view->SetOpensWindow(
        [&](std::unique_ptr<UI::Document>&)
        {
            asked = true;
            return true;
        });
    CHECK(rig.view->Pristine());
    rig.view->Adopt(UI::DocumentFactory::FromPath(rig.files, "/home/b.txt", false));
    CHECK_FALSE(asked);
    CHECK(rig.view->GetModel().Text() == "other");
    CHECK_FALSE(rig.view->Pristine());
}

TEST_CASE("notes: a document named .md is highlighted and a .txt is not", "[notes][ui]")
{
    Rig rig;
    rig.files.AddFile("/home/t.txt", "# Title\n**b**");
    rig.files.AddFile("/home/t.md", "# Title\n**b**");
    rig.view->Start(UI::DocumentFactory::FromPath(rig.files, "/home/t.txt", false));
    rig.driver.Settle();
    const std::vector<uint32_t> plain = rig.driver.Pixels();
    rig.view->Start(UI::DocumentFactory::FromPath(rig.files, "/home/t.md", false));
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() != plain);
    rig.view->Start(UI::DocumentFactory::FromPath(rig.files, "/home/t.txt", false));
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() == plain);
}
