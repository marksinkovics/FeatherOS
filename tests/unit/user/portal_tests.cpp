#include <catch2/catch_test_macros.hpp>

#include "user/desktop/portal/drops.h"
#include "user/desktop/portal/full_access.h"
#include "user/desktop/portal/grants.h"
#include "user/desktop/portal/server.h"
#include "user/ui/portal_wire.h"

#include <cstring>
#include <functional>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace FeatherOS::Desktop::Portal;
namespace U = FeatherOS::User;
namespace UI = FeatherOS::UI;

namespace
{

UI::FileStatus Node(uint64_t node, UI::FileKind kind = UI::FileKind::File, uint64_t volume = 1)
{
    UI::FileStatus status;
    status.kind = kind;
    status.volume = volume;
    status.node = node;
    return status;
}

// What a path names changes between the listing and the open when `on_open` is set: the path
// keeps answering as listed, the descriptor is the new node.
class FakeFiles final : public PickFiles
{
public:
    std::map<std::string, UI::FileStatus> paths;
    std::map<std::string, std::string> links; // path -> where Resolve goes
    bool swap_on_open = false;
    UI::FileStatus opened = Node(10);
    UI::FileError open_error = UI::FileError::None;
    UI::FileError stat_error = UI::FileError::None;
    UI::FileError descriptor_error = UI::FileError::None;
    std::set<int> live;
    int opens = 0;

    UI::FileError Resolve(const std::string& path, std::string* real) override
    {
        const auto link = links.find(path);
        *real = link != links.end() ? link->second : path;
        return paths.count(*real) != 0 ? UI::FileError::None : UI::FileError::NotFound;
    }
    UI::FileError Stat(const std::string& path, bool, UI::FileStatus* status) override
    {
        if (stat_error != UI::FileError::None)
        {
            return stat_error;
        }
        const auto found = paths.find(path);
        if (found == paths.end())
        {
            return UI::FileError::NotFound;
        }
        *status = found->second;
        return UI::FileError::None;
    }
    UI::FileError OpenNoFollow(const std::string& path, int* descriptor) override
    {
        if (open_error != UI::FileError::None)
        {
            return open_error;
        }
        ++opens;
        if (!swap_on_open)
        {
            opened = paths.at(path);
        }
        *descriptor = 100 + opens;
        live.insert(*descriptor);
        return UI::FileError::None;
    }
    UI::FileError StatDescriptor(int, UI::FileStatus* status) override
    {
        if (descriptor_error != UI::FileError::None)
        {
            return descriptor_error;
        }
        *status = opened;
        return UI::FileError::None;
    }
    void CloseDescriptor(int descriptor) override
    {
        live.erase(descriptor);
    }
};

PickVerdict Pick(FakeFiles& files, const UI::FileStatus& listed, int* descriptor = nullptr)
{
    int fd = -1;
    UI::FileError error = UI::FileError::None;
    const PickVerdict verdict = OpenPicked(files, "/home/u/notes.txt", listed, &fd, &error);
    if (descriptor != nullptr)
    {
        *descriptor = fd;
    }
    return verdict;
}

U::PeerCredentials Credentials(uint32_t uid, uint64_t rights, uint32_t flags)
{
    U::PeerCredentials credentials = {};
    credentials.user = uid;
    credentials.real_user = uid;
    credentials.rights = rights;
    credentials.flags = flags;
    return credentials;
}

constexpr size_t Whole = sizeof(U::PeerCredentials);

} // namespace

TEST_CASE("portal save names are field text", "[portal]")
{
    CHECK(ValidSaveName("notes.txt"));
    CHECK(ValidSaveName("..a"));
    CHECK(ValidSaveName(".hidden"));
    CHECK(ValidSaveName(std::string(UI::DocumentTempNameBytes, 'a')));

    CHECK_FALSE(ValidSaveName(""));
    CHECK_FALSE(ValidSaveName("."));
    CHECK_FALSE(ValidSaveName(".."));
    CHECK_FALSE(ValidSaveName("/"));
    CHECK_FALSE(ValidSaveName("a/b"));
    CHECK_FALSE(ValidSaveName("../x"));
    CHECK_FALSE(ValidSaveName("/etc/x"));
    CHECK_FALSE(ValidSaveName("x/"));
    CHECK_FALSE(ValidSaveName(std::string("a\0b", 3)));
    CHECK_FALSE(ValidSaveName(std::string(UI::DocumentTempNameBytes + 1, 'a')));
    CHECK_FALSE(ValidSaveName(std::string(255, 'a')));
    CHECK_FALSE(ValidSaveName(std::string(256, 'a')));
}

