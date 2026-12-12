#include <catch2/catch_test_macros.hpp>

#include "user/desktop/portal/grants.h"
#include "user/ui/portal_wire.h"

#include <cstring>
#include <map>
#include <set>
#include <string>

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
