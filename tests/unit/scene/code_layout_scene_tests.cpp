#include "scene/shell_fixture.h"

#include "user/apps/code/view.h"

#include <catch2/catch_test_macros.hpp>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <fstream>
#include <functional>
#include <memory>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
namespace Code = FeatherOS::CodeApp;
using FeatherOS::Testing::Scene;

std::string Project(bool with_makefile = false)
{
    char pattern[] = "/tmp/featheros-layout-XXXXXX";
    REQUIRE(mkdtemp(pattern) != nullptr);
    const std::string root = pattern;
    REQUIRE(system(("mkdir " + root + "/src " + root + "/.git").c_str()) == 0);
    std::ofstream(root + "/main.c") << "int main(void)\n{\n    return 0;\n}\n";
    std::ofstream(root + "/notes.c") << "int notes(void) { return 2; }\n";
    std::ofstream(root + "/src/util.c") << "int util(void) { return 1; }\n";
    if (with_makefile)
    {
        std::ofstream(root + "/Makefile")
            << "all:\n\t@echo '[1/2] CC main.o'\n"
               "\t@echo 'main.c:2:1: error: expected declaration'\n"
               "\t@echo 'main.c:3:5: warning: careful'\n\t@exit 1\n"
               "slow:\n\t@echo started\n\t@sleep 30\n";
    }
    else
    {
        std::ofstream(root + "/CMakeLists.txt") << "project(p)\n";
        std::ofstream(root + "/feather.build") << "";
    }
    return root;
}

struct Rig
{
    explicit Rig(int32_t scale, bool with_makefile = false, bool open_file = true)
        : scene(scale == 1000 ? 1200 : 2400, scale == 1000 ? 760 : 1500, scale)
    {
        root = Project(with_makefile);
        UI::Application& application = scene.Launch("code");
        application.SetStill(true);
        application.SetQuitsWithLastWindow(true);
        UI::Window* window = application.OpenWindow("Code", Code::WindowSize);
        REQUIRE(window != nullptr);
        view = std::make_unique<Code::View>(
            *window, [&application, window] { application.Close(window); },
            [](const std::string&) {});
        if (open_file)
        {
            view->Start({root, root + "/main.c"}, "");
        }
        else
        {
            view->Start({}, "");
            view->SetFolder(root);
        }
        REQUIRE(scene.WaitIdle());
    }

    ~Rig()
    {
        view.reset();
        (void)system(("rm -rf " + root).c_str());
    }

    void Click(const std::string& path)
    {
        scene.Click(scene.Find(path));
        REQUIRE(scene.WaitIdle());
    }

    void Key(const std::string& chord)
    {
        scene.Key(chord);
        REQUIRE(scene.WaitIdle());
    }

    bool Finish()
    {
        for (int step = 0; step < 600 && view->Builds().Active(); ++step)
        {
            usleep(10000);
            scene.Advance(100);
        }
        return !view->Builds().Active() && scene.WaitIdle();
    }

    Scene scene;
    std::string root;
    std::unique_ptr<Code::View> view;
};