TEST_CASE("portal suggested names that name nothing leave the field empty", "[portal]")
{
    const auto field = [](const char* text)
    {
        UI::PortalSaveAs request = {};
        std::strncpy(request.name, text, sizeof(request.name) - 1);
        return SuggestedName(request.name, sizeof(request.name));
    };
    CHECK(field("notes.txt") == "notes.txt");
    CHECK(field("../x").empty());
    CHECK(field("/etc/x").empty());
    CHECK(field(".").empty());
    CHECK(field("..").empty());
    CHECK(field("").empty());

    // A field of 256 bytes with no NUL is not text: nothing says where it ends.
    char full[UI::PortalNameBytes];
    std::memset(full, 'a', sizeof(full));
    CHECK(SuggestedName(full, sizeof(full)).empty());
    full[sizeof(full) - 1] = '\0';
    CHECK(SuggestedName(full, sizeof(full)).empty()); // 255 bytes is longer than a name may be
    full[UI::DocumentTempNameBytes] = '\0';
    CHECK(SuggestedName(full, sizeof(full)) == std::string(UI::DocumentTempNameBytes, 'a'));

    CHECK(SaveSizeAllowed(UI::DocumentReadLimit));
    CHECK_FALSE(SaveSizeAllowed(UI::DocumentReadLimit + 1));
    CHECK_FALSE(SaveSizeAllowed(UINT64_MAX));
}

TEST_CASE("portal opens the node that was listed, judged after the open", "[portal]")
{
    SECTION("the same node")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10);
        int descriptor = -1;
        CHECK(Pick(files, Node(10), &descriptor) == PickVerdict::Opened);
        CHECK(descriptor == 101);
        CHECK(files.live.size() == 1);
    }
    SECTION("another node after a swap: the path still answers as listed")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10);
        files.swap_on_open = true;
        files.opened = Node(77);
        int descriptor = -1;
        CHECK(Pick(files, Node(10), &descriptor) == PickVerdict::Changed);
        CHECK(descriptor == -1);
        CHECK(files.live.empty());
    }
    SECTION("another volume with the same node number")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10);
        files.swap_on_open = true;
        files.opened = Node(10, UI::FileKind::File, 2);
        CHECK(Pick(files, Node(10)) == PickVerdict::Changed);
        CHECK(files.live.empty());
    }
    SECTION("a file system that names no node proves nothing")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(0, UI::FileKind::File, 0);
        CHECK(Pick(files, Node(0, UI::FileKind::File, 0)) == PickVerdict::Changed);
        CHECK(files.live.empty());
    }
    SECTION("what the descriptor is, not the listing, decides the kind")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10);
        files.swap_on_open = true;
        files.opened = Node(10, UI::FileKind::Directory);
        CHECK(Pick(files, Node(10)) == PickVerdict::NotAFile);
        CHECK(files.live.empty());
    }
}

TEST_CASE("portal never follows a link at the last component", "[portal]")
{
    SECTION("listed as a link")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10, UI::FileKind::Link);
        CHECK(Pick(files, Node(10, UI::FileKind::Link)) == PickVerdict::Link);
        CHECK(files.opens == 0);
    }
    SECTION("replaced by a link after the listing")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(11, UI::FileKind::Link);
        CHECK(Pick(files, Node(10)) == PickVerdict::Link);
        CHECK(files.opens == 0);
    }
    SECTION("replaced by a link between the check and the open")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10);
        files.open_error = UI::FileError::Loop;
        CHECK(Pick(files, Node(10)) == PickVerdict::Link);
        CHECK(files.live.empty());
    }
    SECTION("a folder or a device is not a file")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10, UI::FileKind::Directory);
        CHECK(Pick(files, Node(10, UI::FileKind::Directory)) == PickVerdict::NotAFile);
        CHECK(Pick(files, Node(10, UI::FileKind::Other)) == PickVerdict::NotAFile);
        CHECK(files.opens == 0);
    }
    SECTION("errors are Failed and leave no descriptor")
    {
        FakeFiles files;
        files.paths["/home/u/notes.txt"] = Node(10);
        files.open_error = UI::FileError::Denied;
        CHECK(Pick(files, Node(10)) == PickVerdict::Failed);
        files.open_error = UI::FileError::None;
        files.descriptor_error = UI::FileError::Failed;
        CHECK(Pick(files, Node(10)) == PickVerdict::Failed);
        CHECK(files.live.empty());
        files.descriptor_error = UI::FileError::None;
        files.stat_error = UI::FileError::NotFound;
        CHECK(Pick(files, Node(10)) == PickVerdict::Failed);
    }
}

