#include <algorithm>
#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/settings.h"
#include "user/ui/fake_files.h"

#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
using FeatherOS::UI::Document;
using FeatherOS::UI::TestFiles::FakeFiles;

namespace
{

constexpr char Path[] = "/home/.config/desktop.conf";
constexpr char Folder[] = "/home/.config";

Settings Parse(const std::string& text, std::vector<std::string>* problems = nullptr)
{
    return ParseSettings(text, DefaultSettings(), problems);
}

Settings Changed()
{
    Settings settings = DefaultSettings();
    settings.theme_family = 2;
    settings.theme_light = true;
    settings.accent = 5;
    settings.motion = false;
    settings.buttons_left = false;
    settings.wallpaper_ridges = false;
    settings.workspaces = 7;
    settings.dock_items = {"files", "calc"};
    settings.dock_position = 2;
    settings.bar_items = {"clock", "quill"};
    settings.dock_size = 60;
    settings.dnd = true;
    settings.notify_seconds = 10;
    settings.scroll_natural = false;
    settings.pointer_speed = 150;
    settings.pointer_size = 48;
    settings.swap_buttons = true;
    settings.keyboard_layout = 2;
    settings.repeat_delay = 800;
    settings.repeat_rate = 40;
    settings.screenshot_folder = FeatherOS::Screenshot::Folder::Home;
    settings.others = {{"dock.later", "on"}, {"favorites", "files,notes"}, {"future.key", "x"}};
    return settings;
}

} // namespace

TEST_CASE("the defaults are the table's", "[settings]")
{
    const Settings settings = DefaultSettings();
    CHECK(settings.theme_family == 0);
    CHECK_FALSE(settings.theme_light);
    CHECK(settings.accent == 0);
    CHECK(settings.motion);
    CHECK(settings.buttons_left);
    CHECK(settings.wallpaper_ridges);
    CHECK(settings.workspaces == 4);
    CHECK(settings.dock_items.size() == 10);
    CHECK(settings.dock_items.front() == "files");
    CHECK(settings.dock_size == 44);
    CHECK_FALSE(settings.dnd);
    CHECK(settings.notify_seconds == 5);
    CHECK(settings.scroll_natural);
    CHECK(settings.pointer_speed == 100);
    CHECK(settings.pointer_size == 24);
    CHECK_FALSE(settings.swap_buttons);
    CHECK(settings.keyboard_layout == 0);
    CHECK(settings.repeat_delay == 500);
    CHECK(settings.repeat_rate == 25);
    CHECK(DefaultSettings({"a", "b"}).dock_items == std::vector<std::string>({"a", "b"}));
}

TEST_CASE("every key round trips", "[settings]")
{
    const Settings settings = Changed();
    std::vector<std::string> problems;
    const Settings back = Parse(FormatSettings(settings), &problems);
    CHECK(problems.empty());
    CHECK(back.theme_family == 2);
    CHECK(back.theme_light);
    CHECK(back.accent == 5);
    CHECK_FALSE(back.motion);
    CHECK_FALSE(back.buttons_left);
    CHECK_FALSE(back.wallpaper_ridges);
    CHECK(back.workspaces == 7);
    CHECK(back.dock_items == settings.dock_items);
    CHECK(back.dock_position == 2);
    CHECK(back.dock_size == 60);
    CHECK(back.dnd);
    CHECK(back.notify_seconds == 10);
    CHECK(back.keyboard_layout == 2);
    CHECK(back.repeat_delay == 800);
    CHECK(back.repeat_rate == 40);
    CHECK(back.others == settings.others);
    CHECK(FormatSettings(back) == FormatSettings(settings));
}

TEST_CASE("settings T25: the screenshot folder is one of four, and the default for anything else",
          "[settings]")
{
    namespace S = FeatherOS::Screenshot;
    const Settings defaults = DefaultSettings();
    CHECK(defaults.screenshot_folder == S::Folder::Screenshots);
    CHECK(FormatSettings(defaults).find("\nscreenshot.folder=screenshots\n") != std::string::npos);

    const std::pair<const char*, S::Folder> values[] = {{"screenshots", S::Folder::Screenshots},
                                                        {"pictures", S::Folder::Pictures},
                                                        {"documents", S::Folder::Documents},
                                                        {"home", S::Folder::Home}};
    for (const auto& [name, folder] : values)
    {
        CAPTURE(name);
        std::vector<std::string> problems;
        const Settings read =
            ParseSettings(std::string("screenshot.folder=") + name + "\n", defaults, &problems);
        CHECK(problems.empty());
        CHECK(read.screenshot_folder == folder);
        CHECK(read.others.empty());
        CHECK(ParseSettings(FormatSettings(read), defaults, &problems).screenshot_folder == folder);
        CHECK(problems.empty());
    }

    for (const char* value : {"", "/etc", "Pictures", "..", "home/..", "~"})
    {
        CAPTURE(value);
        std::vector<std::string> problems;
        const Settings read =
            ParseSettings(std::string("screenshot.folder=") + value + "\n", defaults, &problems);
        CHECK(read.screenshot_folder == S::Folder::Screenshots);
        CHECK(problems.size() == 1);
    }
}

TEST_CASE("notices T24: Show opens the last screenshot launch's folder, else the setting's",
          "[settings][notices]")
{
    namespace S = FeatherOS::Screenshot;
    Settings settings = DefaultSettings();
    settings.screenshot_folder = S::Folder::Documents;
    CHECK(ScreenshotShowFolder("/home/u", settings, std::nullopt) == "/home/u/Documents");
    CHECK(ScreenshotShowFolder("/home/u", settings, S::Folder::Pictures) == "/home/u/Pictures");
    CHECK(ScreenshotShowFolder("", settings, std::nullopt).empty());
}

TEST_CASE("notices: Show of a notice's file takes the folder and a checked screenshot name",
          "[settings][notices]")
{
    const std::string name = "Screenshot 2026-01-01 at 00.00.00.png";
    const std::string folder = "/home/u/Pictures";
    CHECK(ScreenshotShowFile(folder, "Screenshot saved\n" + name) == folder + "/" + name);
    CHECK(ScreenshotShowFile(folder, "Saved\nScreenshot 2026-01-01 at 00.00.00 (7).png") ==
          folder + "/Screenshot 2026-01-01 at 00.00.00 (7).png");
    for (const char* text :
         {"", "Screenshot saved", name.c_str(), "Screenshot saved\n", "Screenshot saved\nshot.png",
          "Screenshot saved\n/etc/passwd", "Screenshot saved\n../../etc/passwd",
          "Screenshot saved\n../Screenshot 2026-01-01 at 00.00.00.png",
          "Screenshot saved\nsub/Screenshot 2026-01-01 at 00.00.00.png",
          "Screenshot saved\n/Screenshot 2026-01-01 at 00.00.00.png",
          "Screenshot saved\nScreenshot 2026-01-01 at 00.00.00.png\nmore",
          "Screenshot saved\n\nScreenshot 2026-01-01 at 00.00.00.png",
          "Screenshot saved\nScreenshot 2026-01-01 at 00.00.00.png\x1B",
          "Screenshot saved\nScreenshot 2026-01-01 at 00.00.00.png \xE2\x80\xAE"})
    {
        CAPTURE(text);
        CHECK(ScreenshotShowFile(folder, text).empty());
    }
    CHECK(ScreenshotShowFile("", "Screenshot saved\n" + name).empty());
}

