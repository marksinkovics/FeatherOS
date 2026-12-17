#include <catch2/catch_test_macros.hpp>

#include "../ui/render_support.h"

#include "user/desktop/shell/bar_model.h"
#include "user/desktop/shell/bar_view.h"
#include "user/desktop/shell/status.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/art.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
namespace UI = FeatherOS::UI;
namespace Text = FeatherOS::Text;

namespace
{

class MemorySource final : public Session::FileSource
{
public:
    std::map<std::string, std::string> files;

    bool List(std::vector<std::string>* names, size_t limit) override
    {
        names->clear();
        for (const auto& file : files)
        {
            if (names->size() < limit)
            {
                names->push_back(file.first);
            }
        }
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t limit) override
    {
        const auto found = files.find(name);
        if (found == files.end())
        {
            return false;
        }
        *bytes = found->second.substr(0, limit + 1);
        return true;
    }
};

Session::Registry MakeRegistry(const std::vector<std::pair<std::string, std::string>>& apps)
{
    MemorySource source;
    for (const auto& [id, name] : apps)
    {
        source.files[id + ".app"] = "name=" + name + "\ncommand=/system/" + id + "\n";
    }
    Session::Registry registry;
    registry.Load(source);
    return registry;
}

int64_t Clock(const char* text)
{
    int64_t seconds = 0;
    REQUIRE(ParseClock(text, &seconds));
    return seconds;
}

std::string Bytes(const Text::Foreign& text)
{
    return std::string(text.Bytes());
}

std::vector<std::string> Titles(const BarModel& bar)
{
    std::vector<std::string> titles;
    for (const BarMenu& menu : bar.Menus())
    {
        titles.push_back(Bytes(menu.title));
    }
    return titles;
}

std::vector<std::string> Labels(const BarMenu& menu)
{
    std::vector<std::string> labels;
    for (const BarRow& row : menu.rows)
    {
        labels.push_back(row.kind == BarRowKind::Separator ? "-"
                         : row.kind == BarRowKind::Header  ? "[" + Bytes(row.label) + "]"
                                                           : Bytes(row.label));
    }
    return labels;
}

const BarRow& RowNamed(const BarMenu& menu, const std::string& label)
{
    for (const BarRow& row : menu.rows)
    {
        if (Bytes(row.label) == label)
        {
            return row;
        }
    }
    FAIL("no row " << label);
    return menu.rows.front();
}

const BarMenu& MenuNamed(const BarModel& bar, const std::string& title)
{
    for (const BarMenu& menu : bar.Menus())
    {
        if (Bytes(menu.title) == title)
        {
            return menu;
        }
    }
    FAIL("no menu " << title);
    return bar.Menus().front();
}

void SetText(char* field, size_t size, const std::string& text)
{
    std::memset(field, 0, size);
    std::memcpy(field, text.data(), std::min(text.size(), size - 1));
}

struct Scene
{
    ShellMirror mirror;

    Scene()
    {
        mirror.has_state = true;
        mirror.state.output_width = 1024;
        mirror.state.output_height = 768;
        mirror.state.workspace = 1;
        mirror.state.workspace_count = 4;
    }

    void App(uint32_t app, const std::string& id, uint32_t flags)
    {
        Wire::ShellApp body = {};
        body.flags = flags;
        body.windows = 1;
        SetText(body.app_id, sizeof(body.app_id), id);
        mirror.apps[app] = body;
    }

    void Window(uint32_t window, uint32_t app, uint32_t workspace, uint32_t zone = 0)
    {
        Wire::ShellWindow body = {};
        body.app = app;
        body.workspace = workspace;
        body.zone = zone;
        SetText(body.title, sizeof(body.title), "window");
        mirror.windows[window] = body;
    }

    void Focus(uint32_t window)
    {
        mirror.state.focused_window = window;
        mirror.state.focused_app = window == 0 ? 0 : mirror.windows[window].app;
    }

    // The app's own list: `menus` titles, each with the rows given.
    void Menus(uint32_t app,
               const std::vector<std::pair<std::string, std::vector<std::string>>>& menus)
    {
        ShellMirror::Menu list;
        list.serial = 1;
        uint32_t index = 0;
        uint32_t id = 1;
        const auto add = [&](uint32_t menu, uint32_t kind, uint32_t flags, const std::string& text)
        {
            Wire::MenuItem item = {};
            item.serial = 1;
            item.index = index++;
            item.menu = menu;
            item.kind = kind;
            item.flags = flags;
            item.id = kind == Wire::MenuKindItem && menu != 0 ? id++ : 0;
            SetText(item.text, sizeof(item.text), text);
            list.items.push_back(item);
        };
        for (const auto& menu : menus)
        {
            add(0, Wire::MenuKindItem, Wire::MenuEnabled, menu.first);
        }
        for (uint32_t number = 1; number <= menus.size(); ++number)
        {
            for (const std::string& row : menus[number - 1].second)
            {
                if (row == "-")
                {
                    add(number, Wire::MenuKindSeparator, 0, "");
                }
                else if (row[0] == '!')
                {
                    add(number, Wire::MenuKindItem, 0, row.substr(1));
                }
                else
                {
                    add(number, Wire::MenuKindItem, Wire::MenuEnabled, row);
                }
            }
        }
        mirror.menus[app] = list;
    }
};

int32_t Measure(const Text::Foreign& text, bool tabular)
{
    UITest::UseSystemFonts();
    return BarView::Measure(text, tabular);
}

// Seven pixels per byte: a stand-in for any font, so overflow is tested without one.
int32_t FixedMeasure(const Text::Foreign& text, bool)
{
    return static_cast<int32_t>(text.Size()) * 7;
}

bool IsStatus(BarItemKind kind)
{
    return kind >= BarItemKind::Quill;
}

// The bar's overflow rule at one width: the status is whole at the right, every shown item of
// the left ends before it, and what is left out is the end of the left's list.
void CheckOverflow(const BarModel& bar, int32_t width)
{
    INFO("width " << width);
    int32_t status_left = width;
    int32_t status_right = 0;
    size_t left_out = 0;
    for (const BarItem& item : bar.Items())
    {
        if (IsStatus(item.kind))
        {
            if (item.kind == BarItemKind::Battery && !bar.Battery().present)
            {
                CHECK_FALSE(item.shown);
                continue;
            }
            if (!item.shown)
            {
                // Only the items that give way are ever hidden.
                CHECK((item.kind == BarItemKind::Cpu || item.kind == BarItemKind::Network ||
                       item.kind == BarItemKind::Workspaces));
                ++left_out;
                continue;
            }
            status_left = std::min(status_left, item.rect.x);
            status_right = std::max(status_right, item.rect.x + item.rect.width);
        }
    }
    CHECK(status_right == width - BarPadding);
    bool gone = false;
    int32_t last_right = 0;
    for (const BarItem& item : bar.Items())
    {
        if (IsStatus(item.kind) || item.kind == BarItemKind::Overflow)
        {
            continue;
        }
        if (!item.shown)
        {
            gone = true;
            ++left_out;
            continue;
        }
        CHECK_FALSE(gone);
        CHECK(item.rect.x >= last_right);
        CHECK(item.rect.x + item.rect.width + BarGap <= status_left);
        last_right = item.rect.x + item.rect.width;
    }
    CHECK(left_out == bar.LeftOut());
    for (const BarItem& item : bar.Items())
    {
        if (item.kind == BarItemKind::Overflow)
        {
            CHECK(item.shown == !bar.OverflowMenu().rows.empty());
            if (item.shown)
            {
                CHECK(item.rect.x >= last_right);
                CHECK(item.rect.x + item.rect.width + BarGap <= status_left);
            }
        }
    }
}

} // namespace

