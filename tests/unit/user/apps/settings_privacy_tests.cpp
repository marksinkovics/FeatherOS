#include <catch2/catch_test_macros.hpp>

#include "user/apps/settings/privacy.h"

#include <string>

namespace
{

using namespace FeatherOS;
using namespace FeatherOS::SettingsApp;
namespace S = FeatherOS::Desktop::Session;

class MapSource final : public S::FileSource
{
public:
    bool List(std::vector<std::string>* names, size_t) override
    {
        *names = {"files.app", "notes.app", "probe.app"};
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t) override
    {
        if (name == "files.app")
        {
            *bytes = "name=Files\ncommand=/system/files\n";
        }
        else if (name == "notes.app")
        {
            *bytes = "name=Notes\ncommand=/system/notes\nconfined=yes\nflags=files\n";
        }
        else
        {
            *bytes = "name=Grant Probe\ncommand=/system/grantprobe\nconfined=yes\n";
        }
        return true;
    }
};

} // namespace

TEST_CASE("settings privacy: only confined apps, with their folders and Full Disk Access",
          "[settings][grants]")
{
    MapSource source;
    S::Registry registry;
    registry.Load(source);
    REQUIRE(registry.Entries().size() == 3);
    const std::vector<PrivacyApp> apps =
        PrivacyApps(registry, "probe folder rw /home/mark/Projects\nprobe full r\n", "/home/mark");
    REQUIRE(apps.size() == 2);
    CHECK(apps[0].name == "Grant Probe");
    REQUIRE(apps[0].folders.size() == 1);
    CHECK(apps[0].folders[0].path == "/home/mark/Projects");
    CHECK(apps[0].folders[0].changes);
    CHECK(FullLevelOf(apps[0]) == FullLevel::Read);
    CHECK(apps[1].id == "notes");
    REQUIRE(apps[1].folders.size() == 1);
    CHECK(apps[1].folders[0].path == "/home/mark/Downloads");
    CHECK(FullLevelOf(apps[1]) == FullLevel::Off);

    CHECK(MayAddFolder(apps[1], "/home/mark/Music", "/home/mark"));
    CHECK(MayAddFolder(apps[1], "/media/stick", "/home/mark"));
    for (const char* refused :
         {"/home/mark/Downloads", "/home/mark/Library", "/home/mark/Library/x", "/home/mark",
          "/etc", "relative", "/home/mark/a/../b", ""})
    {
        CHECK_FALSE(MayAddFolder(apps[1], refused, "/home/mark"));
    }
    PrivacyApp full = apps[1];
    full.folders.resize(S::MaxFolderGrants);
    CHECK_FALSE(MayAddFolder(full, "/home/mark/Music", "/home/mark"));
}

TEST_CASE("settings privacy: the changes Settings sends", "[settings][grants]")
{
    const S::GrantChange off = FullLevelChange("notes", FullLevel::Off);
    CHECK(off.kind == static_cast<uint32_t>(S::GrantChangeKind::ClearFullAccess));
    CHECK(std::string(off.app_id) == "notes");
    const S::GrantChange read = FullLevelChange("notes", FullLevel::Read);
    CHECK(read.kind == static_cast<uint32_t>(S::GrantChangeKind::SetFullAccess));
    CHECK(read.changes == 0);
    CHECK(FullLevelChange("notes", FullLevel::ReadWrite).changes == 1);
    const S::GrantChange add =
        MakeGrantChange(S::GrantChangeKind::AddFolder, "notes", "/home/mark/Music", true);
    CHECK(std::string(add.path) == "/home/mark/Music");
    CHECK(add.changes == 1);
    CHECK(add.process_low == 0);
    CHECK(add.process_high == 0);
}

TEST_CASE("settings privacy: which changes widen a grant", "[settings][grants]")
{
    PrivacyApp app;
    app.id = "notes";
    CHECK(WidensGrant(app, MakeGrantChange(S::GrantChangeKind::AddFolder, "notes", "/home/m/A")));
    CHECK(WidensGrant(app, MakeGrantChange(S::GrantChangeKind::SetChanges, "notes", "/a", true)));
    CHECK_FALSE(
        WidensGrant(app, MakeGrantChange(S::GrantChangeKind::SetChanges, "notes", "/a", false)));
    CHECK_FALSE(WidensGrant(app, MakeGrantChange(S::GrantChangeKind::RemoveFolder, "notes", "/a")));
    CHECK_FALSE(WidensGrant(app, FullLevelChange("notes", FullLevel::Off)));
    CHECK(WidensGrant(app, FullLevelChange("notes", FullLevel::Read)));
    app.full_access = true;
    CHECK_FALSE(WidensGrant(app, FullLevelChange("notes", FullLevel::Read)));
    CHECK(WidensGrant(app, FullLevelChange("notes", FullLevel::ReadWrite)));
    app.full_changes = true;
    CHECK_FALSE(WidensGrant(app, FullLevelChange("notes", FullLevel::Read)));
    CHECK_FALSE(WidensGrant(app, FullLevelChange("notes", FullLevel::ReadWrite)));
}
