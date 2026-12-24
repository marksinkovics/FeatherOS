#include "scene/shell_fixture.h"

#include "user/apps/code/view.h"

#include <catch2/catch_test_macros.hpp>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <fstream>
#include <memory>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
namespace Code = FeatherOS::CodeApp;
using FeatherOS::Testing::Scene;

std::string Project()
{
    char pattern[] = "/tmp/featheros-layout-XXXXXX";
    REQUIRE(mkdtemp(pattern) != nullptr);
    const std::string root = pattern;
    REQUIRE(system(("mkdir " + root + "/src " + root + "/.git").c_str()) == 0);
    std::ofstream(root + "/main.c") << "int main(void)\n{\n    return 0;\n}\n";
    std::ofstream(root + "/src/util.c") << "int util(void) { return 1; }\n";
    std::ofstream(root + "/CMakeLists.txt") << "project(p)\n";
    return root;
}

struct Rig
{
    explicit Rig(int32_t scale)
        : scene(scale == 1000 ? 1200 : 2400, scale == 1000 ? 760 : 1500, scale)
    {
        root = Project();
        UI::Application& application = scene.Launch("code");
        application.SetStill(true);
        application.SetQuitsWithLastWindow(true);
        UI::Window* window = application.OpenWindow("Code", Code::WindowSize);
        REQUIRE(window != nullptr);
        view = std::make_unique<Code::View>(
            *window, [&application, window] { application.Close(window); },
            [](const std::string&) {});
        view->Start({root, root + "/main.c"}, "");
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

    Scene scene;
    std::string root;
    std::unique_ptr<Code::View> view;
};

void CheckLayout(int32_t scale)
{
    Rig rig(scale);
    Scene& scene = rig.scene;

    SECTION("activity bar: Code is selected, the others are planned")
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

} // namespace

TEST_CASE("code layout: the window at 100%", "[scene][code]")
{
    CheckLayout(1000);
}

TEST_CASE("code layout: the window at 200%", "[scene][code]")
{
    CheckLayout(2000);
}
