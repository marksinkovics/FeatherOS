#include <catch2/catch_test_macros.hpp>

#include "user/desktop/session/registry.h"
#include "user/desktop/shell/icons_view.h"
#include "user/desktop/shell/settings.h"

#include <string>
#include <vector>

using namespace FeatherOS;
using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;

TEST_CASE("desk icons: they fit from 720 design pixels", "[desk][icons]")
{
    CHECK(DeskIconsFit(720, 1000));
    CHECK_FALSE(DeskIconsFit(719, 1000));
    CHECK(DeskIconsFit(1440, 2000));
    CHECK_FALSE(DeskIconsFit(1000, 2000));
    CHECK_FALSE(DeskIconsFit(1920, 0));
}

TEST_CASE("desk icons: the layer is a Desktop layer at the top right", "[desk][icons]")
{
    const Wire::SetLayer placement = DeskIconsView::Placement(1000);
    CHECK(Wire::ValidLayer(placement));
    CHECK(placement.layer == Wire::LayerDesktop);
    CHECK(placement.edges == (Wire::EdgeTop | Wire::EdgeRight));
    CHECK(placement.margin[1] == 40);
    CHECK(placement.margin[2] == 14);
    CHECK(placement.exclusive == 0);
    const UI::Size size = DeskIconsView::BufferSize(2000);
    CHECK(size.width == 152);
    CHECK(size.height == 504);
    CHECK(DeskIconsView::IconRect(DeskIcon::Trash, 1000).y == 168);
}

TEST_CASE("desk icons: the root menu's apps need the registry", "[desk][icons]")
{
    Session::Registry registry;
    const std::vector<RootRow> rows = RootMenuRows(registry);
    size_t actions = 0;
    for (const RootRow& row : rows)
    {
        if (row.separator)
        {
            continue;
        }
        ++actions;
        const bool app = row.action <= RootAction::Tasks;
        CHECK(row.enabled == !app);
    }
    CHECK(actions == 6);
    const UI::MenuModel menu = MakeRootMenu(rows, {});
    CHECK(menu.Count() == rows.size());
}

TEST_CASE("desk icons: desktop.icons and desktop.menu are settings", "[desk][icons][settings]")
{
    Settings settings = DefaultSettings();
    CHECK(settings.desktop_icons);
    CHECK(settings.desktop_menu);
    bool changed = false;
    CHECK(SettingAnswer("desktop.icons=off", &settings, &changed) == "desktop.icons=off");
    CHECK(changed);
    CHECK_FALSE(settings.desktop_icons);
    CHECK(SettingAnswer("desktop.menu=maybe", &settings, &changed) == "desktop.menu=");
    CHECK(settings.desktop_menu);
    CHECK(SettingAnswer("desktop.menu", &settings, &changed) == "desktop.menu=on");
    const std::string text = FormatSettings(settings);
    CHECK(text.find("desktop.icons=off\n") != std::string::npos);
    std::vector<std::string> problems;
    const Settings back = ParseSettings(text, DefaultSettings(), &problems);
    CHECK(problems.empty());
    CHECK_FALSE(back.desktop_icons);
}
