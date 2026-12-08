#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/bar_model.h"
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

Session::Registry MakeRegistry(const std::vector<std::string>& ids)
{
    MemorySource source;
    for (const std::string& id : ids)
    {
        source.files[id + ".app"] = "name=App " + id + "\ncommand=/system/" + id + "\n";
    }
    Session::Registry registry;
    registry.Load(source);
    return registry;
}

std::string Label(const BarRow& row)
{
    return row.kind == BarRowKind::Separator ? "-" : std::string(row.label.Bytes());
}

const BarRow& RowNamed(const BarMenu& menu, const std::string& label)
{
    for (const BarRow& row : menu.rows)
    {
        if (Label(row) == label)
        {
            return row;
        }
    }
    FAIL("no row " << label);
    return menu.rows.front();
}

} // namespace

TEST_CASE("feather menu: the rows, in order", "[feather]")
{
    const BarMenu menu = BuildFeatherMenu(MakeRegistry({}));
    std::vector<std::string> labels;
    for (const BarRow& row : menu.rows)
    {
        labels.push_back(Label(row));
    }
    CHECK(labels == std::vector<std::string>{"About FeatherOS", "-", "System Settings…",
                                             "Force Quit…", "-", "Lock Screen", "Sleep", "-",
                                             "Restart…", "Shut Down…", "Log Out…"});
    CHECK(std::string(menu.title.Bytes()) == "Feather");
}

TEST_CASE("feather menu: each row names its command", "[feather]")
{
    const BarMenu menu = BuildFeatherMenu(MakeRegistry({"settings"}));
    CHECK(RowNamed(menu, "About FeatherOS").command == "system.about");
    CHECK(RowNamed(menu, "System Settings…").command == BarCommandOpenSettings);
    CHECK(RowNamed(menu, "Force Quit…").command == BarCommandForceQuitList);
    CHECK(RowNamed(menu, "Restart…").command == "session.restart");
    CHECK(RowNamed(menu, "Shut Down…").command == "session.shutdown");
    CHECK(RowNamed(menu, "Log Out…").command == "session.logout");
    for (const char* name : {"About FeatherOS", "System Settings…", "Force Quit…", "Restart…",
                             "Shut Down…", "Log Out…"})
    {
        INFO(name);
        CHECK(RowNamed(menu, name).enabled);
        CHECK(RowNamed(menu, name).reason.empty());
    }
}

TEST_CASE("feather menu: Lock Screen is enabled and Sleep is disabled with its reason",
          "[feather]")
{
    const BarMenu menu = BuildFeatherMenu(MakeRegistry({"settings"}));
    CHECK(RowNamed(menu, "Lock Screen").enabled);
    CHECK(RowNamed(menu, "Lock Screen").reason.empty());
    CHECK_FALSE(RowNamed(menu, "Sleep").enabled);
    CHECK(RowNamed(menu, "Sleep").reason ==
          "Sleep needs power management that FeatherOS does not have yet");
    CHECK(RowNamed(menu, "Lock Screen").command == "session.lock");
    CHECK(RowNamed(menu, "Sleep").command == "session.sleep");
}

TEST_CASE("feather menu: System Settings needs its app (D18)", "[feather]")
{
    const BarMenu bare = BuildFeatherMenu(MakeRegistry({"terminal"}));
    const BarRow& without = RowNamed(bare, "System Settings…");
    CHECK_FALSE(without.enabled);
    CHECK(without.reason == FeatherNeedsSettings);
    const BarMenu with = BuildFeatherMenu(MakeRegistry({"settings"}));
    CHECK(RowNamed(with, "System Settings…").enabled);
}

TEST_CASE("feather menu: the bar's model builds it with the registry", "[feather]")
{
    ShellMirror mirror;
    BarModel bar;
    bar.Update(mirror, MakeRegistry({}));
    CHECK_FALSE(RowNamed(bar.FeatherMenu(), "System Settings…").enabled);
    bar.Update(mirror, MakeRegistry({"settings"}));
    CHECK(RowNamed(bar.FeatherMenu(), "System Settings…").enabled);
    bar.Arrange(1024, [](const FeatherOS::Text::Foreign& text, bool) { return static_cast<int32_t>(text.Size()) * 7; });
    REQUIRE(bar.MenuItems().size() >= 1);
    CHECK(bar.Items()[bar.MenuItems().front()].kind == BarItemKind::Feather);
    CHECK(bar.MenuOf(bar.MenuItems().front()) == &bar.FeatherMenu());
}