TEST_CASE("auto mode is light from 07:00 up to 19:00 by the bar's clock", "[bar][settings]")
{
    CHECK_FALSE(AutoModeLight(Clock("2026-12-12 06:59") + 59));
    CHECK(AutoModeLight(Clock("2026-12-12 07:00")));
    CHECK(AutoModeLight(Clock("2026-12-12 12:00")));
    CHECK(AutoModeLight(Clock("2026-12-12 18:59") + 59));
    CHECK_FALSE(AutoModeLight(Clock("2026-12-12 19:00")));
    CHECK_FALSE(AutoModeLight(Clock("2026-12-12 00:00")));
    CHECK_FALSE(AutoModeLight(Clock("2026-12-12 23:59") + 59));
    CHECK_FALSE(AutoModeLight(-1));
    CHECK_FALSE(AutoModeLight(0));
    CHECK(AutoModeLight(7 * 3600 - 86400 * 3));
    CHECK_FALSE(AutoModeLight(7 * 3600 - 1 - 86400 * 3));

    // The bar has one format (24 hours, no key to change it), so the rule is read off the text it
    // shows: light exactly when that text is 07:00 to 18:59, for every minute of a day.
    const int64_t midnight = Clock("2026-12-12 00:00");
    for (int64_t minute = 0; minute < 24 * 60; ++minute)
    {
        const std::string shown = ClockTime(midnight + minute * 60);
        CHECK(AutoModeLight(midnight + minute * 60) == (shown >= "07:00" && shown < "19:00"));
    }
}

TEST_CASE("bar clock texts in 12 hours", "[bar]")
{
    CHECK(ClockText(Clock("2026-11-30 09:41"), true) == "Mon 30 Nov  9:41 AM");
    CHECK(ClockText(Clock("2026-11-30 00:05"), true) == "Mon 30 Nov  12:05 AM");
    CHECK(ClockText(Clock("2026-11-30 12:00"), true) == "Mon 30 Nov  12:00 PM");
    CHECK(ClockText(Clock("2026-11-30 23:59"), true) == "Mon 30 Nov  11:59 PM");
    CHECK(ClockTime(Clock("2026-11-30 13:07"), true) == "1:07 PM");
    CHECK(ClockTime(Clock("2026-11-30 13:07"), false) == "13:07");
}

TEST_CASE("bar clock texts", "[bar]")
{
    CHECK(ClockText(Clock("2026-11-30 09:41")) == "Mon 30 Nov  09:41");
    CHECK(ClockText(Clock("2026-11-30T09:41")) == "Mon 30 Nov  09:41");
    CHECK(ClockText(0) == "Thu 1 Jan  00:00");
    CHECK(ClockText(Clock("2024-02-29 23:59")) == "Thu 29 Feb  23:59");
    CHECK(ClockText(Clock("2026-01-04 12:05")) == "Sun 4 Jan  12:05");
    CHECK(ClockText(Clock("2026-01-05 00:00")) == "Mon 5 Jan  00:00");
    CHECK(ClockText(Clock("2000-12-31 18:30")) == "Sun 31 Dec  18:30");
    CHECK(ClockText(Clock("2026-11-30 09:41") + 59) == "Mon 30 Nov  09:41");
    CHECK(ClockText(Clock("2026-11-30 09:41") + 60) == "Mon 30 Nov  09:42");
    CHECK(ClockTime(Clock("2026-11-30 09:41")) == "09:41");
    CHECK(ClockTime(Clock("2026-01-05 00:00")) == "00:00");
    CHECK(ClockDate(Clock("2026-11-30 09:41")) == "Monday 30 November");
    CHECK(ClockDate(Clock("2026-01-04 12:05")) == "Sunday 4 January");

    int64_t seconds = 7;
    for (const char* bad :
         {"09:41", "2026-11-30 9:41", "2026-02-29 10:00", "2026-13-01 00:00", "2026-04-31 00:00",
          "2026-11-30 24:00", "1969-12-31 23:59", "2026/11/30 09:41", "2026-11-30 09:41 "})
    {
        INFO(bad);
        CHECK_FALSE(ParseClock(bad, &seconds));
    }
    CHECK(seconds == 7);

    CHECK(MillisecondsToNextMinute(0) == 60000);
    CHECK(MillisecondsToNextMinute(1) == 59999);
    CHECK(MillisecondsToNextMinute(59999) == 1);
    CHECK(MillisecondsToNextMinute(Clock("2026-11-30 09:41") * 1000 + 30500) == 29500);
    CHECK(ClockTimerMilliseconds(0) == 60000);
    CHECK(ClockTimerMilliseconds(59949) == 51);
    CHECK(ClockTimerMilliseconds(59950) == 50);
    CHECK(ClockTimerMilliseconds(59997) == 50);
    CHECK(ClockTimerMilliseconds(59999) == 50);
}