TEST_CASE("portal checks the folder of a grant again before a save", "[portal]")
{
    Grant grant;
    grant.number = 1;
    grant.folder = "/home/u/docs";
    grant.name = "a.txt";
    grant.folder_identity = Node(20, UI::FileKind::Directory);
    UI::FileError error = UI::FileError::None;

    FakeFiles files;
    files.paths["/home/u/docs"] = Node(20, UI::FileKind::Directory);
    CHECK(CheckFolder(files, "/home/u", grant, &error) == FolderVerdict::Same);

    SECTION("the folder became another node")
    {
        files.paths["/home/u/docs"] = Node(21, UI::FileKind::Directory);
        CHECK(CheckFolder(files, "/home/u", grant, &error) == FolderVerdict::Changed);
    }
    SECTION("the folder became a link")
    {
        files.paths["/home/u/other"] = Node(20, UI::FileKind::Directory);
        files.links["/home/u/docs"] = "/home/u/other";
        CHECK(CheckFolder(files, "/home/u", grant, &error) == FolderVerdict::Changed);
    }
    SECTION("the folder became a file")
    {
        files.paths["/home/u/docs"] = Node(20);
        CHECK(CheckFolder(files, "/home/u", grant, &error) == FolderVerdict::Changed);
    }
    SECTION("the folder is gone")
    {
        files.paths.clear();
        CHECK(CheckFolder(files, "/home/u", grant, &error) == FolderVerdict::Failed);
        CHECK(error == UI::FileError::NotFound);
    }
    SECTION("a folder in Library is never written")
    {
        grant.folder = "/home/u/Library/Notes";
        files.paths[grant.folder] = Node(20, UI::FileKind::Directory);
        CHECK(CheckFolder(files, "/home/u", grant, &error) == FolderVerdict::Changed);
    }
    SECTION("no identity")
    {
        grant.folder_identity = Node(0, UI::FileKind::Directory, 0);
        files.paths["/home/u/docs"] = Node(0, UI::FileKind::Directory, 0);
        CHECK(CheckFolder(files, "/home/u", grant, &error) == FolderVerdict::Changed);
    }
}

TEST_CASE("portal grants end with the connection that got them", "[portal]")
{
    GrantBook book;
    const auto first = book.Open();
    const UI::FileStatus folder = Node(20, UI::FileKind::Directory);
    const uint32_t grant = book.Add(first, "/home/u/docs", "a.txt", folder, Node(5));
    REQUIRE(grant != 0);

    const Grant* found = book.Find(first, grant);
    REQUIRE(found != nullptr);
    CHECK(found->folder == "/home/u/docs");
    CHECK(found->name == "a.txt");
    CHECK(found->folder_identity.node == 20);
    CHECK(found->file_identity.node == 5);
    CHECK(book.Find(first, 0) == nullptr);
    CHECK(book.Find(first, grant + 1) == nullptr);

    // Another connection, open at the same time, cannot use it.
    const auto second = book.Open();
    CHECK(book.Find(second, grant) == nullptr);
    const uint32_t other = book.Add(second, "/tmp", "b", folder, Node(6));
    CHECK(other != grant);
    CHECK(book.Find(first, other) == nullptr);

    // Closing ends the grants; a reconnect starts with none, and the old number is not reused.
    book.Close(first);
    CHECK(book.Find(first, grant) == nullptr);
    CHECK(book.Count(first) == 0);
    const auto again = book.Open();
    CHECK(again != first);
    CHECK(book.Find(again, grant) == nullptr);
    const uint32_t renewed = book.Add(again, "/home/u/docs", "a.txt", folder, Node(5));
    CHECK(renewed != grant);
    CHECK(book.Find(again, grant) == nullptr);
    CHECK(book.Find(second, other) != nullptr);
}

TEST_CASE("portal grants are bounded and need an open connection", "[portal]")
{
    GrantBook book;
    CHECK(book.Add(1, "/", "a", Node(1), Node(2)) == 0);
    const auto connection = book.Open();
    for (size_t index = 0; index < MaxGrantsPerConnection; ++index)
    {
        CHECK(book.Add(connection, "/", "a", Node(1), Node(2)) != 0);
    }
    CHECK(book.Add(connection, "/", "a", Node(1), Node(2)) == 0);
    CHECK(book.Count(connection) == MaxGrantsPerConnection);
    const auto other = book.Open();
    CHECK(book.Add(other, "/", "a", Node(1), Node(2)) != 0);
    book.Close(connection);
    book.Close(connection);
    CHECK(book.Count(connection) == 0);
    CHECK(book.Add(connection, "/", "a", Node(1), Node(2)) == 0);
}

