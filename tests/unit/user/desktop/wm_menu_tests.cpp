#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wm/menu.h"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace Wm = FeatherOS::Desktop::Wm;
using Wm::Menu;
using Wm::MenuAction;
using Wm::MenuContext;
using Wm::MenuItem;
using Wm::Rectangle;
using Wm::Size;
using Wm::Zone;

namespace
{

constexpr Size Screen{1024, 768};

std::vector<std::string> Texts(const std::vector<MenuItem>& items)
{
    std::vector<std::string> texts;
    for (const MenuItem& item : items)
    {
        texts.push_back(item.kind == MenuItem::Kind::Separator ? "-" : item.text);
    }
    return texts;
}

MenuContext Context(uint32_t count = 4, uint32_t workspace = 1, Zone zone = Zone::None,
                    bool unresponsive = false)
{
    MenuContext context;
    context.zone = zone;
    context.workspace = workspace;
    context.workspace_count = count;
    context.unresponsive = unresponsive;
    return context;
}

Menu Opened(const MenuContext& context, bool keyboard = false, Size output = Screen)
{
    Menu menu;
    menu.Open(7, context, keyboard, output);
    return menu;
}

} // namespace

TEST_CASE("the rows are the prototype's windowItems", "[wm][menu]")
{
    const std::vector<MenuItem> items = Menu::WindowItems(Context(3, 2));
    CHECK(Texts(items) ==
          std::vector<std::string>{"Minimize", "Maximize", "-", "Snap to", "Left half",
                                   "Right half", "Top left", "Top right", "Bottom left",
                                   "Bottom right", "-", "Move to", "Workspace 1", "Workspace 2",
                                   "Workspace 3", "-", "Close"});
    CHECK(items[0].shortcut == "Super+M");
    CHECK(items[1].shortcut == "Super+\xE2\x86\x91");
    CHECK(items[4].shortcut == "Super+\xE2\x86\x90");
    CHECK(items[5].shortcut == "Super+\xE2\x86\x92");
    CHECK(items[6].shortcut.empty());
    CHECK(items[3].kind == MenuItem::Kind::Header);
    CHECK(items[11].kind == MenuItem::Kind::Header);
    CHECK(items[14].shortcut == "Super+Shift+3");
    CHECK(items[16].shortcut == "Super+W");
    CHECK(items[16].action == MenuAction::Close);
    CHECK(items[0].icon == Wm::MenuIcon::Minimize);
    CHECK(items[1].icon == Wm::MenuIcon::Maximize);
    CHECK(items[16].icon == Wm::MenuIcon::Close);
}

TEST_CASE("every row's action and zone", "[wm][menu]")
{
    const std::vector<MenuItem> items = Menu::WindowItems(Context());
    CHECK(items[0].action == MenuAction::Minimize);
    const Zone zones[] = {Zone::None, Zone::Max, Zone::None, Zone::None, Zone::Left,
                          Zone::Right, Zone::TopLeft, Zone::TopRight, Zone::BottomLeft,
                          Zone::BottomRight};
    for (size_t index = 1; index < 10; ++index)
    {
        if (items[index].kind != MenuItem::Kind::Action)
        {
            continue;
        }
        CHECK(items[index].action == MenuAction::Snap);
        CHECK(items[index].zone == zones[index]);
    }
    for (size_t index = 12; index < 16; ++index)
    {
        CHECK(items[index].action == MenuAction::MoveToWorkspace);
        CHECK(items[index].workspace == index - 11);
    }
}

TEST_CASE("Maximize becomes Restore in a maximized window and nothing else changes", "[wm][menu]")
{
    const std::vector<MenuItem> plain = Menu::WindowItems(Context(4, 1, Zone::None));
    const std::vector<MenuItem> maximized = Menu::WindowItems(Context(4, 1, Zone::Max));
    CHECK(plain[1].text == "Maximize");
    CHECK(maximized[1].text == "Restore");
    CHECK(maximized[1].action == MenuAction::Snap);
    CHECK(maximized[1].zone == Zone::Max);
    // A window in another zone still offers Maximize.
    CHECK(Menu::WindowItems(Context(4, 1, Zone::Left))[1].text == "Maximize");
    CHECK(plain.size() == maximized.size());
}

