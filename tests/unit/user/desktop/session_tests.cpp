#include <catch2/catch_test_macros.hpp>

#include "user/desktop/session/control.h"
#include "user/desktop/session/control_reader.h"
#include "user/desktop/session/greeter_wire.h"
#include "user/desktop/session/launch_plan.h"
#include "user/desktop/session/lock.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/roles.h"
#include "user/desktop/session/session_wire.h"
#include "user/desktop/wire/glyphs.h"
#include "user/ui/glyph_ids.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Session;
namespace Wire = FeatherOS::Desktop::Wire;

namespace
{

using Bytes = std::vector<uint8_t>;

class MemorySource : public FileSource
{
public:
    std::map<std::string, std::string> files;
    std::vector<std::string> extra_names; // listed but not readable
    bool listable = true;
    size_t reads = 0;

    bool List(std::vector<std::string>* names, size_t limit) override
    {
        if (!listable)
        {
            return false;
        }
        names->clear();
        for (const auto& file : files)
        {
            names->push_back(file.first);
        }
        for (const std::string& name : extra_names)
        {
            names->push_back(name);
        }
        if (names->size() > limit)
        {
            names->resize(limit);
        }
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t limit) override
    {
        ++reads;
        const auto found = files.find(name);
        if (found == files.end())
        {
            return false;
        }
        *bytes = found->second.substr(0, limit + 1);
        return true;
    }
};

std::string ReadHostFile(const std::string& path)
{
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.good());
    std::stringstream text;
    text << stream.rdbuf();
    return text.str();
}

MemorySource DirectorySource(const std::string& directory)
{
    MemorySource source;
    for (const auto& item : std::filesystem::directory_iterator(directory))
    {
        source.files[item.path().filename().string()] = ReadHostFile(item.path().string());
    }
    return source;
}

constexpr char Minimal[] = "name=Demo\ncommand=/system/demo\n";

bool Parses(const std::string& text, AppEntry* entry = nullptr, std::string* why = nullptr)
{
    AppEntry local;
    std::string reason;
    const bool ok = ParseAppEntry("demo", text, entry != nullptr ? entry : &local,
                                  why != nullptr ? why : &reason);
    return ok;
}

std::string Why(const std::string& text)
{
    AppEntry entry;
    std::string reason;
    REQUIRE_FALSE(ParseAppEntry("demo", text, &entry, &reason));
    return reason;
}

} // namespace

// The prototype's APPS table (docs/design/gui/prototype.html, `const APPS`) is the reference for
// the nine entries; the test registry runs `wintest --app ID` for each (D19).
TEST_CASE("session.registry: the nine entries of the test registry", "[session]")
{
    struct Row
    {
        const char* id;
        const char* name;
        const char* short_name;
        const char* icon;
        uint32_t color;
        Category category;
        const char* description;
        uint32_t role;
    };
    const Row rows[] = {
        {"calc", "Calculator", "Calculator", "calc", 0x9a7b4f, Category::Accessories,
         "Arithmetic and functions", 0},
        {"elements", "UI Elements", "Elements", "shapes", 0xa86a3c, Category::Accessories,
         "Component gallery for this design", 0},
        {"featherfall", "Featherfall", "Featherfall", "blocks", 0x6f55a8, Category::Games,
         "Falling-block puzzle", 0},
        {"files", "Files", "Files", "folder", 0x3d78b0, Category::System, "Browse the disks", 0},
        {"notes", "Notes", "Notes", "note", 0xb0832a, Category::Accessories, "Plain-text editor",
         0},
        {"settings", "System Settings", "Settings", "sliders", 0x555d68, Category::Settings,
         "Configure this computer", RoleSettings},
        {"tasks", "Task Manager", "Tasks", "pulse", 0x2f6f8f, Category::System,
         "Processes and performance", 0},
        {"terminal", "Terminal", "Terminal", "term", 0x34465c, Category::System,
         "Shell on a pseudo-terminal", 0},
        {"wickdeep", "Wickdeep", "Wickdeep", "lamp", 0x8f4a6e, Category::Games,
         "Turn-based dungeon crawl", 0},
    };
    MemorySource source = DirectorySource(FEATHEROS_APPS_TEST_DIRECTORY);
    Registry registry;
    registry.Load(source);
    CHECK(registry.Problems().empty());
    REQUIRE(registry.Entries().size() == 9);
    for (size_t index = 0; index < 9; ++index)
    {
        INFO(rows[index].id);
        const AppEntry& entry = registry.Entries()[index];
        CHECK(entry.id == rows[index].id);
        CHECK(entry.name == rows[index].name);
        CHECK(entry.short_name == rows[index].short_name);
        CHECK(entry.description == rows[index].description);
        CHECK(entry.glyph == Wire::GlyphByName(rows[index].icon, std::strlen(rows[index].icon)));
        CHECK(entry.glyph != 0);
        CHECK(entry.color == rows[index].color);
        CHECK(entry.category == rows[index].category);
        CHECK(entry.command == std::string("/system/wintest --app ") + rows[index].id);
        CHECK(entry.role == rows[index].role);
        CHECK(entry.rights == FeatherOS::User::RightsAll);
        CHECK(entry.view.empty());
        CHECK(entry.flags == 0);
        CHECK(registry.Find(rows[index].id) == &entry);
    }
    CHECK(registry.Find("nothing") == nullptr);
    CHECK(registry.Find("") == nullptr);
    CHECK(registry.Find("FILES") == nullptr);
    CHECK(registry.Find("files.app") == nullptr);
    // The colour of a tile is the toolkit's own (tokens.cpp has the prototype's eleven).
    CHECK(FeatherOS::UI::AppCount == 11);
}

TEST_CASE("session.registry: the shipped elements.app is the design's example", "[session]")
{
    const std::string text = ReadHostFile(FEATHEROS_APPS_DIRECTORY "/elements.app");
    AppEntry entry;
    std::string why;
    REQUIRE(ParseAppEntry("elements", text, &entry, &why));
    CHECK(entry.name == "UI Elements");
    CHECK(entry.short_name == "Elements");
    CHECK(entry.description == "Component gallery for this design");
    CHECK(entry.glyph == Wire::GlyphByName("shapes", 6));
    CHECK(entry.color == 0xa86a3c);
    CHECK(entry.category == Category::Accessories);
    CHECK(entry.command == "/system/elements");
    CHECK(entry.keywords == "controls widgets");
    CHECK(entry.flags == AppSingle);
    CHECK(entry.role == 0);
    CHECK(entry.rights == (FeatherOS::User::RightSignal | FeatherOS::User::RightIpc));
    CHECK(entry.confined);
    CHECK(entry.view.empty());
    CHECK(text.size() <= MaxEntryBytes);
    // Every file of the folder is a valid entry of its name; the apps of security S8-3 are
    // confined with the same two rights.
    const std::set<std::string> boxed = {"notes", "calculator", "elements", "featherfall",
                                         "wickdeep"};
    for (const auto& item : std::filesystem::directory_iterator(FEATHEROS_APPS_DIRECTORY))
    {
        const std::string name = item.path().filename().string();
        REQUIRE(name.size() > 4);
        AppEntry shipped;
        CHECK(ParseAppEntry(name.substr(0, name.size() - 4), ReadHostFile(item.path().string()),
                            &shipped, &why));
        const std::string id = name.substr(0, name.size() - 4);
        CHECK(shipped.confined == (boxed.count(id) != 0));
        if (shipped.confined)
        {
            CHECK(shipped.rights == (FeatherOS::User::RightSignal | FeatherOS::User::RightIpc));
            CHECK(shipped.view.empty());
        }
    }
}

TEST_CASE("session.registry: the screenshot program is hidden and may only capture", "[session]")
{
    AppEntry entry;
    std::string why;
    REQUIRE(ParseAppEntry("screenshot", ReadHostFile(FEATHEROS_APPS_DIRECTORY "/screenshot.app"),
                          &entry, &why));
    CHECK(entry.flags == AppHidden);
    CHECK(entry.role == RoleCapture);
    CHECK(entry.rights == FeatherOS::User::RightIpc);
    LaunchPlan plan;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    CHECK(plan.Roles() == RoleCapture);
}

TEST_CASE("session.registry: the games ask for the whole screen and start like any app",
          "[session]")
{
    for (const char* id : {"featherfall", "wickdeep"})
    {
        AppEntry entry;
        std::string why;
        REQUIRE(ParseAppEntry(id,
                              ReadHostFile(std::string(FEATHEROS_APPS_DIRECTORY "/") + id + ".app"),
                              &entry, &why));
        CHECK(entry.category == Category::Games);
        CHECK(entry.flags == (AppSingle | AppFullScreen));
        CHECK(entry.command == std::string("/system/") + id);
        CHECK(entry.role == 0);
        LaunchPlan plan;
        uint32_t status = 0;
        REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
        CHECK(plan.Single());
        CHECK(plan.Roles() == 0);
    }
}

TEST_CASE("session.registry: an id is a file name without a path", "[session]")
{
    CHECK(ValidAppId("a"));
    CHECK(ValidAppId("files"));
    CHECK(ValidAppId("a-b.c-9"));
    CHECK(ValidAppId("9"));
    CHECK(ValidAppId("-a"));
    CHECK(ValidAppId(std::string(MaxIdLength, 'a')));
    // 31 is the longest: one more is refused (an over-long id never reaches a path or a table).
    CHECK_FALSE(ValidAppId(std::string(MaxIdLength + 1, 'a')));
    CHECK_FALSE(ValidAppId(std::string(1000, 'a')));
    CHECK_FALSE(ValidAppId(""));
    CHECK_FALSE(ValidAppId("."));
    CHECK_FALSE(ValidAppId(".."));
    CHECK_FALSE(ValidAppId(".hidden"));
    CHECK_FALSE(ValidAppId("a/b"));
    CHECK_FALSE(ValidAppId("../a"));
    CHECK_FALSE(ValidAppId("a\\b"));
    CHECK_FALSE(ValidAppId("A"));
    CHECK_FALSE(ValidAppId("a b"));
    CHECK_FALSE(ValidAppId("a_b"));
    CHECK_FALSE(ValidAppId("caf\xC3\xA9"));
    CHECK_FALSE(ValidAppId(std::string("a\0b", 3)));
    CHECK_FALSE(ValidAppId("a\n"));
    AppEntry entry;
    std::string why;
    CHECK_FALSE(ParseAppEntry(std::string(MaxIdLength + 1, 'a'), Minimal, &entry, &why));
    CHECK(why == "bad id");
    CHECK_FALSE(ParseAppEntry("../x", Minimal, &entry, &why));
    CHECK(ParseAppEntry(std::string(MaxIdLength, 'a'), Minimal, &entry, &why));
}

TEST_CASE("session.registry: every key and its default", "[session]")
{
    AppEntry entry;
    REQUIRE(Parses(Minimal, &entry));
    CHECK(entry.id == "demo");
    CHECK(entry.name == "Demo");
    CHECK(entry.short_name == "Demo");
    CHECK(entry.description.empty());
    CHECK(entry.keywords.empty());
    CHECK(entry.glyph == Wire::GlyphByName("shapes", 6));
    CHECK(entry.color == 0x555d68);
    CHECK(entry.category == Category::Accessories);
    CHECK(entry.flags == 0);
    CHECK(entry.role == 0);
    CHECK(entry.rights == FeatherOS::User::RightsAll);
    CHECK(entry.view.empty());

    REQUIRE(Parses("name=Demo\nshort=D\ndescription=A demo\nicon=gear\ncolor=#0A1b2C\n"
                   "category=Games\ncommand=/bin/demo one \"two words\"\nkeywords=x y\n"
                   "flags=single,hidden full-screen\nrole=settings\nrights=signal,ipc\n"
                   "view=/home:rw,/system:rx\n",
                   &entry));
    CHECK(entry.short_name == "D");
    CHECK(entry.description == "A demo");
    CHECK(entry.glyph == Wire::GlyphByName("gear", 4));
    CHECK(entry.color == 0x0A1B2C);
    CHECK(entry.category == Category::Games);
    CHECK(entry.command == "/bin/demo one \"two words\"");
    CHECK(entry.keywords == "x y");
    CHECK(entry.flags == (AppSingle | AppHidden | AppFullScreen));
    CHECK(entry.role == RoleSettings);
    CHECK(entry.rights == ((1ULL << 2) | (1ULL << 11)));

    CHECK(entry.view == "/home:rw,/system:rx");
    REQUIRE(Parses("name=Demo\ncommand=/x\nrole=tasks\n", &entry));
    CHECK(entry.role == RoleTasks);

    // An empty value is the default of an optional key.
    REQUIRE(Parses("name=Demo\ncommand=/x\nshort=\nicon=\ncolor=\ncategory=\nflags=\nrole=\n"
                   "view=\ndescription=\nkeywords=\n",
                   &entry));
    CHECK(entry.short_name == "Demo");
    CHECK(entry.rights == FeatherOS::User::RightsAll);
    // Comments, blank lines, a CRLF file, values trimmed of spaces, an unknown key.
    REQUIRE(Parses("# comment\n\nname=  Demo  \r\ncommand=/x\r\nfuture=whatever\n# end", &entry));
    CHECK(entry.name == "Demo");
    REQUIRE(Parses("name=Demo\ncommand=/x", &entry));
    REQUIRE(Parses("Name=Demo\nname=Real\ncommand=/x\n", &entry));
    CHECK(entry.name == "Real");
    for (const char* category : {"System", "Accessories", "Games", "Settings"})
    {
        CHECK(Parses(std::string("name=D\ncommand=/x\ncategory=") + category + "\n"));
    }
    CHECK(Parses("name=D\ncommand=/x\nrights=none\n", &entry));
    CHECK(entry.rights == 0);
    CHECK(Parses("name=D\ncommand=/x\nrights=all\n", &entry));
    CHECK(entry.rights == FeatherOS::User::RightsAll);
}