TEST_CASE("portal hides Library from places and listings", "[portal]")
{
    CHECK(InLibrary("/home/u", "/home/u/Library"));
    CHECK(InLibrary("/home/u", "/home/u/Library/Notes"));
    CHECK(InLibrary("/home/u/", "/home/u/Library/Notes/x"));
    CHECK(InLibrary("/home/u", "/home/u/library"));
    CHECK(InLibrary("/", "/Library/x"));

    CHECK_FALSE(InLibrary("/home/u", "/home/u"));
    CHECK_FALSE(InLibrary("/home/u", "/home/u/Libraryx"));
    CHECK_FALSE(InLibrary("/home/u", "/home/u/Docs/Library"));
    CHECK_FALSE(InLibrary("/home/u", "/home/v/Library"));
    CHECK_FALSE(InLibrary("/home/u", "/home/u/Lib"));
    CHECK_FALSE(InLibrary("/home/u", "/Library"));

    // No usable home: everything is out of reach.
    CHECK(InLibrary("", "/home/u/Docs"));
    CHECK(InLibrary("home", "/home/u/Docs"));

    CHECK(PlaceAllowed("/home/u", "/home/u"));
    CHECK(PlaceAllowed("/home/u", "/system"));
    CHECK(PlaceAllowed("/home/u", "/tmp"));
    CHECK_FALSE(PlaceAllowed("/home/u", "/home/u/Library"));
    CHECK_FALSE(PlaceAllowed("/home/u", "/home/u/Library/Notes"));

    CHECK_FALSE(ListedName("/home/u", "/home/u", "Library"));
    CHECK_FALSE(ListedName("/home/u/", "/home/u/", "Library"));
    CHECK_FALSE(ListedName("/home/u", "/home/u/Library", "Notes"));
    CHECK(ListedName("/home/u", "/home/u", "Docs"));
    CHECK(ListedName("/home/u", "/home/u", "Libraries"));
    CHECK(ListedName("/home/u", "/home/u/Docs", "Library"));
    CHECK(ListedName("/home/u", "/", "home"));
}

TEST_CASE("portal checks the listener an app connects to", "[portal]")
{
    constexpr uint32_t Uid = 1000;
    const uint64_t good = U::RightService;
    CHECK(CheckListener(0, Credentials(Uid, good, 0), Whole, Uid) == PeerVerdict::Accepted);

    CHECK(CheckListener(0, Credentials(Uid, U::RightsAll, 0), Whole, Uid) == PeerVerdict::Accepted);
    CHECK(CheckListener(0, Credentials(Uid, U::RightsAll & ~U::RightService, 0), Whole, Uid) ==
          PeerVerdict::NoService);
    CHECK(CheckListener(0, Credentials(Uid, 0, 0), Whole, Uid) == PeerVerdict::NoService);
    CHECK(CheckListener(0, Credentials(Uid + 1, good, 0), Whole, Uid) == PeerVerdict::WrongUser);
    CHECK(CheckListener(0, Credentials(0, good, 0), Whole, Uid) == PeerVerdict::WrongUser);

    U::PeerCredentials split = Credentials(Uid, good, 0);
    split.real_user = 0;
    CHECK(CheckListener(0, split, Whole, Uid) == PeerVerdict::WrongUser);
    split = Credentials(Uid, good, 0);
    split.user = 0;
    CHECK(CheckListener(0, split, Whole, Uid) == PeerVerdict::WrongUser);

    CHECK(CheckListener(0, Credentials(Uid, good, U::CredentialConfined), Whole, Uid) ==
          PeerVerdict::HasView);
    CHECK(CheckListener(0, Credentials(Uid, good, U::CredentialSetId), Whole, Uid) ==
          PeerVerdict::Untrusted);
    CHECK(CheckListener(0, Credentials(Uid, good, U::CredentialPair), Whole, Uid) ==
          PeerVerdict::Untrusted);

    CHECK(CheckListener(-1, Credentials(Uid, good, 0), Whole, Uid) == PeerVerdict::Unreadable);
    CHECK(CheckListener(0, Credentials(Uid, good, 0), Whole - 1, Uid) == PeerVerdict::Unreadable);
    CHECK(CheckListener(0, Credentials(Uid, good, 0), 0, Uid) == PeerVerdict::Unreadable);
}