void CheckLayout(int32_t scale)
{
    Rig rig(scale);
    Scene& scene = rig.scene;

    SECTION("activity bar: Code is selected")
    {
        CHECK(scene.Find("code/Button:Code").Has(UI::State::Selected));
        for (const char* name : {"Search", "Git", "Bookmarks"})
        {
            CHECK_FALSE(scene.Find(std::string("code/Button:") + name).Has(UI::State::Selected));
        }
        const UI::Rectangle bar = scene.ScreenOf(scene.Find("code/Button:Code"));
        CHECK(bar.width == bar.height);
        CHECK(bar.width == 44 * scale / 1000);
    }

    SECTION("the activity bar switches the side panel")
    {
        rig.Click("code/Button:Search");
        CHECK(scene.Find("code/Button:Search").Has(UI::State::Selected));
        CHECK_FALSE(scene.Find("code/Button:Code").Has(UI::State::Selected));
        CHECK(scene.Exists("code/TextField:Search in folder"));
        CHECK_FALSE(scene.Exists("code/ListItem:main.c"));
        rig.Click("code/Button:Bookmarks");
        CHECK(scene.Exists("code/Button:Toggle"));
        CHECK_FALSE(scene.Exists("code/TextField:Search in folder"));
        rig.Click("code/Button:Code");
        CHECK(scene.Exists("code/ListItem:main.c"));
    }

    SECTION("the tree lists the folder, opens a file by click and folds folders")
    {
        CHECK(scene.Exists("code/ListItem:src"));
        CHECK(scene.Exists("code/ListItem:main.c"));
        CHECK_FALSE(scene.Exists("code/ListItem:util.c"));
        rig.Click("code/ListItem:src");
        CHECK_FALSE(scene.Exists("code/ListItem:util.c"));
        rig.Key("Enter");
        CHECK(scene.Exists("code/ListItem:util.c"));
        rig.Click("code/ListItem:util.c");
        CHECK(scene.Exists("code/Tab:util.c"));
        CHECK(scene.Find("code/ListItem:util.c").Has(UI::State::Selected));
        CHECK_FALSE(scene.Find("code/ListItem:main.c").Has(UI::State::Selected));
    }

    SECTION("the tree takes keys")
    {
        rig.Click("code/ListItem:.git");
        rig.Key("Home");
        rig.Key("Down");
        rig.Key("Right");
        CHECK(scene.Exists("code/ListItem:util.c"));
        rig.Key("Left");
        CHECK_FALSE(scene.Exists("code/ListItem:util.c"));
        rig.Key("End");
        rig.Key("Up");
        rig.Key("Up");
        rig.Key("Up");
        rig.Key("Enter");
        CHECK(scene.Exists("code/Tab:CMakeLists.txt"));
    }

    SECTION("find is an overlay: Super+F opens it, Escape closes it")
    {
        CHECK_FALSE(rig.view->FindShown());
        rig.Key("Super+F");
        CHECK(rig.view->FindShown());
        scene.Click(scene.Find("code/TextField:Find"));
        scene.Key("M");
        scene.Key("A");
        REQUIRE(scene.WaitIdle());
        CHECK(scene.Exists("code/Label:1 of 1"));
        rig.Key("Escape");
        CHECK_FALSE(rig.view->FindShown());
    }

    SECTION("the build panel slot shows and toggles with Super+J")
    {
        CHECK(rig.view->BuildPanelShown());
        const UI::Rectangle code = scene.ScreenOf(scene.Find("code/TextArea:Code"));
        rig.Key("Super+J");
        CHECK_FALSE(rig.view->BuildPanelShown());
        CHECK(scene.ScreenOf(scene.Find("code/TextArea:Code")).height > code.height);
        rig.Key("Super+J");
        CHECK(rig.view->BuildPanelShown());
    }
}

void Pump(Rig& rig, const std::function<bool()>& busy)
{
    for (int step = 0; step < 600 && busy(); ++step)
    {
        usleep(10000);
        rig.scene.Advance(100);
    }
    REQUIRE(rig.scene.WaitIdle());
}

void CheckPanels(int32_t scale)
{
    Rig rig(scale);
    Scene& scene = rig.scene;
    Code::View& view = *rig.view;

    SECTION("search: results list, a click jumps and selects the match")
    {
        rig.Click("code/Button:Search");
        view.SearchProject("return");
        Pump(rig, [&] { return view.SearchActive(); });
        CHECK(scene.Exists("code/ListItem:main.c:3  return 0;"));
        CHECK(view.SearchHits().size() == 3);
        CHECK_FALSE(scene.Exists("code/ProgressBar"));
        rig.Click("code/ListItem:main.c:3  return 0;");
        CHECK(view.Code().CaretLine() == 2);
        CHECK(view.Code().Selected() == "return");
        view.SearchProject("nothing-like-this");
        Pump(rig, [&] { return view.SearchActive(); });
        CHECK(scene.Exists("code/Label:No results"));
    }

    SECTION("git: the changed files list and a click opens the file")
    {
        view.SetGitCommand({"sh", "-c", "printf ' M notes.c\\n?? main.c\\n'"});
        rig.Click("code/Button:Git");
        Pump(rig, [&] { return view.GitBusy(); });
        CHECK(scene.Exists("code/Label:2 changes"));
        CHECK(scene.Exists("code/ListItem:M  notes.c"));
        CHECK(scene.Exists("code/ListItem:?  main.c"));
        rig.Click("code/ListItem:M  notes.c");
        CHECK(scene.Exists("code/Tab:notes.c"));
    }

    SECTION("bookmarks: Super+F2 marks the line and the list jumps back")
    {
        rig.Click("code/Button:Bookmarks");
        CHECK(view.CurrentPane() == Code::Pane::Bookmarks);
        rig.Key("Super+F2");
        CHECK(view.Code().BookmarkLines() == std::vector<size_t>{0});
        CHECK(scene.Exists("code/ListItem:main.c:1  int main(void)"));
        view.Code().SetSelection(10, 10);
        rig.Click("code/ListItem:main.c:1  int main(void)");
        CHECK(view.Code().CaretLine() == 0);
        rig.Key("Super+F2");
        CHECK(view.Code().BookmarkLines().empty());
        CHECK_FALSE(scene.Exists("code/ListItem:main.c:1  int main(void)"));
    }

    SECTION("check on save: the problem shows in the list and the toggle stops it")
    {
        view.SetCheckPlanner(
            [](const Code::Tab& tab)
            {
                FeatherOS::Editor::CheckPlan plan;
                plan.directory = "/";
                plan.argv = {"sh", "-c", "echo '" + tab.path + ":2:1: error: bad brace'; exit 1"};
                return plan;
            });
        rig.Key("Super+S");
        Pump(rig, [&] { return view.CheckActive(); });
        CHECK(scene.Exists("code/ListItem:main.c:2:1  error: bad brace"));
        CHECK(scene.Exists("code/Label:1 error"));
        CHECK(view.Code().ErrorCount() == 1);
        CHECK(scene.Exists("code/CheckBox:Check on save"));
    }
}

