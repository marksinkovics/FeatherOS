#include <catch2/catch_test_macros.hpp>

#include "fake_files.h"
#include "render_support.h"
#include "user/ui/art.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/directory_lister.h"
#include "user/ui/file_dialog.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using UI::TestFiles::FakeFiles;
using UITest::Driver;

namespace
{

void Press(UI::Widget* button)
{
    REQUIRE(button != nullptr);
    button->Perform(0, UI::Action::Press, 0, {});
}

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPeriod = 52;
constexpr uint8_t Super = 16;
constexpr uint8_t Shift = 1;

class Rig
{
public:
    explicit Rig(UI::Size size = {640, 480}) : host(size), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        driver.Settle();
        driver.KeyFocus(true);
        UI::ForgetFileDialogPlace();
        files.AddDir("/home/docs");
        files.AddFile("/home/b.txt", "bee");
        files.AddFile("/home/a.txt", "a");
        files.AddFile("/home/.hidden", "h");
        files.AddFile("/home/pic.png", "p");
        files.AddFile("/home/docs/inner.txt", "in");
    }

    UI::FileDialogOptions Options(const std::string& folder = "/home")
    {
        UI::FileDialogOptions options;
        options.title = "Pick";
        options.folder = folder;
        options.home = "/home";
        options.files = &files;
        return options;
    }

    void Open(const UI::FileDialogOptions& options)
    {
        window.ShowOpenDialog(options, Taker());
        Listed();
    }

    void Save(const UI::FileDialogOptions& options)
    {
        window.ShowSaveDialog(options, Taker());
        Listed();
    }

    void Listed()
    {
        driver.Run(60, 1);
    }

    std::function<void(std::unique_ptr<UI::Document>)> Taker()
    {
        return [this](std::unique_ptr<UI::Document> chosen)
        {
            ++calls;
            document = std::move(chosen);
        };
    }

    UI::Widget& Dialog()
    {
        REQUIRE(window.OpenDialog() != nullptr);
        return *window.OpenDialog();
    }

    UI::ListView& List()
    {
        auto* list = static_cast<UI::ListView*>(Dialog().Find(UI::Role::List, "Files"));
        REQUIRE(list != nullptr);
        return *list;
    }

    UI::TextField& Field(const char* name)
    {
        auto* field = static_cast<UI::TextField*>(Dialog().Find(UI::Role::TextField, name));
        REQUIRE(field != nullptr);
        return *field;
    }

    std::vector<std::string> Rows()
    {
        std::vector<std::string> rows;
        for (size_t index = 0; index < List().ItemCount(); ++index)
        {
            rows.push_back(List().ItemText(index));
        }
        return rows;
    }

    void Choose(size_t row)
    {
        List().SetSelected(row);
        window.SetFocus(&List());
        driver.Tap(KeyEnter);
        Listed();
    }

    // Declared first: a dialog's lister closes its folder when the window goes.
    FakeFiles files;
    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    std::unique_ptr<UI::Document> document;
    int calls = 0;
};

} // namespace

TEST_CASE("the open dialog lists folders first, then files by bytes, with sizes",
          "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    REQUIRE(rig.Rows() ==
            std::vector<std::string>{"docs", "a.txt  (1 B)", "b.txt  (3 B)", "pic.png  (1 B)"});
    CHECK(rig.Field("Path").Text() == "/home");
    CHECK(rig.window.Focus() == &rig.List());
}

TEST_CASE("a file chosen by Enter is returned as a document that is not new", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    rig.Choose(2);
    REQUIRE(rig.document != nullptr);
    CHECK(rig.document->Name().Bytes() == "b.txt");
    CHECK_FALSE(rig.document->IsNew());
    std::string bytes;
    CHECK(rig.document->Read(&bytes) == UI::Document::Error::None);
    CHECK(bytes == "bee");
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(UI::FileDialogLastPlace() == "/home");
    CHECK(rig.files.OpenHandles() == 0);
}