TEST_CASE("every family, mode and accent is read and written", "[settings]")
{
    const char* const families[] = {"dusk", "paper", "ember", "hc"};
    const char* const accents[] = {"default", "blue",  "teal", "green",
                                   "amber",   "coral", "pink", "violet"};
    for (uint32_t family = 0; family < 4; ++family)
    {
        for (const bool light : {false, true})
        {
            const Settings settings = Parse(std::string("theme.family=") + families[family] +
                                            "\ntheme.mode=" + (light ? "light" : "dark") + "\n");
            CHECK(settings.theme_family == family);
            CHECK(settings.theme_light == light);
            CHECK(LookOf(settings).theme == family * 2 + (light ? 1U : 0U));
        }
    }
    for (uint32_t accent = 0; accent < 8; ++accent)
    {
        CHECK(Parse(std::string("theme.accent=") + accents[accent] + "\n").accent == accent);
    }
}

TEST_CASE("snapping, wrapping and the 24-hour clock are keys, and snapping and wrapping a look",
          "[settings]")
{
    Settings settings = DefaultSettings();
    bool changed = false;
    CHECK(SettingAnswer("wm.snap", &settings, &changed) == "wm.snap=on");
    CHECK(SettingAnswer("workspaces.wrap", &settings, &changed) == "workspaces.wrap=off");
    CHECK(SettingAnswer("clock.24h", &settings, &changed) == "clock.24h=on");
    CHECK((LookOf(settings).flags & (Wire::LookNoSnapping | Wire::LookWrapWorkspaces)) == 0);
    CHECK(SettingAnswer("wm.snap=off", &settings, &changed) == "wm.snap=off");
    CHECK(changed);
    CHECK(SettingAnswer("workspaces.wrap=on", &settings, &changed) == "workspaces.wrap=on");
    CHECK(SettingAnswer("clock.24h=off", &settings, &changed) == "clock.24h=off");
    CHECK(SettingAnswer("clock.24h=maybe", &settings, &changed) == "clock.24h=");
    const Wire::SetLook look = LookOf(settings);
    CHECK((look.flags & Wire::LookNoSnapping) != 0);
    CHECK((look.flags & Wire::LookWrapWorkspaces) != 0);
    CHECK(ValidSetLook(look));
    Wire::SetLook bad = look;
    bad.flags |= 1U << 29;
    CHECK_FALSE(ValidSetLook(bad));

    const Settings read = Parse("wm.snap=off\nworkspaces.wrap=on\nclock.24h=off\n");
    CHECK_FALSE(read.snap_windows);
    CHECK(read.wrap_workspaces);
    CHECK_FALSE(read.clock_24h);
    CHECK(Parse(FormatSettings(read) + "\n").clock_24h == read.clock_24h);
}

TEST_CASE("settings: bar.battery_percent is an on/off key, on by default, and round-trips",
          "[settings]")
{
    Settings settings = DefaultSettings();
    bool changed = false;
    CHECK(settings.battery_percent);
    CHECK(SettingAnswer("bar.battery_percent", &settings, &changed) == "bar.battery_percent=on");
    CHECK(SettingAnswer("bar.battery_percent=off", &settings, &changed) ==
          "bar.battery_percent=off");
    CHECK(changed);
    CHECK_FALSE(settings.battery_percent);
    CHECK(SettingAnswer("bar.battery_percent=maybe", &settings, &changed) ==
          "bar.battery_percent=");
    CHECK(SettingAnswer("bar.battery_percent=off", &settings, &changed) ==
          "bar.battery_percent=off");
    CHECK_FALSE(changed);
    // The Menu Bar switch for the item itself is a different key and leaves bar.items alone.
    CHECK(settings.bar_items == DefaultSettings().bar_items);

    const Settings read = Parse("bar.battery_percent=off\n");
    CHECK_FALSE(read.battery_percent);
    const Settings again = Parse(FormatSettings(read) + "\n");
    CHECK_FALSE(again.battery_percent);
    CHECK(Parse("").battery_percent);
}

TEST_CASE("the look carries the theme, the flags and the counts", "[settings]")
{
    const Wire::SetLook defaults = LookOf(DefaultSettings());
    CHECK(defaults.theme == 0);
    CHECK(defaults.accent == 0);
    CHECK(defaults.flags ==
          ((50U << Wire::LookRepeatDelayShift) | (25U << Wire::LookRepeatRateShift)));
    CHECK(defaults.workspace_count == 4);
    CHECK(defaults.pointer_size == 24);
    CHECK(defaults.pointer_speed == 100);
    const Wire::SetLook look = LookOf(Changed());
    CHECK(look.theme == 5);
    CHECK(look.accent == 5);
    CHECK(look.flags == (Wire::LookReduceMotion | Wire::LookButtonsRight |
                         Wire::LookPlainWallpaper | Wire::LookScrollTraditional |
                         (2U << Wire::LookLayoutShift) | (80U << Wire::LookRepeatDelayShift) |
                         (40U << Wire::LookRepeatRateShift) | Wire::LookSwapButtons));
    CHECK(look.pointer_size == 48);
    CHECK(look.pointer_speed == 150);
    CHECK(look.workspace_count == 7);
    CHECK(ValidSetLook(look));
    CHECK(ValidSetLook(defaults));
}

TEST_CASE("a bad value is the default and one problem", "[settings]")
{
    const char* const bad[] = {
        "theme.family=neon",  "theme.family=",       "theme.mode=Auto",    "theme.mode=Dark",
        "theme.accent=red",   "motion=yes",          "mouse.primary=up",   "mouse.size=40",
        "window.buttons=up",  "wallpaper=photo",     "workspaces.count=0", "workspaces.count=10",
        "workspaces.count=x", "workspaces.count=-1", "dock.size=31",       "dock.size=65",
        "dock.size=4x",       "notify.dnd=1",        "notify.seconds=7",   "notify.seconds=11",
        "notify.seconds=-5",  "dock.items=Files",    "dock.items=a,,b",    "dock.items=a,a",
        "dock.items=a,",      "dock.items=.hidden",
    };
    for (const char* line : bad)
    {
        INFO(line);
        std::vector<std::string> problems;
        const Settings settings = Parse(std::string(line) + "\n", &problems);
        CHECK(problems.size() == 1);
        CHECK(FormatSettings(settings) == FormatSettings(DefaultSettings()));
    }
}

