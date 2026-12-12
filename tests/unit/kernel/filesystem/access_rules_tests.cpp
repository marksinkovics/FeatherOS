#include <catch2/catch_test_macros.hpp>

#include "kernel/files_caller.h"
#include "recording_driver.h"

#include "kernel/files.h"
#include "kernel/filesystem/drivers.h"
#include "kernel/filesystem/tmpfs.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/security/credentials.h"
#include "support/scheduler_stubs.h"

#include <cstring>

namespace
{

namespace Files = FeatherOS::Files;
namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;
using FeatherOS::Testing::RecordedCall;
using FeatherOS::Testing::RecordingDriver;
using FeatherOS::Testing::Root;

[[maybe_unused]] const bool built_in_mounted = FeatherOS::VFS::MountBuiltIn();

constexpr uint64_t Denied = User::SyscallErrorAccessDenied;
constexpr uint64_t Sticky = User::SyscallErrorNotPermitted;

// A subject that is not the kernel's credentials, so uid 0 here is the user, which the sticky,
// link and creating-open rules do not exempt.
class Person
{
public:
    Person(uint32_t user, uint32_t group)
    {
        Security::Fields fields{};
        fields.user = fields.real_user = fields.saved_user = user;
        fields.group = fields.real_group = fields.saved_group = group;
        fields.permitted = fields.base = User::RightsAll;
        snapshot = Security::Snapshot(Security::Create(fields));
        REQUIRE(snapshot);
    }

    operator const Files::Caller&() const
    {
        caller = {snapshot.Get(), 0};
        return caller;
    }

private:
    Security::Snapshot snapshot;
    mutable Files::Caller caller{};
};

struct People
{
    Person owner{1000, 100};
    Person other{1001, 101};
    Person super{0, 0};
};

struct Fresh
{
    Fresh()
    {
        TestScheduler::Reset();
        FeatherOS::Tmpfs::Reset();
    }
    ~Fresh()
    {
        FeatherOS::Tmpfs::Reset();
    }
    Fresh(const Fresh&) = delete;
    Fresh& operator=(const Fresh&) = delete;
};

void MakeFile(const char* path, const Files::Caller& who, uint32_t mode)
{
    Files::Table table{};
    const uint64_t descriptor =
        Files::Open(&table, path, User::OpenWrite | User::OpenCreate, who, {}, User::ModeGiven | mode);
    REQUIRE_FALSE(User::IsSyscallError(descriptor));
    REQUIRE(Files::Close(&table, descriptor) == 0);
    REQUIRE(Files::ChangeMode(path, mode, 0, who) == 0);
}

void MakeDirectoryAs(const char* path, const Files::Caller& who, uint32_t mode)
{
    REQUIRE(Files::MakeDirectory(path, who, User::ModeGiven | mode) == 0);
    REQUIRE(Files::ChangeMode(path, mode, 0, who) == 0);
}

// A volume that takes hard links and records them, mounted under /etc, which is on another volume.
struct Recorded
{
    mutable RecordingDriver driver{FeatherOS::Filesystem::Drivers::Tmp()};
    uint32_t etc_mode = 0;

    Recorded()
    {
        driver.SetFakeHardLinks(true);
        User::FileStatus status{};
        REQUIRE(Files::Stat("/etc", &status, Root()) == 0);
        etc_mode = status.mode & User::ModePermissionMask;
        REQUIRE(Files::MakeDirectory("/etc/fake", Root()) == 0);
        REQUIRE(FeatherOS::VFS::RegisterVolume(driver, "recording", "recording0"));
        REQUIRE(Files::Mount("recording0", "/etc/fake", "recording", Root()) == 0);
        REQUIRE(Files::ChangeMode("/etc/fake", 0755, 0, Root()) == 0);
    }

    ~Recorded()
    {
        Files::ChangeMode("/etc", etc_mode, 0, Root());
        FeatherOS::VFS::Unmount("/etc/fake");
        FeatherOS::VFS::UnregisterVolumeIfUnmounted(&driver);
    }

    Recorded(const Recorded&) = delete;
    Recorded& operator=(const Recorded&) = delete;
};

uint64_t OpenWith(const char* path, uint64_t flags, const Files::Caller& who)
{
    Files::Table table{};
    const uint64_t descriptor = Files::Open(&table, path, flags, who);
    Files::CloseAll(&table);
    return User::IsSyscallError(descriptor) ? descriptor : 0;
}

uint64_t StatWith(const char* path, const Files::Caller& who)
{
    User::FileStatus status{};
    return Files::Stat(path, &status, who);
}

} // namespace