TEST_CASE("one check item per workspace, ticked at the window's own", "[wm][menu]")
{
    for (uint32_t count = 1; count <= 9; ++count)
    {
        for (uint32_t workspace = 1; workspace <= count; ++workspace)
        {
            const std::vector<MenuItem> items = Menu::WindowItems(Context(count, workspace));
            uint32_t found = 0;
            for (const MenuItem& item : items)
            {
                if (item.action != MenuAction::MoveToWorkspace)
                {
                    continue;
                }
                ++found;
                CHECK(item.check);
                CHECK(item.checked == (item.workspace == workspace));
            }
            CHECK(found == count);
        }
    }
    // The count is cut to 1 to 9.
    CHECK(Menu::WindowItems(Context(0)).size() == Menu::WindowItems(Context(1)).size());
    CHECK(Menu::WindowItems(Context(40)).size() == Menu::WindowItems(Context(9)).size());
}

TEST_CASE("Force Quit is the last row, and only for an unresponsive client", "[wm][menu]")
{
    const std::vector<MenuItem> answering = Menu::WindowItems(Context(4, 1, Zone::None, false));
    const std::vector<MenuItem> silent = Menu::WindowItems(Context(4, 1, Zone::None, true));
    CHECK(silent.size() == answering.size() + 1);
    CHECK(silent.back().text == "Force Quit");
    CHECK(silent.back().action == MenuAction::ForceQuit);
    CHECK(silent.back().shortcut.empty());
    for (const MenuItem& item : answering)
    {
        CHECK(item.action != MenuAction::ForceQuit);
    }
    CHECK(Opened(Context(4, 1, Zone::None, true)).HasForceQuit());
    CHECK_FALSE(Opened(Context()).HasForceQuit());
}

TEST_CASE("the box is 517 px high with nine workspaces and 541 with Force Quit", "[wm][menu]")
{
    CHECK(Opened(Context(9)).FullHeight() == 517);
    CHECK(Opened(Context(9, 1, Zone::None, true)).FullHeight() == 541);
    CHECK(Opened(Context(1)).FullHeight() == 517 - 8 * Wm::MenuRowHeight);
    // The height is the rows' plus 2 * (4 + 1).
    Menu menu = Opened(Context(9));
    int32_t rows = 0;
    for (size_t index = 0; index < menu.Items().size(); ++index)
    {
        rows += menu.ItemHeight(index);
    }
    CHECK(menu.FullHeight() == rows + 10);
    CHECK(menu.ItemTop(0) == 0);
    CHECK(menu.ItemTop(menu.Items().size()) == rows);
}

TEST_CASE("it never scrolls at 600 px or more and scrolls below", "[wm][menu]")
{
    for (const int32_t height : {600, 601, 768, 1080})
    {
        const Menu menu = Opened(Context(9, 1, Zone::None, true), false, {1024, height});
        CHECK(menu.ShownHeight() == menu.FullHeight());
    }
    Menu small = Opened(Context(9), true, {1024, 400});
    CHECK(small.ShownHeight() == 400 - Wm::MenuOutputReserve);
    CHECK(small.ShownHeight() < small.FullHeight());
    CHECK(small.Scroll() == 0);
    small.Last();
    // The last row is shown at the bottom of the padding.
    const int32_t inside = small.ShownHeight() - 10;
    const int32_t last = static_cast<int32_t>(small.Items().size()) - 1;
    CHECK(small.Scroll() + inside == small.ItemTop(static_cast<size_t>(last)) +
                                         small.ItemHeight(static_cast<size_t>(last)));
    small.First();
    CHECK(small.Scroll() == 0);
}

