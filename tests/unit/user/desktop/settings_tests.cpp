#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/settings.h"
#include "user/ui/fake_files.h"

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
    settings.dock_size = 60;
    settings.dnd = true;
    settings.notify_seconds = 10;
    settings.others = {{"dock.position", "left"}, {"favorites", "files,notes"}, {"future.key", "x"}};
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
    CHECK(settings.dock_items.size() == 9);
    CHECK(settings.dock_items.front() == "files");
    CHECK(settings.dock_size == 44);
    CHECK_FALSE(settings.dnd);
    CHECK(settings.notify_seconds == 5);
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
    CHECK(back.dock_size == 60);
    CHECK(back.dnd);
    CHECK(back.notify_seconds == 10);
    CHECK(back.others == settings.others);
    CHECK(FormatSettings(back) == FormatSettings(settings));
}

TEST_CASE("every family, mode and accent is read and written", "[settings]")
{
    const char* const families[] = {"dusk", "paper", "ember", "hc"};
    const char* const accents[] = {"default", "blue", "teal",  "green",
                                   "amber",   "coral", "pink", "violet"};
    for (uint32_t family = 0; family < 4; ++family)
    {
        for (const bool light : {false, true})
        {
            const Settings settings =
                Parse(std::string("theme.family=") + families[family] +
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

TEST_CASE("the look carries the theme, the flags and the counts", "[settings]")
{
    const Wire::SetLook defaults = LookOf(DefaultSettings());
    CHECK(defaults.theme == 0);
    CHECK(defaults.accent == 0);
    CHECK(defaults.flags == 0);
    CHECK(defaults.workspace_count == 4);
    CHECK(defaults.pointer_size == 24);
    CHECK(defaults.reserved == 0);
    const Wire::SetLook look = LookOf(Changed());
    CHECK(look.theme == 5);
    CHECK(look.accent == 5);
    CHECK(look.flags ==
          (Wire::LookReduceMotion | Wire::LookButtonsRight | Wire::LookPlainWallpaper));
    CHECK(look.workspace_count == 7);
    CHECK(ValidSetLook(look));
    CHECK(ValidSetLook(defaults));
}

TEST_CASE("a bad value is the default and one problem", "[settings]")
{
    const char* const bad[] = {
        "theme.family=neon",  "theme.family=",       "theme.mode=auto",    "theme.mode=Dark",
        "theme.accent=red",   "motion=yes",          "window.buttons=up",  "wallpaper=photo",
        "workspaces.count=0", "workspaces.count=10", "workspaces.count=x", "workspaces.count=-1",
        "dock.size=31",       "dock.size=65",        "dock.size=4x",       "notify.dnd=1",
        "notify.seconds=7",   "notify.seconds=11",   "notify.seconds=-5",  "dock.items=Files",
        "dock.items=a,,b",    "dock.items=a,a",      "dock.items=a,",      "dock.items=.hidden",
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
    const Settings settings = ParseSettings("dock.items=A\ndock.size=1\n", DefaultSettings({"x"}),
                                            &problems);
    CHECK(problems.size() == 2);
    CHECK(settings.dock_items == std::vector<std::string>({"x"}));
}

TEST_CASE("an empty dock list is a list, a missing one is the default", "[settings]")
{
    CHECK(Parse("dock.items=\n").dock_items.empty());
    CHECK(Parse("motion=on\n").dock_items.size() == 9);
    CHECK(Parse("dock.items=a,b,c\n").dock_items.size() == 3);
    std::string sixteen = "dock.items=";
    for (int i = 0; i < 16; ++i)
    {
        sixteen += (i == 0 ? "" : ",") + std::string("a") + std::to_string(i);
    }
    CHECK(Parse(sixteen + "\n").dock_items.size() == 16);
    std::vector<std::string> problems;
    CHECK(Parse(sixteen + ",b\n", &problems).dock_items.size() == 9);
    CHECK(problems.size() == 1);
}

TEST_CASE("unknown keys and the keys that do nothing are kept in order", "[settings]")
{
    const Settings settings = Parse(
        "zzz=1\ndock.position=left\ndock.autohide=on\nbar.items=clock,cpu\ndesktop.icons=off\n"
        "desktop.menu=on\nfavorites=a,b\nrecent=c\nfuture.thing=ok\n");
    REQUIRE(settings.others.size() == 9);
    CHECK(settings.others[0].first == "zzz");
    CHECK(settings.others[1] == std::make_pair(std::string("dock.position"), std::string("left")));
    CHECK(settings.others[8].first == "future.thing");
    const std::string text = FormatSettings(settings);
    CHECK(text.find("dock.position=left\n") != std::string::npos);
    CHECK(text.find("future.thing=ok\n") != std::string::npos);
    CHECK(text.find("zzz=1\n") < text.find("dock.position=left\n"));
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
    for (const char* line : {"nothing", "=value", "Upper=1", "a b=1", "key=a\x01"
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
            CHECK(files.Data(Path) ==
                  (error == Document::Error::None ? new_text : exists ? old_text : "<none>"));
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
