#include "scene/golden.h"
#include "scene/picture.h"
#include "scene/shell_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
using FeatherOS::Testing::ExpectNoElement;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

// The fixture's clock reads Monday 30 November 2026, 09:41.
const char* const ClockButton = "shell/Button:Mon 30 Nov  09:41";
const char* const Calendar = "shell/Group:Calendar";

void Click(ShellScene& desk, const std::string& path)
{
    desk.scene.Click(desk.scene.Find(path));
    REQUIRE(desk.scene.WaitIdle());
}

} // namespace

TEST_CASE("harness: the clock opens a calendar of the month, and a second press closes it",
          "[harness][calendar]")
{
    ShellScene desk(Width, Height);
    ExpectNoElement(desk.scene, Calendar);
    Click(desk, ClockButton);
    CHECK(desk.scene.Exists(std::string(Calendar) + "/Label:09:41"));
    CHECK(desk.scene.Exists(std::string(Calendar) + "/Label:Monday 30 November"));
    CHECK(desk.scene.Exists(std::string(Calendar) + "/Label:30"));
    // November 2026 has 30 days: no 31st, and the 1st is there once.
    CHECK(desk.scene.Search(std::string(Calendar) + "/Label:1").size() == 1);
    ExpectNoElement(desk.scene, std::string(Calendar) + "/Label:31");
    FeatherOS::Testing::ExpectTree(desk.scene.Find(Calendar), "clock_calendar");

    Click(desk, ClockButton);
    ExpectNoElement(desk.scene, Calendar);
}

TEST_CASE("harness: the calendar closes on Escape, on a press elsewhere and for the bell",
          "[harness][calendar]")
{
    ShellScene desk(Width, Height);
    Click(desk, ClockButton);
    REQUIRE(desk.scene.Exists(Calendar));
    desk.scene.Key("Escape");
    REQUIRE(desk.scene.WaitIdle());
    ExpectNoElement(desk.scene, Calendar);

    Click(desk, ClockButton);
    REQUIRE(desk.scene.Exists(Calendar));
    desk.scene.Click(300, 400);
    REQUIRE(desk.scene.WaitIdle());
    ExpectNoElement(desk.scene, Calendar);

    Click(desk, ClockButton);
    Click(desk, "shell/MenuItem:Notifications");
    ExpectNoElement(desk.scene, Calendar);
    CHECK(desk.scene.Exists("shell/Group:Notifications"));
    Click(desk, ClockButton);
    ExpectNoElement(desk.scene, "shell/Group:Notifications");
    CHECK(desk.scene.Exists(Calendar));
}

TEST_CASE("harness: today is the one accent cell of the calendar", "[harness][calendar][picture]")
{
    ShellScene desk(Width, Height);
    Click(desk, ClockButton);
    const UI::Rectangle today = desk.scene.Find("shell/#today").screen;
    const auto corner = [&desk](int32_t x, int32_t y) { return desk.scene.Screen().PixelAt(x, y); };
    // A corner of the cell, clear of the digit; the cell to its left is plain.
    const uint32_t accent = corner(today.x + 3, today.y + 3);
    CHECK(accent != corner(today.x - today.width + 3, today.y + 3));
    CHECK(accent == corner(today.x + today.width - 4, today.y + today.height - 4));
    const std::string path =
        FeatherOS::Testing::PictureDirectory() + "/shell/clock_calendar.png";
    std::filesystem::remove(path);
    REQUIRE(FeatherOS::Testing::Screenshot(desk.scene, path));
    CHECK(std::filesystem::exists(path));
}