TEST_CASE("a hit on a scrolled menu names the row under the pixel", "[wm][menu]")
{
    Menu menu = Opened(Context(9), true, {1024, 300});
    for (int step = 0; step < 14; ++step)
    {
        menu.Next();
    }
    REQUIRE(menu.Scroll() > 0);
    for (int32_t y = 0; y < menu.ShownHeight(); ++y)
    {
        const int row = menu.ItemAt(y);
        if (row < 0)
        {
            continue;
        }
        const int32_t inner = y - 5 + menu.Scroll();
        CHECK(inner >= menu.ItemTop(static_cast<size_t>(row)));
        CHECK(inner < menu.ItemTop(static_cast<size_t>(row)) +
                          menu.ItemHeight(static_cast<size_t>(row)));
    }
}

TEST_CASE("only an action row is hit; headers, separators and the padding are not", "[wm][menu]")
{
    const Menu menu = Opened(Context(2));
    for (int32_t y = -3; y < menu.ShownHeight() + 3; ++y)
    {
        const int row = menu.ItemAt(y);
        if (row >= 0)
        {
            CHECK(menu.Items()[static_cast<size_t>(row)].kind == MenuItem::Kind::Action);
            CHECK(y >= 5);
            CHECK(y < menu.ShownHeight() - 5);
        }
    }
    // The first row starts after the border and the padding.
    CHECK(menu.ItemAt(4) == -1);
    CHECK(menu.ItemAt(5) == 0);
    CHECK(menu.ItemAt(5 + 23) == 0);
    CHECK(menu.ItemAt(5 + 24) == 1);
    // The separator after Maximize, then the header "Snap to".
    CHECK(menu.ItemAt(5 + 48) == -1);
    CHECK(menu.ItemAt(5 + 48 + 8) == -1);
    CHECK(menu.ItemAt(5 + 48 + 9 + 23) == -1);
    CHECK(menu.ItemAt(5 + 48 + 9 + 24) == 4);
    CHECK(menu.ItemAt(menu.ShownHeight() - 5) == -1);
    CHECK(menu.ItemAt(menu.ShownHeight() - 6) >= 0);
}

TEST_CASE("the keys walk over action rows only and wrap", "[wm][menu]")
{
    Menu menu = Opened(Context(2));
    std::vector<int> down;
    for (int step = 0; step < 14; ++step)
    {
        menu.Next();
        down.push_back(menu.Selected());
    }
    // Minimize, Maximize, then past the separator and the header to Left half, ... Workspace 2,
    // Close, and round to the top.
    CHECK(down == std::vector<int>{0, 1, 4, 5, 6, 7, 8, 9, 12, 13, 15, 0, 1, 4});
    for (const int index : down)
    {
        CHECK(menu.Items()[static_cast<size_t>(index)].kind == MenuItem::Kind::Action);
    }
    menu.First();
    CHECK(menu.Selected() == 0);
    menu.Previous();
    CHECK(menu.Selected() == 15);
    menu.Previous();
    CHECK(menu.Selected() == 13);
    menu.Last();
    CHECK(menu.Selected() == 15);
    menu.Next();
    CHECK(menu.Selected() == 0);
}

TEST_CASE("from no selection Down takes the first row and Up the last", "[wm][menu]")
{
    Menu down = Opened(Context(2));
    CHECK(down.Selected() == -1);
    down.Next();
    CHECK(down.Selected() == 0);
    Menu up = Opened(Context(2));
    up.Previous();
    CHECK(up.Selected() == 15);
}

TEST_CASE("Super+F5 opens with the first row selected and a click with none", "[wm][menu]")
{
    CHECK(Opened(Context(), true).Selected() == 0);
    CHECK(Opened(Context(), false).Selected() == -1);
}

