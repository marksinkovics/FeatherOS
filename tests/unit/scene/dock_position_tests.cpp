#include "scene/golden.h"
#include "scene/picture.h"
#include "scene/shell_fixture.h"

#include "user/desktop/wire/shell_messages.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
using FeatherOS::Desktop::Shell::DockPosition;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;
constexpr int32_t BarHeight = 28;
constexpr int32_t Thickness = 44 + 18;

const char* const FirstItem = "shell/Button:Files";
const char* const LastItem = "shell/Button:Trash";

// Sets a setting the way the Settings program does.
std::string Ask(ShellScene& desk, const char* text)
{
    FeatherOS::Desktop::Wire::SettingSet body = {};
    FeatherOS::Desktop::Wire::CopyString(body.text, FeatherOS::Desktop::Wire::SettingTextLength,
                                         text);
    desk.shell->OnAppSetting(1, body);
    REQUIRE(desk.scene.WaitIdle());
    return text;
}

void Save(ShellScene& desk, const char* name)
{
    const std::string path = FeatherOS::Testing::PictureDirectory() + "/shell/" + name + ".png";
    std::filesystem::remove(path);
    REQUIRE(FeatherOS::Testing::Screenshot(desk.scene, path));
    CHECK(std::filesystem::exists(path));
}

} // namespace

TEST_CASE("harness: the dock at the bottom is as it was", "[harness][dock]")
{
    ShellScene desk(Width, Height);
    const UI::Rectangle first = desk.scene.Find(FirstItem).screen;
    const UI::Rectangle last = desk.scene.Find(LastItem).screen;
    CHECK(first.y == last.y);
    CHECK(first.x < last.x);
    CHECK(first.y + first.height <= Height - 6);
    const auto reserve = desk.scene.Describe().reserve;
    CHECK(reserve.top == BarHeight);
    CHECK(reserve.bottom == Thickness);
    CHECK(reserve.left == 0);
    CHECK(reserve.right == 0);
    FeatherOS::Testing::ExpectTree(desk.scene.Find(FirstItem), "dock_bottom", true);
    Save(desk, "dock_bottom");
}

TEST_CASE("harness: the dock at the left is a column that reserves the left edge",
          "[harness][dock]")
{
    ShellScene desk(Width, Height, {}, DockPosition::Left);
    const UI::Rectangle first = desk.scene.Find(FirstItem).screen;
    const UI::Rectangle last = desk.scene.Find(LastItem).screen;
    CHECK(first.x == last.x);
    CHECK(first.y < last.y);
    CHECK(first.x >= 6);
    CHECK(first.x + first.width < Thickness);
    CHECK(first.y > BarHeight);
    CHECK(last.y + last.height < Height);
    // Centred on the screen.
    CHECK(std::abs((first.y - 6) - (Height - (last.y + last.height + 6))) <= 1);

    const auto reserve = desk.scene.Describe().reserve;
    CHECK(reserve.left == Thickness);
    CHECK(reserve.top == BarHeight);
    CHECK(reserve.bottom == 0);
    CHECK(reserve.right == 0);
    FeatherOS::Testing::ExpectTree(desk.scene.Find(FirstItem), "dock_left", true);
    Save(desk, "dock_left");
}

TEST_CASE("harness: the dock at the right is a column that reserves the right edge",
          "[harness][dock]")
{
    ShellScene desk(Width, Height, {}, DockPosition::Right);
    const UI::Rectangle first = desk.scene.Find(FirstItem).screen;
    const UI::Rectangle last = desk.scene.Find(LastItem).screen;
    CHECK(first.x == last.x);
    CHECK(first.y < last.y);
    CHECK(first.x + first.width <= Width - 6);
    CHECK(first.x > Width - Thickness);

    const auto reserve = desk.scene.Describe().reserve;
    CHECK(reserve.right == Thickness);
    CHECK(reserve.top == BarHeight);
    CHECK(reserve.left == 0);
    CHECK(reserve.bottom == 0);
    FeatherOS::Testing::ExpectTree(desk.scene.Find(FirstItem), "dock_right", true);
    Save(desk, "dock_right");
}

TEST_CASE("harness: the setting moves the dock at once, and back", "[harness][dock]")
{
    ShellScene desk(Width, Height);
    const UI::Rectangle bottom = desk.scene.Find(FirstItem).screen;

    Ask(desk, "dock.position=left");
    UI::Rectangle moved = desk.scene.Find(FirstItem).screen;
    CHECK(moved.x < Thickness);
    CHECK(moved.y != bottom.y);
    CHECK(desk.scene.Describe().reserve.left == Thickness);
    CHECK(desk.scene.Describe().reserve.bottom == 0);

    Ask(desk, "dock.position=right");
    moved = desk.scene.Find(FirstItem).screen;
    CHECK(moved.x > Width - Thickness);
    CHECK(desk.scene.Describe().reserve.right == Thickness);
    CHECK(desk.scene.Describe().reserve.left == 0);

    Ask(desk, "dock.position=bottom");
    CHECK(desk.scene.Find(FirstItem).screen.x == bottom.x);
    CHECK(desk.scene.Find(FirstItem).screen.y == bottom.y);
    CHECK(desk.scene.Describe().reserve.bottom == Thickness);
    CHECK(desk.scene.Describe().reserve.right == 0);
}

TEST_CASE("harness: a maximized window stays clear of a side dock and the bar", "[harness][dock]")
{
    for (const DockPosition position : {DockPosition::Left, DockPosition::Right})
    {
        ShellScene desk(Width, Height, {}, position);
        desk.desktop.Install("elements",
                             [](UI::Application& application)
                             {
                                 application.SetStill(true);
                                 REQUIRE(application.OpenWindow("UI Elements", {400, 300}) !=
                                         nullptr);
                             });
        desk.scene.Click(desk.scene.Find("shell/Button:UI Elements"));
        REQUIRE(desk.scene.WaitIdle());
        desk.scene.Key("Super+Up");
        REQUIRE(desk.scene.WaitIdle());
        const auto windows = desk.scene.Describe().windows;
        REQUIRE(windows.size() == 1);
        const auto& frame = windows[0].frame;
        if (position == DockPosition::Left)
        {
            CHECK(frame.x == Thickness);
            CHECK(frame.x + frame.width == Width);
        }
        else
        {
            CHECK(frame.x == 0);
            CHECK(frame.x + frame.width == Width - Thickness);
        }
        CHECK(frame.y == BarHeight);
        CHECK(frame.y + frame.height == Height);
    }
}

TEST_CASE("harness: a side dock's tip goes beside the tile, not over its neighbours",
          "[harness][dock]")
{
    ShellScene desk(Width, Height, {}, DockPosition::Left);
    const UI::Rectangle tile = desk.scene.Find(FirstItem).screen;
    desk.scene.Hover(desk.scene.Find(FirstItem));
    desk.scene.Advance(700);
    const auto tips = desk.scene.OpenPopups();
    REQUIRE(tips.size() == 1);
    CHECK(tips[0].x + 8 >= tile.x + tile.width);
    Save(desk, "dock_left_tip");
}