bool HasMake()
{
    return system("make --version > /dev/null 2>&1") == 0;
}

size_t Count(Scene& scene, const std::string& path)
{
    return scene.Search(path).size();
}

void CheckBuild(int32_t scale)
{
    if (!HasMake())
    {
        SKIP("no make on this host");
    }
    Rig rig(scale, true);
    Scene& scene = rig.scene;
    Code::View& view = *rig.view;

    SECTION("the chips name the backend, nothing is placeholder")
    {
        CHECK(scene.Exists("code/Label:make . Makefile"));
        CHECK_FALSE(scene.Exists("code/Label:planned, E2"));
        CHECK(scene.Find("code/Button:Build").Has(UI::State::Enabled));
        CHECK(scene.Find("code/Button:Run").Has(UI::State::Enabled));
    }

    SECTION("a failing build: counts, red mark, problems and click to jump")
    {
        rig.Click("code/Button:Build");
        REQUIRE(rig.Finish());
        CHECK(Count(scene, "code/Label:1 error") == 2);
        CHECK(scene.Exists("code/Label:1 warning"));
        const std::string output = view.Output().GetDocument()->Text();
        CHECK(output.find("main.c:2:1: error: expected declaration") != std::string::npos);
        CHECK(output.find("Build failed") != std::string::npos);
        CHECK(view.Code().ErrorCount() == 1);
        CHECK(view.Code().Diagnostics().size() == 2);
        CHECK(view.MarkedErrors() == 1);

        view.Code().SetSelection(0, 0);
        REQUIRE(view.Builds().Diagnostics().size() == 2);
        rig.Click("code/Tab:Problems");
        REQUIRE(view.Problems().ItemCount() == 2);
        view.Problems().SetSelected(UI::ListView::None);
        const UI::Rectangle list = scene.ScreenOf(scene.Find("code/List:Problems"));
        scene.Click(list.x + list.width / 2, list.y + 4 * scale / 1000 + 36 * scale / 1000);
        REQUIRE(scene.WaitIdle());
        CHECK(view.Code().CaretLine() == 2);
        CHECK(view.Code().CaretColumn() == 4);

        rig.Click("code/Tab:Build");
        view.Code().SetSelection(0, 0);
        const size_t line = [&]
        {
            for (size_t n = 0; n < view.Builds().LineCount(); ++n)
            {
                if (view.Builds().KindOf(n) == FeatherOS::Editor::LineKind::Error)
                {
                    return n;
                }
            }
            return size_t{0};
        }();
        const UI::Rectangle out = scene.ScreenOf(scene.Find("code/TextArea:Build output"));
        const int32_t height = view.Output().LineHeight();
        scene.Click(out.x + out.width / 2,
                    out.y + 4 * scale / 1000 + static_cast<int32_t>(line) * height + height / 2);
        REQUIRE(scene.WaitIdle());
        CHECK(view.Code().CaretLine() == 1);
        CHECK(view.Code().CaretColumn() == 0);
    }

    SECTION("an edit drops the marks from its line down; the next build clears the rest")
    {
        rig.Click("code/Button:Build");
        REQUIRE(rig.Finish());
        REQUIRE(view.Code().Diagnostics().size() == 2);
        rig.Click("code/TextArea:Code");
        view.Code().SetSelection(0, 0);
        scene.Key("X");
        REQUIRE(scene.WaitIdle());
        CHECK(view.Code().Diagnostics().empty());
        CHECK(scene.Exists("code/Label:0 errors"));
        rig.Click("code/Button:Build");
        REQUIRE(rig.Finish());
        CHECK(view.MarkedErrors() == 1);
    }

    SECTION("Super+B builds and Stop ends a long build")
    {
        std::ofstream(rig.root + "/Makefile") << "all:\n\t@echo started\n\t@sleep 30\n";
        rig.Key("Super+B");
        CHECK(view.Builds().Active());
        CHECK(scene.Exists("code/Button:Stop"));
        view.StopBuild();
        CHECK_FALSE(view.Builds().Active());
        CHECK(scene.Exists("code/Label:Stopped"));
        CHECK_FALSE(scene.Exists("code/Button:Stop"));
    }

    SECTION("Run without a target says how to make one")
    {
        std::ofstream(rig.root + "/Makefile") << "all:\n\t@echo fine\n";
        rig.Key("Super+R");
        REQUIRE(rig.Finish());
        CHECK(view.Output().GetDocument()->Text().find("no run target: create .code/run") !=
              std::string::npos);
    }

    SECTION("Run with .code/run shows the program's output")
    {
        std::ofstream(rig.root + "/Makefile") << "all:\n\t@echo fine\n";
        REQUIRE(system(("mkdir " + rig.root + "/.code").c_str()) == 0);
        std::ofstream(rig.root + "/.code/run") << "echo ran-here\n";
        rig.Click("code/Button:Run");
        REQUIRE(rig.Finish());
        const std::string output = view.Output().GetDocument()->Text();
        CHECK(output.find("ran-here\n") != std::string::npos);
        CHECK(output.find("Program exited 0") != std::string::npos);
    }

    SECTION("the open panel state is kept in the session file")
    {
        view.ToggleBuildPanel();
        view.StoreSession();
        CHECK_FALSE(view.BuildPanelShown());
    }
}