TEST_CASE("a header, a separator and a number outside the rows cannot be selected", "[wm][menu]")
{
    Menu menu = Opened(Context(2), true);
    CHECK_FALSE(menu.Select(2));
    CHECK_FALSE(menu.Select(3));
    CHECK_FALSE(menu.Select(11));
    CHECK_FALSE(menu.Select(1000));
    CHECK(menu.Selected() == 0);
    CHECK(menu.Select(8));
    CHECK(menu.Selected() == 8);
    CHECK(menu.Select(-1));
    CHECK(menu.Selected() == -1);
    CHECK(menu.Choice() == Wm::MenuChoice{});
}

TEST_CASE("the choice of a row is its action, zone and workspace", "[wm][menu]")
{
    Menu menu = Opened(Context(3));
    menu.Select(0);
    CHECK(menu.Choice().action == MenuAction::Minimize);
    menu.Select(1);
    CHECK(menu.Choice() == Wm::MenuChoice{MenuAction::Snap, Zone::Max, 0});
    menu.Select(9);
    CHECK(menu.Choice() == Wm::MenuChoice{MenuAction::Snap, Zone::BottomRight, 0});
    menu.Select(14);
    CHECK(menu.Choice() == Wm::MenuChoice{MenuAction::MoveToWorkspace, Zone::None, 3});
    menu.Select(16);
    CHECK(menu.Choice().action == MenuAction::Close);
    CHECK(menu.ChoiceOf(3) == Wm::MenuChoice{});
    CHECK(menu.ChoiceOf(-1) == Wm::MenuChoice{});
    CHECK(menu.ChoiceOf(99) == Wm::MenuChoice{});
}

TEST_CASE("closing forgets the rows and the selection", "[wm][menu]")
{
    Menu menu = Opened(Context(4), true);
    REQUIRE(menu.IsOpen());
    CHECK(menu.Window() == 7);
    menu.Close();
    CHECK_FALSE(menu.IsOpen());
    CHECK(menu.Window() == 0);
    CHECK(menu.Items().empty());
    CHECK(menu.Selected() == -1);
    menu.Open(0, Context(), true, Screen);
    CHECK_FALSE(menu.IsOpen());
}

TEST_CASE("placement: 3 px below the button, 6 px inside the output, 2 px below the bar",
          "[wm][menu]")
{
    const Menu menu = Opened(Context(4));
    const int32_t height = menu.ShownHeight();
    const int32_t width = 220;
    const Rectangle button{100, 40, 26, 24};
    // Free space: the button's left edge, 3 px under it.
    Rectangle box = menu.Place(button, width, 28);
    CHECK(box.x == 100);
    CHECK(box.y == 40 + 24 + 3);
    CHECK(box.width == width);
    CHECK(box.height == height);
    // The four corners of the output.
    box = menu.Place({-50, -50, 26, 24}, width, 28);
    CHECK(box.x == 6);
    CHECK(box.y == 28 + 2);
    box = menu.Place({Screen.width - 10, -50, 26, 24}, width, 28);
    CHECK(box.x == Screen.width - width - 6);
    CHECK(box.y == 30);
    box = menu.Place({-50, Screen.height, 26, 24}, width, 28);
    CHECK(box.x == 6);
    CHECK(box.y == Screen.height - height - 6);
    box = menu.Place({Screen.width, Screen.height, 26, 24}, width, 28);
    CHECK(box.x == Screen.width - width - 6);
    CHECK(box.y == Screen.height - height - 6);
    // A reserved top is respected, a larger one too.
    CHECK(menu.Place({100, 0, 26, 24}, width, 0).y == 24 + 3);
    CHECK(menu.Place({100, -100, 26, 24}, width, 0).y == 2);
    CHECK(menu.Place({100, -100, 26, 24}, width, 70).y == 72);
}

TEST_CASE("a box taller than the output keeps its top inside, the lower bound winning",
          "[wm][menu]")
{
    const Menu menu = Opened(Context(9, 1, Zone::None, true), false, {640, 120});
    const Rectangle box = menu.Place({10, 10, 26, 24}, 200, 28);
    CHECK(box.y == 30);
    CHECK(box.x == 10);
    CHECK(box.height == menu.ShownHeight());
}

