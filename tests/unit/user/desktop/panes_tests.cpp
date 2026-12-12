#include <catch2/catch_test_macros.hpp>

#include "user/desktop/settings/panes.h"
#include "user/desktop/shell/results.h"
#include "user/desktop/shell/settings.h"

#include <set>
#include <string>

namespace SP = FeatherOS::Desktop::SettingsPanes;
using namespace FeatherOS::Desktop::Shell;

TEST_CASE("settings T17: the table has the eighteen panes of the design in four groups",
          "[settings][panes]")
{
    const char* const names[] = {
        "Appearance", "Desktop", "Dock",    "Menu Bar", "Workspaces", "Notifications",
        "Display",    "Keyboard", "Mouse",  "Sound",    "Power",      "Disks",
        "Network",    "Sharing", "Users",   "Date & Time", "Services", "About"};
    const std::span<const SP::Pane> panes = SP::Panes();
    REQUIRE(panes.size() == std::size(names));
    std::set<std::string_view> ids;
    for (size_t index = 0; index < panes.size(); ++index)
    {
        CHECK(panes[index].name == names[index]);
        CHECK(ids.insert(panes[index].id).second);
        CHECK(SP::FindPane(panes[index].id) == &panes[index]);
    }
    CHECK(SP::FindPane("nothing") == nullptr);
    CHECK(SP::FindPane("") == nullptr);
    CHECK(SP::GroupName(SP::Group::System) == "System");
}

TEST_CASE("settings T17: a pane has rows or one sentence, and a disabled row says why (I20)",
          "[settings][panes]")
{
    size_t built = 0;
    for (const SP::Pane& pane : SP::Panes())
    {
        if (pane.rows.empty())
        {
            CHECK((pane.info != SP::Info::None || !pane.sentence.empty()));
            continue;
        }
        CHECK(pane.info == SP::Info::None);
        ++built;
        CHECK(pane.sentence.empty());
        for (const SP::Row& row : pane.rows)
        {
            CHECK_FALSE(row.label.empty());
            if (row.disabled.empty())
            {
                CHECK_FALSE(row.key.empty());
                CHECK((row.control == SP::Control::Switch) == row.options.empty());
            }
            else
            {
                CHECK(row.key.empty());
            }
        }
    }
    CHECK(built == 8);
    for (const char* id : {"display", "disks", "network", "about", "datetime"})
    {
        CHECK(SP::FindPane(id)->info != SP::Info::None);
    }
    CHECK(SP::FindPane("sound")->sentence == "FeatherOS has no sound driver");
    CHECK(SP::FindPane("power")->sentence == "FeatherOS has no battery or sleep support");
}

TEST_CASE("settings T18: Appearance has the rows the shell has keys for", "[settings][panes]")
{
    const SP::Pane* pane = SP::FindPane("appearance");
    REQUIRE(pane != nullptr);
    std::set<std::string_view> keys;
    for (const SP::Row& row : pane->rows)
    {
        keys.insert(row.key);
    }
    const std::set<std::string_view> expected = {"theme.family", "theme.mode", "theme.accent",
                                                 "motion", "window.buttons"};
    CHECK(keys == expected);
    CHECK(pane->rows[0].options.size() == 4);
    CHECK(pane->rows[2].options.size() == 8);
}

TEST_CASE("settings T17: the shell's results are the table", "[settings][panes]")
{
    const std::vector<Candidate> candidates = SettingsCandidates();
    const std::span<const SP::Pane> panes = SP::Panes();
    REQUIRE(candidates.size() == panes.size());
    for (size_t index = 0; index < panes.size(); ++index)
    {
        CHECK(candidates[index].id == panes[index].id);
        CHECK(candidates[index].name == panes[index].name);
        CHECK(candidates[index].description ==
              "Settings · " + std::string(SP::GroupName(panes[index].group)));
    }
}

TEST_CASE("settings T18: Desktop, Dock, Menu Bar, Workspaces and Notifications use keys the shell has",
          "[settings][panes]")
{
    const std::set<std::string_view> expected = {"wallpaper",        "screenshot.folder",
                                                 "dock.position",    "dock.size",
                                                 "workspaces.count",
                                                 "notify.dnd",       "notify.seconds",
                                                 "lock.idle"};
    std::set<std::string_view> keys;
    for (const char* const id : {"desktop", "dockset", "menubar", "workspaces", "notify"})
    {
        const SP::Pane* pane = SP::FindPane(id);
        REQUIRE(pane != nullptr);
        REQUIRE_FALSE(pane->rows.empty());
        for (const SP::Row& row : pane->rows)
        {
            if (row.key.empty())
            {
                CHECK(row.disabled == SP::NotAvailableYet);
                continue;
            }
            keys.insert(row.key);
            FeatherOS::Desktop::Shell::Settings settings = DefaultSettings();
            bool changed = false;
            const std::string key(row.key);
            CHECK(SettingAnswer(key, &settings, &changed) != key + "=");
            std::vector<std::string> values;
            if (row.control == SP::Control::Switch)
            {
                values = {"on", "off"};
            }
            for (const SP::Option& option : row.options)
            {
                values.emplace_back(option.value);
            }
            for (const std::string& value : values)
            {
                CHECK(SettingAnswer(key + "=" + value, &settings, &changed) == key + "=" + value);
            }
        }
    }
    CHECK(keys == expected);
    CHECK(SP::FindPane("menubar")->rows.size() == 3);
}
