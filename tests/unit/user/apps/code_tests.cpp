#include <catch2/catch_test_macros.hpp>

#include "user/apps/code/model.h"
#include "user/apps/code/view.h"
#include "user/apps/code/windows.h"
#include "user/editor/checker.h"
#include "user/ui/art.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using namespace FeatherOS::CodeApp;
namespace Editor = FeatherOS::Editor;

namespace
{

constexpr uint16_t KeyZ = 44;
constexpr uint8_t Command = UI::Mask(UI::Modifier::Super);

std::string Folder()
{
    char pattern[] = "/tmp/featheros-code-XXXXXX";
    REQUIRE(mkdtemp(pattern) != nullptr);
    return pattern;
}

void Write(const std::string& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary) << text;
}

std::string Read(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
}

class Rig
{
public:
    Rig() : host(UI::Size{960, 640}), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        view = std::make_unique<View>(
            window, [this] { ++finished; }, [this](const std::string& text) { title = text; });
    }

    void Start(const std::vector<std::string>& paths, const std::string& session = "")
    {
        view->Start(paths, session);
        driver.Settle();
        driver.KeyFocus(true);
    }

    UI::OffscreenHost host;
    UI::Window window;
    UITest::Driver driver;
    std::unique_ptr<View> view;
    std::string title;
    int finished = 0;
};

} // namespace

TEST_CASE("code: the session text round trips", "[code]")
{
    Session session;
    session.active = 1;
    session.folder = "/home/a";
    session.tabs = {{"/home/a/x.c", 12, 40}, {"/home/a/y h.c", 0, 0}};
    const Session back = ParseSession(SerializeSession(session));
    CHECK(back.active == 1);
    CHECK(back.folder == "/home/a");
    REQUIRE(back.tabs.size() == 2);
    CHECK(back.tabs[1].path == "/home/a/y h.c");
    CHECK(back.tabs[0].caret == 12);
    CHECK(back.tabs[0].scroll_y == 40);
    CHECK(ParseSession("garbage").tabs.empty());
    CHECK(back.panel_open);
    session.panel_open = false;
    CHECK_FALSE(ParseSession(SerializeSession(session)).panel_open);
}

TEST_CASE("code: a file opens, edits, saves and reopens", "[code]")
{
    const std::string folder = Folder();
    const std::string path = folder + "/a.c";
    Write(path, "int a;\n");
    Rig rig;
    rig.Start({path});
    REQUIRE(rig.view->TabCount() == 1);
    CHECK(rig.title == "a.c - Code");
    rig.driver.Type("x");
    CHECK(rig.title.find("\xE2\x80\xA2") != std::string::npos);
    rig.view->SaveActive();
    CHECK(Read(path) == "xint a;\n");
    CHECK(rig.title == "a.c - Code");
    rig.driver.Tap(KeyZ, Command);
    CHECK(rig.view->Code().GetDocument()->Text() == "int a;\n");
    unlink(path.c_str());
    rmdir(folder.c_str());
}

TEST_CASE("code: replace all is one undo step", "[code]")
{
    const std::string folder = Folder();
    const std::string path = folder + "/b.c";
    Write(path, "foo bar foo\nfoo\n");
    Rig rig;
    rig.Start({path});
    rig.view->ShowFind();
    rig.view->ReplaceAllWith("foo", "baz");
    CHECK(rig.view->Code().GetDocument()->Text() == "baz bar baz\nbaz\n");
    rig.driver.Settle();
    rig.view->Code().Undo();
    CHECK(rig.view->Code().GetDocument()->Text() == "foo bar foo\nfoo\n");
    unlink(path.c_str());
    rmdir(folder.c_str());
}

TEST_CASE("code: a second file opens in a new tab and a text that is not UTF-8 is refused",
          "[code]")
{
    const std::string folder = Folder();
    Write(folder + "/a.c", "a\n");
    Write(folder + "/bad.bin", std::string("\xff\xfe\x00", 3));
    Rig rig;
    rig.Start({folder + "/a.c"});
    CHECK_FALSE(rig.view->OpenPath(folder + "/bad.bin"));
    CHECK(rig.view->TabCount() == 1);
    Write(folder + "/b.c", "b\n");
    CHECK(rig.view->OpenPath(folder + "/b.c"));
    CHECK(rig.view->TabCount() == 2);
    CHECK(rig.view->OpenPath(folder + "/a.c"));
    CHECK(rig.view->TabCount() == 2);
    CHECK(rig.view->ActiveTab() == 0);
    for (const char* name : {"a.c", "b.c", "bad.bin"})
    {
        unlink((folder + "/" + name).c_str());
    }
    rmdir(folder.c_str());
}