TEST_CASE("portal checks each app that connects", "[portal]")
{
    constexpr uint32_t Uid = 1000;
    const uint64_t rights = U::RightSignal | U::RightIpc;
    CHECK(CheckApp(0, Credentials(Uid, rights, U::CredentialConfined), Whole, Uid) ==
          PeerVerdict::Accepted);

    CHECK(CheckApp(0, Credentials(Uid, rights, 0), Whole, Uid) == PeerVerdict::NoView);
    CHECK(CheckApp(0, Credentials(Uid + 1, rights, U::CredentialConfined), Whole, Uid) ==
          PeerVerdict::WrongUser);
    CHECK(CheckApp(0, Credentials(0, rights, U::CredentialConfined), Whole, Uid) ==
          PeerVerdict::WrongUser);

    // The real uid decides, not the effective one.
    U::PeerCredentials split = Credentials(Uid, rights, U::CredentialConfined);
    split.user = 0;
    CHECK(CheckApp(0, split, Whole, Uid) == PeerVerdict::Accepted);
    split = Credentials(Uid, rights, U::CredentialConfined);
    split.real_user = 0;
    CHECK(CheckApp(0, split, Whole, Uid) == PeerVerdict::WrongUser);

    CHECK(CheckApp(0, Credentials(Uid, rights, U::CredentialConfined | U::CredentialSetId), Whole,
                   Uid) == PeerVerdict::Untrusted);
    CHECK(CheckApp(0, Credentials(Uid, rights, U::CredentialConfined | U::CredentialPair), Whole,
                   Uid) == PeerVerdict::Untrusted);

    CHECK(CheckApp(-1, Credentials(Uid, rights, U::CredentialConfined), Whole, Uid) ==
          PeerVerdict::Unreadable);
    CHECK(CheckApp(0, Credentials(Uid, rights, U::CredentialConfined), Whole - 1, Uid) ==
          PeerVerdict::Unreadable);
}

namespace
{

DropRecord Record(uint64_t process, uint32_t drag, int64_t at, std::string path = "/home/u/a.txt")
{
    DropRecord record;
    record.process = process;
    record.drag = drag;
    record.volume = 1;
    record.node = 10;
    record.path = std::move(path);
    record.at = at;
    return record;
}

UI::PortalDropGrant GrantOf(uint64_t process, uint32_t drag, const char* path)
{
    UI::PortalDropGrant grant = {};
    grant.process = process;
    grant.drag = drag;
    grant.volume = 1;
    grant.node = 10;
    std::strncpy(grant.path, path, sizeof(grant.path) - 1);
    return grant;
}

DropVerdict Drop(FakeFiles& files, const DropRecord& record, int* descriptor = nullptr)
{
    int fd = -1;
    UI::FileError error = UI::FileError::None;
    const DropVerdict verdict = OpenDropped(files, "/home/u", record, &fd, &error);
    if (descriptor != nullptr)
    {
        *descriptor = fd;
    }
    return verdict;
}

} // namespace

TEST_CASE("portal drop records are taken only by their own process and number", "[portal]")
{
    DropBook book;
    DropRecord got;
    // Forged: nothing was dropped, so a TakeDrop finds nothing.
    CHECK_FALSE(book.Take(7, 1, 0, &got));
    book.Add(Record(7, 1, 0));
    CHECK_FALSE(book.Take(8, 1, 10, &got));
    CHECK_FALSE(book.Take(7, 2, 10, &got));
    REQUIRE(book.Take(7, 1, 10, &got));
    CHECK(got.path == "/home/u/a.txt");
    // Replayed: used once.
    CHECK_FALSE(book.Take(7, 1, 20, &got));
    CHECK(book.Count() == 0);
}

TEST_CASE("portal names a dropped file by its last component", "[portal]")
{
    DropRecord record;
    record.path = "/home/u/docs/changes.txt";
    CHECK(DropName(record) == "changes.txt");
    record.path = "/a";
    CHECK(DropName(record) == "a");
}