TEST_CASE("a bad value does not spoil the keys around it", "[settings]")
{
    std::vector<std::string> problems;
    const Settings settings =
        Parse("workspaces.count=6\ntheme.accent=red\ndock.size=50\n", &problems);
    CHECK(problems.size() == 1);
    CHECK(settings.workspaces == 6);
    CHECK(settings.accent == 0);
    CHECK(settings.dock_size == 50);
}

TEST_CASE("a bad value is the caller's default", "[settings]")
{
    std::vector<std::string> problems;
    const Settings settings =
        ParseSettings("dock.items=A\ndock.size=1\n", DefaultSettings({"x"}), &problems);
    CHECK(problems.size() == 2);
    CHECK(settings.dock_items == std::vector<std::string>({"x"}));
}

TEST_CASE("an empty dock list is a list, a missing one is the default", "[settings]")
{
    CHECK(Parse("dock.items=\n").dock_items.empty());
    CHECK(Parse("motion=on\n").dock_items.size() == 10);
    CHECK(Parse("dock.items=a,b,c\n").dock_items.size() == 3);
    std::string sixteen = "dock.items=";
    for (int i = 0; i < 16; ++i)
    {
        sixteen += (i == 0 ? "" : ",") + std::string("a") + std::to_string(i);
    }
    CHECK(Parse(sixteen + "\n").dock_items.size() == 16);
    std::vector<std::string> problems;
    CHECK(Parse(sixteen + ",b\n", &problems).dock_items.size() == 10);
    CHECK(problems.size() == 1);
}

TEST_CASE("unknown keys and the keys that do nothing are kept in order", "[settings]")
{
    const Settings settings = Parse("zzz=1\ndock.later=on\nbar.extra=clock,cpu\ndesktop.hint=off\n"
                                    "bar.hint=on\nfavorites=a,b\nrecent=c\nfuture.thing=ok\n");
    REQUIRE(settings.others.size() == 8);
    CHECK(settings.others[0].first == "zzz");
    CHECK(settings.others[1] == std::make_pair(std::string("dock.later"), std::string("on")));
    CHECK(settings.others[7].first == "future.thing");
    const std::string text = FormatSettings(settings);
    CHECK(text.find("dock.later=on\n") != std::string::npos);
    CHECK(text.find("future.thing=ok\n") != std::string::npos);
    CHECK(text.find("zzz=1\n") < text.find("dock.later=on\n"));
}

TEST_CASE("an unknown key's odd value is kept as it is", "[settings]")
{
    const Settings settings = Parse("note=a = b, \"c\" # d\n");
    REQUIRE(settings.others.size() == 1);
    CHECK(settings.others[0].second == "a = b, \"c\" # d");
}

TEST_CASE("blank lines, comments and a carriage return are no problem", "[settings]")
{
    std::vector<std::string> problems;
    const Settings settings = Parse("# a comment\r\n\r\nworkspaces.count=5\r\n\n", &problems);
    CHECK(problems.empty());
    CHECK(settings.workspaces == 5);
}

TEST_CASE("a line that is not a key and a value is skipped with one problem", "[settings]")
{
    for (const char* line : {"nothing", "=value", "Upper=1", "a b=1",
                             "key=a\x01"
                             "b"})
    {
        INFO(line);
        std::vector<std::string> problems;
        const Settings settings = Parse(std::string(line) + "\nworkspaces.count=3\n", &problems);
        CHECK(problems.size() == 1);
        CHECK(settings.workspaces == 3);
        CHECK(settings.others.empty());
    }
}

TEST_CASE("a line over 1024 bytes is skipped", "[settings]")
{
    std::vector<std::string> problems;
    const Settings settings =
        Parse("long=" + std::string(MaxSettingsLine, 'x') + "\nworkspaces.count=3\n", &problems);
    CHECK(problems.size() == 1);
    CHECK(settings.others.empty());
    CHECK(settings.workspaces == 3);
}

TEST_CASE("the first of a repeated key wins", "[settings]")
{
    const Settings settings = Parse("workspaces.count=2\nworkspaces.count=3\nx=1\nx=2\n");
    CHECK(settings.workspaces == 2);
    REQUIRE(settings.others.size() == 1);
    CHECK(settings.others[0].second == "1");
}

TEST_CASE("at most 128 keys count", "[settings]")
{
    std::string text;
    for (int i = 0; i < 200; ++i)
    {
        text += "k" + std::to_string(i) + "=v\n";
    }
    std::vector<std::string> problems;
    const Settings settings = Parse(text, &problems);
    CHECK(settings.others.size() == MaxSettingsKeys);
    CHECK(problems.size() == 1);
}

TEST_CASE("the problems are bounded and carry no text of the file", "[settings]")
{
    std::string text;
    for (int i = 0; i < 40; ++i)
    {
        text += "garbage" + std::to_string(i) + "\n";
    }
    text += "theme.accent=<script>\n";
    std::vector<std::string> problems;
    Parse(text, &problems);
    CHECK(problems.size() == MaxSettingsProblems);
    for (const std::string& problem : problems)
    {
        CHECK(problem.find("garbage") == std::string::npos);
        CHECK(problem.find("script") == std::string::npos);
    }
}

TEST_CASE("what is written can always be read again", "[settings]")
{
    Settings settings = Changed();
    settings.others.clear();
    for (int i = 0; i < 128; ++i)
    {
        settings.others.emplace_back("k" + std::to_string(i), std::string(900, 'v'));
    }
    const std::string text = FormatSettings(settings);
    CHECK(text.size() <= SettingsFileLimit);
    std::vector<std::string> problems;
    const Settings back = Parse(text, &problems);
    CHECK(problems.empty());
    CHECK(back.workspaces == 7);
    CHECK(back.others.size() + 11 <= MaxSettingsKeys);
}