TEST_CASE("T4 11: a sticky directory lets only the entry's owner, its own or uid 0 remove", "[files][security]")
{
    const Fresh fresh;
    const People people;
    MakeFile("/tmp/mine", people.owner, 0666);

    SECTION("another user cannot remove or rename away")
    {
        REQUIRE(Files::Remove("/tmp/mine", people.other) == Sticky);
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/moved", people.other) == Sticky);
        REQUIRE(StatWith("/tmp/mine", Root()) == 0);
    }

    SECTION("another user cannot rename over it")
    {
        MakeFile("/tmp/theirs", people.other, 0666);
        REQUIRE(Files::Rename("/tmp/theirs", "/tmp/mine", people.other) == Sticky);
        REQUIRE(StatWith("/tmp/theirs", Root()) == 0);
    }

    SECTION("the owner removes and renames, and uid 0 too")
    {
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/moved", people.owner) == 0);
        REQUIRE(Files::Remove("/tmp/moved", people.owner) == 0);
        MakeFile("/tmp/again", people.owner, 0666);
        REQUIRE(Files::Remove("/tmp/again", people.super) == 0);
    }

    SECTION("the directory's owner removes what others made in it")
    {
        MakeDirectoryAs("/tmp/shared", people.owner, 01777);
        MakeFile("/tmp/shared/theirs", people.other, 0666);
        Person third(1002, 102);
        REQUIRE(Files::Remove("/tmp/shared/theirs", third) == Sticky);
        REQUIRE(Files::Rename("/tmp/shared/theirs", "/tmp/shared/moved", third) == Sticky);
        REQUIRE(Files::Rename("/tmp/shared/theirs", "/tmp/shared/moved", people.owner) == 0);
        REQUIRE(Files::Remove("/tmp/shared/moved", people.owner) == 0);
    }

    SECTION("a directory in it is removed by its owner only")
    {
        MakeDirectoryAs("/tmp/dir", people.owner, 0755);
        REQUIRE(Files::RemoveDirectory("/tmp/dir", people.other) == Sticky);
        REQUIRE(Files::RemoveDirectory("/tmp/dir", people.owner) == 0);
    }

    SECTION("a directory without the sticky bit has no such rule")
    {
        MakeDirectoryAs("/tmp/open", people.owner, 0777);
        MakeFile("/tmp/open/f", people.owner, 0666);
        REQUIRE(Files::Remove("/tmp/open/f", people.other) == 0);
    }
}

TEST_CASE("T3 rename-noreplace: the flag asks for the folders' rights, then reports a name that is there",
          "[files][security][rename-noreplace]")
{
    const Fresh fresh;
    const People people;
    constexpr uint64_t NoReplace = User::RenameNoReplace;
    MakeFile("/tmp/mine", people.owner, 0666);

    SECTION("another user's file in a sticky folder is EEXIST, where plain rename is refused")
    {
        MakeFile("/tmp/theirs", people.other, 0666);
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/theirs", people.owner) == Sticky);
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/theirs", people.owner, NoReplace) ==
                User::SyscallErrorExists);
        REQUIRE(StatWith("/tmp/mine", Root()) == 0);
        REQUIRE(StatWith("/tmp/theirs", Root()) == 0);
    }

    SECTION("a folder without write is EACCES, the name present or not")
    {
        MakeDirectoryAs("/tmp/shut", people.owner, 0777);
        MakeFile("/tmp/shut/there", people.owner, 0666);
        REQUIRE(Files::ChangeMode("/tmp/shut", 0555, 0, Root()) == 0);
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/shut/there", people.owner, NoReplace) == Denied);
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/shut/free", people.owner, NoReplace) == Denied);
        REQUIRE(StatWith("/tmp/mine", Root()) == 0);
    }

    SECTION("a folder without search is EACCES")
    {
        MakeDirectoryAs("/tmp/dark", people.owner, 0777);
        MakeFile("/tmp/dark/there", people.owner, 0666);
        REQUIRE(Files::ChangeMode("/tmp/dark", 0666, 0, Root()) == 0);
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/dark/there", people.owner, NoReplace) == Denied);
        REQUIRE(StatWith("/tmp/mine", Root()) == 0);
    }

    SECTION("a free name in a writable folder succeeds")
    {
        REQUIRE(Files::Rename("/tmp/mine", "/tmp/free", people.owner, NoReplace) == 0);
        REQUIRE(StatWith("/tmp/free", Root()) == 0);
        REQUIRE(StatWith("/tmp/mine", Root()) == User::SyscallErrorNotFound);
    }
}