TEST_CASE("Enter on a folder goes in, Backspace goes up, and the path bar goes anywhere",
          "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    rig.Choose(0);
    CHECK(rig.Rows() == std::vector<std::string>{"inner.txt  (2 B)"});
    CHECK(rig.Field("Path").Text() == "/home/docs");
    CHECK(rig.calls == 0);
    rig.window.SetFocus(&rig.List());
    rig.driver.Tap(KeyBackspace);
    rig.Listed();
    CHECK(rig.Field("Path").Text() == "/home");
    rig.window.SetFocus(&rig.Field("Path"));
    rig.Field("Path").SetText("/home/docs/..");
    rig.driver.Tap(KeyEnter);
    rig.Listed();
    CHECK(rig.Field("Path").Text() == "/home");
    rig.Field("Path").SetText("/nowhere");
    rig.driver.Tap(KeyEnter);
    rig.Listed();
    CHECK(rig.Field("Path").Text() == "/nowhere");
    CHECK(rig.Rows().size() == 4);
    CHECK(rig.window.DialogOpen());
}

TEST_CASE("the Open button on a folder goes in and on nothing stays open", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    UI::Widget* open = rig.Dialog().Find(UI::Role::Button, "Open");
    REQUIRE(open != nullptr);
    Press(open);
    CHECK(rig.window.DialogOpen());
    rig.List().SetSelected(0);
    Press(open);
    rig.Listed();
    CHECK(rig.window.DialogOpen());
    CHECK(rig.Field("Path").Text() == "/home/docs");
    CHECK(rig.calls == 0);
}

TEST_CASE("Escape and Cancel give a null document once", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    rig.window.SetFocus(&rig.List());
    rig.driver.Tap(KeyEscape);
    CHECK(rig.calls == 1);
    CHECK(rig.document == nullptr);
    CHECK_FALSE(rig.window.DialogOpen());

    rig.Open(rig.Options());
    Press(rig.Dialog().Find(UI::Role::Button, "Cancel"));
    CHECK(rig.calls == 2);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog() == nullptr);
}

TEST_CASE("Super+Shift+period shows the hidden names and hides them again", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    rig.window.SetFocus(&rig.List());
    rig.driver.Tap(KeyPeriod, Super | Shift);
    CHECK(rig.Rows().front() == "docs");
    CHECK(rig.Rows().size() == 5);
    CHECK(rig.Rows()[1] == ".hidden  (1 B)");
    rig.driver.Tap(KeyPeriod, Super | Shift);
    CHECK(rig.Rows().size() == 4);
}

TEST_CASE("the extension filter hides other files and keeps folders", "[document-dialog]")
{
    Rig rig;
    UI::FileDialogOptions options = rig.Options();
    options.extensions = {".TXT"};
    rig.Open(options);
    CHECK(rig.Rows() == std::vector<std::string>{"docs", "a.txt  (1 B)", "b.txt  (3 B)"});
}

TEST_CASE("a listing is read in steps and stops at 10 000 names", "[document-dialog]")
{
    Rig rig;
    rig.files.AddDir("/big");
    for (size_t index = 0; index < UI::DirectoryListLimit + 100; ++index)
    {
        rig.files.AddFile("/big/f" + std::to_string(100000 + index), "");
    }
    rig.window.ShowOpenDialog(rig.Options("/big"), rig.Taker());
    rig.driver.Advance(2);
    CHECK(rig.List().ItemCount() == 0);
    rig.Listed();
    CHECK(rig.List().ItemCount() == UI::DirectoryListLimit);
}