TEST_CASE("bar view keeps its tiles while nothing drawn changes", "[bar]")
{
    Scene scene;
    scene.App(2, "win", Wire::ShellAppLaunched);
    scene.Window(5, 2, 1);
    scene.Focus(5);
    const Session::Registry registry = MakeRegistry({{"win", "Win"}});
    BarModel bar;
    int64_t clock = Clock("2026-11-30 09:41");
    const auto refresh = [&]
    {
        bar.Update(scene.mirror, registry);
        bar.SetClock(clock);
        bar.Arrange(1024, &BarView::Measure);
    };
    refresh();
    BarView view(bar, {});
    REQUIRE(view.Rebuild());
    const size_t count = view.ChildCount();
    REQUIRE(count > 0);
    const UI::Widget* first = view.ChildAt(0);
    const UI::Widget* last = view.ChildAt(count - 1);

    refresh();
    CHECK_FALSE(view.Rebuild());
    CHECK(view.ChildAt(0) == first);

    // The pills repaint on the same tiles.
    scene.mirror.state.workspace = 2;
    refresh();
    CHECK(view.Rebuild());
    CHECK(view.ChildCount() == count);
    CHECK(view.ChildAt(0) == first);
    CHECK(view.ChildAt(count - 1) == last);
    CHECK_FALSE(view.Rebuild());

    clock += 60;
    refresh();
    CHECK(view.Rebuild());
    REQUIRE(view.ChildCount() == count);
    CHECK(view.ChildAt(count - 1)->Label() == bar.ClockLabel().Bytes());
    CHECK_FALSE(view.Rebuild());
}

TEST_CASE("bar menus with no focused window are the desktop's", "[bar]")
{
    Scene scene;
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({}));
    CHECK(Bytes(bar.AppMenu().title) == "Desktop");
    CHECK(bar.FocusedApp() == 0);
    CHECK(Titles(bar) == std::vector<std::string>{"File", "View", "Window", "Help"});
    CHECK(Labels(bar.AppMenu()) == std::vector<std::string>{"About FeatherOS", "System Settings…"});
    CHECK_FALSE(RowNamed(bar.AppMenu(), "System Settings…").enabled);
    CHECK_FALSE(RowNamed(MenuNamed(bar, "File"), "Open Terminal Here").enabled);
    CHECK_FALSE(RowNamed(MenuNamed(bar, "View"), "Customize Panels…").enabled);
    CHECK(RowNamed(MenuNamed(bar, "Window"), "Minimize All").command == "desktop.show");

    bar.Update(scene.mirror, MakeRegistry({{"terminal", "Terminal"}, {"settings", "Settings"}}));
    CHECK(RowNamed(MenuNamed(bar, "File"), "Open Terminal Here").enabled);
    CHECK(RowNamed(bar.AppMenu(), "System Settings…").enabled);

    // A focused window the shell was not told of is no focus.
    scene.mirror.state.focused_window = 9;
    bar.Update(scene.mirror, MakeRegistry({}));
    CHECK(Bytes(bar.AppMenu().title) == "Desktop");
}

TEST_CASE("bar menus of an app without its own list are the shell's", "[bar]")
{
    Scene scene;
    scene.App(2, "win", Wire::ShellAppLaunched);
    scene.Window(5, 2, 2);
    scene.Focus(5);
    const Session::Registry registry = MakeRegistry({{"win", "Win"}});
    BarModel bar;
    bar.Update(scene.mirror, registry);
    CHECK(bar.FocusedApp() == 2);
    CHECK(Bytes(bar.AppMenu().title) == "Win");
    CHECK(Labels(bar.AppMenu()) ==
          std::vector<std::string>{"About Win", "-", "Hide", "Minimize", "Quit Win"});
    CHECK(Titles(bar) == std::vector<std::string>{"File", "Edit", "Window", "Help"});
    CHECK_FALSE(RowNamed(MenuNamed(bar, "File"), "New Window").enabled);
    CHECK(Bytes(RowNamed(MenuNamed(bar, "File"), "Close Window").keys) == "Super+W");
    CHECK(Labels(MenuNamed(bar, "Edit")) ==
          std::vector<std::string>{"Undo", "-", "Cut", "Copy", "Paste"});
    for (const BarRow& row : MenuNamed(bar, "Edit").rows)
    {
        CHECK_FALSE(row.enabled);
    }
    CHECK(Labels(MenuNamed(bar, "Window")) ==
          std::vector<std::string>{"Minimize", "Maximize", "-", "[Snap to]", "Left half",
                                   "Right half", "Top left", "Top right", "Bottom left",
                                   "Bottom right", "-", "[Move to]", "Workspace 1", "Workspace 2",
                                   "Workspace 3", "Workspace 4", "-", "Close"});
    CHECK(RowNamed(MenuNamed(bar, "Window"), "Workspace 2").checked);
    CHECK_FALSE(RowNamed(MenuNamed(bar, "Window"), "Workspace 1").checked);
    CHECK(RowNamed(MenuNamed(bar, "Window"), "Workspace 3").argument == 3);
    CHECK(Bytes(RowNamed(MenuNamed(bar, "Window"), "Workspace 3").keys).empty());
    CHECK(RowNamed(MenuNamed(bar, "Window"), "Bottom right").argument == 7);
    CHECK(Labels(MenuNamed(bar, "Help")) ==
          std::vector<std::string>{"Win Help", "Keyboard Shortcuts"});
    CHECK(RowNamed(MenuNamed(bar, "Help"), "Keyboard Shortcuts").enabled);
    CHECK(RowNamed(MenuNamed(bar, "Help"), "Keyboard Shortcuts").command == "help.shortcuts");

    // Maximized, opening windows, not answering.
    scene.Window(5, 2, 2, 1);
    scene.App(2, "win",
              Wire::ShellAppLaunched | Wire::ShellAppOpensWindows | Wire::ShellAppUnresponsive);
    bar.Update(scene.mirror, registry);
    CHECK(RowNamed(MenuNamed(bar, "Window"), "Restore").command == "window.restore");
    CHECK(RowNamed(MenuNamed(bar, "File"), "New Window").enabled);
    CHECK(Labels(bar.AppMenu()).back() == "Force Quit Win");

    // A program that was not launched is named by its id, never by the registry (D10).
    scene.App(2, "win", 0);
    bar.Update(scene.mirror, registry);
    CHECK(Bytes(bar.AppMenu().title) == "win");
}