TEST_CASE("portal drop records expire and are bounded", "[portal]")
{
    DropBook book;
    DropRecord got;
    book.Add(Record(7, 1, 1000));
    CHECK_FALSE(book.Take(7, 1, 1000 + DropRecordMs, &got));
    book.Add(Record(7, 1, 1000));
    CHECK_FALSE(book.Take(7, 1, 999, &got));

    book.Add(Record(7, 1, 0, "/home/u/old.txt"));
    book.Add(Record(7, 1, 0, "/home/u/new.txt"));
    CHECK(book.Count() == 1);
    REQUIRE(book.Take(7, 1, 0, &got));
    CHECK(got.path == "/home/u/new.txt");

    // A delivery's record waits for an app that is still starting.
    constexpr uint32_t Delivery = UI::PortalDeliveryGrant | 1;
    book.Add({7, Delivery, 2, 3, "/home/user/a.txt", 1000});
    CHECK(book.Take(7, Delivery, 1000 + DeliveryRecordMs - 1, &got));

    for (uint32_t drag = 1; drag <= MaxDropRecords + 1; ++drag)
    {
        book.Add(Record(7, drag, 0));
    }
    CHECK(book.Count() == MaxDropRecords);
    CHECK_FALSE(book.Take(7, 1, 0, &got));
    CHECK(book.Take(7, MaxDropRecords + 1, 0, &got));
}

TEST_CASE("portal reads only drop grants desktop could have sent", "[portal]")
{
    DropRecord record;
    REQUIRE(ReadDropGrant(GrantOf(7, 3, "/home/u/a.txt"), 5, &record));
    CHECK(record.process == 7);
    CHECK(record.drag == 3);
    CHECK(record.node == 10);
    CHECK(record.at == 5);
    CHECK_FALSE(ReadDropGrant(GrantOf(0, 3, "/home/u/a.txt"), 5, &record));
    CHECK_FALSE(ReadDropGrant(GrantOf(7, 0, "/home/u/a.txt"), 5, &record));
    UI::PortalDropGrant reserved = GrantOf(7, 3, "/home/u/a.txt");
    reserved.reserved = 1;
    CHECK_FALSE(ReadDropGrant(reserved, 5, &record));
    UI::PortalDropGrant unterminated = GrantOf(7, 3, "/home/u/a.txt");
    std::memset(unterminated.path, 'a', sizeof(unterminated.path));
    unterminated.path[0] = '/';
    CHECK_FALSE(ReadDropGrant(unterminated, 5, &record));
    for (const char* path : {"home/u/a.txt", "/home/u/../a.txt", "/home/./a.txt", "/home//a.txt",
                             "/home/u/", "/", "", "/home/u/a\nb"})
    {
        CHECK_FALSE(ReadDropGrant(GrantOf(7, 3, path), 5, &record));
    }
    UI::PortalDropGrant control = GrantOf(7, 3, "/home/u/a.txt");
    control.path[8] = '\n';
    CHECK_FALSE(ReadDropGrant(control, 5, &record));
}

TEST_CASE("portal takes drop grants only from its parent, desktop", "[portal]")
{
    constexpr uint32_t Uid = 1000;
    constexpr uint64_t Parent = 42;
    U::PeerCredentials desktop = Credentials(0, U::RightsAll, 0);
    desktop.process = Parent;
    CHECK(ClassifyPeer(0, desktop, Whole, Uid, Parent) == PeerRole::Desktop);
    CHECK(ClassifyPeer(0, desktop, Whole, Uid, 0) == PeerRole::None);
    CHECK(ClassifyPeer(-1, desktop, Whole, Uid, Parent) == PeerRole::None);
    CHECK(ClassifyPeer(0, desktop, Whole - 1, Uid, Parent) == PeerRole::None);

    U::PeerCredentials weak = desktop;
    weak.rights = U::RightSignal | U::RightIpc;
    CHECK(ClassifyPeer(0, weak, Whole, Uid, Parent) == PeerRole::None);
    U::PeerCredentials viewed = desktop;
    viewed.flags = U::CredentialConfined;
    CHECK(ClassifyPeer(0, viewed, Whole, Uid, Parent) == PeerRole::None);
    U::PeerCredentials set_id = desktop;
    set_id.flags = U::CredentialSetId;
    CHECK(ClassifyPeer(0, set_id, Whole, Uid, Parent) == PeerRole::None);

    // Another service with every right is not desktop, and not an app either.
    U::PeerCredentials other = desktop;
    other.process = Parent + 1;
    CHECK(ClassifyPeer(0, other, Whole, Uid, Parent) == PeerRole::None);

    U::PeerCredentials app = Credentials(Uid, U::RightSignal | U::RightIpc, U::CredentialConfined);
    app.process = 99;
    CHECK(ClassifyPeer(0, app, Whole, Uid, Parent) == PeerRole::App);
    // A confined app that is the parent is still no desktop.
    app.process = Parent;
    CHECK(ClassifyPeer(0, app, Whole, Uid, Parent) == PeerRole::None);
}

