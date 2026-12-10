#include "scene/golden.h"
#include "scene/shell_fixture.h"

#include "user/apps/calc/app.h"
#include "user/desktop/compositor/seat.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
namespace Calc = FeatherOS::CalcApp;
using FeatherOS::Testing::ExpectNoElement;
using FeatherOS::Testing::Scene;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;
constexpr uint16_t KeyEqual = 13;

void Click(Scene& scene, const std::string& path)
{
    scene.Click(scene.Find(path));
    REQUIRE(scene.WaitIdle());
}

void Key(Scene& scene, const std::string& chord)
{
    scene.Key(chord);
    REQUIRE(scene.WaitIdle());
}

// The window's only label, whose name is the number it shows.
std::string Shown(Scene& scene)
{
    return scene.Find("calculator/Label").name;
}

} // namespace

TEST_CASE("harness: the calculator computes by clicks and by keys", "[harness]")
{
    std::unique_ptr<Calc::View> view;
    Scene scene(Width, Height);
    UI::Application& application = scene.Launch("calculator");
    application.SetStill(true);
    view = Calc::Open(application);
    REQUIRE(view != nullptr);
    REQUIRE(scene.WaitIdle());

    for (const char* button : {"1", "2", "\xC3\x97", "1", "2", "="})
    {
        Click(scene, std::string("calculator/Button:") + button);
    }
    CHECK(Shown(scene) == "144");

    Key(scene, "Escape");
    CHECK(Shown(scene) == "0");
    Key(scene, "7");
    scene.Key(KeyEqual, FeatherOS::Desktop::ModShift);
    REQUIRE(scene.WaitIdle());
    Key(scene, "5");
    Key(scene, "Enter");
    CHECK(Shown(scene) == "12");
}

TEST_CASE("harness: the dock opens the calculator, and closing its window ends it", "[harness]")
{
    std::unique_ptr<Calc::View> view;
    ShellScene desk(Width, Height, {"calculator"});
    desk.desktop.Install("calculator",
                         [&view](UI::Application& application)
                         {
                             application.SetStill(true);
                             view = Calc::Open(application);
                             REQUIRE(view != nullptr);
                         });
    Click(desk.scene, "shell/Button:Calculator");
    REQUIRE(desk.desktop.Launches().size() == 1);
    CHECK(desk.desktop.Launches()[0].app == "calculator");
    REQUIRE(desk.scene.Describe().windows.size() == 1);
    Key(desk.scene, "9");
    CHECK(Shown(desk.scene) == "9");

    Key(desk.scene, "Super+W");
    CHECK(desk.scene.Describe().windows.empty());
    ExpectNoElement(desk.scene, "calculator/Label");
    // A program that did not end would be brought back, not started again.
    Click(desk.scene, "shell/Button:Calculator");
    CHECK(desk.desktop.Launches().size() == 2);
    CHECK(desk.scene.Describe().windows.size() == 1);
}