TEST_CASE("bar menus of an app with its own list come before Window and Help", "[bar]")
{
    Scene scene;
    scene.App(3, "notes", Wire::ShellAppLaunched | Wire::ShellAppHasMenus);
    scene.Window(7, 3, 1);
    scene.Focus(7);
    scene.Menus(3, {{"File", {"Open\tCtrl+O", "-", "!Save\tCtrl+S"}}, {"Format", {"Bold"}}});
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({{"notes", "Notes"}}));
    CHECK(Titles(bar) == std::vector<std::string>{"File", "Format", "Window", "Help"});
    const BarMenu& file = MenuNamed(bar, "File");
    CHECK(file.from_app);
    CHECK(Labels(file) == std::vector<std::string>{"Open", "-", "Save"});
    CHECK(Bytes(file.rows[0].keys) == "Ctrl+O");
    CHECK(file.rows[0].enabled);
    CHECK(file.rows[0].command == BarCommandAppItem);
    CHECK(file.rows[0].argument == 1);
    CHECK_FALSE(file.rows[2].enabled);
    CHECK(file.rows[2].argument == 2);
    CHECK_FALSE(MenuNamed(bar, "Window").from_app);

    // The focus moves to the desktop: the app's list stays the app's, the bar shows the desktop.
    scene.Focus(0);
    bar.Update(scene.mirror, MakeRegistry({}));
    CHECK(Titles(bar) == std::vector<std::string>{"File", "View", "Window", "Help"});
}

TEST_CASE("bar workspaces follow the state and the windows", "[bar]")
{
    Scene scene;
    scene.mirror.state.workspace = 3;
    scene.mirror.state.workspace_count = 5;
    scene.App(2, "a", 0);
    scene.Window(4, 2, 2);
    scene.Window(5, 2, 5);
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({}));
    CHECK(bar.Workspace() == 3);
    CHECK(bar.WorkspaceCount() == 5);
    CHECK_FALSE(bar.Occupied(1));
    CHECK(bar.Occupied(2));
    CHECK_FALSE(bar.Occupied(3));
    CHECK(bar.Occupied(5));
    CHECK_FALSE(bar.Occupied(6));
    CHECK(BarPillsWidth(4) == 65);
    CHECK(BarPillsWidth(0) == 14);
    CHECK(BarPillsWidth(30) == 9 * 14 + 8 * 3);

    scene.mirror.state.workspace_count = 40;
    bar.Update(scene.mirror, MakeRegistry({}));
    CHECK(bar.WorkspaceCount() == BarMaxWorkspaces);
}

TEST_CASE("bar item places at 1024 px", "[bar]")
{
    Scene scene;
    scene.App(2, "win", Wire::ShellAppLaunched);
    scene.Window(5, 2, 1);
    scene.Focus(5);
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({{"win", "Win"}}));
    bar.SetClock(Clock("2026-11-30 09:41"));
    bar.Arrange(1024, &Measure);
    std::vector<std::string> places;
    for (const BarItem& item : bar.Items())
    {
        places.push_back(std::to_string(static_cast<int>(item.kind)) + " " +
                         std::to_string(item.rect.x) + "," + std::to_string(item.rect.y) + " " +
                         std::to_string(item.rect.width) + "x" + std::to_string(item.rect.height));
    }
    // The prototype's numbers: feather 6+17+6 at the padding, gap 2; text items padded 8 and 8;
    // status gap 1 ending 6 before the edge; the pills 4 x 14 and 3 x 3.
    CHECK(places == std::vector<std::string>{
                        "0 6,2 29x24",
                        "1 37,2 40x24",
                        "2 79,2 38x24",
                        "2 119,2 39x24",
                        "2 160,2 67x24",
                        "2 229,2 45x24",
                        "3 0,2 0x24",
                        "4 583,2 32x24",
                        "5 616,2 81x24",
                        "6 698,2 77x24",
                        "11 0,2 0x24",
                        "7 776,2 32x24",
                        "8 809,2 32x24",
                        "9 842,2 32x24",
                        "10 875,2 143x24",
                    });
    CHECK(bar.LeftOut() == 0);
    CHECK(bar.ItemAt(6, 2) == 0);
    CHECK(bar.ItemAt(5, 2) == NoBarItem);
    CHECK(bar.ItemAt(20, 1) == NoBarItem);
    CHECK(bar.ItemAt(20, 26) == NoBarItem);
}

TEST_CASE("bar titles that do not fit are left out from the right at 600 to 1920 px", "[bar]")
{
    Scene scene;
    scene.App(3, "long", Wire::ShellAppLaunched | Wire::ShellAppHasMenus);
    scene.Window(7, 3, 1);
    scene.Focus(7);
    std::vector<std::pair<std::string, std::vector<std::string>>> menus;
    for (int number = 1; number <= 12; ++number)
    {
        menus.push_back({"A rather long menu title " + std::to_string(number), {"Item"}});
    }
    scene.Menus(3, menus);
    const Session::Registry registry = MakeRegistry({});
    for (const auto& measure : {BarMeasure(&FixedMeasure), BarMeasure(&Measure)})
    {
        BarModel bar;
        bar.Update(scene.mirror, registry);
        bar.SetClock(Clock("2026-11-30 09:41"));
        for (int32_t width = 600; width <= 1920; width += 8)
        {
            bar.Arrange(width, measure);
            CheckOverflow(bar, width);
        }
        bar.Arrange(600, measure);
        CHECK(bar.LeftOut() > 0);
        CHECK(bar.Items()[0].shown);
        bar.Arrange(1920, measure);
        CHECK(bar.LeftOut() > 0);
    }

    // One title as long as the wire allows does not fit at 600 and does not cut the status.
    scene.Menus(3, {{std::string(Wire::MenuTextLength - 1, 'W'), {"Item"}}, {"Short", {"Item"}}});
    BarModel bar;
    bar.Update(scene.mirror, registry);
    bar.Arrange(600, &Measure);
    CheckOverflow(bar, 600);
    CHECK_FALSE(bar.Items()[2].shown);
    CHECK_FALSE(bar.Items()[3].shown);

    // The desktop's few titles fit everywhere.
    scene.Focus(0);
    bar.Update(scene.mirror, registry);
    for (int32_t width = 800; width <= 1920; width += 40)
    {
        bar.Arrange(width, &Measure);
        CheckOverflow(bar, width);
        CHECK(bar.LeftOut() == 0);
    }
}