TEST_CASE("portal lets each peer send only its own ops", "[portal]")
{
    using UI::PortalOp;
    CHECK(PeerMaySend(PeerRole::Desktop, PortalOp::DropGrant));
    for (const PortalOp op : {PortalOp::Open, PortalOp::SaveAs, PortalOp::SaveBegin,
                              PortalOp::SaveChunk, PortalOp::SaveEnd, PortalOp::TakeDrop,
                              PortalOp::Answer})
    {
        CHECK_FALSE(PeerMaySend(PeerRole::Desktop, op));
    }
    CHECK(PeerMaySend(PeerRole::App, PortalOp::TakeDrop));
    CHECK(PeerMaySend(PeerRole::App, PortalOp::Open));
    CHECK_FALSE(PeerMaySend(PeerRole::App, PortalOp::DropGrant));
    CHECK_FALSE(PeerMaySend(PeerRole::App, PortalOp::Answer));
    CHECK_FALSE(PeerMaySend(PeerRole::None, PortalOp::TakeDrop));
    CHECK_FALSE(PeerMaySend(PeerRole::None, PortalOp::DropGrant));
    CHECK(PeerMaySend(PeerRole::App, PortalOp::AskFullAccess));
    CHECK_FALSE(PeerMaySend(PeerRole::Desktop, PortalOp::AskFullAccess));
    CHECK_FALSE(PeerMaySend(PeerRole::None, PortalOp::AskFullAccess));
}

TEST_CASE("portal opens a dropped file only if it is still the node the source listed",
          "[portal]")
{
    FakeFiles files;
    files.paths["/home/u"] = Node(2, UI::FileKind::Directory);
    files.paths["/home/u/a.txt"] = Node(10);
    int descriptor = -1;
    CHECK(Drop(files, Record(7, 1, 0), &descriptor) == DropVerdict::Opened);
    CHECK(files.live.count(descriptor) == 1);

    // Replaced after the drag started.
    files.paths["/home/u/a.txt"] = Node(11);
    CHECK(Drop(files, Record(7, 1, 0), &descriptor) == DropVerdict::Changed);
    CHECK(descriptor == -1);

    // Swapped between the check and the open: judged on the descriptor.
    files.paths["/home/u/a.txt"] = Node(10);
    files.swap_on_open = true;
    files.opened = Node(12);
    CHECK(Drop(files, Record(7, 1, 0)) == DropVerdict::Changed);
    files.swap_on_open = false;

    // A link at the last component, a folder, and a volume without nodes.
    files.paths["/home/u/a.txt"] = Node(10, UI::FileKind::Link);
    CHECK(Drop(files, Record(7, 1, 0)) == DropVerdict::Link);
    files.paths["/home/u/a.txt"] = Node(10, UI::FileKind::Directory);
    CHECK(Drop(files, Record(7, 1, 0)) == DropVerdict::NotAFile);
    files.paths["/home/u/a.txt"] = Node(0, UI::FileKind::File, 0);
    DropRecord fat = Record(7, 1, 0);
    fat.volume = 0;
    fat.node = 0;
    CHECK(Drop(files, fat) == DropVerdict::Changed);
}

TEST_CASE("portal never hands over a dropped file from Library", "[portal]")
{
    FakeFiles files;
    files.paths["/home/u/Library/app"] = Node(3, UI::FileKind::Directory);
    files.paths["/home/u/Library/app/a.txt"] = Node(10);
    files.paths["/home/u/library/app"] = Node(3, UI::FileKind::Directory);
    CHECK(Drop(files, Record(7, 1, 0, "/home/u/Library/app/a.txt")) == DropVerdict::InLibrary);
    CHECK(Drop(files, Record(7, 1, 0, "/home/u/library/app/a.txt")) == DropVerdict::InLibrary);
    // A folder that is a link into Library.
    files.links["/home/u/docs"] = "/home/u/Library/app";
    files.paths["/home/u/docs/a.txt"] = Node(10);
    CHECK(Drop(files, Record(7, 1, 0, "/home/u/docs/a.txt")) == DropVerdict::InLibrary);
    CHECK(files.opens == 0);
}