TEST_CASE("session.registry: confined=yes confines an entry with an empty view", "[session]")
{
    AppEntry entry;
    REQUIRE(Parses("name=D\ncommand=/x\n", &entry));
    CHECK_FALSE(entry.confined);
    REQUIRE(Parses("name=D\ncommand=/x\nconfined=yes\n", &entry));
    CHECK(entry.confined);
    CHECK(entry.view.empty());
    REQUIRE(Parses("name=D\ncommand=/x\nconfined=no\n", &entry));
    CHECK_FALSE(entry.confined);
    // The key may come after the others, and an empty `view=` stays empty.
    REQUIRE(Parses("name=D\nview=\ncommand=/x\nconfined=yes\n", &entry));
    CHECK(entry.confined);
    CHECK(entry.view.empty());

    // A view confines too, with the key or without it.
    REQUIRE(Parses("name=D\ncommand=/x\nview=/data:r\n", &entry));
    CHECK(entry.confined);
    REQUIRE(Parses("name=D\ncommand=/x\nview=/data:r\nconfined=yes\n", &entry));
    CHECK(entry.confined);

    CHECK(Why("name=D\ncommand=/x\nview=/data:r\nconfined=no\n") == "view needs confined");
    for (const char* bad : {"", "Yes", "true", "1", "yes ok", "y", "no,yes"})
    {
        CHECK(Why(std::string("name=D\ncommand=/x\nconfined=") + bad + "\n") == "bad confined");
    }
    CHECK(Why("name=D\ncommand=/x\nconfined=yes\nconfined=yes\n") == "duplicate key");
}

TEST_CASE("session.registry: each rule of 1.1 by a file that breaks it", "[session]")
{
    const auto with = [](const std::string& line)
    { return "name=Demo\ncommand=/x\n" + line + "\n"; };
    const std::vector<std::pair<std::string, std::string>> bad = {
        {"missing name", "command=/x\n"},
        {"missing name", "name=\ncommand=/x\n"},
        {"missing command", "name=Demo\n"},
        {"missing command", "name=Demo\ncommand=\n"},
        {"missing name", ""},
        {"line without a key", "name=Demo\ncommand=/x\njust words\n"},
        {"line without a key", "name=Demo\ncommand=/x\n=value\n"},
        {"duplicate key", "name=Demo\nname=Other\ncommand=/x\n"},
        {"duplicate key", "name=Demo\ncommand=/x\nflags=single\nflags=hidden\n"},
        {"unknown icon", with("icon=nosuchglyph")},
        {"unknown icon", with("icon=Folder")},
        {"unknown icon", with("icon=glyph.folder")},
        {"bad color", with("color=a86a3c")},
        {"bad color", with("color=#a86a3")},
        {"bad color", with("color=#a86a3cc")},
        {"bad color", with("color=#a86a3g")},
        {"bad color", with("color=#+86a3c")},
        {"unknown category", with("category=system")},
        {"unknown category", with("category=Other")},
        {"unknown flag", with("flags=single,bogus")},
        {"unknown flag", with("flags=Single")},
        {"unknown role", with("role=shell")},
        {"unknown role", with("role=Settings")},
        {"unknown role", with("role=assistive")},
        {"unknown role", with("role=lock")},
        {"unknown role", with("role=Capture")},
        {"unknown role", with("role=Tasks")},
        {"unknown role", with("role=tester")},
        {"bad rights", with("rights=")},
        {"bad rights", with("rights=  ")},
        {"bad rights", with("rights=everything")},
        {"bad rights", with("rights=signal,")},
        {"bad rights", with("rights=,signal")},
        {"bad rights", with("rights=signal,,ipc")},
        {"bad rights", with("rights=all,signal")},
        {"bad rights", with("rights=signal ipc")},
        {"bad rights", with("rights=Signal")},
        {"bad view", with("view=/home")},
        {"bad view", with("view=home:r")},
        {"bad view", with("view=/home:")},
        {"bad view", with("view=/home:rwxr")},
        {"bad view", with("view=/home:rr")},
        {"bad view", with("view=/home:q")},
        {"bad view", with("view=/home/../etc:r")},
        {"bad view", with("view=/a:r,/b:r,/c:r,/d:r,/e:r,/f:r,/g:r,/h:r,/i:r,/j:r,/k:r,/l:r,/m:r,/"
                          "n:r,/o:r,/p:r,/q:r")},
        {"bad view", with("view=/a:r,/b:r,/c:r,/d:r,/e:r,/f:r,/g:r,/h:r,/i:r,/j:r,/k:r")},
        {"bad view", with("view=/a:r,/b:r,/c:r,/d:r,/e:r,/f:r,/g:r,/h:r,/i:r,/j:r")},
        {"bad command", "name=Demo\ncommand=demo\n"},
        {"bad command", "name=Demo\ncommand=bin/demo\n"},
        {"bad command", "name=Demo\ncommand=/bin/../demo\n"},
        {"bad command", "name=Demo\ncommand=/bin/./demo\n"},
        {"bad command", "name=Demo\ncommand=//demo\n"},
        {"bad command", "name=Demo\ncommand=/bin/\n"},
        {"bad command", "name=Demo\ncommand=/\n"},
        {"bad command", "name=Demo\ncommand=\"/demo\n"},
        {"bad command", "name=Demo\ncommand=\"\"\n"},
        {"bad command", "name=Demo\ncommand=/a 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16\n"},
        {"not plain UTF-8 text", "name=Demo\ncommand=/x\nname2=\x01\n"},
        {"not plain UTF-8 text", "name=Demo\ncommand=/x\nkeywords=\x7F\n"},
        {"not plain UTF-8 text", "name=Demo\ncommand=/x\nkeywords=\xC2\x85\n"},
        {"not plain UTF-8 text", "name=Demo\ncommand=/x\nkeywords=\xFF\n"},
        {"not plain UTF-8 text", "name=Demo\ncommand=/x\nkeywords=\xED\xA0\x80\n"},
        {"not plain UTF-8 text", std::string("name=Demo\ncommand=/x\n\0", 22)},
        {"not plain UTF-8 text", "name=Demo\ncommand=/x\tmore\n"},
        {"bad name", "name=\xC2\xA0\ncommand=/x\n"},
        {"bad name", "name=\xE3\x80\x80\xE2\x80\x80\ncommand=/x\n"},
        {"bad name", "name=\xE2\x80\x8B\ncommand=/x\n"},
        {"bad name", "name=gp\xE2\x80\xAE"
                     "j.exe\ncommand=/x\n"},
        {"bad name", "name=ab\xE2\x81\xA6"
                     "cd\ncommand=/x\n"},
        {"bad name", "name=ab\xEF\xBB\xBF"
                     "cd\ncommand=/x\n"},
        {"bad name", "name=ab\xD8\x9C"
                     "cd\ncommand=/x\n"},
        {"bad name", "name=ab\xE2\x80\xA8"
                     "cd\ncommand=/x\n"},
        {"bad short name", "name=Demo\nshort=\xC2\xA0\ncommand=/x\n"},
        {"bad short name", "name=Demo\nshort=a\xE2\x80\x8F"
                           "b\ncommand=/x\n"},
        {"bad description", "name=Demo\ndescription=a\xE2\x80\xAB"
                            "b\ncommand=/x\n"},
        {"stray carriage return", "name=Demo\r\r\ncommand=/x\n"},
        {"stray carriage return", "name=De\rmo\ncommand=/x\n"},
    };
    for (const auto& [reason, text] : bad)
    {
        INFO(text);
        CHECK(Why(text) == reason);
    }
    CHECK(Parses(with("rights=signal,net-client,ipc")));
    CHECK(Parses(with("view=/a:r,/b:w,/c:x,/d:rwx,/e:xwr,/f:r,/g:r,/h:r,/i:r")));
    CHECK(Parses("name=Demo\ncommand=/a 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n"));
    CHECK(Parses("name=Demo\ncommand=\"/bin/my demo\" \"a b\"\n"));
    CHECK(Parses(with("icon=arrow")));
    CHECK(Parses("name=Caf\xC3\xA9 \xE2\x82\xAC\ncommand=/x\n"));
    // The joiners and the zero-width non-joiner of other scripts are names' own.
    CHECK(Parses("name=a\xE2\x80\x8D"
                 "b\xE2\x80\x8C"
                 "c\ncommand=/x\n"));
    // A blank beside a letter is fine, a blank alone is not.
    CHECK(Parses("name=\xC2\xA0"
                 "a\ncommand=/x\n"));
}

TEST_CASE("session.registry: the bounds of 1.1 and 1.16", "[session]")
{
    const std::string base = "command=/x\n";
    const auto name = [&](size_t size) { return "name=" + std::string(size, 'n') + "\n" + base; };
    CHECK(Parses(name(MaxNameBytes)));
    CHECK(Why(name(MaxNameBytes + 1)) == "name too long");
    CHECK(Parses(name(1)));
    const auto key = [&](const char* name_key, size_t size)
    { return std::string("name=D\n") + base + name_key + "=" + std::string(size, 'k') + "\n"; };
    CHECK(Parses(key("short", MaxShortBytes)));
    CHECK(Why(key("short", MaxShortBytes + 1)) == "short name too long");
    CHECK(Parses(key("description", MaxDescriptionBytes)));
    CHECK(Why(key("description", MaxDescriptionBytes + 1)) == "description too long");
    CHECK(Parses(key("keywords", MaxKeywordsBytes)));
    CHECK(Why(key("keywords", MaxKeywordsBytes + 1)) == "keywords too long");
    // The command: 255 bytes.
    const auto command = [](size_t size)
    { return "name=D\ncommand=/" + std::string(size - 1, 'c') + "\n"; };
    CHECK(Parses(command(MaxCommandBytes)));
    CHECK(Why(command(MaxCommandBytes + 1)) == "bad command");
    // A multi-byte name counts bytes, not characters.
    std::string euro = "name=";
    for (size_t index = 0; index < 16; ++index)
    {
        euro += "\xE2\x82\xAC";
    }
    CHECK(Why(euro + "\n" + base) == "name too long");
    // The short name defaults to the name, cut to 23 bytes at a character.
    AppEntry cut;
    REQUIRE(Parses(name(MaxNameBytes), &cut));
    CHECK(cut.short_name == std::string(MaxShortBytes, 'n'));
    std::string tens = "name=";
    for (size_t index = 0; index < 10; ++index)
    {
        tens += "\xE2\x82\xAC";
    }
    REQUIRE(Parses(tens + "\n" + base, &cut));
    CHECK(cut.short_name.size() == 21);
    // Blanks in front of the name are not the short name's.
    REQUIRE(Parses("name=\xC2\xA0\xC2\xA0\xE3\x80\x80"
                   "abc\n" +
                       base,
                   &cut));
    CHECK(cut.short_name == "abc");
    CHECK(Wire::ValidUtf8(cut.short_name.data(), cut.short_name.size()));
    // Lines: 64, each at most 512 bytes; the file at most 4096.
    std::string lines = "name=D\ncommand=/x\n";
    for (size_t count = 2; count < MaxEntryLines; ++count)
    {
        lines += "# c\n";
    }
    CHECK(Parses(lines));
    CHECK(Parses(lines.substr(0, lines.size() - 1)));
    CHECK(Why(lines + "# one more\n") == "too many lines");
    CHECK(Why(lines + "\n") == "too many lines");
    std::string wide = "name=D\ncommand=/x\n#" + std::string(MaxEntryLineBytes - 1, 'w') + "\n";
    CHECK(Parses(wide));
    wide = "name=D\ncommand=/x\n#" + std::string(MaxEntryLineBytes, 'w') + "\n";
    CHECK(Why(wide) == "line too long");
    std::string big = "name=D\ncommand=/x\n";
    while (big.size() + 513 <= MaxEntryBytes)
    {
        big += "#" + std::string(MaxEntryLineBytes - 1, 'b') + "\n";
    }
    big.resize(MaxEntryBytes - 1, '#');
    big += "\n";
    CHECK(big.size() == MaxEntryBytes);
    CHECK(Parses(big));
    CHECK(Why(big + "#") == "file too long");
    CHECK(Why(std::string(1 << 20, 'a')) == "file too long");
    const std::string view = []
    {
        std::string out = "name=D\ncommand=/x\nview=/";
        out += std::string(MaxViewBytes - 3, 'v');
        out += ":r\n";
        return out;
    }();
    CHECK(Parses(view));
    CHECK(Why(view.substr(0, view.size() - 3) + "v:r\n") == "bad view");
}

TEST_CASE("session.registry: untrusted names, never echoed", "[session]")
{
    // The reason is the program's own words, whatever the file held.
    AppEntry entry;
    std::string why;
    CHECK_FALSE(ParseAppEntry("demo", "name=Demo\ncommand=/x\nicon=\x1B[31mred\n", &entry, &why));
    CHECK(why.find('\x1B') == std::string::npos);
    CHECK_FALSE(ParseAppEntry("demo", "name=Demo\ncommand=/x\nicon=<script>\n", &entry, &why));
    CHECK(why == "unknown icon");
    // A failed parse leaves the entry alone.
    AppEntry kept;
    kept.name = "kept";
    CHECK_FALSE(ParseAppEntry("demo", "name=Demo\n", &kept, &why));
    CHECK(kept.name == "kept");
}

