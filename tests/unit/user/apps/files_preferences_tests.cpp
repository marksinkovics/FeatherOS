#include <catch2/catch_test_macros.hpp>

#include "user/apps/files/format.h"
#include "user/apps/files/preferences.h"

#include <string>

using namespace FeatherOS::FilesApp;

TEST_CASE("files F2: FormatCount names the items and the selection", "[files]")
{
    CHECK(FormatCount(0, 0) == "0 items");
    CHECK(FormatCount(1, 0) == "1 item");
    CHECK(FormatCount(12, 0) == "12 items");
    CHECK(FormatCount(12, 3) == "3 of 12 selected");
    CHECK(FormatCount(1, 1) == "1 of 1 selected");
}

TEST_CASE("files F2: preferences default to everything shown at 32 px", "[files]")
{
    const Preferences defaults = ParsePreferences("");
    CHECK(defaults == Preferences{});
    CHECK(defaults.toolbar);
    CHECK(defaults.statusbar);
    CHECK(IconSizes[defaults.icon_size] == 32);
}

TEST_CASE("files F2: ParsePreferences reads each key and ignores what it does not know",
          "[files]")
{
    const Preferences read = ParsePreferences(
        "files.toolbar=off\nfiles.statusbar=off\nfiles.show_count=off\nfiles.show_free=off\n"
        "files.show_path=off\nfiles.show_size=off\nfiles.icon_size=96\nother=1\nnoequals\n");
    CHECK_FALSE(read.toolbar);
    CHECK_FALSE(read.statusbar);
    CHECK_FALSE(read.show_count);
    CHECK_FALSE(read.show_free);
    CHECK_FALSE(read.show_path);
    CHECK_FALSE(read.show_size);
    CHECK(IconSizes[read.icon_size] == 96);

    const Preferences bad = ParsePreferences(
        "files.toolbar=maybe\nfiles.icon_size=50\nfiles.show_path=\nfiles.icon_size=x1\n");
    CHECK(bad == Preferences{});
    CHECK(ParsePreferences(std::string(PreferencesLimit + 1, '\n') + "files.toolbar=off\n") ==
          Preferences{});
}

TEST_CASE("files F2: WithSetting replaces one line and keeps the others", "[files]")
{
    CHECK(WithSetting("", "files.toolbar", "off") == "files.toolbar=off\n");
    CHECK(WithSetting("a=1\nfiles.toolbar=on\nb=2\n", "files.toolbar", "off") ==
          "a=1\nfiles.toolbar=off\nb=2\n");
    CHECK(WithSetting("a=1\n", "files.icon_size", "64") == "a=1\nfiles.icon_size=64\n");
    CHECK(WithSetting("files.toolbar=on\nfiles.toolbar=on\n", "files.toolbar", "off") ==
          "files.toolbar=off\n");
    CHECK(WithSetting("files.toolbarx=on\n", "files.toolbar", "off") ==
          "files.toolbarx=on\nfiles.toolbar=off\n");
    CHECK(WithSetting(std::string(PreferencesLimit, 'x'), "k", "v").empty());
}

TEST_CASE("files F2: a written preference reads back", "[files]")
{
    std::string text;
    text = WithSetting(text, "files.toolbar", "off");
    text = WithSetting(text, "files.icon_size", "128");
    const Preferences read = ParsePreferences(text);
    CHECK_FALSE(read.toolbar);
    CHECK(IconSizes[read.icon_size] == 128);
}

TEST_CASE("files F3: the view mode and sort are read, written and read back", "[files]")
{
    const Preferences defaults = ParsePreferences("");
    CHECK(defaults.list);
    CHECK(defaults.sort == SortKey::Name);
    CHECK_FALSE(defaults.sort_descending);

    std::string text = WithSetting("", "files.view", "list");
    text = WithSetting(text, "files.sort", "size");
    text = WithSetting(text, "files.sort_desc", "on");
    const Preferences read = ParsePreferences(text);
    CHECK(read.list);
    CHECK(read.sort == SortKey::Size);
    CHECK(read.sort_descending);

    text = WithSetting(text, "files.view", "icons");
    text = WithSetting(text, "files.sort", "modified");
    const Preferences again = ParsePreferences(text);
    CHECK_FALSE(again.list);
    CHECK(again.sort == SortKey::Modified);
    CHECK(again.sort_descending);
}

TEST_CASE("files F3: a bad view or sort value leaves the default", "[files]")
{
    const Preferences read =
        ParsePreferences("files.view=grid\nfiles.sort=added\nfiles.sort_desc=maybe\n");
    CHECK(read == Preferences{});
}