void CheckNoBackend(int32_t scale)
{
    Rig rig(scale);
    CHECK(rig.scene.Exists("code/Label:feather.build generator not available yet"));
    rig.Click("code/Button:Build");
    CHECK(rig.view->Output().GetDocument()->Text() == "feather.build generator not available yet\n");
    CHECK_FALSE(rig.view->Builds().Active());
}

void CheckDebugPanel(int32_t scale)
{
    Rig rig(scale);
    rig.view->ShowBuildTab(3);
    REQUIRE(rig.scene.WaitIdle());
    for (const char* button : {"Continue", "Step Over", "Step Into", "Finish"})
    {
        INFO(button);
        CHECK(rig.scene.Exists(std::string("code/Button:") + button));
    }
    CHECK(rig.scene.Exists("code/Label:Not running"));
    CHECK(rig.scene.Exists("code/Label:Call Stack"));
    CHECK(rig.scene.Exists("code/Label:Variables"));
    CHECK(rig.scene.Exists("code/Label:Output"));
    CHECK_FALSE(rig.view->Debugger().Active());
    for (const char* button : {"Stop Debug", "Restart"})
    {
        INFO(button);
        CHECK(rig.scene.Exists(std::string("code/Button:") + button));
    }
    CHECK_FALSE(rig.view->DebugStopButton().Enabled());
    CHECK_FALSE(rig.view->DebugRestartButton().Enabled());
    CHECK_FALSE(rig.view->Debugger().ContinueButton().Enabled());
    rig.view->ShowBuildTab(0);
    REQUIRE(rig.scene.WaitIdle());
    CHECK_FALSE(rig.scene.Exists("code/Button:Step Over"));
}

