#include "user/desktop/session/control.h"
#include "user/desktop/session/grant_store.h"
#include "user/desktop/session/session_wire.h"

#include <string.h>

#include <catch2/catch_test_macros.hpp>

using namespace FeatherOS::Desktop::Session;

namespace
{

constexpr char Home[] = "/home/mark";

std::vector<std::string> Paths(const std::vector<GrantEntry>& entries)
{
    std::vector<std::string> paths;
    for (const GrantEntry& entry : entries)
    {
        paths.push_back(entry.path + (entry.changes ? ":rw" : ":r"));
    }
    return paths;
}

GrantChangeResult Do(GrantStore& store, GrantChangeKind kind, const char* path = "",
                     bool changes = false, bool opens_files = true, const char* app = "notes")
{
    return store.Change(kind, app, path, changes, opens_files, Home);
}

} // namespace

TEST_CASE("grants D3: a folder is normal, in the home or /media, never Library", "[grants]")
{
    CHECK(ValidGrantFolder("/home/mark/Projects", Home));
    CHECK(ValidGrantFolder("/home/mark/Projects", "/home/mark/"));
    CHECK(ValidGrantFolder("/media/stick/photos", Home));
    CHECK(ValidGrantFolder("/media/stick", Home));
    CHECK_FALSE(ValidGrantFolder("/media", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark", Home));
    CHECK_FALSE(ValidGrantFolder("/home/markus/x", Home));
    CHECK_FALSE(ValidGrantFolder("/home/other", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/Library", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/Library/notes", Home));
    CHECK(ValidGrantFolder("/home/mark/Library2", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/a/../Library", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/./x", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark//x", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/x/", Home));
    CHECK_FALSE(ValidGrantFolder("home/mark/x", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/a\nb", Home));
    CHECK_FALSE(ValidGrantFolder("/etc", Home));
    CHECK_FALSE(ValidGrantFolder("/tmp/x", Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/x", "/"));
    CHECK_FALSE(ValidGrantFolder("/x", ""));
    CHECK(ValidGrantFolder("/home/mark/" + std::string(MaxGrantPathBytes - 11, 'a'), Home));
    CHECK_FALSE(ValidGrantFolder("/home/mark/" + std::string(MaxGrantPathBytes - 10, 'a'), Home));
    CHECK(DownloadsOf("/home/mark/") == "/home/mark/Downloads");
    CHECK(DownloadsOf("/").empty());
    CHECK_FALSE(ValidGrantAppId("Notes"));
    CHECK_FALSE(ValidGrantAppId("a b"));
    CHECK(ValidGrantAppId("notes"));
}

TEST_CASE("grants D4: Downloads read-only by default, removed for good", "[grants]")
{
    GrantStore store;
    CHECK(Paths(store.FoldersOf("notes", true, Home)) ==
          std::vector<std::string>{"/home/mark/Downloads:r"});
    CHECK(store.FoldersOf("notes", false, Home).empty());
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/Downloads").done == false);
    const GrantChangeResult removed = Do(store, GrantChangeKind::RemoveFolder, "/home/mark/Downloads");
    CHECK(removed.done);
    CHECK(removed.narrows);
    CHECK(store.FoldersOf("notes", true, Home).empty());
    CHECK(store.Format() == "notes nodefault\n");
    CHECK_FALSE(Do(store, GrantChangeKind::RemoveFolder, "/home/mark/Downloads").done);
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/Downloads").done);
    CHECK(Paths(store.FoldersOf("notes", true, Home)) ==
          std::vector<std::string>{"/home/mark/Downloads:r"});

    GrantStore other;
    const GrantChangeResult widened =
        Do(other, GrantChangeKind::SetChanges, "/home/mark/Downloads", true);
    CHECK(widened.done);
    CHECK_FALSE(widened.narrows);
    CHECK(Paths(other.FoldersOf("notes", true, Home)) ==
          std::vector<std::string>{"/home/mark/Downloads:rw"});
    const GrantChangeResult lowered =
        Do(other, GrantChangeKind::SetChanges, "/home/mark/Downloads", false);
    CHECK(lowered.narrows);
}

TEST_CASE("grants: add, change, remove, the limit, and what narrows", "[grants]")
{
    GrantStore store;
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/A").done);
    CHECK_FALSE(Do(store, GrantChangeKind::AddFolder, "/home/mark/A").done);
    CHECK_FALSE(Do(store, GrantChangeKind::AddFolder, "/home/mark/Library/x").done);
    CHECK_FALSE(Do(store, GrantChangeKind::AddFolder, "/etc").done);
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/B", true).done);
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/C").done);
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/D").done);
    // With the default Downloads that makes 5; one more fits.
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/E").done);
    CHECK_FALSE(Do(store, GrantChangeKind::AddFolder, "/home/mark/F").done);
    CHECK(Do(store, GrantChangeKind::AddFolder, "/home/mark/F", false, false).done);
    CHECK(store.FoldersOf("notes", true, Home).size() == MaxFolderGrants);

    const GrantChangeResult up = Do(store, GrantChangeKind::SetChanges, "/home/mark/A", true);
    CHECK((up.done && !up.narrows));
    const GrantChangeResult down = Do(store, GrantChangeKind::SetChanges, "/home/mark/B", false);
    CHECK((down.done && down.narrows));
    CHECK_FALSE(Do(store, GrantChangeKind::SetChanges, "/home/mark/Z", true).done);
    const GrantChangeResult gone = Do(store, GrantChangeKind::RemoveFolder, "/home/mark/C");
    CHECK((gone.done && gone.narrows));
    CHECK_FALSE(Do(store, GrantChangeKind::RemoveFolder, "/home/mark/C").done);
    // Another app's list is its own.
    CHECK(store.FoldersOf("calculator", false, Home).empty());
    CHECK_FALSE(Do(store, GrantChangeKind::AddFolder, "/home/mark/A", false, true, "Bad id").done);
}

TEST_CASE("grants: Full Disk Access, its two levels and the portal's check", "[grants]")
{
    GrantStore store;
    bool changes = true;
    CHECK_FALSE(store.FullAccessOf("notes", &changes));
    CHECK(Do(store, GrantChangeKind::FullAccessAsked).done);
    const GrantChangeResult given = Do(store, GrantChangeKind::SetFullAccess);
    CHECK((given.done && !given.narrows));
    REQUIRE(store.FullAccessOf("notes", &changes));
    CHECK_FALSE(changes);
    CHECK_FALSE(Do(store, GrantChangeKind::FullAccessAsked).done);
    CHECK_FALSE(Do(store, GrantChangeKind::SetFullAccess, "", true).narrows);
    CHECK(Do(store, GrantChangeKind::SetFullAccess, "", false).narrows);
    const GrantChangeResult cleared = Do(store, GrantChangeKind::ClearFullAccess);
    CHECK((cleared.done && cleared.narrows));
    CHECK_FALSE(store.FullAccessOf("notes", &changes));
    CHECK_FALSE(Do(store, GrantChangeKind::ClearFullAccess).done);
}

TEST_CASE("grants D6: the file round-trips and bad lines are skipped", "[grants]")
{
    GrantStore store;
    const std::string text = "notes folder r /home/mark/A\n"
                             "notes folder rw /home/mark/With space\n"
                             "notes full rw\n"
                             "calculator nodefault\n";
    CHECK(store.Parse(text) == 0);
    CHECK(store.Format() == text);
    bool changes = false;
    CHECK((store.FullAccessOf("notes", &changes) && changes));
    CHECK(Paths(store.FoldersOf("notes", true, Home)) ==
          std::vector<std::string>{"/home/mark/Downloads:r", "/home/mark/A:r",
                                   "/home/mark/With space:rw"});

    CHECK(store.Parse("notes folder x /home/mark/A\n"
                      "notes folder r relative\n"
                      "notes folder r /home/mark/A/../B\n"
                      "Notes folder r /home/mark/A\n"
                      "notes full\n"
                      "notes full r extra\n"
                      "notes nodefault extra\n"
                      "notes something\n"
                      "notes folder r /home/mark/A\n"
                      "notes folder r /home/mark/A\n"
                      "notes full r\n"
                      "notes full rw\n") == 10);
    CHECK(store.Records().size() == 2);
    CHECK((store.FullAccessOf("notes", &changes) && !changes));
    // A record the rules refuse now (a path in Library) stays in the file but is not given.
    CHECK(store.Parse("notes folder rw /home/mark/Library/other\n") == 0);
    CHECK(store.FoldersOf("notes", false, Home).empty());
}

TEST_CASE("grants 6: GrantChange is Settings' and the portal's alone", "[grants]")
{
    CHECK(MayRequest(SessionOp::GrantChange, RoleSettings));
    CHECK(MayRequest(SessionOp::GrantChange, RolePortal));
    CHECK_FALSE(MayRequest(SessionOp::GrantChange, 0));
    CHECK_FALSE(MayRequest(SessionOp::GrantChange, RoleShell | RoleTasks | RoleCapture));
    GrantChange change = {};
    change.kind = static_cast<uint32_t>(GrantChangeKind::AddFolder);
    strcpy(change.app_id, "notes");
    strcpy(change.path, "/home/mark/A");
    CHECK(ValidGrantChange(change));
    change.changes = 2;
    CHECK_FALSE(ValidGrantChange(change));
    change.changes = 1;
    change.kind = 8;
    CHECK_FALSE(ValidGrantChange(change));
    change.kind = 1;
    change.path[20] = 'x';
    CHECK_FALSE(ValidGrantChange(change));
    change.path[20] = '\0';
    change.app_id[0] = '\0';
    CHECK_FALSE(ValidGrantChange(change));

    SessionRequest request;
    SessionMessage message = {};
    message.op = SessionOp::GrantChange;
    strcpy(message.body.grant.app_id, "notes");
    CHECK(request.Offer(message) == SessionRequest::Step::Complete);
    CHECK(std::string(request.GrantRequest().app_id) == "notes");
}