TEST_CASE("T4 12: a link in a sticky directory of another owner is not followed, by uid 0 too",
          "[files][security]")
{
    const Fresh fresh;
    const People people;
    MakeFile("/tmp/plain", people.owner, 0666);
    REQUIRE(Files::SymbolicLink("/tmp/plain", "/tmp/link", people.owner) == 0);
    REQUIRE(Files::SymbolicLink("/tmp", "/tmp/dirlink", people.owner) == 0);

    SECTION("refused to everyone but the link's owner")
    {
        REQUIRE(StatWith("/tmp/link", people.other) == Denied);
        REQUIRE(StatWith("/tmp/link", people.super) == Denied);
        REQUIRE(OpenWith("/tmp/link", User::OpenRead, people.super) == Denied);
        REQUIRE(StatWith("/tmp/link", people.owner) == 0);
    }

    SECTION("a link in the middle of a path counts too")
    {
        REQUIRE(StatWith("/tmp/dirlink/plain", people.other) == Denied);
        REQUIRE(StatWith("/tmp/dirlink/plain", people.super) == Denied);
        REQUIRE(StatWith("/tmp/dirlink/plain", people.owner) == 0);
    }

    SECTION("a link is still seen, read and removed as itself")
    {
        User::FileStatus status{};
        REQUIRE(Files::LinkStat("/tmp/link", &status, people.other) == 0);
        char buffer[32];
        REQUIRE(Files::ReadLink("/tmp/link", buffer, sizeof(buffer), people.other) ==
                std::strlen("/tmp/plain"));
        REQUIRE(Files::Remove("/tmp/link", people.other) == Sticky);
    }

    SECTION("a link of the directory's owner is followed by anyone")
    {
        REQUIRE(Files::SymbolicLink("/tmp/plain", "/tmp/rootlink", people.super) == 0);
        REQUIRE(StatWith("/tmp/rootlink", people.other) == 0);
    }

    SECTION("a directory without the sticky bit is not special")
    {
        MakeDirectoryAs("/tmp/open", people.owner, 0777);
        REQUIRE(Files::SymbolicLink("/tmp/plain", "/tmp/open/link", people.owner) == 0);
        REQUIRE(StatWith("/tmp/open/link", people.other) == 0);
    }
}

TEST_CASE("T4 13: a creating open of another user's file in a sticky directory is refused",
          "[files][security]")
{
    const Fresh fresh;
    const People people;
    MakeFile("/tmp/file", people.owner, 0666);
    constexpr uint64_t Create = User::OpenWrite | User::OpenCreate;

    SECTION("by others and by uid 0, though the mode would allow it")
    {
        REQUIRE(OpenWith("/tmp/file", User::OpenWrite, people.other) == 0);
        REQUIRE(OpenWith("/tmp/file", Create, people.other) == Denied);
        REQUIRE(OpenWith("/tmp/file", Create | User::OpenTruncate, people.super) == Denied);
    }

    SECTION("by the owner")
    {
        REQUIRE(OpenWith("/tmp/file", Create, people.owner) == 0);
    }

    SECTION("a new name is created, and an exclusive open of an existing one is EEXIST")
    {
        REQUIRE(OpenWith("/tmp/new", Create, people.other) == 0);
        REQUIRE(OpenWith("/tmp/file", Create | User::OpenExclusive, people.other) ==
                User::SyscallErrorExists);
    }

    SECTION("a directory without the sticky bit has no such rule")
    {
        MakeDirectoryAs("/tmp/open", people.owner, 0777);
        MakeFile("/tmp/open/file", people.owner, 0666);
        REQUIRE(OpenWith("/tmp/open/file", Create, people.other) == 0);
    }
}

TEST_CASE("T4 15: OpenNoLinks fails a link anywhere in the path with ELOOP", "[files][security]")
{
    const Fresh fresh;
    const People people;
    MakeDirectoryAs("/tmp/real", people.super, 0755);
    MakeFile("/tmp/real/file", people.super, 0644);
    REQUIRE(Files::SymbolicLink("real/file", "/tmp/last", people.super) == 0);
    REQUIRE(Files::SymbolicLink("real", "/tmp/middle", people.super) == 0);

    REQUIRE(OpenWith("/tmp/real/file", User::OpenRead | User::OpenNoLinks, people.other) == 0);
    REQUIRE(OpenWith("/tmp/last", User::OpenRead, people.other) == 0);
    REQUIRE(OpenWith("/tmp/last", User::OpenRead | User::OpenNoLinks, people.other) ==
            User::SyscallErrorLoop);
    REQUIRE(OpenWith("/tmp/middle/file", User::OpenRead, people.other) == 0);
    REQUIRE(OpenWith("/tmp/middle/file", User::OpenRead | User::OpenNoLinks, people.other) ==
            User::SyscallErrorLoop);

    SECTION("a link the caller may not follow is EACCES, not ELOOP")
    {
        REQUIRE(Files::SymbolicLink("real/file", "/tmp/theirs", people.owner) == 0);
        REQUIRE(OpenWith("/tmp/theirs", User::OpenRead | User::OpenNoLinks, people.other) ==
                Denied);
    }

    SECTION("a link behind a directory the caller may not search is EACCES")
    {
        MakeDirectoryAs("/tmp/closed", people.super, 0700);
        REQUIRE(Files::SymbolicLink("../real/file", "/tmp/closed/link", people.super) == 0);
        REQUIRE(OpenWith("/tmp/closed/link", User::OpenRead | User::OpenNoLinks, people.other) ==
                Denied);
    }
}