TEST_CASE("bar sheets in dusk and the light high-contrast theme", "[bar]")
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
    struct Cell
    {
        std::string name;
        int32_t width;
        uint32_t focus;
        int32_t hover_x;
    };
    // The desktop; an app at 1024 px with the pointer on its second title; a long list at 600 px.
    const std::vector<Cell> cells = {
        {"desktop", 1024, 0, -1}, {"app", 1024, 5, 0}, {"long", 600, 7, -1}};
    std::vector<UITest::SheetCell> sheet;
    for (const Cell& cell : cells)
    {
        sheet.push_back(
            {cell.name,
             {cell.width, BarHeight},
             [cell](UITest::Driver& driver)
             {
                 auto scene = std::make_unique<Scene>();
                 scene->mirror.state.workspace = 2;
                 scene->App(2, "win", Wire::ShellAppLaunched);
                 scene->Window(5, 2, 2);
                 scene->Window(6, 2, 3);
                 scene->App(3, "long", Wire::ShellAppLaunched | Wire::ShellAppHasMenus);
                 scene->Window(7, 3, 2);
                 std::vector<std::pair<std::string, std::vector<std::string>>> menus;
                 for (int number = 1; number <= 12; ++number)
                 {
                     menus.push_back({"Menu title " + std::to_string(number), {"Item"}});
                 }
                 scene->Menus(3, menus);
                 scene->Focus(cell.focus);
                 auto bar = std::make_shared<BarModel>();
                 bar->Update(scene->mirror, MakeRegistry({{"win", "Win"}}));
                 bar->SetClock(Clock("2026-11-30 09:41"));
                 bar->SetCpu(18);
                 bar->SetNetworkUp(true);
                 bar->Arrange(cell.width, &BarView::Measure);
                 // The callback holds the model the view refers to for as long as the view.
                 auto view = std::make_unique<BarView>(*bar, BarView::Callbacks{[bar] {}});
                 view->Rebuild();
                 driver.window.GetRoot().SetContent(std::move(view));
                 driver.window.GetRoot().Layout();
                 if (cell.hover_x >= 0)
                 {
                     const BarRect& title = bar->Items()[3].rect;
                     driver.Enter(title.x + 4, 12);
                     driver.Move(title.x + 5, 12);
                 }
             }});
    }
    static const uint32_t BarSheetPins[] = {0x538e251d, 0x731cd6e2};
    const UI::ThemeId themes[] = {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight};
    for (size_t index = 0; index < 2; ++index)
    {
        const UI::Theme& theme = UI::BaseTheme(themes[index]);
        const FeatherOS::Graphics::Surface picture = UITest::RenderSheet(theme, sheet, 1);
        INFO("theme " << theme.name);
        const char* dump = std::getenv("FEATHEROS_UI_DUMP");
        if (dump != nullptr && dump[0] != '\0')
        {
            UITest::WritePng(
                std::filesystem::path(dump) / ("bar-" + std::to_string(index) + ".png"), picture);
        }
        CHECK(picture.Checksum() == BarSheetPins[index]);
    }
}

TEST_CASE("bar at 200%: the zone, the items and the pills are twice as large", "[bar][scale]")
{
    CHECK(BarView::Placement(2000).exclusive == 2 * BarView::Placement().exclusive);
    CHECK(BarPillsWidth(3, 2000) == 2 * BarPillsWidth(3));
    const Session::Registry registry = MakeRegistry({{"win", "Win"}});
    Scene scene;
    BarModel bar;
    bar.Update(scene.mirror, registry);
    bar.Arrange(2048, [](const Text::Foreign&, bool) { return 80; }, 2000);
    BarModel plain;
    plain.Update(scene.mirror, registry);
    plain.Arrange(1024, [](const Text::Foreign&, bool) { return 40; });
    REQUIRE(bar.Items().size() == plain.Items().size());
    for (size_t index = 0; index < bar.Items().size(); ++index)
    {
        CHECK(bar.Items()[index].rect.x == 2 * plain.Items()[index].rect.x);
        CHECK(bar.Items()[index].rect.width == 2 * plain.Items()[index].rect.width);
        CHECK(bar.Items()[index].rect.height == 2 * plain.Items()[index].rect.height);
    }
}

TEST_CASE("bar customize: the status items follow the list, and a drop reorders it", "[bar]")
{
    Scene scene;
    const Session::Registry registry = MakeRegistry({});
    BarModel bar;
    const auto refresh = [&]
    {
        bar.Update(scene.mirror, registry);
        bar.Arrange(1024, &BarView::Measure);
    };
    const auto shown = [&]
    {
        std::vector<BarItemKind> kinds;
        for (const BarItem& item : bar.Items())
        {
            if (item.shown && item.kind != BarItemKind::Feather &&
                item.kind != BarItemKind::AppName && item.kind != BarItemKind::Title)
            {
                kinds.push_back(item.kind);
            }
        }
        return kinds;
    };
    refresh();
    // No battery: its item is neither shown nor counted as left out.
    std::vector<BarItemKind> without_battery = DefaultBarStatus();
    without_battery.erase(
        std::find(without_battery.begin(), without_battery.end(), BarItemKind::Battery));
    CHECK(shown() == without_battery);
    CHECK(bar.LeftOut() == 0);
    BatteryState battery;
    battery.present = true;
    bar.SetBattery(battery);
    refresh();
    CHECK(shown() == DefaultBarStatus());

    bar.SetStatus({BarItemKind::Clock, BarItemKind::Quill});
    refresh();
    CHECK(shown() == std::vector<BarItemKind>{BarItemKind::Clock, BarItemKind::Quill});
    int32_t clock_x = 0;
    int32_t quill_x = 0;
    for (const BarItem& item : bar.Items())
    {
        clock_x = item.kind == BarItemKind::Clock ? item.rect.x : clock_x;
        quill_x = item.kind == BarItemKind::Quill ? item.rect.x : quill_x;
    }
    CHECK(clock_x < quill_x);

    // Dropped at the far right, at the far left, and over the item's own place.
    CHECK(bar.StatusDropped(BarItemKind::Clock, 1023) ==
          std::vector<BarItemKind>{BarItemKind::Quill, BarItemKind::Clock});
    CHECK(bar.StatusDropped(BarItemKind::Quill, 0) ==
          std::vector<BarItemKind>{BarItemKind::Quill, BarItemKind::Clock});
    CHECK(bar.StatusDropped(BarItemKind::Clock, clock_x) == bar.Status());
    // An item that is not shown stays out.
    CHECK(bar.StatusDropped(BarItemKind::Workspaces, 0) == bar.Status());

    bar.SetStatus({});
    refresh();
    CHECK(shown().empty());
    CHECK(BarStatusKind("notifications") == BarItemKind::Notifications);
    CHECK(BarStatusKind("cpu") == BarItemKind::Cpu);
    CHECK_FALSE(BarStatusKind("sound").has_value());
}