TEST_CASE("names from the file system are drawn without control characters and cut",
          "[document-dialog]")
{
    CHECK(UI::DisplayFileName("a\nb\x1b"
                              "c\x7f"
                              "d") == "a\xEF\xBF\xBD"
                                      "b\xEF\xBF\xBD"
                                      "c\xEF\xBF\xBD"
                                      "d");
    CHECK(UI::DisplayFileName("x\xE2\x80\xAE"
                              "y") == "x\xEF\xBF\xBD"
                                      "y");
    CHECK(UI::DisplayFileName("bad\xFF"
                              "name") == "bad\xEF\xBF\xBD"
                                         "name");
    CHECK(UI::DisplayFileName("\xC3\xA9t\xC3\xA9") == "\xC3\xA9t\xC3\xA9");
    const std::string cut = UI::DisplayFileName(std::string(255, 'n'));
    CHECK(cut == std::string(UI::FileDialogNameBytes, 'n') + "\xE2\x80\xA6");
    CHECK(UI::DisplayFileName(std::string(4, 'n'), 4) == "nnnn");
    CHECK(UI::DisplayFileName("\xC3\xA9\xC3\xA9", 3) == "\xC3\xA9\xE2\x80\xA6");

    Rig rig;
    const std::string odd = "line\nbreak\xFF.txt";
    rig.files.AddFile("/home/" + odd, "odd");
    rig.files.AddFile("/home/" + std::string(255, 'z'), "long");
    rig.Open(rig.Options());
    for (const std::string& row : rig.Rows())
    {
        INFO(row);
        CHECK(row.find('\n') == std::string::npos);
        CHECK(row.size() <= UI::FileDialogNameBytes + 3 + 16);
    }
    size_t row = 0;
    for (; row < rig.List().ItemCount(); ++row)
    {
        if (rig.List().ItemText(row).rfind("line", 0) == 0)
        {
            break;
        }
    }
    REQUIRE(row < rig.List().ItemCount());
    rig.Choose(row);
    REQUIRE(rig.document != nullptr);
    std::string bytes;
    CHECK(rig.document->Read(&bytes) == UI::Document::Error::None);
    CHECK(bytes == "odd");
}

TEST_CASE("a typed name makes a new document and the place is remembered", "[document-dialog]")
{
    Rig rig;
    UI::FileDialogOptions options = rig.Options();
    options.name = "fresh.txt";
    rig.Save(options);
    CHECK(rig.Field("Name").Text() == "fresh.txt");
    CHECK(rig.window.Focus() == &rig.Field("Name"));
    rig.driver.Tap(KeyEnter);
    REQUIRE(rig.document != nullptr);
    CHECK(rig.document->IsNew());
    CHECK(rig.document->Name().Bytes() == "fresh.txt");
    CHECK(rig.document->Save("hello") == UI::Document::Error::None);
    CHECK(rig.files.Data("/home/fresh.txt") == "hello");
    CHECK(UI::FileDialogLastPlace() == "/home");

    Rig next;
    next.files.AddDir("/other");
    UI::FileDialogOptions again = next.Options();
    again.folder.clear();
    UI::ForgetFileDialogPlace();
    next.Save(again);
    CHECK(next.Field("Path").Text() == "/home");
}

TEST_CASE("a name with a slash, an empty name or a folder's name keeps the save open",
          "[document-dialog]")
{
    Rig rig;
    rig.Save(rig.Options());
    for (const char* bad : {"", "a/b", "..", "docs"})
    {
        INFO(bad);
        rig.Field("Name").SetText(bad);
        rig.window.SetFocus(&rig.Field("Name"));
        rig.driver.Tap(KeyEnter);
        CHECK(rig.window.DialogOpen());
        CHECK(rig.calls == 0);
    }
    rig.Field("Name").SetText(std::string(201, 'n'));
    rig.driver.Tap(KeyEnter);
    CHECK(rig.window.DialogOpen());
    rig.Field("Name").SetText(std::string(200, 'n'));
    rig.driver.Tap(KeyEnter);
    CHECK(rig.document != nullptr);
}