TEST_CASE("portal: drag 0 starts no wait", "[portal][drag]")
{
    CHECK_FALSE(ValidTakeDrop(UI::PortalTakeDrop{0}));
    CHECK(ValidTakeDrop(UI::PortalTakeDrop{1}));
}

namespace
{

class FakeDesk final : public FullAccessDesk
{
public:
    bool asked_ok = true;
    bool grant_ok = true;
    std::vector<std::pair<std::string, uint64_t>> asked;
    std::vector<std::pair<std::string, uint64_t>> granted;

    bool Asked(const std::string& app_id, uint64_t process) override
    {
        asked.emplace_back(app_id, process);
        return asked_ok;
    }
    bool Grant(const std::string& app_id, uint64_t process) override
    {
        granted.emplace_back(app_id, process);
        return grant_ok;
    }
};

class FakeUi final : public PortalUi
{
public:
    bool busy = false;
    std::vector<std::string> dialogs;
    std::function<void(bool)> pending;

    bool Busy() const override
    {
        return busy;
    }
    void Pick(bool, std::string, std::vector<std::string>, std::string,
              std::function<void(PickedFile)> done) override
    {
        done(PickedFile());
    }
    void Notice(std::string, std::function<void()> done) override
    {
        done();
    }
    void AskFullAccess(std::string app_id, std::function<void(bool)> done) override
    {
        dialogs.push_back(std::move(app_id));
        pending = std::move(done);
    }
};

UI::PortalAskFullAccess Request(const char* app_id)
{
    UI::PortalAskFullAccess request = {};
    std::strncpy(request.app_id, app_id, sizeof(request.app_id) - 1);
    return request;
}

} // namespace

TEST_CASE("portal full access: the record holds a registry id", "[portal][grants]")
{
    CHECK(RequestedAppId(Request("notes")) == "notes");
    CHECK(RequestedAppId(Request("org.feather-os_2")) == "org.feather-os_2");
    CHECK(RequestedAppId(Request("")).empty());
    CHECK(RequestedAppId(Request("Notes")).empty());
    CHECK(RequestedAppId(Request("../x")).empty());
    UI::PortalAskFullAccess whole;
    std::memset(whole.app_id, 'a', sizeof(whole.app_id));
    CHECK(RequestedAppId(whole).empty());
}

TEST_CASE("portal full access: only the user's Allow grants, and only read-only",
          "[portal][grants]")
{
    FakeDesk desk;
    FakeUi ui;
    std::optional<UI::PortalError> answer;
    const auto ask = [&](const std::string& app_id, uint64_t process)
    {
        answer.reset();
        AskFullAccess(desk, ui, app_id, process, [&answer](UI::PortalError error) { answer = error; });
    };

    SECTION("desktop refuses: no dialog")
    {
        desk.asked_ok = false;
        ask("notes", 77);
        CHECK(answer == UI::PortalError::NotPermitted);
        CHECK(ui.dialogs.empty());
        REQUIRE(desk.asked.size() == 1);
        CHECK(desk.asked[0] == std::make_pair(std::string("notes"), uint64_t{77}));
    }
    SECTION("another dialog is up: refused at once")
    {
        ui.busy = true;
        ask("notes", 77);
        CHECK(answer == UI::PortalError::NotPermitted);
        CHECK(ui.dialogs.empty());
        CHECK(desk.asked.empty());
    }
    SECTION("no id or no process: refused")
    {
        ask("", 77);
        CHECK(answer == UI::PortalError::NotPermitted);
        ask("notes", 0);
        CHECK(answer == UI::PortalError::NotPermitted);
        CHECK(ui.dialogs.empty());
    }
    SECTION("the dialog waits for the user")
    {
        ask("notes", 77);
        REQUIRE(ui.dialogs.size() == 1);
        CHECK(ui.dialogs[0] == "notes");
        CHECK_FALSE(answer.has_value());
        CHECK(desk.granted.empty());
        SECTION("Deny grants nothing")
        {
            ui.pending(false);
            CHECK(answer == UI::PortalError::Cancelled);
            CHECK(desk.granted.empty());
        }
        SECTION("Allow grants for the process that asked")
        {
            ui.pending(true);
            CHECK(answer == UI::PortalError::None);
            REQUIRE(desk.granted.size() == 1);
            CHECK(desk.granted[0] == std::make_pair(std::string("notes"), uint64_t{77}));
        }
        SECTION("desktop refuses the grant after Allow")
        {
            desk.grant_ok = false;
            ui.pending(true);
            CHECK(answer == UI::PortalError::Failed);
        }
    }
}