TEST_CASE("session.registry: loading a folder", "[session]")
{
    const auto app = [](const std::string& name)
    { return "name=" + name + "\ncommand=/system/" + name + "\n"; };
    SECTION("sorted by file name, whatever the listing's order")
    {
        MemorySource source;
        source.files = {{"zed.app", app("Z")}, {"alpha.app", app("A")}, {"mid.app", app("M")}};
        Registry registry;
        registry.Load(source);
        REQUIRE(registry.Entries().size() == 3);
        CHECK(registry.Entries()[0].id == "alpha");
        CHECK(registry.Entries()[1].id == "mid");
        CHECK(registry.Entries()[2].id == "zed");
        CHECK(registry.Problems().empty());
    }
    SECTION("129 files: the first 128 by name, one line")
    {
        MemorySource source;
        for (size_t index = 0; index < 129; ++index)
        {
            char name[16];
            std::snprintf(name, sizeof(name), "a%03zu", index);
            source.files[std::string(name) + ".app"] = app(name);
        }
        Registry registry;
        registry.Load(source);
        CHECK(registry.Entries().size() == 128);
        CHECK(registry.Find("a127") != nullptr);
        CHECK(registry.Find("a128") == nullptr);
        CHECK(registry.Problems().size() == 1);
        CHECK(source.reads == 128);
    }
    SECTION("the 128 count accepted entries, so broken files do not push good ones out")
    {
        MemorySource source;
        for (size_t index = 0; index < 128; ++index)
        {
            char name[16];
            std::snprintf(name, sizeof(name), "b%03zu.app", index);
            source.files[name] = "name=Broken\n";
        }
        for (size_t index = 0; index < 5; ++index)
        {
            source.files["c" + std::to_string(index) + ".app"] = app("Good");
        }
        Registry registry;
        registry.Load(source);
        CHECK(registry.Entries().size() == 5);
        CHECK(registry.Find("c4") != nullptr);
        CHECK(registry.Problems().size() == 128);
        CHECK(source.reads == 133);
    }
    SECTION("128 good ones after 100 broken: 128 kept, the rest not read")
    {
        MemorySource source;
        for (size_t index = 0; index < 100; ++index)
        {
            char name[16];
            std::snprintf(name, sizeof(name), "b%03zu.app", index);
            source.files[name] = "name=Broken\n";
        }
        for (size_t index = 0; index < 130; ++index)
        {
            char name[16];
            std::snprintf(name, sizeof(name), "g%03zu.app", index);
            source.files[name] = app("Good");
        }
        Registry registry;
        registry.Load(source);
        CHECK(registry.Entries().size() == 128);
        CHECK(registry.Find("g127") != nullptr);
        CHECK(registry.Find("g128") == nullptr);
        CHECK(registry.Problems().size() == 101);
        CHECK(source.reads == 228);
    }
    SECTION("a bad file costs one line and nothing else")
    {
        MemorySource source;
        source.files = {{"good.app", app("G")},
                        {"bad.app", "name=Bad\n"},
                        {"huge.app", std::string(1 << 20, 'a')},
                        {"binary.app", std::string("name=\0\0", 7)}};
        Registry registry;
        registry.Load(source);
        REQUIRE(registry.Entries().size() == 1);
        CHECK(registry.Entries()[0].id == "good");
        CHECK(registry.Problems().size() == 3);
        for (const std::string& line : registry.Problems())
        {
            CHECK(line.size() < 80);
        }
    }
    SECTION("names that are not apps")
    {
        MemorySource source;
        source.files = {{"README", app("R")},      {"a.app.bak", app("B")}, {".app", app("E")},
                        {".hidden.app", app("H")}, {"Upper.app", app("U")}, {"a b.app", app("S")},
                        {"x.app", app("X")},       {"app", app("N")},       {"y.APP", app("Y")}};
        source.extra_names = {"../up.app", "dir/x.app", std::string(40, 'a') + ".app"};
        Registry registry;
        registry.Load(source);
        REQUIRE(registry.Entries().size() == 1);
        CHECK(registry.Entries()[0].id == "x");
        // Only names that end in .app and have a bad id are reported, as one line.
        CHECK(registry.Problems().size() == 1);
    }
    SECTION("a name listed twice is read once")
    {
        MemorySource source;
        source.files = {{"x.app", app("X")}};
        source.extra_names = {"x.app", "x.app"};
        Registry registry;
        registry.Load(source);
        CHECK(registry.Entries().size() == 1);
        CHECK(source.reads == 1);
    }
    SECTION("a file that cannot be read")
    {
        MemorySource source;
        source.files = {{"x.app", app("X")}};
        source.extra_names = {"gone.app"};
        Registry registry;
        registry.Load(source);
        CHECK(registry.Entries().size() == 1);
        REQUIRE(registry.Problems().size() == 1);
        CHECK(registry.Problems()[0] == "gone.app: cannot be read");
    }
    SECTION("a folder that cannot be listed, and a source that lists too much")
    {
        MemorySource source;
        source.files = {{"x.app", app("X")}};
        source.listable = false;
        Registry registry;
        registry.Load(source);
        CHECK(registry.Entries().empty());
        CHECK(registry.Problems().size() == 1);

        struct Greedy : FileSource
        {
            bool List(std::vector<std::string>* names, size_t) override
            {
                names->assign(100000, "x.app");
                return true;
            }
            bool Read(const std::string&, std::string* bytes, size_t) override
            {
                *bytes = "name=X\ncommand=/x\n";
                return true;
            }
        } greedy;
        registry.Load(greedy);
        CHECK(registry.Entries().size() == 1);
    }
    SECTION("a second load replaces the first")
    {
        MemorySource source;
        source.files = {{"x.app", app("X")}};
        Registry registry;
        registry.Load(source);
        source.files = {{"y.app", app("Y")}};
        registry.Load(source);
        REQUIRE(registry.Entries().size() == 1);
        CHECK(registry.Entries()[0].id == "y");
        CHECK(registry.Find("x") == nullptr);
    }
    SECTION("a file that grew past its bound while it was read")
    {
        MemorySource source;
        source.files = {{"x.app", app("X") + std::string(MaxEntryBytes, '#')}};
        Registry registry;
        registry.Load(source);
        CHECK(registry.Entries().empty());
        CHECK(registry.Problems().size() == 1);
    }
}

TEST_CASE("session.registry: 100000 mutated files never break the parser", "[session]")
{
    std::vector<std::string> seeds;
    for (const auto& item : std::filesystem::directory_iterator(FEATHEROS_APPS_TEST_DIRECTORY))
    {
        seeds.push_back(ReadHostFile(item.path().string()));
    }
    seeds.push_back(ReadHostFile(FEATHEROS_APPS_DIRECTORY "/elements.app"));
    seeds.push_back(
        "name=D\ncommand=\"/a b\" c\nrights=signal,ipc\nview=/a:rw,/b:x\nflags=single hidden\n");
    static const char* const Pieces[] = {"=",
                                         "\n",
                                         "#",
                                         "\"",
                                         ",",
                                         " ",
                                         "/",
                                         "..",
                                         ":",
                                         "\x01",
                                         "\xC2\x85",
                                         "\xFF",
                                         "\r",
                                         "\t",
                                         "name=",
                                         "command=",
                                         "icon=",
                                         "rights=",
                                         "view=",
                                         "flags=",
                                         "all",
                                         "\xE2\x82\xAC",
                                         "\xE2\x80\xAE",
                                         "\xC2\xA0",
                                         "\xEF\xBB\xBF",
                                         "short=",
                                         "description="};
    std::mt19937 random(42);
    size_t accepted = 0;
    for (int round = 0; round < 100000; ++round)
    {
        std::string text = seeds[random() % seeds.size()];
        const unsigned edits = 1 + random() % 4;
        for (unsigned edit = 0; edit < edits; ++edit)
        {
            if (text.empty())
            {
                text = "n";
            }
            const size_t at = random() % text.size();
            switch (random() % 5)
            {
            case 0:
                text[at] ^= static_cast<char>(1U << (random() % 8));
                break;
            case 1:
                text.insert(at, Pieces[random() % (sizeof(Pieces) / sizeof(Pieces[0]))]);
                break;
            case 2:
                text.erase(at, 1 + random() % 8);
                break;
            case 3:
                text.insert(at, std::string(1 + random() % 600, "nac/ "[random() % 5]));
                break;
            default:
                text.resize(random() % (text.size() + 1));
                break;
            }
        }
        AppEntry entry;
        std::string why;
        if (!ParseAppEntry("fuzz", text, &entry, &why))
        {
            CHECK_FALSE(why.empty());
            continue;
        }
        ++accepted;
        // Whatever the parser accepts is inside every bound.
        REQUIRE(entry.id == "fuzz");
        REQUIRE(text.size() <= MaxEntryBytes);
        REQUIRE(!entry.name.empty());
        REQUIRE(entry.name.size() <= MaxNameBytes);
        REQUIRE(entry.short_name.size() <= MaxShortBytes);
        REQUIRE(!entry.short_name.empty());
        REQUIRE(entry.description.size() <= MaxDescriptionBytes);
        REQUIRE(entry.keywords.size() <= MaxKeywordsBytes);
        REQUIRE(!entry.command.empty());
        REQUIRE(entry.command.size() <= MaxCommandBytes);
        REQUIRE(entry.view.size() <= MaxViewBytes);
        for (const std::string* shown : {&entry.name, &entry.short_name, &entry.description})
        {
            bool visible = false;
            for (size_t at = 0; at < shown->size();)
            {
                const size_t used =
                    Wire::Utf8SequenceLength(shown->data() + at, shown->size() - at);
                REQUIRE(used != 0);
                const uint32_t code = Wire::Utf8CodePoint(shown->data() + at, used);
                REQUIRE_FALSE(Wire::IsDirectionOrInvisible(code));
                visible = visible || !Wire::IsBlank(code);
                at += used;
            }
            REQUIRE((visible || shown == &entry.description));
        }
        REQUIRE(Wire::ValidGlyph(entry.glyph));
        REQUIRE(entry.glyph != 0);
        REQUIRE(entry.color <= 0xFFFFFF);
        REQUIRE(static_cast<uint8_t>(entry.category) <= 3);
        REQUIRE((entry.flags & ~(AppSingle | AppHidden | AppFullScreen)) == 0);
        REQUIRE((entry.role & ~(RoleSettings | RoleCapture)) == 0);
        REQUIRE((entry.rights & ~FeatherOS::User::RightsAll) == 0);
        for (const std::string* field : {&entry.name, &entry.short_name, &entry.description,
                                         &entry.keywords, &entry.command, &entry.view})
        {
            for (const char byte : *field)
            {
                REQUIRE(static_cast<uint8_t>(byte) >= 0x20);
                REQUIRE(byte != 0x7F);
            }
            REQUIRE(Wire::ValidUtf8(field->data(), field->size()));
        }
        // A plan can always be made from it, and it names the same program.
        LaunchPlan plan;
        uint32_t status = 99;
        REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
        REQUIRE(plan.WordCount() >= 1);
        REQUIRE(plan.WordCount() <= MaxCommandWords);
        REQUIRE(plan.Word(0)[0] == '/');
        REQUIRE(plan.Word(plan.WordCount()) == nullptr);
    }
    CHECK(accepted > 1000);
}

TEST_CASE("session.roles: a grant to a process, and nothing else gives a role", "[session]")
{
    RoleTable table;
    CHECK(table.Count() == 0);
    CHECK(table.Of(0) == 0);
    CHECK(table.Of(7) == 0);
    CHECK(table.AppOf(7) == nullptr);
    CHECK_FALSE(table.Holds(7, RoleShell));

    Grant shell = {};
    shell.process_low = 7;
    shell.roles = RoleShell;
    std::strcpy(shell.app_id, "shell");
    REQUIRE(table.Grant(shell));
    CHECK(table.Of(7) == RoleShell);
    CHECK(table.Holds(7, RoleShell));
    CHECK_FALSE(table.Holds(7, RoleAssistive));
    CHECK_FALSE(table.Holds(7, 0));
    CHECK(std::string(table.AppOf(7)) == "shell");
    CHECK(table.Of(8) == 0);
    CHECK(table.Count() == 1);

    // The process is the 64-bit pair, whole.
    Grant high = {};
    high.process_low = 7;
    high.process_high = 1;
    high.roles = RoleAssistive;
    std::strcpy(high.app_id, "uitest");
    REQUIRE(table.Grant(high));
    CHECK(table.Of(7) == RoleShell);
    CHECK(table.Of(ProcessOf(7, 1)) == RoleAssistive);
    CHECK(table.Of(uint64_t{1} << 32) == 0);

    // A second Shell is refused, and nothing changed.
    Grant second = shell;
    second.process_low = 9;
    CHECK_FALSE(table.Grant(second));
    CHECK(table.Of(9) == 0);
    CHECK(table.Count() == 2);
    // The same process cannot be granted twice, not to add a role either.
    Grant again = shell;
    again.roles = RoleSettings;
    CHECK_FALSE(table.Grant(again));
    CHECK(table.Of(7) == RoleShell);
    // One assistive process at most (one reader, M42 1.15).
    Grant third = high;
    third.process_high = 2;
    CHECK_FALSE(table.Grant(third));
    CHECK(table.Of(ProcessOf(7, 2)) == 0);
    CHECK(table.Count() == 2);

    // Revoke takes everything, and a revoked shell can be replaced.
    table.Revoke(7);
    CHECK(table.Of(7) == 0);
    CHECK(table.AppOf(7) == nullptr);
    CHECK(table.Count() == 1);
    REQUIRE(table.Grant(second));
    CHECK(table.Of(9) == RoleShell);
    // A revoked reader is replaced too.
    table.Revoke(ProcessOf(7, 1));
    REQUIRE(table.Grant(third));
    table.Revoke(7);
    table.Revoke(0);
    table.Revoke(12345);
    CHECK(table.Count() == 2);
    // A revoked process that is granted again is a new grant.
    table.Revoke(9);
    shell.process_low = 9;
    REQUIRE(table.Grant(shell));
}