TEST_CASE("saving over a file asks; Replace gives the old file, Cancel opens the save again",
          "[document-dialog]")
{
    Rig rig;
    UI::FileDialogOptions options = rig.Options();
    options.name = "a.txt";
    rig.Save(options);
    rig.driver.Tap(KeyEnter);
    rig.driver.Advance(10);
    CHECK(rig.calls == 0);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.Dialog().Label().rfind("Replace a.txt", 0) == 0);

    Press(rig.Dialog().Find(UI::Role::Button, "Cancel"));
    rig.driver.Advance(10);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.Dialog().Label() == "Pick");
    CHECK(rig.Field("Name").Text() == "a.txt");
    CHECK(rig.calls == 0);

    rig.Listed();
    rig.driver.Tap(KeyEnter);
    rig.driver.Advance(10);
    Press(rig.Dialog().Find(UI::Role::Button, "Replace"));
    REQUIRE(rig.document != nullptr);
    CHECK_FALSE(rig.document->IsNew());
    CHECK(rig.document->Save("new") == UI::Document::Error::None);
    CHECK(rig.files.Data("/home/a.txt") == "new");
}

TEST_CASE("Escape on the question gives a null document", "[document-dialog]")
{
    Rig rig;
    UI::FileDialogOptions options = rig.Options();
    options.name = "b.txt";
    rig.Save(options);
    rig.driver.Tap(KeyEnter);
    rig.driver.Advance(10);
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    CHECK(rig.calls == 1);
    CHECK(rig.document == nullptr);
    CHECK(rig.files.Data("/home/b.txt") == "bee");
}

TEST_CASE("a save to a full disk reports it and keeps the old file", "[document-dialog]")
{
    Rig rig;
    UI::FileDialogOptions options = rig.Options();
    options.name = "a.txt";
    rig.Save(options);
    rig.driver.Tap(KeyEnter);
    rig.driver.Advance(10);
    Press(rig.Dialog().Find(UI::Role::Button, "Replace"));
    REQUIRE(rig.document != nullptr);
    rig.files.capacity = 1;
    CHECK(rig.document->Save("a long text that does not fit") == UI::Document::Error::NoSpace);
    CHECK(rig.files.Data("/home/a.txt") == "a");
    CHECK(rig.files.Temporaries("/home").empty());
}

TEST_CASE("an unreadable folder says so and the dialog stays usable", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options("/nowhere"));
    CHECK(rig.Field("Path").Text() == "/");
    CHECK(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    CHECK(rig.calls == 1);
}

TEST_CASE("a file dialog waits behind another dialog and opens after it", "[document-dialog]")
{
    Rig rig;
    rig.window.ShowDialog("First", "body", {{"OK", UI::ButtonKind::Primary, {}}});
    rig.window.ShowOpenDialog(rig.Options(), rig.Taker());
    CHECK(rig.window.DialogsWaiting() == 1);
    CHECK(rig.window.OpenDialog()->Label() == "First");
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(60, 1);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->Label() == "Pick");
    CHECK(rig.Rows().size() == 4);
}

TEST_CASE("the box fits a small window and the places are a sidebar list", "[document-dialog]")
{
    Rig rig({300, 220});
    rig.Open(rig.Options());
    const UI::Rectangle box = rig.window.OpenDialog()->Box();
    CHECK(box.x >= 0);
    CHECK(box.y >= 0);
    CHECK(box.width <= 300 - 32);
    CHECK(box.height <= 220 - 32);
    auto* places = static_cast<UI::ListView*>(rig.Dialog().Find(UI::Role::List, "Places"));
    REQUIRE(places != nullptr);
    REQUIRE(places->ItemCount() >= 4);
    CHECK(places->ItemText(0) == "Home");
    CHECK(places->ItemText(1) == "Root");
    CHECK(places->ItemText(2) == "System");
    CHECK(places->ItemText(3) == "Temporary");
    CHECK(places->Selected() == 0);
    rig.window.SetFocus(places);
    rig.driver.Tap(108);
    rig.Listed();
    CHECK(rig.Field("Path").Text() == "/");
    CHECK(rig.Rows() == std::vector<std::string>{"home"});
}