TEST_CASE("bar view: customize mode removes by the cross and reorders by a drag", "[bar]")
{
    Scene scene;
    const Session::Registry registry = MakeRegistry({});
    BarModel bar;
    bar.Update(scene.mirror, registry);
    bar.Arrange(1024, &BarView::Measure);
    std::vector<std::string> heard;
    int32_t dropped_at = 0;
    BarView::Callbacks callbacks;
    callbacks.open = [&](size_t) { heard.push_back("open"); };
    callbacks.remove = [&](size_t item) { heard.push_back("remove " + std::to_string(item)); };
    callbacks.drop = [&](size_t item, int32_t x)
    {
        heard.push_back("drop " + std::to_string(item));
        dropped_at = x;
    };
    BarView view(bar, std::move(callbacks));
    view.Rebuild();
    view.Arrange({0, 0, 1024, BarHeight});
    size_t clock = 0;
    for (size_t index = 0; index < bar.Items().size(); ++index)
    {
        clock = bar.Items()[index].kind == BarItemKind::Clock ? index : clock;
    }
    UI::Widget* tile = view.TileOf(clock);
    REQUIRE(tile != nullptr);
    const auto pointer = [](UI::PointerKind kind, int32_t x, int32_t y)
    {
        UI::PointerEvent event;
        event.kind = kind;
        event.position = {x, y};
        return event;
    };
    const int32_t width = tile->Bounds().width;

    view.SetEditing(true);
    tile->OnPointer(pointer(UI::PointerKind::Press, 4, 12));
    tile->OnPointer(pointer(UI::PointerKind::Release, 4, 12));
    CHECK(heard.empty());
    tile->OnPointer(pointer(UI::PointerKind::Press, width - 2, 2));
    tile->OnPointer(pointer(UI::PointerKind::Release, width - 2, 2));
    CHECK(heard == std::vector<std::string>{"remove " + std::to_string(clock)});

    heard.clear();
    tile->OnPointer(pointer(UI::PointerKind::Press, 4, 12));
    tile->OnPointer(pointer(UI::PointerKind::Move, -60, 12));
    tile->OnPointer(pointer(UI::PointerKind::Release, -60, 12));
    CHECK(heard == std::vector<std::string>{"drop " + std::to_string(clock)});
    CHECK(dropped_at == tile->Bounds().x - 60);

    // Outside the mode a press opens as before.
    heard.clear();
    view.SetEditing(false);
    tile->OnPointer(pointer(UI::PointerKind::Press, 4, 12));
    CHECK(heard == std::vector<std::string>{"open"});
}

TEST_CASE("bar: the titles that do not fit are in the overflow menu, each under its title", "[bar]")
{
    Scene scene;
    scene.App(3, "long", Wire::ShellAppLaunched | Wire::ShellAppHasMenus);
    scene.Window(7, 3, 1);
    std::vector<std::pair<std::string, std::vector<std::string>>> menus;
    for (int number = 1; number <= 8; ++number)
    {
        menus.push_back(
            {"Menu title " + std::to_string(number), {"Item " + std::to_string(number)}});
    }
    scene.Menus(3, menus);
    scene.Focus(7);
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({{"long", "Long"}}));
    bar.SetClock(Clock("2026-11-30 09:41"));
    bar.Arrange(700, FixedMeasure);
    const std::vector<BarRow>& rows = bar.OverflowMenu().rows;
    std::vector<std::string> headers;
    for (const BarRow& row : rows)
    {
        if (row.kind == BarRowKind::Header)
        {
            headers.emplace_back(row.label.Bytes());
        }
    }
    for (const BarItem& item : bar.Items())
    {
        if (item.kind == BarItemKind::Title && !item.shown)
        {
            const std::string title(bar.Menus()[item.menu].title.Bytes());
            CHECK(std::count(headers.begin(), headers.end(), title) >= 1);
        }
    }
    CHECK(std::count(headers.begin(), headers.end(), "Help") == 1);
    CHECK(bar.LeftOut() > 0);
    bool overflow = false;
    for (size_t index : bar.MenuItems())
    {
        if (bar.Items()[index].kind == BarItemKind::Overflow)
        {
            overflow = true;
            CHECK(bar.MenuOf(index) == &bar.OverflowMenu());
        }
    }
    CHECK(overflow);
    bar.Arrange(1920, FixedMeasure);
    CHECK(bar.OverflowMenu().rows.empty());
}