TEST_CASE("session.roles: grants that are not valid change nothing", "[session]")
{
    RoleTable table;
    const auto make = [](uint32_t low, uint32_t high, uint32_t roles, const char* id)
    {
        Grant grant = {};
        grant.process_low = low;
        grant.process_high = high;
        grant.roles = roles;
        std::strcpy(grant.app_id, id);
        return grant;
    };
    CHECK_FALSE(table.Grant(make(0, 0, RoleShell, "shell")));
    CHECK_FALSE(table.Grant(make(5, 0, RoleShell | RoleLock, "shell")));
    CHECK_FALSE(table.Grant(make(5, 0, RoleSettings | RoleLock, "lock")));
    CHECK_FALSE(table.Grant(make(5, 0, RoleTasks | RoleLock, "tasks")));
    CHECK_FALSE(table.Grant(make(5, 0, 256, "shell")));
    CHECK_FALSE(table.Grant(make(5, 0, 0x80000000, "shell")));
    CHECK_FALSE(table.Grant(make(5, 0, RoleShell, "")));
    CHECK_FALSE(table.Grant(make(5, 0, RoleShell, "Shell")));
    CHECK_FALSE(table.Grant(make(5, 0, RoleShell, "../shell")));
    CHECK_FALSE(table.Grant(make(5, 0, RoleShell, std::string(32, 'a').c_str())));
    // Flags: "by the user" and the session's number in bits 8 to 15; no other.
    for (const uint32_t bits : {2U, 4U, 0x80U, 0x10000U, 0x80000000U, 3U})
    {
        Grant flags = make(5, 0, RoleShell, "shell");
        flags.flags = bits;
        CHECK_FALSE(table.Grant(flags));
    }
    Grant unterminated = make(5, 0, RoleShell, "shell");
    std::memset(unterminated.app_id, 'a', ControlAppIdLength);
    CHECK_FALSE(table.Grant(unterminated));
    CHECK(table.Count() == 0);
    CHECK(table.Of(5) == 0);
    // An app with no role is granted all the same, to be named (D10); with or without the flag.
    Grant plain = make(6, 0, 0, "files");
    REQUIRE(table.Grant(plain));
    CHECK(table.Of(6) == 0);
    CHECK_FALSE(table.Holds(6, RoleShell));
    CHECK(std::string(table.AppOf(6)) == "files");
    CHECK_FALSE(table.ByUser(6));
    Grant by_user = make(7, 0, 0, "files");
    by_user.flags = GrantByUser;
    REQUIRE(table.Grant(by_user));
    CHECK(table.ByUser(7));
    CHECK(table.Of(7) == 0);
    CHECK_FALSE(table.ByUser(8));
    CHECK(table.Count() == 2);
    // It takes a place in the table and gives it back, and costs the shell nothing.
    Grant shell_too = make(8, 0, RoleShell, "shell");
    REQUIRE(table.Grant(shell_too));
    table.Revoke(8);
    table.Revoke(6);
    table.Revoke(7);
    CHECK(table.Count() == 0);
    // Roles together: shell and settings in one grant are two bits of one holder.
    REQUIRE(table.Grant(make(5, 0, RoleShell | RoleSettings, "shell")));
    CHECK(table.Of(5) == (RoleShell | RoleSettings));
    CHECK(table.Holds(5, RoleShell | RoleSettings));
    CHECK_FALSE(table.Holds(5, RoleShell | RoleAssistive));
}

TEST_CASE("session.roles: one holder of the Lock role", "[session]")
{
    RoleTable table;
    Grant lock = {};
    lock.process_low = 7;
    lock.roles = RoleLock;
    std::strcpy(lock.app_id, "greeter");
    REQUIRE(table.Grant(lock));
    CHECK(table.Holds(7, RoleLock));
    Grant second = lock;
    second.process_low = 8;
    CHECK_FALSE(table.Grant(second));
    CHECK(table.Of(8) == 0);
    CHECK(table.Of(7) == RoleLock);
    CHECK(table.Count() == 1);
    table.Revoke(7);
    CHECK(table.Grant(second));
}

TEST_CASE("session.roles: the grant's session number", "[session]")
{
    RoleTable table;
    CHECK(table.SessionOf(7) == 0);
    Grant grant = {};
    grant.process_low = 7;
    grant.roles = RoleShell;
    grant.flags = GrantByUser | 255U << GrantSessionShift;
    std::strcpy(grant.app_id, "shell");
    REQUIRE(table.Grant(grant));
    CHECK(table.SessionOf(7) == 255);
    CHECK(table.ByUser(7));
    grant.process_low = 8;
    grant.roles = 0;
    grant.flags = 3U << GrantSessionShift;
    REQUIRE(table.Grant(grant));
    CHECK(table.SessionOf(8) == 3);
    CHECK_FALSE(table.ByUser(8));
    for (const uint32_t flags : {2U, 0x80U, 1U << 16, 0x80000000U})
    {
        grant.process_low = 9;
        grant.flags = flags;
        CHECK_FALSE(table.Grant(grant));
    }
}

TEST_CASE("session.roles: a table of 64, and no more", "[session]")
{
    RoleTable table;
    for (uint32_t process = 1; process <= RoleTable::Capacity; ++process)
    {
        Grant grant = {};
        grant.process_low = process;
        grant.roles = RoleSettings;
        std::strcpy(grant.app_id, "settings");
        REQUIRE(table.Grant(grant));
    }
    CHECK(table.Count() == RoleTable::Capacity);
    Grant grant = {};
    grant.process_low = 1000;
    grant.roles = RoleSettings;
    std::strcpy(grant.app_id, "settings");
    CHECK_FALSE(table.Grant(grant));
    CHECK(table.Of(1000) == 0);
    for (uint32_t process = 1; process <= RoleTable::Capacity; ++process)
    {
        CHECK(table.Of(process) == RoleSettings);
    }
    table.Revoke(33);
    CHECK(table.Grant(grant));
    CHECK(table.Of(1000) == RoleSettings);
    CHECK(table.Of(33) == 0);
    CHECK(table.Count() == RoleTable::Capacity);
    // Many rounds of grants and revokes leave nothing behind.
    std::mt19937 random(5);
    for (int round = 0; round < 20000; ++round)
    {
        Grant g = {};
        g.process_low = 1 + random() % 200;
        g.roles = (random() % 3 == 0) ? RoleAssistive : RoleSettings;
        std::strcpy(g.app_id, "x");
        if (random() % 2 == 0)
        {
            table.Grant(g);
        }
        else
        {
            table.Revoke(g.process_low);
        }
        REQUIRE(table.Count() <= RoleTable::Capacity);
    }
    for (uint32_t process = 1; process <= 200; ++process)
    {
        table.Revoke(process);
    }
    table.Revoke(1000);
    CHECK(table.Count() == 0);
}

namespace
{

Bytes EncodedGrant(uint32_t low, uint32_t high, uint32_t roles, const char* id)
{
    Grant grant = {};
    grant.process_low = low;
    grant.process_high = high;
    grant.roles = roles;
    std::strncpy(grant.app_id, id, ControlAppIdLength - 1);
    Bytes out(MaxFrameSize);
    const size_t size = EncodeControl(grant, out.data(), out.size());
    out.resize(size);
    return out;
}

// The same bytes without the encoder's checks, for what a hostile peer could write.
Bytes RawFrame(uint16_t opcode, uint32_t object, const Bytes& body)
{
    Bytes out(8 + body.size());
    const uint16_t size = static_cast<uint16_t>(out.size());
    std::memcpy(out.data(), &opcode, 2);
    std::memcpy(out.data() + 2, &size, 2);
    std::memcpy(out.data() + 4, &object, 4);
    std::copy(body.begin(), body.end(), out.begin() + 8);
    return out;
}

Wire::DecodeStatus Feed(ControlDecoder& decoder, const Bytes& bytes, ControlMessage* message)
{
    size_t offset = 0;
    while (offset < bytes.size())
    {
        const size_t taken = decoder.Feed(bytes.data() + offset, bytes.size() - offset);
        offset += taken;
        const Wire::DecodeStatus status = decoder.Next(message);
        if (status != Wire::DecodeStatus::Need)
        {
            return status;
        }
        if (taken == 0)
        {
            break;
        }
    }
    return decoder.Next(message);
}

} // namespace

TEST_CASE("session.control: every message round trips in its own direction", "[session]")
{
    Bytes out(MaxFrameSize);
    ControlMessage message;
    {
        const Bytes frame = EncodedGrant(0x11223344, 0x55667788, RoleShell | RoleSettings, "shell");
        REQUIRE(frame.size() == 96);
        CHECK(frame[0] == 1);
        CHECK(frame[2] == 96);
        CHECK(frame[4] == 0);
        CHECK(frame[8] == 0x44);
        CHECK(frame[15] == 0x55);
        CHECK(frame[16] == 5);
        CHECK(frame[24 + 0] == 's');
        ControlDecoder decoder(ControlDirection::ToCompositor);
        REQUIRE(Feed(decoder, frame, &message) == Wire::DecodeStatus::Ready);
        CHECK(message.op == ControlOp::Grant);
        CHECK(ProcessOf(message.body.grant.process_low, message.body.grant.process_high) ==
              0x5566778811223344ULL);
        CHECK(message.body.grant.roles == (RoleShell | RoleSettings));
        CHECK(std::string(message.body.grant.app_id) == "shell");
        CHECK(decoder.Empty());
    }
    {
        const Revoke revoke{9, 0};
        REQUIRE(EncodeControl(revoke, out.data(), out.size()) == 16);
        ControlDecoder decoder(ControlDirection::ToCompositor);
        REQUIRE(Feed(decoder, Bytes(out.begin(), out.begin() + 16), &message) ==
                Wire::DecodeStatus::Ready);
        CHECK(message.op == ControlOp::Revoke);
        CHECK(message.body.revoke.process_low == 9);
    }
    for (const ControlOp op : {ControlOp::EndClients, ControlOp::Quit})
    {
        REQUIRE(EncodeControlBare(op, out.data(), out.size()) == 8);
        ControlDecoder decoder(ControlDirection::ToCompositor);
        REQUIRE(Feed(decoder, Bytes(out.begin(), out.begin() + 8), &message) ==
                Wire::DecodeStatus::Ready);
        CHECK(message.op == op);
        ControlDecoder other(ControlDirection::ToDesktop);
        CHECK(Feed(other, Bytes(out.begin(), out.begin() + 8), &message) ==
              Wire::DecodeStatus::Bad);
    }
    {
        const Ready ready{1920, 1080};
        REQUIRE(EncodeControl(ready, out.data(), out.size()) == 16);
        CHECK(out[0] == 101);
        ControlDecoder decoder(ControlDirection::ToDesktop);
        REQUIRE(Feed(decoder, Bytes(out.begin(), out.begin() + 16), &message) ==
                Wire::DecodeStatus::Ready);
        CHECK(message.body.ready.width == 1920);
        CHECK(message.body.ready.height == 1080);
        ControlDecoder wrong(ControlDirection::ToCompositor);
        CHECK(Feed(wrong, Bytes(out.begin(), out.begin() + 16), &message) ==
              Wire::DecodeStatus::Bad);
    }
    {
        const Stuck stuck{77, 0};
        REQUIRE(EncodeControl(stuck, out.data(), out.size()) == 16);
        CHECK(out[0] == 102);
        ControlDecoder decoder(ControlDirection::ToDesktop);
        REQUIRE(Feed(decoder, Bytes(out.begin(), out.begin() + 16), &message) ==
                Wire::DecodeStatus::Ready);
        CHECK(message.op == ControlOp::Stuck);
        REQUIRE(EncodeControlBare(ControlOp::ExitAsked, out.data(), out.size()) == 8);
        CHECK(out[0] == 103);
        ControlDecoder again(ControlDirection::ToDesktop);
        REQUIRE(Feed(again, Bytes(out.begin(), out.begin() + 8), &message) ==
                Wire::DecodeStatus::Ready);
        CHECK(message.op == ControlOp::ExitAsked);
    }
}

TEST_CASE("session.control: the heartbeat's two frames, each in its own direction", "[session]")
{
    Bytes out(MaxFrameSize);
    ControlMessage message;
    const Ping ping{0xA1B2C3D4};
    REQUIRE(EncodeControl(ping, out.data(), out.size()) == 12);
    CHECK(out[0] == 7);
    CHECK(out[2] == 12);
    CHECK(out[4] == 0);
    CHECK(out[8] == 0xD4);
    ControlDecoder to_compositor(ControlDirection::ToCompositor);
    REQUIRE(Feed(to_compositor, Bytes(out.begin(), out.begin() + 12), &message) ==
            Wire::DecodeStatus::Ready);
    CHECK(message.op == ControlOp::Ping);
    CHECK(message.body.ping.serial == 0xA1B2C3D4);
    ControlDecoder wrong(ControlDirection::ToDesktop);
    CHECK(Feed(wrong, Bytes(out.begin(), out.begin() + 12), &message) == Wire::DecodeStatus::Bad);

    const Pong pong{7};
    REQUIRE(EncodeControl(pong, out.data(), out.size()) == 12);
    CHECK(out[0] == 105);
    ControlDecoder to_desktop(ControlDirection::ToDesktop);
    REQUIRE(Feed(to_desktop, Bytes(out.begin(), out.begin() + 12), &message) ==
            Wire::DecodeStatus::Ready);
    CHECK(message.op == ControlOp::Pong);
    CHECK(message.body.pong.serial == 7);
    ControlDecoder also_wrong(ControlDirection::ToCompositor);
    CHECK(Feed(also_wrong, Bytes(out.begin(), out.begin() + 12), &message) ==
          Wire::DecodeStatus::Bad);

    // Bare, or of another size, is not a ping.
    CHECK(EncodeControlBare(ControlOp::Ping, out.data(), out.size()) == 0);
    CHECK(EncodeControl(ControlOp::Pong, &pong, 2, out.data(), out.size()) == 0);
    CHECK(EncodeControl(ControlOp::Ping, &ping, 8, out.data(), out.size()) == 0);
    // Op 6 and op 104 stay reserved: no frame carries them.
    for (const uint16_t op : {uint16_t{6}, uint16_t{104}})
    {
        Bytes frame = {static_cast<uint8_t>(op), 0, 8, 0, 0, 0, 0, 0};
        ControlDecoder a(ControlDirection::ToCompositor);
        ControlDecoder b(ControlDirection::ToDesktop);
        CHECK(Feed(a, frame, &message) == Wire::DecodeStatus::Bad);
        CHECK(Feed(b, frame, &message) == Wire::DecodeStatus::Bad);
    }
}