namespace
{

void Settled(Rig& rig, const std::function<bool()>& done)
{
    for (int step = 0; step < 1000 && !done(); ++step)
    {
        rig.view->PollBackground();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    rig.driver.Settle();
}

void Cleanup(const std::string& folder)
{
    REQUIRE(system(("rm -rf " + folder).c_str()) == 0);
}

} // namespace

TEST_CASE("code: the session keeps bookmarks and the check setting", "[code]")
{
    Session session;
    session.check_on_save = false;
    session.bookmarks = {{"/p/a b.c", 7}, {"/p/c.c", 0}};
    const Session back = ParseSession(SerializeSession(session));
    CHECK_FALSE(back.check_on_save);
    REQUIRE(back.bookmarks.size() == 2);
    CHECK(back.bookmarks[0].path == "/p/a b.c");
    CHECK(back.bookmarks[0].line == 7);
    CHECK(ParseSession(SerializeSession(Session{})).check_on_save);
}

TEST_CASE("code: bookmarks toggle, list, jump and persist across a restart", "[code]")
{
    const std::string folder = Folder();
    Write(folder + "/a.c", "one\ntwo\nthree\nfour\n");
    Write(folder + "/b.c", "alpha\nbeta\n");
    const std::string session = folder + "/session";
    {
        Rig rig;
        rig.Start({folder + "/a.c"}, session);
        rig.view->Code().SetSelection(8, 8);
        rig.view->ToggleBookmark();
        REQUIRE(rig.view->Marks().All().size() == 1);
        CHECK(rig.view->Marks().Has(folder + "/a.c", 2));
        CHECK(rig.view->Code().BookmarkLines() == std::vector<size_t>{2});
        rig.view->OpenPath(folder + "/b.c");
        rig.view->Code().SetSelection(6, 6);
        rig.view->ToggleBookmark();
        rig.view->ShowPane(Pane::Bookmarks);
        REQUIRE(rig.view->BookmarkList().ItemCount() == 2);
        CHECK(rig.view->BookmarkList().ItemText(0) == "a.c:3  three");
        CHECK(rig.view->BookmarkList().ItemText(1) == "b.c:2  beta");
        rig.view->OpenBookmark(0);
        CHECK(rig.view->Active()->path == folder + "/a.c");
        CHECK(rig.view->Code().CaretLine() == 2);
        rig.view->ToggleBookmark();
        CHECK(rig.view->Marks().All().size() == 1);
        rig.view->ToggleBookmark();
    }
    {
        Rig rig;
        rig.Start({folder + "/a.c"}, session);
        REQUIRE(rig.view->Marks().All().size() == 2);
        CHECK(rig.view->Code().BookmarkLines() == std::vector<size_t>{2});
    }
    Cleanup(folder);
}

TEST_CASE("code: the project search lists hits and a click jumps", "[code]")
{
    const std::string folder = Folder();
    REQUIRE(system(("mkdir " + folder + "/sub " + folder + "/build " + folder + "/.git").c_str()) ==
            0);
    Write(folder + "/a.c", "int a;\nint needle = 1;\n");
    Write(folder + "/sub/b.c", "// needle\n");
    Write(folder + "/build/c.c", "needle\n");
    Write(folder + "/.git/d", "needle\n");
    Write(folder + "/bin.dat", std::string("needle\0x", 8));
    Rig rig;
    rig.Start({folder + "/a.c"});
    rig.view->ShowPane(Pane::Search);
    rig.view->SearchProject("needle");
    CHECK(rig.view->SearchActive());
    Settled(rig, [&] { return !rig.view->SearchActive(); });
    REQUIRE(rig.view->SearchHits().size() == 2);
    REQUIRE(rig.view->SearchResults().ItemCount() == 2);
    CHECK(rig.view->SearchResults().ItemText(0) == "a.c:2  int needle = 1;");
    CHECK(rig.view->SearchResults().ItemText(1) == "sub/b.c:1  // needle");
    rig.view->OpenHit(1);
    CHECK(rig.view->Active()->path == folder + "/sub/b.c");
    CHECK(rig.view->Code().Selected() == "needle");
    rig.view->SearchProject("zzz");
    Settled(rig, [&] { return !rig.view->SearchActive(); });
    CHECK(rig.view->SearchResults().ItemCount() == 0);
    Cleanup(folder);
}

TEST_CASE("code: the git panel lists changes from the status command", "[code]")
{
    const std::string folder = Folder();
    Write(folder + "/a.c", "a\n");
    Rig rig;
    rig.Start({folder + "/a.c"});
    rig.view->SetGitCommand({"sh", "-c", "printf ' M a.c\\n?? new.txt\\n D gone.c\\n'"});
    rig.view->ShowPane(Pane::Git);
    CHECK(rig.view->GitBusy());
    Settled(rig, [&] { return !rig.view->GitBusy(); });
    REQUIRE(rig.view->GitList().ItemCount() == 3);
    CHECK(rig.view->GitList().ItemText(0) == "M  a.c");
    CHECK(rig.view->GitList().ItemText(1) == "?  new.txt");
    CHECK(rig.view->GitList().ItemText(2) == "D  gone.c");
    rig.view->SetGitCommand({"sh", "-c", "exit 128"});
    rig.view->RefreshGit();
    Settled(rig, [&] { return !rig.view->GitBusy(); });
    CHECK(rig.view->GitList().ItemCount() == 0);
    Cleanup(folder);
}

TEST_CASE("code: saving runs the check, marks the file and lists the problem", "[code]")
{
    const std::string folder = Folder();
    const std::string path = folder + "/a.c";
    Write(path, "int a;\n");
    Rig rig;
    rig.Start({path});
    int runs = 0;
    rig.view->SetCheckPlanner(
        [&](const Tab& tab)
        {
            ++runs;
            Editor::CheckPlan plan;
            plan.directory = "/";
            plan.argv = {"sh", "-c",
                         "echo '" + tab.path +
                             ":1:5: error: expected something'; "
                             "echo '" +
                             tab.path + ":2:1: warning: careful'; exit 1"};
            return plan;
        });
    rig.driver.Type("x");
    rig.view->SaveActive();
    CHECK(rig.view->CheckActive());
    Settled(rig, [&] { return !rig.view->CheckActive(); });
    CHECK(runs == 1);
    REQUIRE(rig.view->CheckDiagnostics().size() == 2);
    CHECK(rig.view->Code().Diagnostics().size() == 2);
    CHECK(rig.view->MarkedErrors() == 1);
    REQUIRE(rig.view->Problems().ItemCount() == 2);
    CHECK(rig.view->Problems().ItemText(0) == "a.c:1:5  error: expected something");

    rig.view->SetCheckOnSave(false);
    rig.driver.Type("y");
    rig.view->SaveActive();
    CHECK_FALSE(rig.view->CheckActive());
    CHECK(runs == 1);

    rig.view->SetCheckOnSave(true);
    rig.driver.Type("z");
    rig.view->SaveActive();
    CHECK(rig.view->CheckActive());
    rig.driver.Type("w");
    rig.view->SaveActive();
    Settled(rig, [&] { return !rig.view->CheckActive(); });
    CHECK(runs == 3);
    Cleanup(folder);
}

TEST_CASE("code: a file opened outside the folder moves the folder to its project", "[code]")
{
    const std::string root = Folder();
    const std::string project = root + "/proj";
    const std::string other = root + "/other";
    mkdir(project.c_str(), 0755);
    mkdir((project + "/src").c_str(), 0755);
    mkdir(other.c_str(), 0755);
    Write(project + "/Makefile", "all:\n");
    Write(project + "/src/a.c", "int a;\n");
    Write(project + "/b.c", "int b;\n");
    Write(other + "/c.txt", "c\n");
    Rig rig;
    rig.Start({});
    rig.view->SetFolder(root + "/elsewhere");
    rig.view->Adopt(UI::DocumentFactory::FromPath(project + "/src/a.c", false));
    CHECK(rig.view->FolderPath() == project);

    rig.view->Adopt(UI::DocumentFactory::FromPath(project + "/b.c", false));
    CHECK(rig.view->FolderPath() == project);

    rig.view->Adopt(UI::DocumentFactory::FromPath(other + "/c.txt", false));
    CHECK(rig.view->FolderPath() == other);

    rig.view->SetFolder(project);
    rig.view->Adopt(UI::DocumentFactory::FromPath(project + "/src/a.c", false));
    CHECK(rig.view->FolderPath() == project);
    system(("rm -rf '" + root + "'").c_str());
}

TEST_CASE("code: a file given on the command line sets the folder to its project", "[code]")
{
    const std::string root = Folder();
    mkdir((root + "/src").c_str(), 0755);
    Write(root + "/CMakeLists.txt", "");
    Write(root + "/src/a.c", "int a;\n");
    Rig rig;
    rig.Start({root + "/src/a.c"});
    CHECK(rig.view->FolderPath() == root);
    system(("rm -rf '" + root + "'").c_str());
}

TEST_CASE("code: the welcome card's Open Folder and Open File buttons show their dialogs", "[code]")
{
    Rig rig;
    rig.Start({});
    for (const char* name : {"Open Folder...", "Open File..."})
    {
        UI::Widget* button = rig.window.GetRoot().Content()->Find(UI::Role::Button, name);
        REQUIRE(button != nullptr);
        UI::Point at = {button->Bounds().width / 2, button->Bounds().height / 2};
        for (const UI::Widget* up = button; up != nullptr; up = up->Parent())
        {
            at.x += up->Bounds().x;
            at.y += up->Bounds().y;
        }
        rig.driver.Click(at.x, at.y);
        rig.driver.Settle();
        CHECK(rig.window.DialogOpen());
        UI::Widget* cancel = rig.window.OpenDialog()->Find(UI::Role::Button, "Cancel");
        REQUIRE(cancel != nullptr);
        cancel->Perform(0, UI::Action::Press, 0, {});
        rig.driver.Settle();
        CHECK_FALSE(rig.window.DialogOpen());
    }
}

TEST_CASE("code: choosing a folder from the welcome card hides the card", "[code]")
{
    Rig rig;
    rig.Start({});
    UI::Widget* button = rig.window.GetRoot().Content()->Find(UI::Role::Button, "Open Folder...");
    REQUIRE(button != nullptr);
    UI::Point at = {button->Bounds().width / 2, button->Bounds().height / 2};
    for (const UI::Widget* up = button; up != nullptr; up = up->Parent())
    {
        at.x += up->Bounds().x;
        at.y += up->Bounds().y;
    }
    rig.driver.Click(at.x, at.y);
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    UI::Widget* choose = rig.window.OpenDialog()->Find(UI::Role::Button, "Choose");
    REQUIRE(choose != nullptr);
    choose->Perform(0, UI::Action::Press, 0, {});
    rig.driver.Settle();
    CHECK_FALSE(rig.window.DialogOpen());
    const UI::Widget* welcome = rig.window.GetRoot().Content()->Find(UI::Role::Group, "Welcome");
    REQUIRE(welcome != nullptr);
    CHECK_FALSE(welcome->Visible());
}

TEST_CASE("code: a gutter click toggles a breakpoint that persists and feeds the debug script",
          "[code]")
{
    const std::string folder = Folder();
    Write(folder + "/a.c", "one\ntwo\nthree\n");
    const std::string session = folder + "/session";
    {
        Rig rig;
        rig.Start({folder + "/a.c"}, session);
        UI::Point at = {4, 4};
        for (const UI::Widget* up = &rig.view->Code(); up != nullptr; up = up->Parent())
        {
            at.x += up->Bounds().x;
            at.y += up->Bounds().y;
        }
        rig.driver.Click(at.x, at.y);
        rig.driver.Settle();
        CHECK(rig.view->Breakpoints().Has(folder + "/a.c", 0));
        CHECK(rig.view->Code().BreakpointLines() == std::vector<size_t>{0});
        REQUIRE(rig.view->Debugger().Session().Breakpoints().size() == 1);
        CHECK(rig.view->Debugger().Session().Breakpoints()[0].file == folder + "/a.c");
        CHECK(rig.view->Debugger().Session().Breakpoints()[0].line == 0);
        CHECK(rig.view->Code().CaretLine() == 0);
        rig.view->Code().SetSelection(8, 8);
        rig.view->ToggleBreakpoint(2);
        CHECK(DebugScript(rig.view->Breakpoints().All()) ==
              "break main\nbreak " + folder + "/a.c:1\nbreak " + folder + "/a.c:3\nrun\n");
        rig.view->ToggleBreakpoint(0);
        CHECK(rig.view->Breakpoints().All().size() == 1);
    }
    {
        Rig rig;
        rig.Start({folder + "/a.c"}, session);
        CHECK(rig.view->Code().BreakpointLines() == std::vector<size_t>{2});
    }
    Cleanup(folder);
}

TEST_CASE("code: the Debug / Release choice is per project and shown", "[code]")
{
    const std::string first = Folder();
    const std::string second = Folder();
    Write(first + "/CMakeLists.txt", "project(x)\n");
    Write(first + "/a.c", "one\n");
    Write(second + "/CMakeLists.txt", "project(y)\n");
    Rig rig;
    rig.Start({first + "/a.c"});
    CHECK(rig.view->Config() == Editor::BuildConfig::Debug);
    CHECK(rig.view->ConfigBox().Selected() == 0);
    CHECK(rig.view->ConfigLabel().Text() == "Debug");
    rig.view->SetConfig(Editor::BuildConfig::Release);
    CHECK(rig.view->ConfigBox().Selected() == 1);
    CHECK(rig.view->ConfigLabel().Text() == "Release");
    CHECK(rig.view->Builds().Plan().build_name == "build-release");
    CHECK(Read(first + "/.code/config") == "Release\n");
    rig.view->OpenProject(second);
    CHECK(rig.view->Config() == Editor::BuildConfig::Debug);
    CHECK(rig.view->ConfigBox().Selected() == 0);
    rig.view->OpenProject(first);
    CHECK(rig.view->Config() == Editor::BuildConfig::Release);
    CHECK(rig.view->ConfigBox().Selected() == 1);
    Cleanup(first);
    Cleanup(second);
}

TEST_CASE("code: opening another folder closes the tabs and swaps the breakpoints", "[code]")
{
    const std::string first = Folder();
    const std::string second = Folder();
    Write(first + "/a.c", "one\ntwo\n");
    Write(second + "/b.c", "x\ny\n");
    mkdir((second + "/.code").c_str(), 0755);
    Write(second + "/.code/breakpoints", "1\tb.c\n");
    Rig rig;
    rig.Start({first + "/a.c"});
    rig.view->ToggleBreakpoint(0);
    REQUIRE(rig.view->Breakpoints().All().size() == 1);
    rig.view->OpenProject(second);
    rig.driver.Settle();
    CHECK(rig.view->FolderPath() == second);
    CHECK(rig.view->TabCount() == 1);
    CHECK(rig.view->Active()->path.empty());
    CHECK(rig.view->Breakpoints().All() == std::vector<Editor::Bookmark>{{second + "/b.c", 1}});
    CHECK(rig.view->Code().BreakpointLines().empty());
    rig.view->OpenProject(first);
    CHECK(rig.view->Breakpoints().All() == std::vector<Editor::Bookmark>{{first + "/a.c", 0}});
    Cleanup(first);
    Cleanup(second);
}

TEST_CASE("code: reopen last project is a setting and an argument wins", "[code]")
{
    const std::string folder = Folder();
    const std::string other = Folder();
    Write(folder + "/a.c", "one\n");
    Write(other + "/o.c", "o\n");
    const std::string session = folder + "/session";
    {
        Rig rig;
        rig.Start({folder + "/a.c"}, session);
        rig.view->StoreSession();
    }
    {
        Rig rig;
        rig.Start({}, session);
        CHECK(rig.view->FolderPath() == folder);
        CHECK(rig.view->Active()->path == folder + "/a.c");
    }
    Session off = ParseSession(Read(session));
    off.reopen = false;
    Write(session, SerializeSession(off));
    {
        Rig rig;
        rig.Start({}, session);
        CHECK(rig.view->FolderPath() != folder);
        CHECK(rig.view->Active()->path.empty());
    }
    CHECK_FALSE(ParseSession(SerializeSession(off)).reopen);
    CHECK(ParseSession(SerializeSession(Session{})).reopen);
    Cleanup(folder);
    Cleanup(other);
}

TEST_CASE("code: the breakpoint file keeps relative paths and drops bad rows", "[code]")
{
    const std::vector<FeatherOS::Editor::Bookmark> marks = {{"/p/a.c", 3}, {"/q/b.c", 0}};
    const std::string text = SerializeBreakpoints(marks, "/p");
    CHECK(text == "3\ta.c\n0\t/q/b.c\n");
    CHECK(ParseBreakpoints(text + "x\ty\n\n5\n", "/p") == marks);
}

TEST_CASE("code: the watch file keeps one expression per line and drops duplicates", "[code]")
{
    const std::vector<std::string> watches = {"x", "p->next", "a[1] + 2"};
    const std::string text = SerializeWatches(watches);
    CHECK(text == "x\np->next\na[1] + 2\n");
    CHECK(ParseWatches(text) == watches);
    CHECK(ParseWatches("  x \r\n\nx\n\t\ny\n") == std::vector<std::string>{"x", "y"});
    CHECK(ParseWatches(std::string(401, 'a') + "\nb\n") == std::vector<std::string>{"b"});
    std::string many;
    for (int index = 0; index < 100; ++index)
    {
        many += "w" + std::to_string(index) + "\n";
    }
    CHECK(ParseWatches(many).size() == 64);
}

TEST_CASE("code: opening another folder swaps the watches", "[code]")
{
    const std::string first = Folder();
    const std::string second = Folder();
    Write(first + "/a.c", "one\n");
    Write(second + "/b.c", "x\n");
    mkdir((first + "/.code").c_str(), 0755);
    Write(first + "/.code/watches", "name\ncount\n");
    Rig rig;
    rig.Start({first + "/a.c"});
    CHECK(rig.view->Debugger().Session().WatchExpressions() ==
          std::vector<std::string>{"name", "count"});
    rig.view->OpenProject(second);
    CHECK(rig.view->Debugger().Session().WatchExpressions().empty());
    CHECK(rig.view->Debugger().WatchTree().RowCount() == 0);
    CHECK_FALSE(rig.view->Debugger().CanRestart());
    CHECK_FALSE(rig.view->DebugStopButton().Enabled());
    rig.view->OpenProject(first);
    CHECK(rig.view->Debugger().Session().WatchExpressions() ==
          std::vector<std::string>{"name", "count"});
    Cleanup(first);
    Cleanup(second);
}

TEST_CASE("code: the toolbar's debug Stop and Restart are off without a run", "[code]")
{
    const std::string folder = Folder();
    Write(folder + "/a.c", "one\n");
    Rig rig;
    rig.Start({folder + "/a.c"});
    CHECK_FALSE(rig.view->DebugStopButton().Enabled());
    CHECK_FALSE(rig.view->DebugRestartButton().Enabled());
    Cleanup(folder);
}

TEST_CASE("code: the bottom panel height is clamped and saved", "[code]")
{
    CHECK(ClampPanelHeight(10, 600) == MinimumBottomHeight);
    CHECK(ClampPanelHeight(300, 600) == 300);
    CHECK(ClampPanelHeight(900, 600) == 600 - MinimumEditorHeight);
    CHECK(ClampPanelHeight(900, 100) == MinimumBottomHeight);
    Session session;
    CHECK(SerializeSession(session).find("height") == std::string::npos);
    session.panel_height = 321;
    CHECK(ParseSession(SerializeSession(session)).panel_height == 321);
}

TEST_CASE("code: dragging the divider resizes the bottom panel and the session keeps it", "[code]")
{
    const std::string folder = Folder();
    Write(folder + "/a.c", "one\n");
    const std::string session = folder + "/session";
    int32_t before = 0;
    {
        Rig rig;
        rig.Start({folder + "/a.c"}, session);
        before = rig.view->PanelHeight();
        auto where = [&rig]
        {
            UI::Point at = {20, 2};
            for (const UI::Widget* up = &rig.view->Divider(); up != nullptr; up = up->Parent())
            {
                at.x += up->Bounds().x;
                at.y += up->Bounds().y;
            }
            return at;
        };
        auto drag = [&rig, &where](int32_t to_offset)
        {
            const UI::Point at = where();
            rig.driver.Move(at.x, at.y);
            rig.driver.Press(at.x, at.y);
            rig.driver.Settle();
            rig.driver.Move(at.x, at.y + to_offset / 2);
            rig.driver.Settle();
            rig.driver.Move(at.x, at.y + to_offset);
            rig.driver.Settle();
            rig.driver.Release(at.x, at.y + to_offset);
            rig.driver.Settle();
        };
        drag(-60);
        CHECK(rig.view->PanelHeight() == before + 60);
        drag(600);
        CHECK(rig.view->PanelHeight() == MinimumBottomHeight);
        drag(-5000);
        CHECK(rig.view->PanelHeight() > before + 60);
        CHECK(rig.view->PanelHeight() <= 640 - MinimumEditorHeight);
        rig.view->StoreSession();
    }
    {
        Rig rig;
        rig.Start({}, session);
        CHECK(rig.view->PanelHeight() > before + 60);
    }
    Cleanup(folder);
}

TEST_CASE("code: several folders show as roots and the focused file picks the active one", "[code]")
{
    const std::string first = Folder();
    const std::string second = Folder();
    const std::string loose = Folder();
    Write(first + "/a.c", "one\n");
    Write(second + "/b.c", "two\n");
    Write(loose + "/l.c", "loose\n");
    Rig rig;
    rig.Start({first, second, first + "/a.c", loose + "/l.c"});
    const Editor::Workspace& workspace = rig.view->Workspace();
    REQUIRE(workspace.Roots().size() == 2);
    CHECK(rig.view->Tree().Multi());
    CHECK(rig.view->Tree().Rows()[0].path == first);
    CHECK(rig.view->Tree().IndexOf(second) != FileTree::None);
    CHECK(rig.view->Tree().IndexOf(std::string(FileTree::OthersPath)) != FileTree::None);
    CHECK(rig.view->FolderPath() == first);
    rig.view->OpenPath(second + "/b.c");
    CHECK(rig.view->FolderPath() == second);
    rig.view->OpenPath(loose + "/l.c");
    CHECK(rig.view->FolderPath() == second);
    CHECK(rig.view->Builds().Folder() == second);
    Cleanup(first);
    Cleanup(second);
    Cleanup(loose);
}

TEST_CASE("code: closing a folder drops its tabs, breakpoints and bookmarks", "[code]")
{
    const std::string first = Folder();
    const std::string second = Folder();
    Write(first + "/a.c", "one\ntwo\n");
    Write(second + "/b.c", "x\ny\n");
    Rig rig;
    rig.Start({first, second, first + "/a.c", second + "/b.c"});
    rig.view->OpenPath(second + "/b.c");
    rig.view->ToggleBreakpoint(1);
    rig.view->OpenPath(first + "/a.c");
    rig.view->ToggleBreakpoint(0);
    REQUIRE(rig.view->Breakpoints().All().size() == 2);
    CHECK(rig.view->Workspace().BreakpointsOf(first).size() == 1);
    CHECK(Read(first + "/.code/breakpoints") == "0\ta.c\n");
    CHECK(Read(second + "/.code/breakpoints") == "1\tb.c\n");
    rig.view->CloseFolder(first);
    rig.driver.Settle();
    CHECK(rig.view->Workspace().Roots() == std::vector<std::string>{second});
    CHECK_FALSE(rig.view->Tree().Multi());
    CHECK(rig.view->FolderPath() == second);
    CHECK(rig.view->TabCount() == 1);
    CHECK(rig.view->Active()->path == second + "/b.c");
    CHECK(rig.view->Breakpoints().All() == std::vector<Editor::Bookmark>{{second + "/b.c", 1}});
    Cleanup(first);
    Cleanup(second);
}

TEST_CASE("code: the workspace survives a restart and skips a missing folder", "[code]")
{
    const std::string first = Folder();
    const std::string second = Folder();
    const std::string third = Folder();
    const std::string session = Folder() + "/session";
    Write(first + "/a.c", "one\n");
    Write(second + "/b.c", "two\n");
    {
        Rig rig;
        rig.Start({first, second, third, second + "/b.c"}, session);
        REQUIRE(rig.view->Workspace().Roots().size() == 3);
        rig.view->StoreSession();
    }
    Cleanup(third);
    {
        Rig rig;
        rig.Start({}, session);
        CHECK(rig.view->Workspace().Roots() == std::vector<std::string>{first, second});
        CHECK(rig.view->FolderPath() == second);
        CHECK(rig.view->Active()->path == second + "/b.c");
    }
    Cleanup(first);
    Cleanup(second);
    Cleanup(third);
}

TEST_CASE("code: the workspace text round trips through the session", "[code]")
{
    Session session;
    session.workspace = "root\t/a\nroot\t/b\nselected\t/b\n";
    session.folder = "/b";
    const Session back = ParseSession(SerializeSession(session));
    CHECK(back.workspace == session.workspace);
    CHECK(ParseSession(SerializeSession(Session())).workspace.empty());
}

TEST_CASE("code: the window set keeps one window per project and survives a round trip", "[code]")
{
    WindowSet set;
    CHECK(set.Add("/p/a"));
    CHECK(set.Add("/p/b"));
    CHECK_FALSE(set.Add("/p/a"));
    CHECK_FALSE(set.Add(""));
    CHECK(set.Rename("/p/a", "/p/c"));
    CHECK_FALSE(set.Rename("/p/c", "/p/b"));
    CHECK_FALSE(set.Rename("/p/zzz", "/p/d"));
    CHECK(set.Projects() == std::vector<std::string>{"/p/c", "/p/b"});
    set.SetReopen(false);
    const WindowSet back = WindowSet::Parse(set.Serialize());
    CHECK(back.Projects() == set.Projects());
    CHECK_FALSE(back.Reopen());
}

TEST_CASE("code: the last window keeps its project for the next launch", "[code]")
{
    WindowSet set;
    set.Add("/p/a");
    set.Add("/p/b");
    CHECK(set.Remove("/p/a"));
    CHECK_FALSE(set.Remove("/p/b"));
    CHECK(set.Contains("/p/b"));
    CHECK_FALSE(set.Remove("/p/missing"));
}

TEST_CASE("code: a damaged window list is ignored", "[code]")
{
    CHECK(WindowSet::Parse("").Projects().empty());
    CHECK(WindowSet::Parse("nonsense\nopen\t/p/a\n").Projects().empty());
    const WindowSet partial = WindowSet::Parse("code-windows 1\nopen\trelative\nopen\t/p/a\nx\n");
    CHECK(partial.Projects() == std::vector<std::string>{"/p/a"});
    CHECK(partial.Reopen());
}

TEST_CASE("code: each project has its own state file", "[code]")
{
    const std::string one = ProjectSessionFile("/c/projects", "/work/app");
    const std::string two = ProjectSessionFile("/c/projects", "/other/app");
    CHECK(one != two);
    CHECK(one == ProjectSessionFile("/c/projects", "/work/app"));
    CHECK(one.rfind("/c/projects/app-", 0) == 0);
    CHECK(ProjectSessionFile("/c", "/a b/c d").find(' ') == std::string::npos);
}

TEST_CASE("code: the window title names the project", "[code]")
{
    Tab tab;
    tab.name = "main.c";
    CHECK(WindowTitle(&tab) == "main.c - Code");
    CHECK(WindowTitle(&tab, "proj") == "main.c - proj - Code");
    CHECK(WindowTitle(nullptr, "proj") == "proj - Code");
}

TEST_CASE("code: two windows keep their own project and state", "[code]")
{
    const std::string state = Folder();
    const std::string first = Folder();
    const std::string second = Folder();
    Write(first + "/a.c", "one\ntwo\n");
    Write(second + "/b.c", "three\n");
    std::vector<std::string> opened;
    {
        Rig one;
        one.view->SetSessionDir(state);
        one.view->SetWindowOpener(
            [&opened](const std::string& folder)
            {
                opened.push_back(folder);
                return true;
            });
        one.Start({first});
        Rig two;
        two.view->SetSessionDir(state);
        two.Start({second + "/b.c"});
        one.view->SetShowProject(true);
        CHECK(one.view->ProjectKey() == Editor::NormalizeRoot(first));
        CHECK(two.view->ProjectKey() == Editor::NormalizeRoot(second));
        CHECK(one.title.find(first.substr(first.rfind('/') + 1)) != std::string::npos);
        one.view->OpenPath(first + "/a.c");
        one.view->ToggleBreakpoint(0);
        two.view->ToggleBreakpoint(0);
        one.view->StoreSession();
        two.view->StoreSession();
        CHECK(one.view->Breakpoints().All().size() == 1);
        CHECK(Read(ProjectSessionFile(state, one.view->ProjectKey())).find("a.c") !=
              std::string::npos);
        CHECK(Read(ProjectSessionFile(state, two.view->ProjectKey())).find("b.c") !=
              std::string::npos);
        const UI::MenuModel& file = one.view->Menus().MenuAt(0);
        for (size_t row = 0; row < file.Count(); ++row)
        {
            if (file.At(row).text == "New Window")
            {
                file.At(row).action();
            }
        }
        REQUIRE(opened.size() == 1);
        CHECK(opened[0].empty());
    }
    Cleanup(state);
    Cleanup(first);
    Cleanup(second);
}

TEST_CASE("code: the build history is kept per root, newest first, and comes back", "[code]")
{
    const std::string state = Folder();
    const std::string first = Folder();
    const std::string second = Folder();
    Write(first + "/a.c", "x\n");
    Write(second + "/b.c", "x\n");
    Editor::BuildReport report;
    {
        Rig rig;
        rig.view->SetSessionDir(state);
        rig.Start({first + "/a.c"});
        CHECK(rig.view->HistoryRows().empty());
        report.config = "Debug";
        report.total_ms = 4200;
        rig.view->RecordBuild(report);
        report.config = "Release";
        report.ok = false;
        rig.view->RecordBuild(report);
        const std::vector<std::string> rows = rig.view->HistoryRows();
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].find("failed  Release") != std::string::npos);
        CHECK(rows[1].find("4.2 s  ok  Debug") != std::string::npos);
    }
    {
        Rig again;
        again.view->SetSessionDir(state);
        again.Start({first + "/a.c"});
        again.view->RecordBuild(report);
        CHECK(again.view->HistoryRows().size() == 3);
    }
    {
        Rig other;
        other.view->SetSessionDir(state);
        other.Start({second + "/b.c"});
        CHECK(other.view->HistoryRows().empty());
    }
    Cleanup(state);
    Cleanup(first);
    Cleanup(second);
}