TEST_CASE("Back and Forward walk the visited folders and Up goes to the parent",
          "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    auto* back = rig.Dialog().Find(UI::Role::Button, "Back");
    auto* forward = rig.Dialog().Find(UI::Role::Button, "Forward");
    REQUIRE(back != nullptr);
    REQUIRE(forward != nullptr);
    CHECK_FALSE(back->Enabled());
    rig.Choose(0);
    CHECK(rig.Field("Path").Text() == "/home/docs");
    CHECK(back->Enabled());
    Press(back);
    rig.Listed();
    CHECK(rig.Field("Path").Text() == "/home");
    CHECK(forward->Enabled());
    Press(forward);
    rig.Listed();
    CHECK(rig.Field("Path").Text() == "/home/docs");
    Press(rig.Dialog().Find(UI::Role::Button, "Up"));
    rig.Listed();
    CHECK(rig.Field("Path").Text() == "/home");
}

TEST_CASE("New Folder makes a folder, lists it and selects it", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    Press(rig.Dialog().Find(UI::Role::Button, "New Folder"));
    rig.Listed();
    CHECK(rig.Rows() ==
          std::vector<std::string>{"New Folder", "docs", "a.txt  (1 B)", "b.txt  (3 B)",
                                   "pic.png  (1 B)"});
    CHECK(rig.List().Selected() == 0);
    Press(rig.Dialog().Find(UI::Role::Button, "New Folder"));
    rig.Listed();
    CHECK(rig.Rows()[1] == "New Folder 2");
}

TEST_CASE("the filter narrows the listing and a new folder clears it", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    rig.window.SetFocus(&rig.Field("Filter"));
    rig.driver.Type("B.T");
    rig.Listed();
    CHECK(rig.Rows() == std::vector<std::string>{"b.txt  (3 B)"});
    for (int step = 0; step < 3; ++step)
    {
        rig.driver.Tap(KeyBackspace);
    }
    rig.Listed();
    CHECK(rig.Rows().size() == 4);
}

TEST_CASE("Tab leaves the list for the buttons and stays in the dialog", "[document-dialog]")
{
    Rig rig;
    rig.Open(rig.Options());
    rig.window.SetFocus(&rig.List());
    for (int step = 0; step < 12; ++step)
    {
        rig.driver.Tap(KeyTab);
        REQUIRE(rig.window.Focus() != nullptr);
        const UI::Widget* up = rig.window.Focus();
        while (up != nullptr && up != &rig.Dialog())
        {
            up = up->Parent();
        }
        CHECK(up == &rig.Dialog());
    }
}

TEST_CASE("the folder dialog lists folders only and Choose gives the shown folder",
          "[document-dialog]")
{
    Rig rig;
    std::vector<std::string> answers;
    rig.window.ShowFolderDialog(rig.Options(),
                                [&](const std::string& path) { answers.push_back(path); });
    rig.Listed();
    CHECK(rig.Rows() == std::vector<std::string>{"docs"});
    rig.Choose(0);
    CHECK(rig.Field("Path").Text() == "/home/docs");
    CHECK(answers.empty());
    Press(rig.Dialog().Find(UI::Role::Button, "Choose"));
    REQUIRE(answers.size() == 1);
    CHECK(answers[0] == "/home/docs");
    CHECK_FALSE(rig.window.DialogOpen());
}

TEST_CASE("the folder dialog gives the folder selected in the list", "[document-dialog]")
{
    Rig rig;
    std::vector<std::string> answers;
    rig.window.ShowFolderDialog(rig.Options(),
                                [&](const std::string& path) { answers.push_back(path); });
    rig.Listed();
    rig.window.SetFocus(&rig.List());
    rig.driver.Tap(KeyDown);
    CHECK(rig.Field("Path").Text() == "/home/docs");
    Press(rig.Dialog().Find(UI::Role::Button, "Choose"));
    REQUIRE(answers.size() == 1);
    CHECK(answers[0] == "/home/docs");
}

TEST_CASE("the folder dialog answers empty on Cancel", "[document-dialog]")
{
    Rig rig;
    std::vector<std::string> answers;
    rig.window.ShowFolderDialog(rig.Options(),
                                [&](const std::string& path) { answers.push_back(path); });
    rig.Listed();
    Press(rig.Dialog().Find(UI::Role::Button, "Cancel"));
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].empty());
}
