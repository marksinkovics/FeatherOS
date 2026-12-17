#include <catch2/catch_test_macros.hpp>

#include "user/desktop/settings/panes.h"
#include "user/desktop/shell/results.h"
#include "user/desktop/shell/settings.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace SP = FeatherOS::Desktop::SettingsPanes;
using namespace FeatherOS::Desktop::Shell;

TEST_CASE("settings T17: the table has the eighteen panes of the design in four groups",
          "[settings][panes]")
{
    const char* const names[] = {"Appearance",  "Desktop",       "Dock",    "Menu Bar",
                                 "Workspaces",  "Notifications", "Display", "Keyboard",
                                 "Mouse",       "Sound",         "Power",   "Disks",
                                 "Network",     "Sharing",       "Users",   "Privacy",
                                 "Date & Time", "Services",      "About"};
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

namespace
{

// A pane has rows or information or a sentence; only a pane with administrator rows may have
// rows together with information (facts first) and a sentence (after the rows).
bool PaneShapeOk(const SP::Pane& pane)
{
    const bool admin = std::any_of(pane.rows.begin(), pane.rows.end(),
                                   [](const SP::Row& row) { return !row.admin.empty(); });
    if (pane.rows.empty())
    {
        return pane.info != SP::Info::None || !pane.sentence.empty();
    }
    return admin || pane.info == SP::Info::None;
}

bool RowShapeOk(const SP::Row& row)
{
    if (row.label.empty())
    {
        return false;
    }
    if (!row.disabled.empty())
    {
        return row.key.empty() && row.admin.empty();
    }
    if (!row.admin.empty())
    {
        return row.key.empty() && (row.control == SP::Control::Choice) != row.options.empty();
    }
    return !row.key.empty() &&
           (row.control == SP::Control::Switch || row.control == SP::Control::Choice ||
            row.control == SP::Control::Slider) &&
           (row.control == SP::Control::Choice) != row.options.empty();
}

} // namespace

TEST_CASE("settings T17: a pane has rows or information or one sentence, and a disabled row says "
          "why (I20)",
          "[settings][panes]")
{
    size_t built = 0;
    for (const SP::Pane& pane : SP::Panes())
    {
        CHECK(PaneShapeOk(pane));
        if (pane.rows.empty())
        {
            continue;
        }
        ++built;
        for (const SP::Row& row : pane.rows)
        {
            CHECK(RowShapeOk(row));
        }
    }
    CHECK(built == 15);
    for (const char* id : {"display", "disks", "network", "about", "datetime"})
    {
        CHECK(SP::FindPane(id)->info != SP::Info::None);
    }
    CHECK(SP::FindPane("sound")->info == SP::Info::Sound);
    CHECK(SP::FindPane("power")->sentence == "FeatherOS has no battery or sleep support");
}

TEST_CASE("settings T17: the shape rule refuses an empty pane and information beside plain rows",
          "[settings][panes]")
{
    static constexpr SP::Row Plain[] = {{"a", "A", {}, SP::Control::Switch, "motion", {}, {}, {}}};
    static constexpr SP::Row Admin[] = {{"b", "B", {}, SP::Control::Switch, {}, {}, {}, "httpd"}};
    static constexpr SP::Row Both[] = {{"a", "A", {}, SP::Control::Switch, "motion", {}, {}, {}},
                                       {"b", "B", {}, SP::Control::Action, {}, {}, {}, "password"}};
    const auto pane = [](std::span<const SP::Row> rows, std::string_view sentence, SP::Info info)
    { return SP::Pane{"x", "X", SP::Group::System, rows, sentence, info}; };

    CHECK_FALSE(PaneShapeOk(pane({}, {}, SP::Info::None)));
    CHECK(PaneShapeOk(pane({}, "Sentence", SP::Info::None)));
    CHECK(PaneShapeOk(pane({}, {}, SP::Info::Disks)));
    CHECK(PaneShapeOk(pane(Plain, {}, SP::Info::None)));
    CHECK(PaneShapeOk(pane(Plain, "Sentence", SP::Info::None)));
    CHECK_FALSE(PaneShapeOk(pane(Plain, {}, SP::Info::Network)));
    CHECK(PaneShapeOk(pane(Admin, "Sentence", SP::Info::Network)));
    CHECK(PaneShapeOk(pane(Admin, {}, SP::Info::Services)));
    CHECK(PaneShapeOk(pane(Both, "Sentence", SP::Info::Users)));

    CHECK(RowShapeOk(Admin[0]));
    CHECK_FALSE(RowShapeOk({"c", "C", {}, SP::Control::Switch, "motion", {}, {}, "httpd"}));
    CHECK_FALSE(RowShapeOk({"c", "C", {}, SP::Control::Action, {}, {}, {}, {}}));
    CHECK_FALSE(RowShapeOk({"c", "C", {}, SP::Control::Entry, "motion", {}, {}, {}}));
    CHECK_FALSE(RowShapeOk({"c", "C", {}, SP::Control::Switch, {}, {}, "Planned", "httpd"}));
}

TEST_CASE("settings T17: the system panes carry the administrator's rows of the design",
          "[settings][panes]")
{
    const struct
    {
        const char* pane;
        std::vector<std::string_view> admin;
    } expected[] = {{"network", {"dhcp", "dns"}},
                    {"sharing", {"httpd"}},
                    {"datetime", {"ntp", "timezone"}},
                    {"services", {}}};
    for (const auto& want : expected)
    {
        const SP::Pane* pane = SP::FindPane(want.pane);
        REQUIRE(pane != nullptr);
        std::vector<std::string_view> admin;
        for (const SP::Row& row : pane->rows)
        {
            if (row.admin.empty())
            {
                continue;
            }
            admin.push_back(row.admin);
            CHECK(row.hint.ends_with("Needs an administrator's password."));
        }
        CHECK(admin == want.admin);
    }
    CHECK(SP::FindPane("network")->rows[1].control == SP::Control::Entry);
    CHECK(SP::FindPane("services")->info == SP::Info::Services);
    // The planned row has no control behind it.
    const SP::Row& remote = SP::FindPane("sharing")->rows[1];
    CHECK(remote.disabled == "Planned");
    CHECK(remote.key.empty());
}

TEST_CASE("settings T17: Users has facts, the password, automatic login and no way to add a user",
          "[settings][panes]")
{
    const SP::Pane* users = SP::FindPane("users");
    REQUIRE(users != nullptr);
    CHECK(users->info == SP::Info::Users);
    REQUIRE(users->rows.size() == 3);
    CHECK(users->rows[0].admin == "password");
    CHECK(users->rows[0].control == SP::Control::Action);
    CHECK(users->rows[0].hint == "Asks for your current password.");
    CHECK(users->rows[1].admin == "autologin");
    CHECK(users->rows[1].control == SP::Control::Switch);
    CHECK(users->rows[1].hint.ends_with("Needs an administrator's password."));
    CHECK(users->rows[2].disabled == "Use sudo useradd in Terminal");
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

TEST_CASE(
    "settings T18: Desktop, Dock, Menu Bar, Workspaces and Notifications use keys the shell has",
    "[settings][panes]")
{
    const std::set<std::string_view> expected = {
        "wallpaper",     "screenshot.folder",   "dock.position",  "dock.size",
        "dock.autohide", "workspaces.count",    "wm.snap",        "workspaces.wrap",
        "clock.24h",     "notify.dnd",          "notify.seconds", "lock.idle",
        "bar.battery",   "bar.battery_percent", "bar.sound",      "bar.cpu",
        "bar.network",   "bar.workspaces",      "bar.notifications",
        "bar.clock"};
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
    CHECK(SP::FindPane("menubar")->rows.size() == 9);
}

TEST_CASE("settings: every pane has its own glyph, and Quill shows it in the group's colour",
          "[settings][panes]")
{
    std::set<FeatherOS::UI::GlyphId> glyphs;
    const std::vector<Candidate> results = SettingsCandidates();
    REQUIRE(results.size() == SP::Panes().size());
    for (size_t index = 0; index < results.size(); ++index)
    {
        const SP::Pane& pane = SP::Panes()[index];
        CHECK(glyphs.insert(pane.glyph).second);
        CHECK(results[index].glyph == pane.glyph);
        CHECK(results[index].has_color);
        CHECK(results[index].color == SP::TileColor(pane.group));
    }
}

TEST_CASE("settings: a choice with more than three options or a long label is a drop-down",
          "[settings][panes]")
{
    std::set<std::string_view> dropdowns;
    for (const SP::Pane& pane : SP::Panes())
    {
        for (const SP::Row& row : pane.rows)
        {
            if (row.control != SP::Control::Choice)
            {
                CHECK_FALSE(SP::UsesDropdown(row));
                continue;
            }
            bool long_label = false;
            for (const SP::Option& option : row.options)
            {
                long_label = long_label || option.label.size() > SP::MaximumSegmentChars;
            }
            CHECK(SP::UsesDropdown(row) == (row.options.size() > SP::MaximumSegments || long_label));
            if (SP::UsesDropdown(row) && !row.key.empty())
            {
                dropdowns.insert(row.key);
            }
        }
    }
    const std::set<std::string_view> expected = {
        "theme.family",         "theme.accent",    "mouse.speed",         "keyboard.repeat_delay",
        "keyboard.repeat_rate", "screenshot.folder", "dock.size",         "workspaces.count",
        "lock.idle",            "power.screen_off"};
    CHECK(dropdowns == expected);
}
