#include "scene/scene.h"
#include "scene/shell_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace FeatherOS;
using namespace FeatherOS::Testing;

namespace
{

constexpr int32_t Width = 1024;
constexpr int32_t Height = 640;
constexpr uint16_t Print = 99;

// The note of the one screenshot launched since the last call, "" for none.
std::string Launched(ShellScene& s, size_t& seen)
{
    REQUIRE(s.scene.WaitIdle());
    s.scene.Advance(100);
    REQUIRE(s.scene.WaitIdle());
    if (s.desktop.Launches().size() == seen)
    {
        return {};
    }
    REQUIRE(s.desktop.Launches().size() == seen + 1);
    const auto& launch = s.desktop.Launches().back();
    seen = s.desktop.Launches().size();
    CHECK(launch.app == "screenshot");
    return launch.note;
}

} // namespace

TEST_CASE("screenshot keys: the shell launches the whole screen and a selection",
          "[harness][capture]")
{
    ShellScene s(Width, Height);
    Scene& scene = s.scene;
    size_t seen = 0;

    scene.Key("Super+Shift+3");
    CHECK(Launched(s, seen) == "screen to=screenshots");
    scene.Key(Print);
    CHECK(Launched(s, seen) == "screen to=screenshots");

    scene.Key("Super+Shift+4");
    REQUIRE(scene.WaitIdle());
    scene.Drag(100, 100, 300, 250);
    CHECK(Launched(s, seen) == "rect 100 100 200 150 to=screenshots");

    // The layer is gone: the next drag chooses nothing.
    scene.Drag(100, 100, 300, 250);
    CHECK(Launched(s, seen).empty());

    scene.Key("Super+Shift+4");
    REQUIRE(scene.WaitIdle());
    scene.Key("Escape");
    REQUIRE(scene.WaitIdle());
    scene.Drag(100, 100, 300, 250);
    CHECK(Launched(s, seen).empty());

    // Super+Shift+3 over the selection ends it and takes the screen.
    scene.Key("Super+Shift+4");
    REQUIRE(scene.WaitIdle());
    scene.Key("Super+Shift+3");
    CHECK(Launched(s, seen) == "screen to=screenshots");
    scene.Drag(100, 100, 300, 250);
    CHECK(Launched(s, seen).empty());

    UI::Application& other = scene.Launch("cover");
    other.SetStill(true);
    REQUIRE(other.OpenWindow("Cover", {400, 300}) != nullptr);
    REQUIRE(scene.WaitIdle());
    const auto window = scene.Windows().back();
    // Off the window both times, so that only the layer could change these pixels.
    scene.MovePointer(Width - 20, Height / 2);
    REQUIRE(scene.WaitIdle());
    const auto inside = [&] { return scene.Screen().PixelAt(window.x + 100, window.y + 100); };
    const auto outside = [&] { return scene.Screen().PixelAt(Width - 60, Height / 2); };
    const auto plain_inside = inside();
    const auto plain_outside = outside();
    scene.Key("Super+Shift+4");
    REQUIRE(scene.WaitIdle());
    scene.Key("Space");
    scene.MovePointer(window.x + 50, window.y + 50);
    REQUIRE(scene.WaitIdle());
    CHECK(inside() != plain_inside);
    CHECK(outside() == plain_outside);
    scene.Click(window.x + 50, window.y + 50);
    CHECK(Launched(s, seen) == "window " + std::to_string(window.surface) + " to=screenshots");
}