TEST_CASE("placement never leaves the output for any anchor", "[wm][menu]")
{
    std::mt19937 random(5);
    for (int round = 0; round < 2000; ++round)
    {
        const Size output{static_cast<int32_t>(500 + random() % 1500),
                          static_cast<int32_t>(300 + random() % 1200)};
        const Menu menu = Opened(Context(1 + random() % 9, 1, Zone::None, random() % 2 != 0),
                                 false, output);
        const int32_t width = 190 + static_cast<int32_t>(random() % 200);
        const int32_t top = static_cast<int32_t>(random() % 60);
        const Rectangle anchor{static_cast<int32_t>(random() % 4000) - 1000,
                               static_cast<int32_t>(random() % 4000) - 1000, 26, 24};
        const Rectangle box = menu.Place(anchor, width, top);
        CHECK(box.x >= 6);
        CHECK(box.x + box.width <= output.width - 6);
        CHECK(box.y >= top + 2);
        if (box.height + top + 2 + 6 <= output.height)
        {
            CHECK(box.y + box.height <= output.height - 6);
        }
    }
}

TEST_CASE("any walk keeps the selection on an action row and the scroll in range",
          "[wm][menu]")
{
    std::mt19937 random(11);
    for (const int32_t height : {260, 400, 700})
    {
        Menu menu = Opened(Context(9, 3, Zone::None, true), false, {1024, height});
        for (int step = 0; step < 3000; ++step)
        {
            switch (random() % 6)
            {
            case 0:
                menu.Next();
                break;
            case 1:
                menu.Previous();
                break;
            case 2:
                menu.First();
                break;
            case 3:
                menu.Last();
                break;
            case 4:
                menu.Select(static_cast<int>(random() % 30) - 3);
                break;
            default:
                menu.SetScroll(static_cast<int32_t>(random() % 600) - 100);
                break;
            }
            const int selected = menu.Selected();
            if (selected >= 0)
            {
                REQUIRE(menu.Items()[static_cast<size_t>(selected)].kind ==
                        MenuItem::Kind::Action);
            }
            const int32_t slack = menu.FullHeight() - menu.ShownHeight();
            REQUIRE(menu.Scroll() >= 0);
            REQUIRE(menu.Scroll() <= slack);
        }
    }
}

TEST_CASE("the menu's rows, padding and placement at 200%", "[wm][menu]")
{
    Menu one;
    Menu two;
    two.SetScale(2000);
    const Size output{2048, 1536};
    one.Open(7, Context(), false, output);
    two.Open(7, Context(), false, output);
    REQUIRE(two.Scale() == 2000);
    CHECK(two.FullHeight() == 2 * one.FullHeight());
    CHECK(two.Inset() == 2 * one.Inset());
    for (size_t index = 0; index < one.Items().size(); ++index)
    {
        CHECK(two.ItemHeight(index) == 2 * one.ItemHeight(index));
        CHECK(two.ItemTop(index) == 2 * one.ItemTop(index));
    }
    for (int index = 0; index < static_cast<int>(one.Items().size()); ++index)
    {
        if (one.ItemHeight(static_cast<size_t>(index)) > 0)
        {
            const int y = one.Inset() + one.ItemTop(static_cast<size_t>(index)) + 1;
            CHECK(two.ItemAt(2 * y) == one.ItemAt(y));
        }
    }
    const Wm::Rectangle anchor{100, 50, 52, 48};
    const Wm::Rectangle at_one = one.Place(anchor, 220, 0);
    const Wm::Rectangle at_two = two.Place(anchor, 440, 0);
    CHECK(at_two.y == anchor.y + anchor.height + 6);
    CHECK(at_one.y == anchor.y + anchor.height + 3);
}