TEST_CASE("session.control: what the checks refuse", "[session]")
{
    Bytes out(MaxFrameSize);
    CHECK(EncodedGrant(0, 0, RoleShell, "shell").empty());
    CHECK_FALSE(EncodedGrant(1, 0, 0, "files").empty());
    CHECK(EncodedGrant(1, 0, RoleLock | RoleShell, "shell").empty());
    CHECK(EncodedGrant(1, 0, 256, "shell").empty());
    CHECK(EncodedGrant(1, 0, RoleShell, "").empty());
    CHECK(EncodedGrant(1, 0, RoleShell, "BAD").empty());
    CHECK(EncodedGrant(1, 0, RoleShell, "a/b").empty());
    CHECK_FALSE(EncodedGrant(1, 0, RoleShell, "shell").empty());
    CHECK(EncodeControl(Revoke{0, 0}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(Ready{0, 100}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(Ready{100, 0}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(Ready{16385, 100}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(Ready{16384, 16384}, out.data(), out.size()) == 16);
    CHECK(EncodeControl(Stuck{0, 0}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(Revoke{1, 0}, out.data(), 15) == 0);
    CHECK(EncodeControl(static_cast<ControlOp>(50), out.data(), 0, out.data(), out.size()) == 0);
    CHECK(EncodeControl(ControlOp::Grant, nullptr, 0, out.data(), out.size()) == 0);
    CHECK(EncodeControl(ControlOp::Revoke, out.data(), 4, out.data(), out.size()) == 0);

    // The decoder checks the same, and ends for good.
    ControlMessage message;
    const auto bad = [&](ControlDirection direction, const Bytes& frame)
    {
        ControlDecoder decoder(direction);
        const Wire::DecodeStatus status = Feed(decoder, frame, &message);
        const bool failed = status == Wire::DecodeStatus::Bad && decoder.Failed();
        const Bytes good = EncodedGrant(1, 0, RoleShell, "shell");
        return failed && decoder.Feed(good.data(), good.size()) == 0 &&
               decoder.Next(&message) == Wire::DecodeStatus::Bad;
    };
    Bytes grant(88, 0);
    grant[0] = 1;                               // process
    grant[8] = RoleShell;                       // roles
    std::memcpy(grant.data() + 16, "shell", 5); // app_id
    {
        ControlDecoder decoder(ControlDirection::ToCompositor);
        REQUIRE(Feed(decoder, RawFrame(1, 0, grant), &message) == Wire::DecodeStatus::Ready);
    }
    Bytes nobody = grant;
    nobody[0] = 0;
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(1, 0, nobody)));
    // A grant of no role is an app's: the decoder takes it, with or without the flag.
    for (const uint8_t flag : {0, 1})
    {
        Bytes no_role = grant;
        no_role[8] = 0;
        no_role[12] = flag;
        ControlDecoder decoder(ControlDirection::ToCompositor);
        REQUIRE(Feed(decoder, RawFrame(1, 0, no_role), &message) == Wire::DecodeStatus::Ready);
        CHECK(message.body.grant.roles == 0);
        CHECK(message.body.grant.flags == flag);
        CHECK_FALSE(decoder.Failed());
        Bytes next = EncodedGrant(2, 0, RoleShell, "shell");
        decoder.Feed(next.data(), next.size());
        CHECK(decoder.Next(&message) == Wire::DecodeStatus::Ready);
    }
    Bytes upper = grant;
    upper[16] = 'S';
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(1, 0, upper)));
    Bytes unterminated = grant;
    std::memset(unterminated.data() + 16, 'a', 64);
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(1, 0, unterminated)));
    for (const uint8_t bits : {2, 4, 0x80})
    {
        Bytes flagged = grant;
        flagged[12] = bits;
        CHECK(bad(ControlDirection::ToCompositor, RawFrame(1, 0, flagged)));
    }
    Bytes lock = grant;
    lock[8] = RoleLock | RoleShell;
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(1, 0, lock)));
    // A frame with an object, a wrong size, an unknown opcode, a size past the buffer.
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(2, 1, Bytes(8, 1))));
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(2, 0, Bytes(4, 1))));
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(2, 0, Bytes(12, 1))));
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(5, 0, Bytes(8, 1))));
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(0, 0, {})));
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(104, 0, {})));
    CHECK(bad(ControlDirection::ToDesktop, RawFrame(1, 0, grant)));
    CHECK(bad(ControlDirection::ToDesktop, RawFrame(101, 0, Bytes(8, 0))));
    // Reserved: op 104 (an app refuses to quit).
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(6, 0, {})));
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(6, 0, Bytes(8, 1))));
    CHECK(bad(ControlDirection::ToDesktop, RawFrame(104, 0, {})));
    CHECK(bad(ControlDirection::ToDesktop, RawFrame(6, 0, {})));
    Bytes above_session = grant;
    above_session[14] = 1;
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(1, 0, above_session)));
    Bytes tasks = grant;
    tasks[8] = RoleTasks | RoleLock;
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(1, 0, tasks)));
    // AppEnded: a process and a status of 1 to 255.
    Bytes ended(12, 0);
    ended[0] = 9;
    ended[8] = 1;
    {
        ControlDecoder decoder(ControlDirection::ToCompositor);
        REQUIRE(Feed(decoder, RawFrame(5, 0, ended), &message) == Wire::DecodeStatus::Ready);
        CHECK(message.op == ControlOp::AppEnded);
        CHECK(message.body.ended.process_low == 9);
        CHECK(message.body.ended.status == 1);
    }
    CHECK(bad(ControlDirection::ToDesktop, RawFrame(5, 0, ended)));
    Bytes no_status = ended;
    no_status[8] = 0;
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(5, 0, no_status)));
    Bytes big_status = ended;
    big_status[9] = 1;
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(5, 0, big_status)));
    Bytes no_process = ended;
    no_process[0] = 0;
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(5, 0, no_process)));
    CHECK(bad(ControlDirection::ToCompositor, RawFrame(5, 0, Bytes(8, 1))));
    CHECK(EncodeControl(AppEnded{9, 0, 255}, out.data(), out.size()) == 20);
    CHECK(out[0] == 5);
    CHECK(EncodeControl(AppEnded{9, 1, 1}, out.data(), out.size()) == 20);
    CHECK(EncodeControl(AppEnded{9, 0, 0}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(AppEnded{9, 0, 256}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(AppEnded{0, 0, 1}, out.data(), out.size()) == 0);
    CHECK(EncodeControl(AppEnded{9, 0, 1}, out.data(), 19) == 0);
    Bytes huge = RawFrame(2, 0, Bytes(8, 1));
    huge[2] = 0xFF;
    huge[3] = 0xFF;
    CHECK(bad(ControlDirection::ToCompositor, huge));
}

TEST_CASE("session.control: SetSession and LockAsked", "[session]")
{
    CHECK(static_cast<uint16_t>(ControlOp::SetSession) == 6);
    CHECK(static_cast<uint16_t>(ControlOp::LockAsked) == 106);
    Bytes out(MaxFrameSize);
    const SetSession good = {3, 255, 2, SetSessionNoFade};
    REQUIRE(EncodeControl(good, out.data(), out.size()) == 24);
    out.resize(24);
    ControlMessage message;
    {
        ControlDecoder decoder(ControlDirection::ToCompositor);
        REQUIRE(Feed(decoder, out, &message) == Wire::DecodeStatus::Ready);
        CHECK(message.op == ControlOp::SetSession);
        CHECK(message.body.session.phase == 3);
        CHECK(message.body.session.session == 255);
        CHECK(message.body.session.look == 2);
        CHECK(message.body.session.flags == SetSessionNoFade);
    }
    {
        ControlDecoder decoder(ControlDirection::ToDesktop);
        CHECK(Feed(decoder, out, &message) == Wire::DecodeStatus::Bad);
    }
    for (const SetSession bad :
         {SetSession{0, 0, 1, 0}, SetSession{5, 0, 1, 0}, SetSession{1, 256, 1, 0},
          SetSession{1, 0, 0, 0}, SetSession{1, 0, 3, 0}, SetSession{1, 0, 1, 2}})
    {
        Bytes frame(MaxFrameSize);
        CHECK(EncodeControl(bad, frame.data(), frame.size()) == 0);
        Bytes body(sizeof(bad));
        std::memcpy(body.data(), &bad, sizeof(bad));
        ControlDecoder decoder(ControlDirection::ToCompositor);
        CHECK(Feed(decoder, RawFrame(6, 0, body), &message) == Wire::DecodeStatus::Bad);
    }
    Bytes asked(MaxFrameSize);
    REQUIRE(EncodeControlBare(ControlOp::LockAsked, asked.data(), asked.size()) == 8);
    asked.resize(8);
    {
        ControlDecoder decoder(ControlDirection::ToDesktop);
        REQUIRE(Feed(decoder, asked, &message) == Wire::DecodeStatus::Ready);
        CHECK(message.op == ControlOp::LockAsked);
    }
    {
        ControlDecoder decoder(ControlDirection::ToCompositor);
        CHECK(Feed(decoder, asked, &message) == Wire::DecodeStatus::Bad);
    }
}

namespace
{

class OneRead : public ControlSource
{
public:
    Bytes bytes;
    bool done = false;
    int64_t Read(uint8_t* buffer, size_t capacity) override
    {
        if (done || capacity < bytes.size())
        {
            return 0;
        }
        done = true;
        std::copy(bytes.begin(), bytes.end(), buffer);
        return static_cast<int64_t>(bytes.size());
    }
};

class SessionSink : public ControlSink
{
public:
    std::vector<SetSession> sessions;
    void OnGrant(const Grant&) override {}
    void OnRevoke(uint64_t) override {}
    void OnAppEnded(uint64_t, uint32_t) override {}
    void OnEndClients() override {}
    void OnQuit() override {}
    void OnSetSession(const SetSession& session) override
    {
        sessions.push_back(session);
    }
};

} // namespace

TEST_CASE("session.control: the reader hands SetSession to its sink", "[session]")
{
    OneRead source;
    source.bytes.resize(MaxFrameSize);
    source.bytes.resize(
        EncodeControl(SetSession{2, 7, 1, 0}, source.bytes.data(), source.bytes.size()));
    SessionSink sink;
    ControlReader reader;
    CHECK(reader.Drain(source, sink) == DrainResult::Idle);
    REQUIRE(sink.sessions.size() == 1);
    CHECK(sink.sessions[0].session == 7);
}

namespace
{

template <typename Body> Bytes GreeterFrame(const Body& body)
{
    Bytes out(MaxFrameSize);
    out.resize(EncodeGreeter(body, out.data(), out.size()));
    return out;
}

Wire::DecodeStatus Decode(GreeterDirection direction, const Bytes& bytes, GreeterMessage* message)
{
    GreeterDecoder decoder(direction);
    REQUIRE(decoder.Feed(bytes.data(), bytes.size()) == bytes.size());
    return decoder.Next(message);
}

GreeterPerson PersonBody()
{
    GreeterPerson person = {};
    person.uid = 1000;
    person.flags = PersonAdministrator | PersonHasPassword | PersonOfSession;
    std::strcpy(person.name, "feather");
    std::strcpy(person.full_name, "Feather User");
    return person;
}

} // namespace

TEST_CASE("session.greeter wire: every frame round trips in its own direction", "[session]")
{
    GreeterMessage message;
    const auto check =
        [&](const Bytes& frame, GreeterOp op, GreeterDirection direction, size_t size)
    {
        REQUIRE(frame.size() == size);
        REQUIRE(Decode(direction, frame, &message) == Wire::DecodeStatus::Ready);
        CHECK(message.op == op);
        const GreeterDirection other = direction == GreeterDirection::ToGreeter
                                           ? GreeterDirection::ToDesktop
                                           : GreeterDirection::ToGreeter;
        CHECK(Decode(other, frame, &message) == Wire::DecodeStatus::Bad);
        REQUIRE(Decode(direction, frame, &message) == Wire::DecodeStatus::Ready);
    };
    check(GreeterFrame(PersonBody()), GreeterOp::Person, GreeterDirection::ToGreeter, 112);
    CHECK(message.body.person.uid == 1000);
    CHECK(std::string(message.body.person.name) == "feather");
    CHECK(std::string(message.body.person.full_name) == "Feather User");
    check(GreeterFrame(GreeterShow{GreeterModeEnding, EndRestart, 7, 30000}), GreeterOp::Show,
          GreeterDirection::ToGreeter, 24);
    CHECK(message.body.show.kind == EndRestart);
    CHECK(message.body.show.wait_ms == 30000);
    check(GreeterFrame(GreeterVerdict{9, VerdictBusy, 1000}), GreeterOp::Verdict,
          GreeterDirection::ToGreeter, 20);
    CHECK(message.body.verdict.serial == 9);
    CHECK(message.body.verdict.result == VerdictBusy);
    GreeterAttempt attempt = {5, 1000, 255, {}};
    std::memset(attempt.password, 'x', MaxGreeterPasswordLength);
    check(GreeterFrame(attempt), GreeterOp::Attempt, GreeterDirection::ToDesktop, 276);
    CHECK(message.body.attempt.serial == 5);
    CHECK(message.body.attempt.length == 255);
    CHECK(message.body.attempt.password[254] == 'x');
    check(GreeterFrame(GreeterPower{EndShutDown}), GreeterOp::Power, GreeterDirection::ToDesktop,
          12);
    Bytes ready(MaxFrameSize);
    ready.resize(EncodeGreeterReady(ready.data(), ready.size()));
    check(ready, GreeterOp::Ready, GreeterDirection::ToDesktop, 8);
}

TEST_CASE("session.greeter wire: each bad field, wrong sizes and unknown ops", "[session]")
{
    const auto person = [](auto change)
    {
        GreeterPerson value = PersonBody();
        change(value);
        return GreeterFrame(value).empty();
    };
    CHECK(person([](GreeterPerson& p) { p.flags = 8; }));
    CHECK(person(
        [](GreeterPerson& p)
        {
            p.name[0] = 0;
            std::memset(p.name, 0, 32);
        }));
    CHECK(person([](GreeterPerson& p) { std::memset(p.name, 'a', 32); }));
    CHECK(person([](GreeterPerson& p) { std::memset(p.full_name, 'a', 64); }));
    CHECK(person([](GreeterPerson& p) { p.name[31] = 'a'; }));
    CHECK(GreeterFrame(GreeterShow{0, 0, 0, 0}).empty());
    CHECK(GreeterFrame(GreeterShow{4, 0, 0, 0}).empty());
    CHECK(GreeterFrame(GreeterShow{GreeterModeLogin, EndLogOut, 0, 0}).empty());
    CHECK(GreeterFrame(GreeterShow{GreeterModeEnding, 0, 0, 0}).empty());
    CHECK(GreeterFrame(GreeterShow{GreeterModeEnding, 4, 0, 0}).empty());
    CHECK(GreeterFrame(GreeterShow{GreeterModeLock, 0, 8, 0}).empty());
    CHECK(GreeterFrame(GreeterVerdict{1, 5, 0}).empty());
    CHECK(GreeterFrame(GreeterAttempt{1, 1000, 256, {}}).empty());
    CHECK_FALSE(GreeterFrame(GreeterAttempt{1, 1000, 0, {}}).empty());
    CHECK(GreeterFrame(GreeterPower{EndLogOut}).empty());
    CHECK(GreeterFrame(GreeterPower{4}).empty());

    // The decoder checks the same, and every size but the op's own is refused for good.
    GreeterMessage message;
    Bytes long_attempt(268, 0);
    long_attempt[9] = 1;
    CHECK(Decode(GreeterDirection::ToDesktop, RawFrame(102, 0, long_attempt), &message) ==
          Wire::DecodeStatus::Bad);
    Bytes log_out(4, 0);
    log_out[0] = 1;
    CHECK(Decode(GreeterDirection::ToDesktop, RawFrame(103, 0, log_out), &message) ==
          Wire::DecodeStatus::Bad);
    const std::map<uint16_t, size_t> sizes = {{1, 104}, {2, 16},    {3, 12},
                                              {101, 0}, {102, 268}, {103, 4}};
    for (const auto direction : {GreeterDirection::ToGreeter, GreeterDirection::ToDesktop})
    {
        for (uint16_t op = 0; op < 110; ++op)
        {
            const bool known =
                sizes.count(op) != 0 && (op > 100) == (direction == GreeterDirection::ToDesktop);
            for (size_t size = 0; size <= MaxFrameSize - 8; size += 4)
            {
                if (known && size == sizes.at(op))
                {
                    continue;
                }
                const Bytes frame = RawFrame(op, 0, Bytes(size, 0));
                GreeterDecoder decoder(direction);
                decoder.Feed(frame.data(), frame.size());
                REQUIRE(decoder.Next(&message) == Wire::DecodeStatus::Bad);
                REQUIRE(decoder.Failed());
                REQUIRE(decoder.Feed(frame.data(), frame.size()) == 0);
            }
        }
    }
    CHECK(Decode(GreeterDirection::ToDesktop, RawFrame(101, 1, {}), &message) ==
          Wire::DecodeStatus::Bad);
}

TEST_CASE("session.greeter wire: the decoder keeps no copy of a password", "[session]")
{
    GreeterAttempt attempt = {1, 1000, 255, {}};
    std::memset(attempt.password, 'Q', attempt.length);
    const Bytes frame = GreeterFrame(attempt);
    Bytes ready(MaxFrameSize);
    ready.resize(EncodeGreeterReady(ready.data(), ready.size()));
    alignas(GreeterDecoder) uint8_t storage[sizeof(GreeterDecoder)] = {};
    const auto left = [&]
    {
        const uint8_t pattern[] = {'Q', 'Q', 'Q'};
        return std::search(std::begin(storage), std::end(storage), std::begin(pattern),
                           std::end(pattern)) != std::end(storage);
    };
    GreeterMessage message;
    auto* decoder = new (storage) GreeterDecoder(GreeterDirection::ToDesktop);

    // Behind another frame, so that the next Feed moves it down the buffer.
    Bytes stream = ready;
    stream.insert(stream.end(), frame.begin(), frame.end());
    const size_t taken = decoder->Feed(stream.data(), stream.size());
    REQUIRE(taken < stream.size());
    REQUIRE(decoder->Next(&message) == Wire::DecodeStatus::Ready);
    CHECK(left());
    decoder->Feed(stream.data() + taken, stream.size() - taken);
    REQUIRE(decoder->Next(&message) == Wire::DecodeStatus::Ready);
    CHECK(message.body.attempt.password[99] == 'Q');
    CHECK_FALSE(left());

    // Never taken out: gone with the decoder.
    decoder->Feed(frame.data(), 200);
    CHECK(left());
    decoder->~GreeterDecoder();
    CHECK_FALSE(left());

    // Refused: gone at once, from the message too.
    for (const size_t at : {size_t{16}, size_t{4}})
    {
        decoder = new (storage) GreeterDecoder(GreeterDirection::ToDesktop);
        Bytes bad = frame;
        bad[at + 1] = 1; // a length above 255, or an object
        decoder->Feed(bad.data(), bad.size());
        std::memset(&message, 0, sizeof(message));
        REQUIRE(decoder->Next(&message) == Wire::DecodeStatus::Bad);
        CHECK_FALSE(left());
        CHECK(message.body.attempt.password[99] == 0);
        decoder->~GreeterDecoder();
    }
}

TEST_CASE("session.greeter wire: 200000 random buffers", "[session]")
{
    std::mt19937 random(43);
    const uint16_t ops[] = {1, 2, 3, 101, 102, 103};
    const size_t sizes[] = {104, 16, 12, 0, 268, 4};
    size_t accepted = 0;
    for (int round = 0; round < 200000; ++round)
    {
        const size_t pick = random() % 6;
        Bytes body(sizes[pick]);
        for (uint8_t& byte : body)
        {
            byte = random() % 4 == 0 ? static_cast<uint8_t>(random()) : 0;
        }
        Bytes frame = RawFrame(ops[pick], 0, body);
        if (random() % 8 == 0)
        {
            frame[random() % frame.size()] = static_cast<uint8_t>(random());
        }
        GreeterDecoder decoder(ops[pick] > 100 ? GreeterDirection::ToDesktop
                                               : GreeterDirection::ToGreeter);
        decoder.Feed(frame.data(), frame.size());
        GreeterMessage message;
        if (decoder.Next(&message) != Wire::DecodeStatus::Ready)
        {
            continue;
        }
        ++accepted;
        if (message.op == GreeterOp::Attempt)
        {
            REQUIRE(message.body.attempt.length <= MaxGreeterPasswordLength);
        }
        if (message.op == GreeterOp::Person)
        {
            REQUIRE(std::memchr(message.body.person.name, 0, GreeterNameLength) != nullptr);
        }
    }
    CHECK(accepted > 1000);
}

TEST_CASE("session.control: frames in one stream, in pieces, and random bytes", "[session]")
{
    Bytes stream;
    for (uint32_t process = 1; process <= 5; ++process)
    {
        const Bytes grant = EncodedGrant(process, 0, RoleSettings, "settings");
        stream.insert(stream.end(), grant.begin(), grant.end());
        Bytes out(MaxFrameSize);
        const size_t size = EncodeControl(Revoke{process, 0}, out.data(), out.size());
        stream.insert(stream.end(), out.begin(), out.begin() + size);
    }
    std::mt19937 random(3);
    for (int round = 0; round < 200; ++round)
    {
        ControlDecoder decoder(ControlDirection::ToCompositor);
        size_t offset = 0;
        std::vector<ControlOp> seen;
        while (offset < stream.size())
        {
            const size_t piece = std::min<size_t>(stream.size() - offset, 1 + random() % 40);
            size_t given = 0;
            while (given < piece)
            {
                given += decoder.Feed(stream.data() + offset + given, piece - given);
                ControlMessage message;
                while (decoder.Next(&message) == Wire::DecodeStatus::Ready)
                {
                    seen.push_back(message.op);
                }
            }
            offset += piece;
        }
        REQUIRE(seen.size() == 10);
        CHECK(seen[0] == ControlOp::Grant);
        CHECK(seen[1] == ControlOp::Revoke);
        CHECK(decoder.Empty());
        CHECK_FALSE(decoder.Failed());
    }
    size_t accepted = 0;
    for (int round = 0; round < 100000; ++round)
    {
        Bytes bytes = stream;
        bytes.resize(random() % 120);
        for (size_t flip = random() % 4; flip > 0 && !bytes.empty(); --flip)
        {
            bytes[random() % bytes.size()] = static_cast<uint8_t>(random());
        }
        for (const ControlDirection direction :
             {ControlDirection::ToCompositor, ControlDirection::ToDesktop})
        {
            ControlDecoder decoder(direction);
            size_t offset = 0;
            while (offset < bytes.size())
            {
                const size_t taken = decoder.Feed(bytes.data() + offset, bytes.size() - offset);
                offset += taken;
                ControlMessage message;
                for (;;)
                {
                    const Wire::DecodeStatus status = decoder.Next(&message);
                    if (status != Wire::DecodeStatus::Ready)
                    {
                        break;
                    }
                    ++accepted;
                    if (message.op == ControlOp::Grant)
                    {
                        REQUIRE(ValidGrant(message.body.grant));
                    }
                }
                if (taken == 0)
                {
                    break;
                }
            }
        }
    }
    CHECK(accepted > 1000);
}

TEST_CASE("session.wire: Launch, documents and EndSession", "[session]")
{
    const auto launch = [](uint32_t flags, uint32_t documents, const char* id)
    {
        Launch request = {};
        request.flags = flags;
        request.documents = documents;
        std::strncpy(request.app_id, id, SessionAppIdLength - 1);
        return request;
    };
    Bytes out(MaxFrameSize);
    SessionMessage message;
    const auto decode = [&](SessionDirection direction, size_t size)
    {
        SessionDecoder decoder(direction);
        decoder.Feed(out.data(), size);
        return decoder.Next(&message);
    };
    REQUIRE(EncodeSession(launch(LaunchNewInstance, 2, "files"), out.data(), out.size()) == 80);
    CHECK(out[0] == 1);
    CHECK(out[8] == 1);
    CHECK(out[12] == 2);
    CHECK(out[16] == 'f');
    REQUIRE(decode(SessionDirection::Requests, 80) == Wire::DecodeStatus::Ready);
    CHECK(message.op == SessionOp::Launch);
    CHECK(message.body.launch.documents == 2);
    CHECK(std::string(message.body.launch.app_id) == "files");
    CHECK(decode(SessionDirection::Replies, 80) == Wire::DecodeStatus::Bad);

    LaunchDocument document = {};
    document.index = 3;
    std::strcpy(document.name, "/home/report \xE2\x82\xAC.txt");
    REQUIRE(EncodeSession(document, out.data(), out.size()) == 268);
    REQUIRE(decode(SessionDirection::Requests, 268) == Wire::DecodeStatus::Ready);
    CHECK(message.body.document.index == 3);
    CHECK(std::string(message.body.document.name) == "/home/report \xE2\x82\xAC.txt");
    // A name must be absolute and normal, without control characters, and at most 255 bytes.
    for (const char* bad : {"a.txt", "/a/../b", "/a//b",
                            "/a\x01"
                            "b",
                            "/a\nb", "/a\x7F", "/"})
    {
        std::memset(document.name, 0, sizeof(document.name));
        std::strcpy(document.name, bad);
        CHECK(EncodeSession(document, out.data(), out.size()) == 0);
    }
    std::memset(document.name, 'x', 255);
    document.name[0] = '/';
    CHECK(EncodeSession(document, out.data(), out.size()) == 268);
    std::memset(document.name, 'x', 256);
    document.name[0] = '/';
    CHECK(EncodeSession(document, out.data(), out.size()) == 0);
    LaunchNote note = {};
    std::strcpy(note.text, "cd /home\x01");
    REQUIRE(EncodeSession(note, out.data(), out.size()) == 264);
    CHECK(out[0] == 4);
    REQUIRE(decode(SessionDirection::Requests, 264) == Wire::DecodeStatus::Ready);
    CHECK(std::string(message.body.note.text) == "cd /home\x01");
    CHECK(decode(SessionDirection::Replies, 264) == Wire::DecodeStatus::Bad);
    document.index = 0;

    REQUIRE(EncodeSession(EndSession{EndShutDown}, out.data(), out.size()) == 12);
    REQUIRE(decode(SessionDirection::Requests, 12) == Wire::DecodeStatus::Ready);
    CHECK(message.body.end.kind == EndShutDown);
    REQUIRE(EncodeSession(Result{static_cast<uint32_t>(LaunchStatus::AlreadyRunning), 5, 6},
                          out.data(), out.size()) == 20);
    CHECK(out[0] == 101);
    REQUIRE(decode(SessionDirection::Replies, 20) == Wire::DecodeStatus::Ready);
    CHECK(message.body.result.status == 2);
    CHECK(message.body.result.process_low == 5);
    CHECK(decode(SessionDirection::Requests, 20) == Wire::DecodeStatus::Bad);

    // What the checks refuse, on both sides.
    CHECK(EncodeSession(launch(4, 0, "files"), out.data(), out.size()) == 0);
    CHECK(EncodeSession(launch(LaunchHasNote | LaunchNewInstance, 0, "files"), out.data(),
                        out.size()) == 80);
    CHECK(EncodeSession(launch(0, MaxDocuments + 1, "files"), out.data(), out.size()) == 0);
    CHECK(EncodeSession(launch(0, MaxDocuments, "files"), out.data(), out.size()) == 80);
    CHECK(EncodeSession(launch(0, 0, ""), out.data(), out.size()) == 0);
    CHECK(EncodeSession(launch(0, 0, "Files"), out.data(), out.size()) == 0);
    CHECK(EncodeSession(launch(0, 0, "../files"), out.data(), out.size()) == 0);
    CHECK(EncodeSession(launch(0, 0, "/system/files"), out.data(), out.size()) == 0);
    CHECK(EncodeSession(launch(0, 0, std::string(32, 'a').c_str()), out.data(), out.size()) == 0);
    CHECK(EncodeSession(launch(0, 0, std::string(31, 'a').c_str()), out.data(), out.size()) == 80);
    document.index = MaxDocuments;
    CHECK(EncodeSession(document, out.data(), out.size()) == 0);
    CHECK(EncodeSession(EndSession{0}, out.data(), out.size()) == 0);
    CHECK(EncodeSession(EndSession{4}, out.data(), out.size()) == 0);
    CHECK(EncodeSession(Result{8, 0, 0}, out.data(), out.size()) == 0);
    CHECK(EncodeSession(EndSession{1}, out.data(), 11) == 0);
    CHECK(EncodeSession(SessionOp::Launch, out.data(), 12, out.data(), out.size()) == 0);
    CHECK(EncodeSession(SessionOp::Launch, nullptr, 0, out.data(), out.size()) == 0);

    // Decoding refuses the same, and for good.
    Bytes body(72, 0);
    std::memcpy(body.data() + 8, "files", 5);
    body[4] = 9;
    SessionDecoder decoder(SessionDirection::Requests);
    const Bytes frame = RawFrame(1, 0, body);
    decoder.Feed(frame.data(), frame.size());
    CHECK(decoder.Next(&message) == Wire::DecodeStatus::Bad);
    CHECK(decoder.Failed());
    CHECK(decoder.Feed(frame.data(), frame.size()) == 0);
    body[4] = 1;
    body[8 + 0] = 'F';
    SessionDecoder second(SessionDirection::Requests);
    const Bytes upper = RawFrame(1, 0, body);
    second.Feed(upper.data(), upper.size());
    CHECK(second.Next(&message) == Wire::DecodeStatus::Bad);
}

TEST_CASE("session.wire: who may ask", "[session]")
{
    for (const uint32_t roles :
         {0U, RoleAssistive, RoleSettings, RoleShell, RoleShell | RoleSettings})
    {
        CHECK(MayRequest(SessionOp::Launch, roles));
        CHECK(MayRequest(SessionOp::LaunchDocument, roles));
        CHECK(MayRequest(SessionOp::EndSession, roles) == ((roles & RoleShell) != 0));
        CHECK_FALSE(MayRequest(SessionOp::Result, roles));
    }
    CHECK_FALSE(MayRequest(SessionOp::EndSession, RoleAssistive | RoleSettings));
    CHECK_FALSE(MayRequest(static_cast<SessionOp>(77), RoleShell));
}

TEST_CASE("session.wire: the shape of one request", "[session]")
{
    const auto launch = [](uint32_t documents)
    {
        SessionMessage message = {};
        message.op = SessionOp::Launch;
        message.body.launch.documents = documents;
        std::strcpy(message.body.launch.app_id, "files");
        return message;
    };
    const auto document = [](uint32_t index)
    {
        SessionMessage message = {};
        message.op = SessionOp::LaunchDocument;
        message.body.document.index = index;
        return message;
    };
    SessionMessage end = {};
    end.op = SessionOp::EndSession;
    end.body.end.kind = EndRestart;
    SessionMessage result = {};
    result.op = SessionOp::Result;

    SECTION("a Launch alone")
    {
        SessionRequest request;
        CHECK_FALSE(request.ExpectsDescriptor());
        CHECK(request.Offer(launch(0)) == SessionRequest::Step::Complete);
        CHECK(request.Complete());
        CHECK_FALSE(request.ExpectsDescriptor());
        CHECK(std::string(request.LaunchRequest().app_id) == "files");
        CHECK(request.Offer(launch(0)) == SessionRequest::Step::Bad);
    }
    SECTION("a Launch and its documents, in order, each with a descriptor")
    {
        SessionRequest request;
        CHECK(request.Offer(launch(3)) == SessionRequest::Step::More);
        CHECK_FALSE(request.Complete());
        for (uint32_t index = 0; index < 3; ++index)
        {
            CHECK(request.ExpectsDescriptor());
            CHECK(request.Offer(document(index)) ==
                  (index == 2 ? SessionRequest::Step::Complete : SessionRequest::Step::More));
        }
        CHECK(request.Complete());
        CHECK_FALSE(request.ExpectsDescriptor());
        CHECK(request.LaunchRequest().documents == 3);
        CHECK(request.Offer(document(3)) == SessionRequest::Step::Bad);
        CHECK_FALSE(request.Complete());
    }
    SECTION("eight documents are the most")
    {
        SessionRequest request;
        CHECK(request.Offer(launch(MaxDocuments)) == SessionRequest::Step::More);
        for (uint32_t index = 0; index < MaxDocuments; ++index)
        {
            request.Offer(document(index));
        }
        CHECK(request.Complete());
    }
    SECTION("a document out of order, repeated, early or after the end")
    {
        for (const uint32_t index : {1U, 2U, 7U})
        {
            SessionRequest request;
            request.Offer(launch(3));
            CHECK(request.Offer(document(index)) == SessionRequest::Step::Bad);
            CHECK_FALSE(request.ExpectsDescriptor());
            CHECK_FALSE(request.Complete());
        }
        SessionRequest repeated;
        repeated.Offer(launch(3));
        repeated.Offer(document(0));
        CHECK(repeated.Offer(document(0)) == SessionRequest::Step::Bad);
        SessionRequest first;
        CHECK(first.Offer(document(0)) == SessionRequest::Step::Bad);
        SessionRequest missing;
        missing.Offer(launch(2));
        missing.Offer(document(0));
        CHECK_FALSE(missing.Complete());
    }
    SECTION("an EndSession alone")
    {
        SessionRequest request;
        CHECK(request.Offer(end) == SessionRequest::Step::Complete);
        CHECK(request.Complete());
        CHECK(request.EndRequest().kind == EndRestart);
        CHECK(request.Offer(end) == SessionRequest::Step::Bad);
        SessionRequest after;
        after.Offer(launch(1));
        CHECK(after.Offer(end) == SessionRequest::Step::Bad);
        SessionRequest done;
        done.Offer(end);
        CHECK(done.Offer(document(0)) == SessionRequest::Step::Bad);
    }
    SECTION("a reply is not a request")
    {
        SessionRequest request;
        CHECK(request.Offer(result) == SessionRequest::Step::Bad);
        CHECK(request.Offer(launch(0)) == SessionRequest::Step::Bad);
    }
}

TEST_CASE("session.plan: what desktop does for one launch", "[session]")
{
    AppEntry entry;
    REQUIRE(Parses("name=Files\ncommand=\"/system/my files\" one \"two three\"\nflags=single\n"
                   "role=settings\n",
                   &entry));
    LaunchPlan plan;
    uint32_t status = 99;
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::Started));
    CHECK(plan.WordCount() == 3);
    CHECK(std::string(plan.Word(0)) == "/system/my files");
    CHECK(std::string(plan.Word(1)) == "one");
    CHECK(std::string(plan.Word(2)) == "two three");
    CHECK(plan.Word(3) == nullptr);
    CHECK(plan.Word(1000) == nullptr);
    CHECK(std::string(plan.AppId()) == "demo");
    CHECK(plan.Roles() == RoleSettings);
    CHECK(plan.Single());

    // The plan owns its bytes: it copies, and outlives the entry.
    LaunchPlan copy = plan;
    entry.command = "/changed";
    entry.id = "changed";
    CHECK(std::string(copy.Word(0)) == "/system/my files");
    CHECK(std::string(copy.AppId()) == "demo");
    CHECK(std::string(copy.Word(2)) == "two three");

    REQUIRE(Parses(Minimal, &entry));
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    CHECK(plan.Roles() == 0);
    CHECK_FALSE(plan.Single());
    CHECK(plan.WordCount() == 1);
    CHECK(plan.Word(1) == nullptr);
    CHECK(std::string(plan.AppId()) == "demo");
}

