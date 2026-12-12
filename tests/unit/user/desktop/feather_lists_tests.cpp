#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/feather_lists.h"
#include "user/desktop/shell/feather_model.h"

#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;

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

Session::Registry MakeRegistry()
{
    MemorySource source;
    const auto add = [&source](const char* id, const char* name, const char* description,
                               const char* category, const char* extra = "")
    {
        source.files[std::string(id) + ".app"] = std::string("name=") + name +
                                                 "\ndescription=" + description +
                                                 "\ncategory=" + category + "\ncommand=/system/" +
                                                 id + "\n" + extra;
    };
    add("files", "Files", "Browse folders", "System");
    add("terminal", "Terminal", "Run commands", "System");
    add("notes", "Notes", "Write things down", "Accessories");
    add("calculator", "Calculator", "Do the sums", "Accessories");
    add("wickdeep", "Wickdeep", "A dungeon", "Games");
    add("viewer", "Viewer", "Look at pictures", "Accessories", "flags=hidden\n");
    Session::Registry registry;
    registry.Load(source);
    return registry;
}

std::vector<std::string> Ids(const std::vector<FeatherEntry>& list)
{
    std::vector<std::string> ids;
    for (const FeatherEntry& entry : list)
    {
        ids.push_back(entry.id);
    }
    return ids;
}

FeatherSource MakeSource(const Session::Registry& registry)
{
    FeatherSource source;
    source.registry = &registry;
    source.panes = SettingsCandidates();
    source.favorites = {"notes", "files", "nothing"};
    source.recent = {"wickdeep", "terminal"};
    return source;
}

} // namespace

TEST_CASE("feather lists: Favorites and Recent keep their order and skip unknown apps", "[feather]")
{
    const Session::Registry registry = MakeRegistry();
    const FeatherSource source = MakeSource(registry);
    CHECK(Ids(FeatherList(source, FeatherChip::Favorites, "")) ==
          std::vector<std::string>{"notes", "files"});
    CHECK(Ids(FeatherList(source, FeatherChip::Recent, "")) ==
          std::vector<std::string>{"wickdeep", "terminal"});
}

TEST_CASE("feather lists: All is by name and the category chips filter", "[feather]")
{
    const Session::Registry registry = MakeRegistry();
    const FeatherSource source = MakeSource(registry);
    const std::vector<std::string> all = Ids(FeatherList(source, FeatherChip::All, ""));
    CHECK(all == std::vector<std::string>{"calculator", "files", "notes", "terminal", "wickdeep"});
    CHECK(Ids(FeatherList(source, FeatherChip::Accessories, "")) ==
          std::vector<std::string>{"calculator", "notes"});
    CHECK(Ids(FeatherList(source, FeatherChip::Games, "")) == std::vector<std::string>{"wickdeep"});
    CHECK(Ids(FeatherList(source, FeatherChip::System, "")) ==
          std::vector<std::string>{"files", "terminal"});
}

TEST_CASE("feather lists: the Settings chip lists the panes", "[feather]")
{
    const Session::Registry registry = MakeRegistry();
    FeatherSource source = MakeSource(registry);
    const std::vector<FeatherEntry> panes = FeatherList(source, FeatherChip::Settings, "");
    REQUIRE_FALSE(panes.empty());
    CHECK(panes.front().pane);
    CHECK(panes.front().enabled);
    source.settings_installed = false;
    const std::vector<FeatherEntry> blocked = FeatherList(source, FeatherChip::Settings, "");
    CHECK_FALSE(blocked.front().enabled);
    CHECK(blocked.front().disabled_reason == FeatherNeedsSettings);
}

TEST_CASE("feather lists: a query searches name and description, best position first",
          "[feather]")
{
    const Session::Registry registry = MakeRegistry();
    const FeatherSource source = MakeSource(registry);
    // "sums" is only in Calculator's description; "e" is in several names.
    CHECK(Ids(FeatherList(source, FeatherChip::Favorites, "SUMS")) ==
          std::vector<std::string>{"calculator"});
    const std::vector<std::string> found = Ids(FeatherList(source, FeatherChip::Games, "no"));
    REQUIRE(found.size() >= 2);
    // "Notes" has it at 0, "Terminal"... later or in a description.
    CHECK(found.front() == "notes");
    CHECK(Ids(FeatherList(source, FeatherChip::All, "zzzz")).empty());
    // A blank query is no query.
    CHECK(Ids(FeatherList(source, FeatherChip::Games, "  ")) ==
          std::vector<std::string>{"wickdeep"});
}

TEST_CASE("feather lists: a hidden app is never listed", "[feather]")
{
    const Session::Registry registry = MakeRegistry();
    FeatherSource source = MakeSource(registry);
    source.favorites = {"viewer", "notes"};
    CHECK(Ids(FeatherList(source, FeatherChip::Favorites, "")) ==
          std::vector<std::string>{"notes"});
    for (const std::string& id : Ids(FeatherList(source, FeatherChip::All, "")))
    {
        CHECK(id != "viewer");
    }
}

TEST_CASE("feather lists: favorites and recent are read from and written to the settings",
          "[feather]")
{
    Settings settings = DefaultSettings();
    CHECK(ReadIdList(settings, "favorites", DefaultFavorites(), MaxFavorites) == DefaultFavorites());
    CHECK(ReadIdList(settings, "recent", {}, MaxFeatherRecent).empty());

    WriteIdList(&settings, "recent", {"notes", "files"});
    CHECK(ReadIdList(settings, "recent", {}, MaxFeatherRecent) ==
          std::vector<std::string>{"notes", "files"});
    WriteIdList(&settings, "recent", {"terminal"});
    CHECK(ReadIdList(settings, "recent", {}, MaxFeatherRecent) ==
          std::vector<std::string>{"terminal"});

    // Bad IDs, repeats and the limit.
    settings.others.emplace_back("favorites", "a,../b,a,c,,d");
    CHECK(ReadIdList(settings, "favorites", {}, 3) == std::vector<std::string>{"a", "c", "d"});
    CHECK(ReadIdList(settings, "favorites", {}, 2) == std::vector<std::string>{"a", "c"});
}

TEST_CASE("feather lists: PushRecent moves to the front and keeps five", "[feather]")
{
    std::vector<std::string> list;
    for (const char* id : {"a", "b", "c", "d", "e", "f"})
    {
        CHECK(PushRecent(&list, id, MaxFeatherRecent));
    }
    CHECK(list == std::vector<std::string>{"f", "e", "d", "c", "b"});
    CHECK_FALSE(PushRecent(&list, "f", MaxFeatherRecent));
    CHECK(PushRecent(&list, "c", MaxFeatherRecent));
    CHECK(list == std::vector<std::string>{"c", "f", "e", "d", "b"});
}