TEST_CASE("a missing file is the defaults and no problem", "[settings]")
{
    FakeFiles files;
    SettingsFile file(files, Path);
    const LoadedSettings loaded = file.Load(DefaultSettings());
    CHECK(loaded.problems.empty());
    CHECK_FALSE(loaded.file_found);
    CHECK(loaded.settings.workspaces == 4);
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("a file is read, and a bad value in it gives one problem", "[settings]")
{
    FakeFiles files;
    files.AddFile(Path, "workspaces.count=8\ntheme.accent=red\nx=1\n");
    SettingsFile file(files, Path);
    const LoadedSettings loaded = file.Load(DefaultSettings());
    CHECK(loaded.file_found);
    CHECK(loaded.problems.size() == 1);
    CHECK(loaded.settings.workspaces == 8);
    CHECK(loaded.settings.others.size() == 1);
}

TEST_CASE("a file over 16 KiB, a folder and a failed read are the defaults and one problem",
          "[settings]")
{
    {
        FakeFiles files;
        files.AddFile(Path, "workspaces.count=8\n" + std::string(SettingsFileLimit, '#'));
        const LoadedSettings loaded = SettingsFile(files, Path).Load(DefaultSettings());
        CHECK(loaded.problems.size() == 1);
        CHECK(loaded.settings.workspaces == 4);
    }
    {
        FakeFiles files;
        files.AddDir(Path);
        const LoadedSettings loaded = SettingsFile(files, Path).Load(DefaultSettings());
        CHECK(loaded.problems.size() == 1);
    }
    {
        FakeFiles files;
        files.AddFile(Path, "workspaces.count=8\n");
        files.fail_at = 3;
        const LoadedSettings loaded = SettingsFile(files, Path).Load(DefaultSettings());
        CHECK(loaded.problems.size() == 1);
        CHECK(loaded.settings.workspaces == 4);
        CHECK(files.OpenHandles() == 0);
    }
}

TEST_CASE("a file of exactly 16 KiB is read", "[settings]")
{
    FakeFiles files;
    std::string text = "workspaces.count=8\n";
    text += std::string(SettingsFileLimit - text.size(), '#');
    files.AddFile(Path, text);
    const LoadedSettings loaded = SettingsFile(files, Path).Load(DefaultSettings());
    CHECK(loaded.problems.empty());
    CHECK(loaded.settings.workspaces == 8);
}

TEST_CASE("a write makes the missing folder with mode 0700 and the file", "[settings]")
{
    FakeFiles files;
    SettingsFile file(files, Path);
    REQUIRE(file.Write(Changed()) == Document::Error::None);
    REQUIRE(files.Has(Folder));
    CHECK(files.nodes[Folder].mode == 0700);
    CHECK(files.Data(Path) == FormatSettings(Changed()));
    CHECK(files.Temporaries(Folder).empty());
    const LoadedSettings loaded = file.Load(DefaultSettings());
    CHECK(loaded.settings.workspaces == 7);
}

TEST_CASE("a write over an old file keeps its mode and leaves no temporary", "[settings]")
{
    FakeFiles files;
    files.AddFile(Path, "workspaces.count=2\n", 0600);
    REQUIRE(SettingsFile(files, Path).Write(Changed()) == Document::Error::None);
    CHECK(files.Data(Path) == FormatSettings(Changed()));
    CHECK(files.nodes[Path].mode == 0600);
    CHECK(files.Temporaries(Folder).empty());
}

TEST_CASE("a folder that is there already is not made again", "[settings]")
{
    FakeFiles files;
    files.AddDir(Folder);
    files.nodes[Folder].mode = 0755;
    REQUIRE(SettingsFile(files, Path).Write(Changed()) == Document::Error::None);
    CHECK(files.nodes[Folder].mode == 0755);
    for (const std::string& mutation : files.mutations)
    {
        CHECK(mutation.find("mkdir") == std::string::npos);
    }
}

TEST_CASE("a write that fails at every call in turn leaves the old file or the new one",
          "[settings]")
{
    for (const bool exists : {true, false})
    {
        size_t total = 0;
        {
            FakeFiles files;
            if (exists)
            {
                files.AddFile(Path, "workspaces.count=2\n");
            }
            REQUIRE(SettingsFile(files, Path).Write(Changed()) == Document::Error::None);
            total = files.calls;
        }
        REQUIRE(total >= 9);
        const std::string old_text = "workspaces.count=2\n";
        const std::string new_text = FormatSettings(Changed());
        for (size_t at = 1; at <= total; ++at)
        {
            INFO("exists " << exists << ", call " << at);
            FakeFiles files;
            if (exists)
            {
                files.AddFile(Path, old_text);
            }
            bool violated = false;
            files.before_call = [&](size_t)
            {
                const std::string now = files.Data(Path);
                if (now != new_text && now != (exists ? old_text : "<none>"))
                {
                    violated = true;
                }
            };
            files.fail_at = at;
            const Document::Error error = SettingsFile(files, Path).Write(Changed());
            files.before_call(0);
            files.before_call = nullptr;
            CHECK_FALSE(violated);
            // The first call only asks whether the folder is there: a fault in it is not one of
            // the write.
            CHECK((error != Document::Error::None || at == 1));
            CHECK(files.Data(Path) == (error == Document::Error::None ? new_text
                                       : exists                       ? old_text
                                                                      : "<none>"));
            CHECK(files.Temporaries(Folder).empty());
            CHECK(files.OpenHandles() == 0);
            files.fail_at = 0;
            CHECK(SettingsFile(files, Path).Write(Changed()) == Document::Error::None);
            CHECK(files.Data(Path) == new_text);
        }
    }
}

TEST_CASE("a power cut after any call leaves the old file or the new one", "[settings]")
{
    for (const bool exists : {true, false})
    {
        size_t total = 0;
        {
            FakeFiles files;
            if (exists)
            {
                files.AddFile(Path, "workspaces.count=2\n");
            }
            REQUIRE(SettingsFile(files, Path).Write(Changed()) == Document::Error::None);
            total = files.calls;
        }
        for (size_t at = 1; at <= total + 1; ++at)
        {
            INFO("exists " << exists << ", cut at " << at);
            FakeFiles files;
            if (exists)
            {
                files.AddFile(Path, "workspaces.count=2\n");
            }
            files.crash_from = at;
            (void)SettingsFile(files, Path).Write(Changed());
            files.crash_from = 0;
            const std::string data = files.Data(Path);
            CHECK((data == FormatSettings(Changed()) ||
                   data == (exists ? "workspaces.count=2\n" : "<none>")));
            // After the reboot the next write works, and the loader reads whole what is there.
            files.pid = 9;
            files.calls = 0;
            const LoadedSettings loaded = SettingsFile(files, Path).Load(DefaultSettings());
            CHECK(loaded.problems.empty());
            CHECK(SettingsFile(files, Path).Write(Changed()) == Document::Error::None);
            CHECK(files.Data(Path) == FormatSettings(Changed()));
        }
    }
}

TEST_CASE("a read-only disk and a full disk are errors that leave the old file", "[settings]")
{
    {
        FakeFiles files;
        files.AddFile(Path, "workspaces.count=2\n");
        files.read_only = true;
        CHECK(SettingsFile(files, Path).Write(Changed()) == Document::Error::ReadOnly);
        CHECK(files.Data(Path) == "workspaces.count=2\n");
    }
    {
        FakeFiles files;
        files.AddFile(Path, "workspaces.count=2\n");
        files.capacity = 10;
        CHECK(SettingsFile(files, Path).Write(Changed()) == Document::Error::NoSpace);
        CHECK(files.Data(Path) == "workspaces.count=2\n");
        CHECK(files.Temporaries(Folder).empty());
    }
    {
        FakeFiles files;
        files.read_only = true;
        CHECK(SettingsFile(files, Path).Write(Changed()) == Document::Error::ReadOnly);
        CHECK_FALSE(files.Has(Folder));
    }
}

TEST_CASE("a file that someone reads is Busy", "[settings]")
{
    FakeFiles files;
    files.AddFile(Path, "workspaces.count=2\n");
    files.held.insert(Path);
    CHECK(SettingsFile(files, Path).Write(Changed()) == Document::Error::Busy);
    CHECK(files.Data(Path) == "workspaces.count=2\n");
    CHECK(files.Temporaries(Folder).empty());
}

TEST_CASE("the saver writes 1 s after the last change", "[settings]")
{
    FakeFiles files;
    SettingsFile file(files, Path);
    SettingsSaver saver(file);
    std::string message;
    CHECK_FALSE(saver.Pending());
    CHECK(saver.NextDelay(0) == -1);
    CHECK(saver.Poll(5000, &message) == SettingsSaver::Result::Idle);

    Settings settings = Changed();
    saver.Changed(settings, 100);
    CHECK(saver.Pending());
    CHECK(saver.NextDelay(100) == 1000);
    settings.workspaces = 3;
    saver.Changed(settings, 900);
    CHECK(saver.NextDelay(1000) == 900);
    CHECK(saver.Poll(1899, &message) == SettingsSaver::Result::Idle);
    CHECK_FALSE(files.Has(Path));
    CHECK(saver.Poll(1900, &message) == SettingsSaver::Result::Saved);
    CHECK_FALSE(saver.Pending());
    CHECK(files.Data(Path) == FormatSettings(settings));
    CHECK(saver.NextDelay(2000) == -1);
    CHECK(saver.Poll(9000, &message) == SettingsSaver::Result::Idle);
}

TEST_CASE("the saver tries again after 5 s when the file is Busy", "[settings]")
{
    FakeFiles files;
    files.AddFile(Path, "workspaces.count=2\n");
    files.held.insert(Path);
    SettingsFile file(files, Path);
    SettingsSaver saver(file);
    std::string message;
    saver.Changed(Changed(), 0);
    CHECK(saver.Poll(1000, &message) == SettingsSaver::Result::Retry);
    CHECK(saver.Pending());
    CHECK(saver.NextDelay(1000) == SettingsBusyRetryMs);
    CHECK(saver.Poll(5999, &message) == SettingsSaver::Result::Idle);
    CHECK(saver.Poll(6000, &message) == SettingsSaver::Result::Retry);
    files.held.clear();
    CHECK(saver.Poll(11000, &message) == SettingsSaver::Result::Saved);
    CHECK(files.Data(Path) == FormatSettings(Changed()));
    CHECK(message.empty());
}

TEST_CASE("the saver gives one message for a full disk and keeps nothing pending", "[settings]")
{
    FakeFiles files;
    files.AddFile(Path, "workspaces.count=2\n");
    files.read_only = true;
    SettingsFile file(files, Path);
    SettingsSaver saver(file);
    std::string message;
    saver.Changed(Changed(), 0);
    REQUIRE(saver.Poll(1000, &message) == SettingsSaver::Result::Failed);
    CHECK_FALSE(message.empty());
    CHECK(message.find(Path) == std::string::npos);
    CHECK_FALSE(saver.Pending());
    CHECK(saver.Poll(9000, &message) == SettingsSaver::Result::Idle);
    // The next change tries again.
    files.read_only = false;
    saver.Changed(Changed(), 10000);
    CHECK(saver.Poll(11000, &message) == SettingsSaver::Result::Saved);
}

TEST_CASE("theme.mode auto is read, written and answered, and a fixed mode ends it", "[settings]")
{
    const Settings settings = Parse("theme.mode=auto\n");
    CHECK(settings.theme_auto);
    CHECK(FormatSettings(settings).find("theme.mode=auto\n") != std::string::npos);
    CHECK(Parse(FormatSettings(settings)).theme_auto);

    Settings live = DefaultSettings();
    bool changed = false;
    CHECK(SettingAnswer("theme.mode=auto", &live, &changed) == "theme.mode=auto");
    CHECK(changed);
    live.theme_light = true;
    CHECK(SettingAnswer("theme.mode=auto", &live, &changed) == "theme.mode=auto");
    CHECK_FALSE(changed);
    CHECK(SettingAnswer("theme.mode", &live, &changed) == "theme.mode=auto");
    CHECK(SettingAnswer("theme.mode=light", &live, &changed) == "theme.mode=light");
    CHECK(changed);
    CHECK_FALSE(live.theme_auto);
    CHECK(live.theme_light);
    CHECK(SettingAnswer("theme.mode=auto", &live, &changed) == "theme.mode=auto");
    CHECK(SettingAnswer("theme.mode=dark", &live, &changed) == "theme.mode=dark");
    CHECK_FALSE(live.theme_auto);
    CHECK_FALSE(live.theme_light);

    Settings before = DefaultSettings();
    Settings after = before;
    after.theme_auto = true;
    CHECK(ChangedSettings(before, after) == std::vector<std::string>{"theme.mode=auto"});
    // The look the clock picks is not a change the file or a client hears of.
    Settings flipped = after;
    flipped.theme_light = true;
    CHECK(ChangedSettings(after, flipped).empty());
}

// M44 C1, T16: the shell's side of the relay (D23, I16).
TEST_CASE("settings relay T16: a set changes the value and answers it as the file writes it",
          "[settings][relay]")
{
    Settings settings = DefaultSettings();
    bool changed = false;
    CHECK(SettingAnswer("theme.mode=light", &settings, &changed) == "theme.mode=light");
    CHECK(changed);
    CHECK(settings.theme_light);
    CHECK(SettingAnswer("theme.mode=light", &settings, &changed) == "theme.mode=light");
    CHECK_FALSE(changed);
    CHECK(SettingAnswer("workspaces.count=7", &settings, &changed) == "workspaces.count=7");
    CHECK(settings.workspaces == 7);
    CHECK(SettingAnswer("motion=off", &settings, &changed) == "motion=off");
    CHECK_FALSE(settings.motion);
    CHECK(SettingAnswer("dock.items=files,notes", &settings, &changed) == "dock.items=files,notes");
    CHECK(settings.dock_items.size() == 2);
    CHECK(SettingAnswer("notify.seconds=10", &settings, &changed) == "notify.seconds=10");
    CHECK(settings.notify_seconds == 10);
}

TEST_CASE("settings relay T16: a key without a value is a question and changes nothing",
          "[settings][relay]")
{
    Settings settings = Changed();
    const Settings before = settings;
    bool changed = true;
    CHECK(SettingAnswer("theme.family", &settings, &changed) == "theme.family=ember");
    CHECK_FALSE(changed);
    CHECK(SettingAnswer("theme.accent", &settings, &changed) == "theme.accent=coral");
    CHECK(SettingAnswer("theme.mode", &settings, &changed) == "theme.mode=light");
    CHECK(SettingAnswer("workspaces.count", &settings, &changed) == "workspaces.count=7");
    CHECK(SettingAnswer("wm.tile", &settings, &changed) == "wm.tile=");
    CHECK(FormatSettings(settings) == FormatSettings(before));
}

TEST_CASE("settings relay T16: an unknown key or a value that is not valid is refused as key=",
          "[settings][relay]")
{
    const char* const refused[] = {
        "theme.family=neon",
        "theme.mode=Auto",
        "theme.accent=",
        "motion=maybe",
        "workspaces.count=0",
        "workspaces.count=10",
        "workspaces.count=x",
        "workspaces.count=1000",
        "dock.size=7",
        "dock.size=999",
        "notify.seconds=3",
        "notify.seconds=11",
        "window.buttons=up",
        "wallpaper=cats",
        "wm.tile=on",
        "lock.idle=7",
        "keyboard.rate=10",
        "nothing=1",
        "theme.family=dusk\n",
        "Theme.mode=dark",
        "=dark",
        "",
        "a=\x1B",
    };
    for (const char* text : refused)
    {
        INFO(text);
        Settings settings = Changed();
        const std::string before = FormatSettings(settings);
        bool changed = true;
        const std::string answer = SettingAnswer(text, &settings, &changed);
        const std::string key(text, std::strcspn(text, "="));
        CHECK(answer == key + "=");
        CHECK_FALSE(changed);
        CHECK(FormatSettings(settings) == before);
    }
    Settings settings = Changed();
    bool changed = false;
    // The value after a refusal is still the old one.
    CHECK(SettingAnswer("theme.family=neon", &settings, &changed) == "theme.family=");
    CHECK(SettingAnswer("theme.family", &settings, &changed) == "theme.family=ember");
}

TEST_CASE("settings relay T16: an answer that would not pass the wire is a refusal, not an error",
          "[settings][relay]")
{
    Settings settings = DefaultSettings();
    settings.dock_items.clear();
    for (int index = 0; index < 40; ++index)
    {
        settings.dock_items.push_back("an-id-of-twelve" + std::to_string(index));
    }
    bool changed = false;
    CHECK(SettingAnswer("dock.items", &settings, &changed) == "dock.items=");
    settings.dock_items = {"files"};
    CHECK(SettingAnswer("dock.items", &settings, &changed) == "dock.items=files");
}

TEST_CASE(
    "settings relay T16: only a value that moved reaches the saver, a refused one never the file",
    "[settings][relay]")
{
    FakeFiles files;
    files.AddFile(Path, FormatSettings(DefaultSettings()));
    SettingsFile file(files, Path);
    SettingsSaver saver(file);
    Settings settings = DefaultSettings();
    std::string message;
    bool changed = false;

    for (const char* text :
         {"theme.family=neon", "workspaces.count=99", "nothing=1", "motion", "theme.mode=dark"})
    {
        INFO(text);
        ApplySetting(text, &settings, &saver, 0, &changed);
        CHECK_FALSE(changed);
        CHECK_FALSE(saver.Pending());
    }
    CHECK(saver.Poll(5000, &message) == SettingsSaver::Result::Idle);
    CHECK(files.Data(Path) == FormatSettings(DefaultSettings()));
    CHECK(files.mutations.empty());

    CHECK(ApplySetting("workspaces.count=6", &settings, &saver, 0, &changed) ==
          "workspaces.count=6");
    CHECK(changed);
    CHECK(saver.Pending());
    ApplySetting("theme.family=neon", &settings, &saver, 10, &changed);
    CHECK(saver.Poll(1000, &message) == SettingsSaver::Result::Saved);
    CHECK(files.Data(Path) == FormatSettings(settings));
    CHECK(settings.workspaces == 6);
    CHECK(settings.theme_family == 0);

    SECTION("no settings file is not an error")
    {
        Settings plain = DefaultSettings();
        CHECK(ApplySetting("motion=off", &plain, nullptr, 0, &changed) == "motion=off");
        CHECK(changed);
    }
}

TEST_CASE("settings relay T16: the shell's own changes are the keys that differ",
          "[settings][relay]")
{
    Settings before = DefaultSettings();
    Settings after = before;
    CHECK(ChangedSettings(before, after).empty());
    after.dnd = true;
    after.notify_seconds = 10;
    after.dock_items = {"files", "notes"};
    after.theme_light = true;
    const std::vector<std::string> texts = ChangedSettings(before, after);
    REQUIRE(texts.size() == 4);
    CHECK(texts[0] == "theme.mode=light");
    CHECK(texts[1] == "dock.items=files,notes");
    CHECK(texts[2] == "notify.dnd=on");
    CHECK(texts[3] == "notify.seconds=10");
}

TEST_CASE(
    "settings relay T16: random texts never change a value they refuse, and the file always parses",
    "[settings][relay][random]")
{
    std::mt19937 random(44);
    const char alphabet[] = "abcdlmnorsuw.=_-0123456789\n,";
    const char* const keys[] = {"theme.family",   "theme.mode", "theme.accent",     "motion",
                                "window.buttons", "wallpaper",  "workspaces.count", "dock.items",
                                "dock.size",      "notify.dnd", "notify.seconds"};
    Settings settings = DefaultSettings();
    for (int round = 0; round < 100000; ++round)
    {
        std::string text;
        if (random() % 2 == 0)
        {
            text = keys[random() % 11];
            text += random() % 3 == 0 ? "" : "=";
        }
        const size_t length = random() % 12;
        for (size_t at = 0; at < length; ++at)
        {
            text += alphabet[random() % (sizeof(alphabet) - 1)];
        }
        const std::string before = FormatSettings(settings);
        bool changed = false;
        const std::string answer = SettingAnswer(text, &settings, &changed);
        if (!changed)
        {
            REQUIRE(FormatSettings(settings) == before);
        }
        REQUIRE(answer.size() < Wire::SettingTextLength);
        REQUIRE(answer.find('=') != std::string::npos);
        std::vector<std::string> problems;
        const Settings parsed =
            ParseSettings(FormatSettings(settings), DefaultSettings(), &problems);
        REQUIRE(problems.empty());
        REQUIRE(FormatSettings(parsed) == FormatSettings(settings));
    }
}

TEST_CASE(
    "settings relay T16: a change of the shell's own that does not fit the wire is not announced",
    "[settings][relay]")
{
    Settings before = DefaultSettings();
    Settings after = before;
    after.dock_items.clear();
    for (int index = 0; index < 16; ++index)
    {
        after.dock_items.push_back(std::string(30, 'a') + static_cast<char>('a' + index));
    }
    after.dnd = true;
    const std::vector<std::string> texts = ChangedSettings(before, after);
    REQUIRE(texts.size() == 1);
    CHECK(texts[0] == "notify.dnd=on");
}

TEST_CASE("settings relay T16: no pins is answered `-`, never the refusal form `key=`",
          "[settings][relay]")
{
    Settings settings = DefaultSettings();
    bool changed = false;
    CHECK(SettingAnswer("dock.items=-", &settings, &changed) == "dock.items=-");
    CHECK(changed);
    CHECK(settings.dock_items.empty());
    CHECK(SettingAnswer("dock.items", &settings, &changed) == "dock.items=-");
    CHECK_FALSE(changed);
    CHECK(SettingAnswer("dock.items=-", &settings, &changed) == "dock.items=-");
    CHECK_FALSE(changed);
    CHECK(SettingAnswer("dock.items=files", &settings, &changed) == "dock.items=files");
    CHECK(SettingAnswer("dock.items=", &settings, &changed) == "dock.items=-");
    CHECK(settings.dock_items.empty());
    CHECK(SettingAnswer("dock.items=files,-", &settings, &changed) == "dock.items=files,-");

    Settings before = DefaultSettings();
    Settings after = before;
    after.dock_items.clear();
    const std::vector<std::string> texts = ChangedSettings(before, after);
    REQUIRE(texts.size() == 1);
    CHECK(texts[0] == "dock.items=-");
}

TEST_CASE("dock.position is bottom, left or right, and is acted on", "[settings][dock]")
{
    CHECK(DefaultSettings().dock_position == 0);
    CHECK(Parse("dock.position=left\n").dock_position == 1);
    CHECK(Parse("dock.position=right\n").dock_position == 2);
    CHECK(Parse("dock.position=bottom\n").dock_position == 0);
    CHECK(Parse("dock.position=left\n").others.empty());

    std::vector<std::string> problems;
    CHECK(Parse("dock.position=top\n", &problems).dock_position == 0);
    CHECK(problems.size() == 1);

    Settings settings = DefaultSettings();
    settings.dock_position = 1;
    const std::string text = FormatSettings(settings);
    CHECK(text.find("dock.position=left\n") != std::string::npos);
    CHECK(Parse(text).dock_position == 1);
    CHECK(text.find("dock.items=") < text.find("dock.position=left\n"));
    CHECK(text.find("dock.position=left\n") < text.find("dock.size="));

    bool changed = false;
    CHECK(SettingAnswer("dock.position=right", &settings, &changed) == "dock.position=right");
    CHECK(changed);
    CHECK(settings.dock_position == 2);
    CHECK(SettingAnswer("dock.position", &settings, &changed) == "dock.position=right");
    CHECK_FALSE(changed);
    CHECK(SettingAnswer("dock.position=up", &settings, &changed) == "dock.position=");
    CHECK_FALSE(changed);
    CHECK(settings.dock_position == 2);

    Settings after = settings;
    after.dock_position = 0;
    CHECK(ChangedSettings(settings, after) == std::vector<std::string>{"dock.position=bottom"});
}

TEST_CASE("settings T20: bar.items is a list of status names, in order, and may be empty",
          "[settings]")
{
    CHECK(DefaultSettings().bar_items ==
          std::vector<std::string>{"quill", "workspaces", "cpu", "battery", "network", "volume",
                                   "notifications", "clock"});
    std::vector<std::string> problems;
    CHECK(Parse("bar.items=clock,quill\n", &problems).bar_items ==
          std::vector<std::string>{"clock", "quill"});
    CHECK(problems.empty());
    CHECK(Parse("bar.items=\n", &problems).bar_items.empty());
    CHECK(problems.empty());
    const Settings empty = Parse("bar.items=\n");
    CHECK(FormatSettings(empty).find("bar.items=\n") != std::string::npos);
    CHECK(Parse(FormatSettings(empty)).bar_items.empty());

    for (const char* bad : {"bar.items=sound\n", "bar.items=clock,clock\n",
                            "bar.items=clock,,quill\n", "bar.items=Clock\n"})
    {
        problems.clear();
        CHECK(Parse(bad, &problems).bar_items == DefaultSettings().bar_items);
        CHECK(problems.size() == 1);
    }
}

TEST_CASE("settings: the keyboard keys are checked and reach the look", "[settings]")
{
    std::vector<std::string> problems;
    Settings settings = Parse(
        "keyboard.layout=hu\nkeyboard.repeat_delay=250\nkeyboard.repeat_rate=10\n", &problems);
    CHECK(problems.empty());
    CHECK(settings.keyboard_layout == 2);
    CHECK(settings.repeat_delay == 250);
    CHECK(settings.repeat_rate == 10);
    const FeatherOS::Desktop::Wire::SetLook look = LookOf(settings);
    CHECK(((look.flags >> 4) & 0xF) == 2);
    CHECK(((look.flags >> 8) & 0xFF) == 25);
    CHECK(((look.flags >> 16) & 0xFF) == 10);
    CHECK(FeatherOS::Desktop::Wire::ValidSetLook(look));
    problems.clear();
    settings = Parse("keyboard.layout=de\nkeyboard.repeat_delay=95\nkeyboard.repeat_rate=0\n"
                     "keyboard.repeat_delay=2010\n",
                     &problems);
    CHECK(problems.size() == 3);
    CHECK(settings.keyboard_layout == 0);
    CHECK(settings.repeat_delay == 500);
    CHECK(settings.repeat_rate == 25);
}

TEST_CASE("settings T19: lock.idle is off or 1, 5, 15, 30 minutes and reaches the look in seconds",
          "[settings]")
{
    Settings settings = DefaultSettings();
    CHECK(settings.lock_idle_minutes == 0);
    CHECK(LookOf(settings).idle_seconds == 0);
    bool changed = false;
    CHECK(SettingAnswer("lock.idle=15", &settings, &changed) == "lock.idle=15");
    CHECK(changed);
    CHECK(LookOf(settings).idle_seconds == 900);
    CHECK(ValidSetLook(LookOf(settings)));
    for (const char* bad :
         {"lock.idle=2", "lock.idle=0", "lock.idle=31", "lock.idle=", "lock.idle=x"})
    {
        changed = true;
        CHECK(SettingAnswer(bad, &settings, &changed) == "lock.idle=");
        CHECK_FALSE(changed);
        CHECK(settings.lock_idle_minutes == 15);
    }
    CHECK(SettingAnswer("lock.idle=off", &settings, &changed) == "lock.idle=off");
    CHECK(LookOf(settings).idle_seconds == 0);
}

TEST_CASE("settings: power.button and power.screen_off are read, bounded and reach the look",
          "[settings]")
{
    Settings settings = DefaultSettings();
    CHECK(settings.power_button == PowerButton::Ask);
    CHECK(settings.screen_off_minutes == 0);
    CHECK(((LookOf(settings).flags >> FeatherOS::Desktop::Wire::LookScreenOffShift) & 3) == 0);
    bool changed = false;
    CHECK(SettingAnswer("power.button=shutdown", &settings, &changed) == "power.button=shutdown");
    CHECK(settings.power_button == PowerButton::ShutDown);
    CHECK(SettingAnswer("power.button=nothing", &settings, &changed) == "power.button=nothing");
    CHECK(settings.power_button == PowerButton::Nothing);
    CHECK(SettingAnswer("power.screen_off=10", &settings, &changed) == "power.screen_off=10");
    CHECK(((LookOf(settings).flags >> FeatherOS::Desktop::Wire::LookScreenOffShift) & 3) == 2);
    CHECK(ValidSetLook(LookOf(settings)));
    for (const char* bad : {"power.button=", "power.button=x", "power.screen_off=7",
                            "power.screen_off=0", "power.screen_off=20", "power.screen_off="})
    {
        changed = true;
        CHECK(SettingAnswer(bad, &settings, &changed) ==
              std::string(bad).substr(0, std::string(bad).find('=') + 1));
        CHECK_FALSE(changed);
    }
    CHECK(settings.power_button == PowerButton::Nothing);
    CHECK(settings.screen_off_minutes == 10);
    CHECK(SettingAnswer("power.screen_off=off", &settings, &changed) == "power.screen_off=off");
    CHECK(settings.screen_off_minutes == 0);
}

TEST_CASE("settings: the sound volume and mute are read, bounded and written back", "[settings]")
{
    std::vector<std::string> problems;
    const Settings read =
        ParseSettings("sound.volume=35\nsound.muted=on\n", DefaultSettings(), &problems);
    CHECK(problems.empty());
    CHECK(read.sound_volume == 35);
    CHECK(read.sound_muted);
    CHECK(FormatSettings(read).find("sound.volume=35\nsound.muted=on\n") != std::string::npos);

    Settings settings;
    bool changed = false;
    CHECK(SettingAnswer("sound.volume=101", &settings, &changed) == "sound.volume=");
    CHECK_FALSE(changed);
    CHECK(SettingAnswer("sound.volume=0", &settings, &changed) == "sound.volume=0");
    CHECK(changed);
}

TEST_CASE("settings: the Menu Bar switches turn status items on and off in bar.items", "[settings]")
{
    Settings settings = DefaultSettings();
    bool changed = false;
    CHECK(SettingAnswer("bar.battery", &settings, &changed) == "bar.battery=on");
    CHECK(SettingAnswer("bar.cpu", &settings, &changed) == "bar.cpu=on");
    CHECK(SettingAnswer("bar.sound", &settings, &changed) == "bar.sound=on");

    CHECK(SettingAnswer("bar.battery=off", &settings, &changed) == "bar.battery=off");
    CHECK(changed);
    CHECK(SettingAnswer("bar.battery=on", &settings, &changed) == "bar.battery=on");
    CHECK(changed);
    CHECK(settings.bar_items == std::vector<std::string>{"quill", "workspaces", "cpu", "battery",
                                                         "network", "volume", "notifications",
                                                         "clock"});
    CHECK(SettingAnswer("bar.battery=on", &settings, &changed) == "bar.battery=on");
    CHECK_FALSE(changed);

    CHECK(SettingAnswer("bar.sound=off", &settings, &changed) == "bar.sound=off");
    CHECK(SettingAnswer("bar.cpu=off", &settings, &changed) == "bar.cpu=off");
    CHECK(SettingAnswer("bar.network=off", &settings, &changed) == "bar.network=off");
    CHECK(settings.bar_items ==
          std::vector<std::string>{"quill", "workspaces", "battery", "notifications", "clock"});
    // A new item goes before the first listed item that follows it, else last.
    CHECK(SettingAnswer("bar.network=on", &settings, &changed) == "bar.network=on");
    CHECK(SettingAnswer("bar.sound=on", &settings, &changed) == "bar.sound=on");
    CHECK(settings.bar_items == std::vector<std::string>{"quill", "workspaces", "battery",
                                                         "network", "volume", "notifications",
                                                         "clock"});
    settings.bar_items = {"clock"};
    CHECK(SettingAnswer("bar.cpu=on", &settings, &changed) == "bar.cpu=on");
    CHECK(settings.bar_items == std::vector<std::string>{"cpu", "clock"});
    settings.bar_items.clear();
    CHECK(SettingAnswer("bar.cpu=on", &settings, &changed) == "bar.cpu=on");
    CHECK(settings.bar_items == std::vector<std::string>{"cpu"});

    CHECK(SettingAnswer("bar.cpu=maybe", &settings, &changed) == "bar.cpu=");

    for (const char* name : {"workspaces", "notifications", "clock"})
    {
        const std::string key = std::string("bar.") + name;
        Settings shown = DefaultSettings();
        CHECK(SettingAnswer(key, &shown, &changed) == key + "=on");
        CHECK(SettingAnswer(key + "=off", &shown, &changed) == key + "=off");
        CHECK(changed);
        CHECK(Parse(FormatSettings(shown)).bar_items == shown.bar_items);
        CHECK(std::find(shown.bar_items.begin(), shown.bar_items.end(), name) ==
              shown.bar_items.end());
        CHECK(SettingAnswer(key + "=on", &shown, &changed) == key + "=on");
        CHECK(shown.bar_items == DefaultSettings().bar_items);
    }

    // A saved list without the battery stays without it.
    CHECK(SettingAnswer("bar.battery",
                        &(settings = Parse("bar.items=quill,clock\n")), &changed) ==
          "bar.battery=off");

    // The switches are not written to the file: bar.items carries them.
    CHECK(FormatSettings(settings).find("bar.cpu") == std::string::npos);
    CHECK(Parse("bar.items=battery,clock\n").bar_items ==
          std::vector<std::string>{"battery", "clock"});

    Settings before = DefaultSettings();
    Settings after = before;
    SetBarItem(&after, "cpu", false);
    const std::vector<std::string> told = ChangedSettings(before, after);
    CHECK(std::find(told.begin(), told.end(), "bar.cpu=off") != told.end());
    CHECK(std::find(told.begin(), told.end(),
                    "bar.items=quill,workspaces,battery,network,volume,notifications,clock") != told.end());
}