TEST_CASE("T4 16: Link needs a file the caller owns or a regular one it may read and write, and "
          "write on the new name's directory",
          "[files][security]")
{
    const Fresh fresh;
    const People people;
    const Recorded rig;
    RecordingDriver& driver = rig.driver;
    MakeDirectoryAs("/etc/fake/d", Root(), 0777);
    MakeFile("/etc/fake/d/private", people.owner, 0600);
    MakeFile("/etc/fake/d/readonly", people.owner, 0644);
    MakeFile("/etc/fake/d/shared", people.owner, 0666);
    REQUIRE(Files::SymbolicLink("shared", "/etc/fake/d/symlink", people.owner) == 0);
    MakeDirectoryAs("/etc/fake/d/dir", people.owner, 0777);

    const auto reached = [&driver]()
    {
        for (const RecordedCall& call : driver.Calls())
        {
            if (call.call == "Link")
            {
                return true;
            }
        }
        return false;
    };
    // Whether the driver saw a Link, and what the call answered.
    const auto link = [&](const char* from, const char* to, const Files::Caller& who)
    {
        driver.Clear();
        return Files::Link(from, to, who);
    };

    SECTION("a file of another user")
    {
        REQUIRE(link("/etc/fake/d/private", "/etc/fake/d/h1", people.other) == Sticky);
        REQUIRE_FALSE(reached());
        REQUIRE(link("/etc/fake/d/readonly", "/etc/fake/d/h2", people.other) == Sticky);
        REQUIRE_FALSE(reached());
        REQUIRE(link("/etc/fake/d/shared", "/etc/fake/d/h3", people.other) == 0);
        REQUIRE(reached());
        REQUIRE(link("/etc/fake/d/private", "/etc/fake/d/h4", people.owner) == 0);
        REQUIRE(reached());
        REQUIRE(link("/etc/fake/d/private", "/etc/fake/d/h5", people.super) == 0);
        REQUIRE(reached());
    }

    SECTION("a symbolic link is linked by its owner and uid 0, not by another user")
    {
        REQUIRE(link("/etc/fake/d/symlink", "/etc/fake/d/s1", people.other) == Sticky);
        REQUIRE_FALSE(reached());
        REQUIRE(link("/etc/fake/d/symlink", "/etc/fake/d/s2", people.owner) == 0);
        REQUIRE(reached());
        REQUIRE(link("/etc/fake/d/symlink", "/etc/fake/d/s3", people.super) == 0);
        REQUIRE(reached());
    }

    SECTION("a directory is still not linkable")
    {
        REQUIRE(link("/etc/fake/d/dir", "/etc/fake/d/h", people.owner) ==
                User::SyscallErrorNotPermitted);
        REQUIRE_FALSE(reached());
    }

    SECTION("a new name in a directory without write")
    {
        MakeDirectoryAs("/etc/fake/d/ro", people.owner, 0555);
        REQUIRE(link("/etc/fake/d/private", "/etc/fake/d/ro/h", people.owner) == Denied);
        REQUIRE_FALSE(reached());
    }

}

TEST_CASE("T4 17: a directory moved to another parent needs write on itself", "[files][security]")
{
    const Fresh fresh;
    const People people;
    MakeDirectoryAs("/tmp/p1", people.owner, 0777);
    MakeDirectoryAs("/tmp/p2", people.owner, 0777);
    MakeDirectoryAs("/tmp/p1/d", people.owner, 0555);

    SECTION("without write")
    {
        REQUIRE(Files::Rename("/tmp/p1/d", "/tmp/p2/d", people.owner) == Denied);
        REQUIRE(StatWith("/tmp/p1/d", Root()) == 0);
    }

    SECTION("within one parent it is a plain rename")
    {
        REQUIRE(Files::Rename("/tmp/p1/d", "/tmp/p1/e", people.owner) == 0);
    }

    SECTION("with write")
    {
        REQUIRE(Files::ChangeMode("/tmp/p1/d", 0755, 0, people.owner) == 0);
        REQUIRE(Files::Rename("/tmp/p1/d", "/tmp/p2/d", people.owner) == 0);
    }

    SECTION("a file moves without write on itself")
    {
        MakeFile("/tmp/p1/f", people.owner, 0444);
        REQUIRE(Files::Rename("/tmp/p1/f", "/tmp/p2/f", people.owner) == 0);
    }
}