void CheckUx(int32_t scale)
{
    SECTION("an opened file takes the empty Untitled tab and the welcome card goes")
    {
        Rig rig(scale, false, false);
        Code::View& view = *rig.view;
        CHECK(view.TabCount() == 1);
        CHECK(rig.scene.Exists("code/Button:Open Folder..."));
        CHECK(rig.scene.Exists("code/Button:Open File..."));
        REQUIRE(view.OpenPath(rig.root + "/main.c"));
        REQUIRE(rig.scene.WaitIdle());
        CHECK(view.TabCount() == 1);
        CHECK(view.Active()->name == "main.c");
        CHECK_FALSE(rig.scene.Exists("code/Button:Open Folder..."));
    }

    SECTION("an Untitled tab with text stays when a file opens")
    {
        Rig rig(scale, false, false);
        Code::View& view = *rig.view;
        rig.scene.Key(45, 0);
        REQUIRE(rig.scene.WaitIdle());
        REQUIRE(view.OpenPath(rig.root + "/main.c"));
        CHECK(view.TabCount() == 2);
        CHECK(view.ActiveTab() == 1);
    }

    SECTION("the toolbar has Build, Run, Debug and no Clean; the activity sits in the status bar")
    {
        Rig rig(scale, true);
        for (const char* name : {"Build", "Run", "Debug", "Stop Debug", "Restart"})
        {
            CHECK(rig.scene.Exists(std::string("code/Button:") + name));
        }
        CHECK_FALSE(rig.scene.Exists("code/Button:Stop"));
        CHECK_FALSE(rig.scene.Exists("code/Button:Clean"));
        const UI::Rectangle title = rig.scene.ScreenOf(rig.scene.Find("code/Button:Debug"));
        const UI::Rectangle problems = rig.scene.ScreenOf(rig.scene.Find("code/Label:0 errors"));
        CHECK(title.y < problems.y);
        rig.Click("code/Button:Build");
        REQUIRE(rig.Finish());
        const UI::Rectangle state = rig.scene.ScreenOf(rig.scene.Find("code/Label:Failed"));
        CHECK(state.y == problems.y);
    }

    SECTION("dragging the divider resizes the bottom panel within its limits")
    {
        Rig rig(scale, true);
        const int32_t before = rig.view->PanelHeight();
        const UI::Rectangle bar =
            rig.scene.ScreenOf(rig.scene.Find("code/Separator:Resize bottom panel"));
        const int32_t x = bar.x + bar.width / 2;
        const int32_t y = bar.y + bar.height / 2;
        rig.scene.Drag(x, y, x, y - 60 * scale / 1000);
        REQUIRE(rig.scene.WaitIdle());
        CHECK(rig.view->PanelHeight() == before + 60);
        const UI::Rectangle moved =
            rig.scene.ScreenOf(rig.scene.Find("code/Separator:Resize bottom panel"));
        CHECK(moved.y == bar.y - 60 * scale / 1000);
        rig.scene.Drag(moved.x + 10, moved.y + 1, moved.x + 10, moved.y + 4000);
        REQUIRE(rig.scene.WaitIdle());
        CHECK(rig.view->PanelHeight() == 96);
        const UI::Rectangle low =
            rig.scene.ScreenOf(rig.scene.Find("code/Separator:Resize bottom panel"));
        rig.scene.Drag(low.x + 10, low.y + 1, low.x + 10, 0);
        REQUIRE(rig.scene.WaitIdle());
        const UI::Rectangle editor = rig.scene.ScreenOf(rig.scene.Find("code/Separator:Resize bottom panel"));
        CHECK(editor.y > 0);
        CHECK(rig.view->PanelHeight() > before + 60);
    }

    SECTION("Clean runs make clean and the build folder shows in the tree")
    {
        Rig rig(scale);
        std::ofstream(rig.root + "/Makefile")
            << "all:\n\t@mkdir -p build\n\t@echo built\nclean:\n\t@rm -rf build\n";
        rig.Key("Super+B");
        REQUIRE(rig.Finish());
        CHECK(rig.view->Tree().IndexOf(rig.root + "/build") != FeatherOS::CodeApp::FileTree::None);
        rig.Key("Super+Shift+K");
        REQUIRE(rig.Finish());
        CHECK(rig.view->Builds().GetState() == FeatherOS::Editor::BuildSession::State::Succeeded);
        CHECK(rig.view->Builds().Output().find("$ make -C " + rig.root + " clean") !=
              std::string::npos);
        CHECK(rig.view->Tree().IndexOf(rig.root + "/build") == FeatherOS::CodeApp::FileTree::None);
    }
}

} // namespace

TEST_CASE("code editor ux at 100%", "[scene][code][ux]")
{
    CheckUx(1000);
}

TEST_CASE("code editor ux at 200%", "[scene][code][ux]")
{
    CheckUx(2000);
}

TEST_CASE("code build: panel and diagnostics at 100%", "[scene][code][build]")
{
    CheckBuild(1000);
}

TEST_CASE("code build: panel and diagnostics at 200%", "[scene][code][build]")
{
    CheckBuild(2000);
}

TEST_CASE("code debug: the panel at 100%", "[scene][code][debug]")
{
    CheckDebugPanel(1000);
}

TEST_CASE("code debug: the panel at 200%", "[scene][code][debug]")
{
    CheckDebugPanel(2000);
}

TEST_CASE("code build: a project without a backend", "[scene][code][build]")
{
    CheckNoBackend(1000);
    CheckNoBackend(2000);
}

TEST_CASE("code panels: search, git, bookmarks and check at 100%", "[scene][code][panels]")
{
    CheckPanels(1000);
}

TEST_CASE("code panels: search, git, bookmarks and check at 200%", "[scene][code][panels]")
{
    CheckPanels(2000);
}

TEST_CASE("code layout: the window at 100%", "[scene][code]")
{
    CheckLayout(1000);
}

TEST_CASE("code layout: the window at 200%", "[scene][code]")
{
    CheckLayout(2000);
}