TEST_CASE("code: the Window menu lists the windows, checks the current and raises by index", "[code]")
{
    Rig rig;
    rig.Start({});
    std::vector<size_t> raised;
    rig.view->SetWindowList({{"a", false}, {"b", true}}, [&raised](size_t i) { raised.push_back(i); });
    const UI::MenuBarModel& bar = rig.view->Menus();
    size_t menu = bar.MenuCount();
    for (size_t index = 0; index < bar.MenuCount(); ++index)
    {
        if (bar.Title(index) == "Window")
        {
            menu = index;
        }
    }
    REQUIRE(menu < bar.MenuCount());
    const UI::MenuModel& window = bar.MenuAt(menu);
    REQUIRE(window.Count() == 2);
    CHECK_FALSE(window.At(0).checked);
    CHECK(window.At(1).checked);
    window.At(0).action();
    CHECK(raised == std::vector<size_t>{0});
    rig.view->SetWindowList({{"c", true}}, [](size_t) {});
    CHECK(rig.view->Menus().MenuAt(menu).Count() == 1);
}

TEST_CASE("code: a project held by another window is not opened twice", "[code]")
{
    const std::string state = Folder();
    const std::string first = Folder();
    const std::string second = Folder();
    Write(second + "/b.c", "x\n");
    {
        Rig rig;
        rig.view->SetSessionDir(state);
        rig.view->SetProjectGate([&second](const std::string& path)
                                 { return path == Editor::NormalizeRoot(second); });
        std::string changed;
        rig.view->SetProjectChanged([&changed](const std::string& key) { changed = key; });
        rig.Start({first});
        rig.view->OpenProject(second);
        CHECK(rig.view->ProjectKey() == Editor::NormalizeRoot(first));
        CHECK(changed.empty());
        rig.view->AddFolder(second);
        CHECK(rig.view->Workspace().Roots().size() == 1);
    }
    Cleanup(state);
    Cleanup(first);
    Cleanup(second);
}