TEST_CASE("session.plan: statuses and the counts they depend on", "[session]")
{
    AppEntry entry;
    REQUIRE(Parses(Minimal, &entry));
    LaunchPlan plan;
    uint32_t status = 99;

    // Up to MaxDocuments documents are planned; more are refused, with the plan as it was.
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    for (const size_t documents : {1U, 8U})
    {
        REQUIRE(PlanLaunch(entry, documents, 0, &plan, &status));
    }
    for (const size_t documents : {9U, 1000U})
    {
        status = 99;
        CHECK_FALSE(PlanLaunch(entry, documents, 0, &plan, &status));
        CHECK(status == static_cast<uint32_t>(LaunchStatus::Refused));
    }
    CHECK_FALSE(PlanLaunch(entry, SIZE_MAX, 0, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::Refused));
    CHECK(MaxDocuments == 8);

    // Children: `desktop` raises its cap to the kernel's 128 and counts all of them (compositor,
    // shell, readers, apps), so the 128th is told so.
    CHECK(MaxChildren == 128);
    REQUIRE(PlanLaunch(entry, 0, 127, &plan, &status));
    CHECK_FALSE(PlanLaunch(entry, 0, 128, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    CHECK_FALSE(PlanLaunch(entry, 0, 1000, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    CHECK_FALSE(PlanLaunch(entry, 0, SIZE_MAX, &plan, &status));

    // A full-screen app is started like any other (M44 1.8, F1c): it asks for the screen itself.
    REQUIRE(Parses("name=Game\ncommand=/system/game\nflags=single full-screen\n", &entry));
    CHECK((entry.flags & AppFullScreen) != 0);
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::Started));
    CHECK(std::string(plan.Word(0)) == "/system/game");
    CHECK(plan.Single());
    CHECK_FALSE(PlanLaunch(entry, 0, MaxChildren, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::TooManyPrograms));

    // An entry that did not come from the parser is checked again.
    AppEntry hand;
    hand.id = "demo";
    hand.command = "relative";
    CHECK_FALSE(PlanLaunch(hand, 0, 0, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::Refused));
    hand.command = "";
    CHECK_FALSE(PlanLaunch(hand, 0, 0, &plan, &status));
    hand.command = std::string(MaxCommandBytes + 1, '/');
    CHECK_FALSE(PlanLaunch(hand, 0, 0, &plan, &status));
    hand.command = "/a 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16";
    CHECK_FALSE(PlanLaunch(hand, 0, 0, &plan, &status));
    for (const char* path : {"/a/../b", "/a/./b", "//x", "/ok/", "/", "/a//b"})
    {
        hand.command = path;
        CHECK_FALSE(PlanLaunch(hand, 0, 0, &plan, &status));
        CHECK(status == static_cast<uint32_t>(LaunchStatus::Refused));
    }
    hand.command = "/a/b c";
    CHECK(PlanLaunch(hand, 0, 0, &plan, &status));
    hand.command = "\"/a";
    CHECK_FALSE(PlanLaunch(hand, 0, 0, &plan, &status));
    hand.command = "/ok";
    hand.id = "../x";
    CHECK_FALSE(PlanLaunch(hand, 0, 0, &plan, &status));
    CHECK(status == static_cast<uint32_t>(LaunchStatus::Refused));
    hand.id = "x";
    hand.role = RoleShell;
    REQUIRE(PlanLaunch(hand, 0, 0, &plan, &status));
    // An entry can ask for the settings and capture roles and no other (I1).
    CHECK(plan.Roles() == 0);
    hand.role = RoleSettings | RoleShell | RoleAssistive;
    REQUIRE(PlanLaunch(hand, 0, 0, &plan, &status));
    CHECK(plan.Roles() == RoleSettings);
    hand.role = RoleCapture | RoleTester | RoleLock;
    REQUIRE(PlanLaunch(hand, 0, 0, &plan, &status));
    CHECK(plan.Roles() == RoleCapture);
}

TEST_CASE("session.control: the wire glyph numbers the registry uses are the toolkit's drawings",
          "[session]")
{
    // An icon is a glyph's name in the registry; every name of the toolkit is accepted.
    namespace UI = FeatherOS::UI;
    for (uint32_t index = 0; index < UI::GlyphCount; ++index)
    {
        const std::string drawing = UI::GlyphDrawingNames[index];
        REQUIRE(drawing.rfind("glyph.", 0) == 0);
        const std::string name = drawing.substr(6);
        AppEntry entry;
        std::string why;
        REQUIRE(ParseAppEntry("demo", "name=D\ncommand=/x\nicon=" + name + "\n", &entry, &why));
        CHECK(entry.glyph == index + 1);
    }
}

TEST_CASE("session.plan: a note is cleaned and cut", "[session]")
{
    char out[MaxNoteBytes + 1];
    const auto cut = [&](const std::string& name)
    {
        std::memset(out, 'X', sizeof(out));
        const size_t length = CleanNote(name, out);
        REQUIRE(length <= MaxNoteBytes);
        REQUIRE(out[length] == 0);
        return std::string(out, length);
    };
    CHECK(cut("report.txt") == "report.txt");
    CHECK(cut("") == "");
    // 255 bytes of the note, and one more is cut.
    CHECK(cut(std::string(255, 'n')) == std::string(255, 'n'));
    CHECK(cut(std::string(256, 'n')) == std::string(255, 'n'));
    CHECK(cut(std::string(300, 'n')) == std::string(255, 'n'));
    // Never inside a character: 86 euro signs are 258 bytes, and 85 are kept.
    std::string euros;
    for (int index = 0; index < 86; ++index)
    {
        euros += "\xE2\x82\xAC";
    }
    const std::string kept = cut(euros);
    CHECK(kept.size() == 255);
    CHECK(Wire::ValidUtf8(kept.data(), kept.size()));
    // Control characters are removed before the cut, so they cost nothing.
    CHECK(cut(std::string("a\x01\n\tb\x7F") + "c\xC2\x85" + "d") == "abcd");
    CHECK(cut(std::string(300, '\n') + std::string(80, 'x')) == std::string(80, 'x'));
    CHECK(cut("caf\xC3\xA9 \xC2\xA0") == "caf\xC3\xA9 \xC2\xA0");
    // Bytes that are not UTF-8 are dropped: a stray continuation, an overlong lead, a cut
    // sequence, a surrogate, a byte that is no lead at all.
    CHECK(cut("a\x80"
              "b") == "ab");
    CHECK(cut(std::string("a\xC0\x80") + "b") == "ab");
    CHECK(cut(std::string("a\xC1\xBF") + "b") == "ab");
    CHECK(cut("ab\xC3") == "ab");
    CHECK(cut(std::string("a\xE2\x82") + "b") == "ab");
    CHECK(cut(std::string("a\xED\xA0\x80") + "b") == "ab");
    CHECK(cut("a\xFF"
              "b\xF5"
              "c") == "abc");
    // Characters that turn text around or hide in it are dropped, a joiner stays.
    CHECK(cut(std::string("gp\xE2\x80\xAE") + "j.exe") == "gpj.exe");
    CHECK(cut(std::string("a\xE2\x81\xA6") + "b\xEF\xBB\xBF" + "c\xE2\x80\x8B" + "d") == "abcd");
    CHECK(cut(std::string("a\xE2\x80\x8D") + "b") == "a\xE2\x80\x8D"
                                                     "b");
    // A random name never overruns its buffer or leaves a control character.
    std::mt19937 random(8);
    for (int round = 0; round < 20000; ++round)
    {
        std::string name;
        const size_t length = random() % 300;
        for (size_t index = 0; index < length; ++index)
        {
            static const char* const Pieces[] = {"a",
                                                 "\x01",
                                                 "\n",
                                                 "\xC2\x85",
                                                 "\xC3\xA9",
                                                 "\xE2\x82\xAC",
                                                 "\xF0\x9F\x98\x80",
                                                 "\x7F",
                                                 "\x80",
                                                 "\xC0",
                                                 "\xFF",
                                                 "\xE2\x80\xAE"};
            name += Pieces[random() % 12];
        }
        const std::string text = cut(name);
        REQUIRE(Wire::ValidUtf8(text.data(), text.size()));
        for (const char byte : text)
        {
            REQUIRE(static_cast<uint8_t>(byte) >= 0x20);
            REQUIRE(byte != 0x7F);
        }
        REQUIRE(text.find("\xC2\x85") == std::string::npos);
        REQUIRE(text.find("\xE2\x80\xAE") == std::string::npos);
    }
}

TEST_CASE("session S1b-2: apps start without Service, the desktop's own programs keep what it has",
          "[session][roles]")
{
    constexpr uint64_t All = FeatherOS::User::RightsAll;
    constexpr uint64_t Service = FeatherOS::User::RightService;
    CHECK(RightsToStart(Kind::App, All) == (All & ~Service));
    CHECK(RightsToStart(Kind::App, All & ~Service) == (All & ~Service));
    CHECK(RightsToStart(Kind::App, Service) == 0);
    for (const Kind kind : {Kind::Compositor, Kind::Shell, Kind::Reader, Kind::TextShell})
    {
        CHECK(RightsToStart(kind, All) == All);
    }
    CHECK(SetsRightsOnStart(Kind::App));
    for (const Kind kind : {Kind::Compositor, Kind::Shell, Kind::Reader, Kind::TextShell})
    {
        CHECK_FALSE(SetsRightsOnStart(kind));
    }
    CHECK(RolesNeedingService == (RoleShell | RoleAssistive | RoleTester | RolePortal));
    CHECK((GrantableRoles & RoleTester) != 0);
}

TEST_CASE("session S7-2: an app's rights are its entry's, at most an unconfined app's",
          "[session][roles]")
{
    namespace U = FeatherOS::User;
    constexpr uint64_t All = U::RightsAll;
    CHECK(UnconfinedAppRights == (U::RightSignal | U::RightNetClient | U::RightNetServer |
                                  U::RightIpc | U::RightPower | U::RightElevate | U::RightSound));
    CHECK((UnconfinedAppRights & (U::RightService | U::RightSeat | U::RightIdentity |
                                  U::RightMount | U::RightNetAdmin | U::RightTime)) == 0);

    AppEntry named;
    named.rights = U::RightIpc | U::RightPages;
    CHECK(AppRights(named) == (U::RightIpc | U::RightPages));
    CHECK(RightsToStart(Kind::App, All, AppRights(named), true) == (U::RightIpc | U::RightPages));
    named.rights = U::RightsAll;
    CHECK((AppRights(named) & U::RightPages) == 0);
    CHECK((RightsToStart(Kind::App, All & ~U::RightPages, All, true) & U::RightPages) == 0);

    AppEntry entry;
    CHECK(entry.rights == All);
    CHECK(AppRights(entry) == UnconfinedAppRights);
    entry.rights = U::RightSignal | U::RightService | U::RightMount;
    CHECK(AppRights(entry) == U::RightSignal);
    entry.rights = 0;
    CHECK(AppRights(entry) == 0);
    entry.rights = All;
    entry.view = "/system:rx";
    entry.confined = true;
    CHECK(AppRights(entry) == (UnconfinedAppRights & ~(U::RightElevate | U::RightSound)));
    entry.rights = U::RightIpc | U::RightSound;
    CHECK(AppRights(entry) == U::RightIpc);

    entry = AppEntry();
    entry.id = "terminal";
    entry.command = "/system/terminal";
    LaunchPlan plan;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    CHECK(plan.Rights() == UnconfinedAppRights);

    // What starts is the most of the three: the entry's, the table's cap and what `desktop` has.
    CHECK(RightsToStart(Kind::App, All, UnconfinedAppRights) == UnconfinedAppRights);
    CHECK(RightsToStart(Kind::App, U::RightSignal | U::RightPower, UnconfinedAppRights) ==
          (U::RightSignal | U::RightPower));
    CHECK(RightsToStart(Kind::App, All, All) == (All & ~U::RightService));
    CHECK(RightsToStart(Kind::Shell, All, 0) == All);
    CHECK((RightsToStart(Kind::Shell, All, 0, true) & U::RightSound) != 0);
    CHECK((RightsToStart(Kind::Reader, All, 0, true) & U::RightSound) == 0);
}

TEST_CASE(
    "session S7-1: Force Quit refuses uid 0, _greeter and Service, and no number but the peer's",
    "[session]")
{
    CHECK_FALSE(RefusesForceQuit(false, 1000, 1000, false));
    CHECK_FALSE(RefusesForceQuit(false, 1001, 1000, false));
    CHECK(RefusesForceQuit(true, 1000, 1000, false));
    CHECK(RefusesForceQuit(false, 1000, 1000, true));
    CHECK(RefusesForceQuit(false, 0, 1000, false));
    CHECK(RefusesForceQuit(false, 1000, 0, false));
    CHECK(RefusesForceQuit(false, GreeterUser, GreeterUser, false));
    CHECK(RefusesForceQuit(false, 1000, GreeterUser, false));
    CHECK(RefusesForceQuit(false, GreeterUser, 1000, false));
    CHECK(GreeterUser == 21);
}

TEST_CASE("session T30: only _greeter has the lock surface, by both uids and never with Service",
          "[session][lock]")
{
    CHECK(JudgeLockSurface({true, GreeterUser, GreeterUser, false, false}) == LockVerdict::Allowed);
    // The shell's uid holding Service, a plain client, uid 0 and the other service users.
    CHECK(JudgeLockSurface({true, 1000, 1000, false, true}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({true, 1000, 1000, false, false}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({true, 0, 0, false, true}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({true, 0, 0, false, false}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({true, 10, 10, false, false}) == LockVerdict::Refused);
    // One uid alone is not enough: a setuid-root child has the effective one, a process that
    // dropped keeps the real one.
    CHECK(JudgeLockSurface({true, GreeterUser, 0, false, false}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({true, 0, GreeterUser, false, false}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({true, GreeterUser, GreeterUser, false, true}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({true, GreeterUser, GreeterUser, true, false}) ==
          LockVerdict::Disconnect);
    CHECK(JudgeLockSurface({true, 1000, 1000, true, false}) == LockVerdict::Disconnect);
}

TEST_CASE("session T30: credentials the kernel did not attest never give the lock surface",
          "[session][lock]")
{
    CHECK(JudgeLockSurface({}) == LockVerdict::Refused);
    CHECK(JudgeLockSurface({false, GreeterUser, GreeterUser, false, false}) ==
          LockVerdict::Refused);
    CHECK(JudgeLockSurface({false, GreeterUser, GreeterUser, true, false}) == LockVerdict::Refused);
}

TEST_CASE("session S7-3: the greeter starts as _greeter with no right, nothing else changes",
          "[session][lock]")
{
    CHECK(StartUser(Kind::Greeter, 0) == GreeterUser);
    CHECK(StartUser(Kind::Greeter, 1000) == GreeterUser);
    for (const Kind kind :
         {Kind::Compositor, Kind::Shell, Kind::Reader, Kind::App, Kind::TextShell})
    {
        CHECK(StartUser(kind, 0) == 0);
        CHECK(StartUser(kind, 1000) == 1000);
    }
    CHECK(RightsToStart(Kind::Greeter, FeatherOS::User::RightsAll) == 0);
    CHECK(SetsRightsOnStart(Kind::Greeter));
}

namespace
{

LaunchPlan ConfinedPlan(const std::string& view)
{
    AppEntry entry;
    entry.id = "notes";
    entry.command = "/system/notes";
    entry.view = view;
    entry.confined = !view.empty();
    LaunchPlan plan;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    return plan;
}

std::string Text(const std::vector<ViewGrant>& view)
{
    namespace U = FeatherOS::User;
    std::string text;
    for (const ViewGrant& grant : view)
    {
        text += (text.empty() ? "" : ",") + grant.path + ":" +
                ((grant.access & U::ViewRead) != 0 ? "r" : "") +
                ((grant.access & U::ViewWrite) != 0 ? "w" : "") +
                ((grant.access & U::ViewExecute) != 0 ? "x" : "") +
                ((grant.access & U::ViewHide) != 0 ? "hide" : "") +
                ((grant.access & U::ViewLift) != 0 ? "+lift" : "");
    }
    return text;
}

} // namespace

TEST_CASE("session S8-0: the greeter's and the compositor's views", "[session]")
{
    CHECK(Text(GreeterView()) == "/system:rx");
    CHECK(Text(CompositorView()) == "/system:rx,/proc:r,/dev/fb0:rw,/dev/mouse:r");
    CHECK(Text(CompositorView(true)) == "/system:rx,/proc:r,/dev/fb0:rw,/dev/mouse:r,/tmp:r");

    CHECK_FALSE(StartsTester({"compositor", "--log"}));
    CHECK_FALSE(StartsTester({"compositor", "--start-role", "shell", "x"}));
    CHECK_FALSE(StartsTester({"compositor", "--start-role"}));
    CHECK(
        StartsTester({"compositor", "--log", "--start-role", "tester", "uitest --script /tmp/t"}));
}

TEST_CASE("session S8-0: an app's view is /system, its own folder and its entry's", "[session]")
{
    std::vector<ViewGrant> view;
    std::vector<std::string> folders;
    const AppGrants none;

    const LaunchPlan plan = ConfinedPlan("/etc:r,/tmp:rw");
    CHECK(plan.Confined());
    REQUIRE(AppView(plan, "/home/mark", none, &view, &folders));
    CHECK(Text(view) == "/system:rx,/home/mark/Library/notes:rw+lift,/home/mark/Library:hide,"
                        "/etc:r,/tmp:rw");
    CHECK(folders == std::vector<std::string>{"/home/mark/Library", "/home/mark/Library/notes",
                                              "/home/mark/Library/notes/tmp"});

    REQUIRE(AppView(plan, "/home/mark/", none, &view, &folders));
    CHECK(view[1].path == "/home/mark/Library/notes");
    REQUIRE(AppView(plan, "/", none, &view, &folders));
    CHECK(view[1].path == "/Library/notes");

    // Without a user there is no folder to make or to give.
    REQUIRE(AppView(plan, "", none, &view, &folders));
    CHECK(Text(view) == "/system:rx,/etc:r,/tmp:rw");
    CHECK(folders.empty());

    CHECK_FALSE(ConfinedPlan("").Confined());
    CHECK_FALSE(AppView(ConfinedPlan(""), "/home/mark", none, &view, &folders));

    // 4 devices + /system + the folder + the hide + 9 of the entry's fill the 16.
    const LaunchPlan full = ConfinedPlan("/a:r,/b:r,/c:r,/d:r,/e:r,/f:r,/g:r,/h:r,/i:r");
    REQUIRE(AppView(full, "/home/mark", none, &view, &folders));
    CHECK(view.size() + 4 == FeatherOS::User::MaximumViewEntries);
    AppGrants one;
    one.folders.push_back({"/home/mark/Projects", false});
    CHECK_FALSE(AppView(full, "/home/mark", one, &view, &folders));
}

TEST_CASE("grants: folders and Full Disk Access join an app's view", "[session][grants]")
{
    std::vector<ViewGrant> view;
    std::vector<std::string> folders;
    AppGrants grants;
    grants.folders = {{"/home/mark/Downloads", false},
                      {"/home/mark/Projects", true},
                      {"/home/mark/Library/other", true},
                      {"/etc", false}};
    grants.full_access = true;
    grants.full_roots = {"/home", "/media"};
    REQUIRE(AppView(ConfinedPlan("/x:r"), "/home/mark", grants, &view, &folders));
    // A folder the rules refuse is never given, whatever the store held.
    CHECK(Text(view) == "/system:rx,/home/mark/Library/notes:rw+lift,/home/mark/Library:hide,"
                        "/x:r,/home/mark/Downloads:r,/home/mark/Projects:rw,/home:r,/media:r");
    CHECK(folders.back() == "/home/mark/Downloads");
    grants.full_changes = true;
    REQUIRE(AppView(ConfinedPlan("/x:r"), "/home/mark", grants, &view, &folders));
    CHECK(Text(view).find("/home:rw,/media:rw") != std::string::npos);
    // Without a user, no grant applies.
    REQUIRE(AppView(ConfinedPlan("/x:r"), "", grants, &view, &folders));
    CHECK(Text(view) == "/system:rx,/x:r");
}