TEST_CASE("bar: workspaces hides only when the overflow menu does not fit beside the app's name",
          "[bar]")
{
    Scene scene;
    scene.App(2, "win", Wire::ShellAppLaunched);
    scene.Window(5, 2, 1);
    scene.Focus(5);
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({{"win", "Win"}}));
    bar.SetClock(Clock("2026-11-30 09:41"));
    const auto shown = [&bar](BarItemKind kind)
    {
        for (const BarItem& item : bar.Items())
        {
            if (item.kind == kind)
            {
                return item.shown;
            }
        }
        return false;
    };
    int32_t width = 800;
    for (; width > 100; --width)
    {
        bar.Arrange(width, FixedMeasure);
        if (!shown(BarItemKind::Workspaces))
        {
            break;
        }
    }
    REQUIRE(width > 100);
    // At the widest width that hides it, the status had no room beside the name and the menu.
    bar.Arrange(width + 1, FixedMeasure);
    CHECK(shown(BarItemKind::Workspaces));
    CHECK(shown(BarItemKind::AppName));
    CHECK(shown(BarItemKind::Overflow));
    bar.Arrange(width, FixedMeasure);
    CHECK(shown(BarItemKind::Clock));
    CHECK(shown(BarItemKind::Notifications));
    CHECK(shown(BarItemKind::Quill));
}

TEST_CASE("bar: the CPU share is the busy time of all CPUs between two samples", "[bar]")
{
    CHECK(CpuPercent({1000, 0, 4}, {2000, 720, 4}) == 18);
    CHECK(CpuPercent({1000, 0, 1}, {2000, 2000, 1}) == 100);
    CHECK(CpuPercent({1000, 500, 2}, {1000, 600, 2}) == -1);
    CHECK(CpuPercent({1000, 500, 2}, {2000, 400, 2}) == -1);
    CHECK(CpuPercent({1000, 0, 2}, {2000, 0, 0}) == -1);
    CHECK(CpuText(-1) == "--%");
    CHECK(CpuText(7) == "7%");
}

TEST_CASE("bar: CPU, then network, then workspaces give way, and the item keeps its width", "[bar]")
{
    Scene scene;
    scene.App(2, "win", Wire::ShellAppLaunched);
    scene.Window(5, 2, 1);
    scene.Focus(5);
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({{"win", "Win"}}));
    bar.SetClock(Clock("2026-11-30 09:41"));
    const auto item = [&bar](BarItemKind kind)
    {
        for (const BarItem& each : bar.Items())
        {
            if (each.kind == kind)
            {
                return each;
            }
        }
        return BarItem{};
    };
    bar.SetCpu(5);
    bar.Arrange(1024, FixedMeasure);
    const int32_t narrow = item(BarItemKind::Cpu).rect.width;
    bar.SetCpu(100);
    bar.Arrange(1024, FixedMeasure);
    CHECK(item(BarItemKind::Cpu).rect.width == narrow);
    std::vector<BarItemKind> gone;
    for (int32_t width = 1024; width > 100; --width)
    {
        bar.Arrange(width, FixedMeasure);
        for (BarItemKind kind : {BarItemKind::Cpu, BarItemKind::Network, BarItemKind::Workspaces})
        {
            if (!item(kind).shown && std::find(gone.begin(), gone.end(), kind) == gone.end())
            {
                gone.push_back(kind);
            }
        }
        CHECK(item(BarItemKind::Clock).shown);
    }
    CHECK(gone == std::vector<BarItemKind>{BarItemKind::Cpu, BarItemKind::Network,
                                           BarItemKind::Workspaces});
}

TEST_CASE("bar: the workspaces list counts the windows of each", "[bar]")
{
    Scene scene;
    scene.mirror.state.workspace = 2;
    scene.mirror.state.workspace_count = 3;
    scene.App(2, "a", 0);
    scene.Window(4, 2, 2);
    scene.Window(5, 2, 2);
    scene.Window(6, 2, 3);
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({}));
    const BarMenu menu = bar.WorkspaceMenu();
    CHECK(Labels(menu) ==
          std::vector<std::string>{"Workspace 1 · 0 windows", "Workspace 2 · 2 windows",
                                   "Workspace 3 · 1 window", "-", "Remove Workspace 2", "Workspace Settings…"});
    CHECK(menu.rows[1].checked);
    CHECK_FALSE(menu.rows[0].checked);
    CHECK(menu.rows[2].command == "workspace.go");
    CHECK(menu.rows[2].argument == 3);
    CHECK(menu.rows.back().command == BarCommandWorkspaceSettings);
    CHECK(menu.rows[4].command == "workspace.remove");
    CHECK(menu.rows[4].argument == 2);
    CHECK(menu.rows[4].enabled);
}

TEST_CASE("bar: the last workspace cannot be removed from the list", "[bar]")
{
    Scene scene;
    scene.mirror.state.workspace = 1;
    scene.mirror.state.workspace_count = 1;
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({}));
    const BarMenu menu = bar.WorkspaceMenu();
    REQUIRE(menu.rows.size() == 4);
    CHECK(menu.rows[2].command == "workspace.remove");
    CHECK_FALSE(menu.rows[2].enabled);
}

TEST_CASE("bar: /proc/battery parses to a percent, charging and discharging", "[bar][battery]")
{
    CHECK_FALSE(ParseBattery("absent\n").present);
    CHECK_FALSE(ParseBattery("").present);
    CHECK_FALSE(ParseBattery("ac 1\nbattery 0 present 0 state unknown percent 0\n").present);

    const BatteryState discharging = ParseBattery(
        "ac 0\nbattery 0 present 1 state discharging percent 87 remaining_mwh 40000 full_mwh "
        "46000 rate_mw 9000 voltage_mv 11500\n");
    CHECK(discharging.present);
    CHECK(discharging.percent == 87);
    CHECK(discharging.discharging);
    CHECK_FALSE(discharging.charging);
    CHECK_FALSE(discharging.ac);
    CHECK(BatteryText(discharging) == "87%");
    CHECK(BatteryName(discharging) == "Battery 87%, on battery");

    const BatteryState charging =
        ParseBattery("ac 1\nbattery 0 present 1 state charging percent 50 remaining_mwh 0 "
                     "full_mwh 0 rate_mw 0 voltage_mv 0\n");
    CHECK(charging.charging);
    CHECK(charging.ac);
    CHECK(charging.percent == 50);
    CHECK(BatteryName(charging) == "Battery 50%, charging");
    CHECK(BatteryCueOf(charging) == BatteryCue::Charging);
    CHECK(BatteryCueOf(discharging) == BatteryCue::None);
    BatteryState held = charging;
    held.charging = false;
    CHECK(BatteryCueOf(held) == BatteryCue::PluggedIn);
    CHECK(BatteryName(held) == "Battery 50%, plugged in");
    CHECK(BatteryCueOf(BatteryState{}) == BatteryCue::None);
    BatteryState idle = discharging;
    idle.discharging = false;
    CHECK(BatteryName(idle) == "Battery 87%, on battery");

    // Two batteries add up by energy, and one that discharges makes the pair discharge.
    const BatteryState both = ParseBattery(
        "ac 0\nbattery 0 present 1 state discharging percent 10 remaining_mwh 1000 full_mwh "
        "10000\nbattery 1 present 1 state charging percent 100 remaining_mwh 9000 full_mwh "
        "10000\n");
    CHECK(both.percent == 50);
    CHECK(both.discharging);
    CHECK_FALSE(both.charging);

    const BatteryState unknown =
        ParseBattery("ac 1\nbattery 0 present 1 state unknown percent junk\n");
    CHECK(unknown.present);
    CHECK(unknown.percent == -1);
    CHECK(BatteryText(unknown) == "--%");
}

TEST_CASE("bar: the battery is low at 15% and under, on the battery only", "[bar][battery]")
{
    BatteryState state;
    state.present = true;
    state.discharging = true;
    state.percent = 15;
    CHECK(BatteryLow(state));
    state.percent = 16;
    CHECK_FALSE(BatteryLow(state));
    state.percent = 5;
    state.discharging = false;
    CHECK_FALSE(BatteryLow(state));
    state.discharging = true;
    state.percent = -1;
    CHECK_FALSE(BatteryLow(state));
}

TEST_CASE("bar: --battery fixes a battery", "[bar][battery]")
{
    BatteryState state;
    REQUIRE(ParseBatteryFixed("87", &state));
    CHECK(state.present);
    CHECK(state.percent == 87);
    CHECK_FALSE(state.charging);
    REQUIRE(ParseBatteryFixed("12:discharging", &state));
    CHECK(BatteryLow(state));
    REQUIRE(ParseBatteryFixed("40:charging", &state));
    CHECK(state.charging);
    CHECK(state.ac);
    REQUIRE(ParseBatteryFixed("100:full", &state));
    CHECK(state.ac);
    CHECK_FALSE(state.charging);
    for (const char* bad : {"", "101", "x", "5:flat", ":full", "-1"})
    {
        CHECK_FALSE(ParseBatteryFixed(bad, &state));
    }
}

TEST_CASE(
    "bar: the battery item is hidden without a battery and has room for the cue only with one",
    "[bar][battery]")
{
    Scene scene;
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({}));
    bar.SetClock(Clock("2026-11-30 09:41"));
    CHECK(BarStatusKind("battery") == BarItemKind::Battery);
    CHECK(std::string(BarStatusName(BarItemKind::Battery)) == "battery");
    std::vector<BarItemKind> status = bar.Status();
    CHECK(std::find(status.begin(), status.end(), BarItemKind::Battery) != status.end());
    const auto item = [&bar]
    {
        for (const BarItem& each : bar.Items())
        {
            if (each.kind == BarItemKind::Battery)
            {
                return each;
            }
        }
        return BarItem{};
    };
    bar.Arrange(1024, FixedMeasure);
    CHECK_FALSE(item().shown);

    BatteryState state;
    state.present = true;
    state.percent = 5;
    bar.SetBattery(state);
    bar.Arrange(1024, FixedMeasure);
    REQUIRE(item().shown);
    const int32_t width = item().rect.width;
    state.percent = 100;
    bar.SetBattery(state);
    bar.Arrange(1024, FixedMeasure);
    CHECK(item().rect.width == width);
    state.ac = true;
    state.charging = true;
    bar.SetBattery(state);
    bar.Arrange(1024, FixedMeasure);
    CHECK(item().rect.width > width);
    CHECK(bar.BatteryLabel().Bytes() == "100%");
    state.ac = false;
    state.charging = false;
    bar.SetBattery(state);
    bar.Arrange(1024, FixedMeasure);
    CHECK(item().rect.width == width);
    for (const BarItem& each : bar.Items())
    {
        if (each.kind == BarItemKind::Cpu)
        {
            CHECK(each.rect.width == width);
            CHECK(each.rect.x < item().rect.x);
        }
    }

    // It gives way after the CPU item and before the network item.
    std::vector<BarItemKind> gone;
    for (int32_t narrow = 1024; narrow > 100; --narrow)
    {
        bar.Arrange(narrow, FixedMeasure);
        for (const BarItem& each : bar.Items())
        {
            if ((each.kind == BarItemKind::Cpu || each.kind == BarItemKind::Battery ||
                 each.kind == BarItemKind::Network) &&
                !each.shown && std::find(gone.begin(), gone.end(), each.kind) == gone.end())
            {
                gone.push_back(each.kind);
            }
        }
    }
    CHECK(gone ==
          std::vector<BarItemKind>{BarItemKind::Cpu, BarItemKind::Battery, BarItemKind::Network});
}

TEST_CASE("bar: the battery item is narrower without the percentage and grows back",
          "[bar][battery]")
{
    Scene scene;
    BarModel bar;
    bar.Update(scene.mirror, MakeRegistry({}));
    bar.SetClock(Clock("2026-11-30 09:41"));
    CHECK(bar.BatteryPercent());
    BatteryState state;
    state.present = true;
    state.percent = 80;
    bar.SetBattery(state);
    const auto width = [&bar]
    {
        bar.Arrange(1024, FixedMeasure);
        for (const BarItem& each : bar.Items())
        {
            if (each.kind == BarItemKind::Battery)
            {
                REQUIRE(each.shown);
                return each.rect.width;
            }
        }
        return int32_t{0};
    };
    const int32_t with_text = width();
    bar.SetBatteryPercent(false);
    CHECK_FALSE(bar.BatteryPercent());
    const int32_t without = width();
    CHECK(without < with_text);
    CHECK(without > 0);
    state.ac = true;
    state.charging = true;
    bar.SetBattery(state);
    CHECK(width() > without);
    bar.SetBatteryPercent(true);
    state.ac = false;
    state.charging = false;
    bar.SetBattery(state);
    CHECK(width() == with_text);
}
