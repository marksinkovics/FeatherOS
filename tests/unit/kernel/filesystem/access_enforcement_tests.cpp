#include <catch2/catch_test_macros.hpp>

#include "kernel/files_caller.h"
#include "recording_driver.h"

#include "kernel/files.h"
#include "kernel/filesystem/drivers.h"
#include "kernel/filesystem/tmpfs.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/security/credentials.h"
#include "kernel/security/view.h"
#include "support/scheduler_stubs.h"

#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <vector>

using FeatherOS::Testing::Root;

namespace
{

namespace Files = FeatherOS::Files;
namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;
using FeatherOS::Testing::RecordedCall;
using FeatherOS::Testing::RecordingDriver;

[[maybe_unused]] const bool built_in_mounted = FeatherOS::VFS::MountBuiltIn();

constexpr char Base[] = "/etc/fake";
constexpr char Deep[] = "/etc/fake/d1/d2";
constexpr char Target[] = "/etc/fake/d1/d2/f";

class Stranger
{
public:
    Stranger()
    {
        Security::Fields fields{};
        fields.user = fields.real_user = fields.saved_user = 1000;
        fields.group = fields.real_group = fields.saved_group = 100;
        fields.permitted = fields.base = User::RightsAll;
        snapshot = Security::Snapshot(Security::Create(fields));
        REQUIRE(snapshot);
    }

    Files::Caller Caller() const
    {
        return {snapshot.Get(), 0};
    }

private:
    Security::Snapshot snapshot;
};

uint32_t ModeOf(const char* path)
{
    User::FileStatus status{};
    REQUIRE(Files::Stat(path, &status, Root()) == 0);
    return status.mode & User::ModePermissionMask;
}

void Make(const char* path, uint32_t mode)
{
    REQUIRE(Files::MakeDirectory(path, Root(), User::ModeGiven | mode) == 0);
    REQUIRE(Files::ChangeMode(path, mode, 0, Root()) == 0);
}

void MakeFile(const char* path, uint32_t mode, const char* bytes = "data")
{
    Files::Table table{};
    const uint64_t descriptor = Files::Open(&table, path, User::OpenWrite | User::OpenCreate,
                                            Root(), {}, User::ModeGiven | mode);
    REQUIRE_FALSE(User::IsSyscallError(descriptor));
    REQUIRE(Files::Write(&table, descriptor, bytes, std::strlen(bytes)) == std::strlen(bytes));
    REQUIRE(Files::Close(&table, descriptor) == 0);
    REQUIRE(Files::ChangeMode(path, mode, 0, Root()) == 0);
}

// The fake forwards to the /tmp filesystem, so what is made under /tmp shows at its root; /etc is
// on another volume, so every path under Base crosses two.
struct Rig
{
    RecordingDriver driver{FeatherOS::Filesystem::Drivers::Tmp()};
    uint32_t etc_mode = 0;

    Rig()
    {
        TestScheduler::Reset();
        FeatherOS::Tmpfs::Reset();
        REQUIRE(Files::MakeDirectory(Base, Root()) == 0);
        REQUIRE(FeatherOS::VFS::RegisterVolume(driver, "recording", "recording0"));
        REQUIRE(Files::Mount("recording0", Base, "recording", Root()) == 0);
        etc_mode = ModeOf("/etc");
        REQUIRE(Files::ChangeMode(Base, 0755, 0, Root()) == 0);
        Make("/etc/fake/d1", 0777);
        Make(Deep, 0777);
        MakeFile(Target, 0666);
        Make("/etc/fake/d1/d2/sub", 0777);
        REQUIRE(Files::SymbolicLink("f", "/etc/fake/d1/d2/l", Root()) == 0);
    }

    ~Rig()
    {
        Files::Testing::SetPauseHook(nullptr);
        REQUIRE(Files::ChangeMode("/etc", etc_mode, 0, Root()) == 0);
        REQUIRE(FeatherOS::VFS::Unmount(Base) == FeatherOS::VFS::MountResult::Done);
        REQUIRE(FeatherOS::VFS::UnregisterVolumeIfUnmounted(&driver));
        FeatherOS::Tmpfs::Reset();
    }

    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;
};

bool IsRead(const RecordedCall& call)
{
    return call.call == "StatChain" || call.call == "FindLink" || call.call == "Stat";
}

struct Operation
{
    const char* name;
    std::function<uint64_t(const Files::Caller&)> run;
};

bool NoWorkingDirectory(const char*)
{
    return false;
}

std::vector<Operation> Operations()
{
    return {
        {"Open",
         [](const Files::Caller& who)
         {
             Files::Table table{};
             const uint64_t descriptor = Files::Open(&table, Target, User::OpenRead, who);
             Files::CloseAll(&table);
             return User::IsSyscallError(descriptor) ? descriptor : 0;
         }},
        {"Stat",
         [](const Files::Caller& who)
         {
             User::FileStatus status{};
             return Files::Stat(Target, &status, who);
         }},
        {"LinkStat",
         [](const Files::Caller& who)
         {
             User::FileStatus status{};
             return Files::LinkStat(Target, &status, who);
         }},
        {"ReadDirectory",
         [](const Files::Caller& who)
         {
             User::DirectoryEntry entry{};
             return Files::ReadDirectory(Deep, 0, &entry, who);
         }},
        {"Remove", [](const Files::Caller& who) { return Files::Remove(Target, who); }},
        {"MakeDirectory",
         [](const Files::Caller& who) { return Files::MakeDirectory("/etc/fake/d1/d2/new", who); }},
        {"RemoveDirectory",
         [](const Files::Caller& who) { return Files::RemoveDirectory("/etc/fake/d1/d2/sub", who); }},
        {"Rename",
         [](const Files::Caller& who) { return Files::Rename(Target, "/etc/fake/d1/d2/g", who); }},
        {"ReadLink",
         [](const Files::Caller& who)
         {
             char buffer[16];
             return Files::ReadLink("/etc/fake/d1/d2/l", buffer, sizeof(buffer), who);
         }},
        {"SymbolicLink",
         [](const Files::Caller& who) { return Files::SymbolicLink("f", "/etc/fake/d1/d2/l2", who); }},
        {"Link",
         [](const Files::Caller& who) { return Files::Link(Target, "/etc/fake/d1/d2/h", who); }},
        {"ChangeMode",
         [](const Files::Caller& who) { return Files::ChangeMode(Target, 0600, 0, who); }},
        {"ChangeOwner",
         [](const Files::Caller& who) { return Files::ChangeOwner(Target, 1000 | (uint64_t{100} << 32), 0, who); }},
        {"ResolvePath",
         [](const Files::Caller& who)
         {
             char buffer[User::MaximumPathLength];
             return Files::ResolvePath(Target, buffer, sizeof(buffer), who);
         }},
        {"CheckDirectory", [](const Files::Caller& who) { return Files::CheckDirectory(Deep, who); }},
        {"ChangeDirectory",
         [](const Files::Caller& who)
         {
             char directory[User::MaximumPathLength] = {};
             return Files::ChangeDirectory(Deep, directory, who);
         }},
        {"ProgramFile::Open",
         [](const Files::Caller& who)
         {
             Files::ProgramFile program;
             return program.Open(Target, who);
         }},
        {"Mount",
         [](const Files::Caller& who) { return Files::Mount("recording0", Deep, "recording", who); }},
        {"Unmount",
         [](const Files::Caller& who) { return Files::Unmount(Deep, NoWorkingDirectory, who); }},
        {"Remount",
         [](const Files::Caller& who)
         { return Files::Remount(Deep, FeatherOS::Filesystem::MountMode::ReadOnly, who); }},
    };
}

constexpr uint64_t Refused = User::SyscallErrorAccessDenied;

// The directories every path in the rig has above its last component, outermost first.
// The root's own mode cannot be changed, so "/" is not in the list.
const char* const Chain[] = {"/etc", Base, "/etc/fake/d1", Deep};

} // namespace

TEST_CASE("T5 5: every call refuses at each directory of its path, across two mounts",
          "[files][security][statchain]")
{
    Rig rig;
    const Stranger stranger;
    const std::vector<Operation> operations = Operations();
    REQUIRE(operations.size() == 20);

    for (const Operation& operation : operations)
    {
        INFO(operation.name);
        for (const char* directory : Chain)
        {
            INFO(directory);
            const uint32_t mode = ModeOf(directory);
            REQUIRE(Files::ChangeMode(directory, mode & ~0111U, 0, Root()) == 0);
            rig.driver.Clear();
            const uint64_t result = operation.run(stranger.Caller());
            const std::vector<RecordedCall> calls = rig.driver.Calls();
            REQUIRE(Files::ChangeMode(directory, mode, 0, Root()) == 0);
            REQUIRE(result == Refused);
            // Test 7: until a refusal, only the reads the check itself makes.
            for (const RecordedCall& call : calls)
            {
                INFO(call.call << " " << call.path);
                REQUIRE(IsRead(call));
            }
        }
        // With every directory open the call gets past the walk and the chain; a program also
        // needs its execute bit.
        REQUIRE(Files::ChangeMode(Target, 0777, 0, Root()) == 0);
        if (std::strcmp(operation.name, "Remove") != 0 && std::strcmp(operation.name, "Rename") != 0)
        {
            REQUIRE(operation.run(stranger.Caller()) != Refused);
        }
    }
    // Test 10: one volume lock at a time, through all of it.
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("T5 5: the wants of each call are asked of the last node", "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();

    SECTION("a file is read, written, or neither")
    {
        Files::Table table{};
        REQUIRE(Files::ChangeMode(Target, 0200, 0, Root()) == 0);
        REQUIRE(Files::Open(&table, Target, User::OpenRead, who) == Refused);
        REQUIRE(Files::ChangeMode(Target, 0444, 0, Root()) == 0);
        REQUIRE(Files::Open(&table, Target, User::OpenWrite, who) == Refused);
        REQUIRE(Files::Open(&table, Target, User::OpenRead | User::OpenWrite, who) == Refused);
        REQUIRE(Files::ChangeMode(Target, 0000, 0, Root()) == 0);
        User::FileStatus status{};
        REQUIRE(Files::Stat(Target, &status, who) == 0);
        const uint64_t opened = Files::Open(&table, Target, User::OpenRead, who);
        REQUIRE(opened == Refused);
        Files::CloseAll(&table);
    }
    SECTION("a directory is listed with read, and changed with write")
    {
        User::DirectoryEntry entry{};
        REQUIRE(Files::ChangeMode(Deep, 0733, 0, Root()) == 0);
        REQUIRE(Files::ReadDirectory(Deep, 0, &entry, who) == Refused);
        User::DirectoryEntry batch[4]{};
        uint64_t cursor = 0;
        REQUIRE(Files::ReadDirectoryEntries(Deep, &cursor, batch, 4, who) == Refused);
        REQUIRE(cursor == 0);
        REQUIRE(Files::MakeDirectory("/etc/fake/d1/d2/n", who) == 0);
        REQUIRE(Files::ChangeMode(Deep, 0555, 0, Root()) == 0);
        REQUIRE(Files::MakeDirectory("/etc/fake/d1/d2/m", who) == Refused);
        REQUIRE(Files::Remove(Target, who) == Refused);
        REQUIRE(Files::Rename(Target, "/etc/fake/d1/d2/g", who) == Refused);
        REQUIRE(Files::SymbolicLink("f", "/etc/fake/d1/d2/l3", who) == Refused);
        REQUIRE(Files::Link(Target, "/etc/fake/d1/d2/h", who) == Refused);
        REQUIRE(Files::RemoveDirectory("/etc/fake/d1/d2/sub", who) == Refused);
        REQUIRE(ModeOf(Deep) == 0555);
        REQUIRE(Files::ReadDirectory(Deep, 0, &entry, who) == 0);
        REQUIRE_FALSE(User::IsSyscallError(Files::ReadDirectoryEntries(Deep, &cursor, batch, 4, who)));
        // Nothing there to remove: ENOENT comes before the refusal of the directory's write.
        REQUIRE(Files::Remove("/etc/fake/d1/d2/absent", who) == User::SyscallErrorNotFound);
        REQUIRE(Files::RemoveDirectory("/etc/fake/d1/d2/absent", who) == User::SyscallErrorNotFound);
        REQUIRE(Files::Rename("/etc/fake/d1/d2/absent", "/etc/fake/d1/d2/g", who) ==
                User::SyscallErrorNotFound);
    }
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("T5 6: a link or a .. behind a refused directory shows nothing of itself",
          "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    Make("/etc/fake/priv", 0700);
    Make("/etc/fake/priv/sub", 0755);
    Make("/etc/fake/priv/plain", 0755);
    REQUIRE(Files::SymbolicLink("sub", "/etc/fake/priv/lnk", Root()) == 0);
    REQUIRE(Files::SymbolicLink("loop", "/etc/fake/priv/loop", Root()) == 0);
    const std::string too_long(User::MaximumPathLength - 4, 'x');
    REQUIRE(Files::SymbolicLink(too_long.c_str(), "/etc/fake/priv/long", Root()) == 0);

    const auto open = [&](const char* path)
    {
        Files::Table table{};
        const uint64_t descriptor = Files::Open(&table, path, User::OpenRead, who);
        Files::CloseAll(&table);
        return User::IsSyscallError(descriptor) ? descriptor : 0;
    };
    const uint64_t plain = open("/etc/fake/priv/plain/f");
    REQUIRE(plain == Refused);
    for (const char* path : {"/etc/fake/priv/lnk/f", "/etc/fake/priv/loop/f",
                             "/etc/fake/priv/long/f", "/etc/fake/priv/sub/../plain/f",
                             "/etc/fake/priv/lnk/../plain/f", "/etc/fake/priv/loop"})
    {
        INFO(path);
        REQUIRE(open(path) == plain);
    }
    // The expansion would overflow the path, but the link is behind a refused directory.
    const std::string wide(500, 'w');
    REQUIRE(Files::SymbolicLink(wide.c_str(), "/etc/fake/priv/wide", Root()) == 0);
    std::string remainder = "/etc/fake/priv/wide";
    for (int part = 0; part < 6; ++part)
    {
        remainder += "/" + std::string(100, 'r');
    }
    REQUIRE(open(remainder.c_str()) == plain);
    // A link in a directory the caller can search is followed, and its own errors show.
    REQUIRE(Files::SymbolicLink("loop", "/etc/fake/d1/loop", Root()) == 0);
    REQUIRE(open("/etc/fake/d1/loop/f") == User::SyscallErrorLoop);
    REQUIRE(TestScheduler::volume_violations == 0);
}

namespace
{

std::function<void(const char*)>& Hook()
{
    static std::function<void(const char*)> hook;
    return hook;
}

void Dispatch(const char* point)
{
    if (Hook())
    {
        Hook()(point);
    }
}

// Runs action once, at the first pause named point.
void Once(const char* point, std::function<void()> action)
{
    static bool fired;
    fired = false;
    Hook() = [point, action = std::move(action)](const char* name)
    {
        if (!fired && std::strcmp(name, point) == 0)
        {
            fired = true;
            action();
        }
    };
    Files::Testing::SetPauseHook(Dispatch);
}

void Unhook()
{
    Files::Testing::SetPauseHook(nullptr);
    Hook() = nullptr;
}

} // namespace

TEST_CASE("T5 8: a directory renamed over the one that was checked is checked as it is",
          "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    Make("/etc/fake/pub", 0755);
    MakeFile("/etc/fake/pub/old.txt", 0644);
    Make("/etc/fake/priv", 0700);
    MakeFile("/etc/fake/priv/secret.txt", 0644);

    Once("enter.walked",
         []
         {
             REQUIRE(Files::Rename("/etc/fake/pub", "/etc/fake/pub.gone", Root()) == 0);
             REQUIRE(Files::Rename("/etc/fake/priv", "/etc/fake/pub", Root()) == 0);
         });
    User::DirectoryEntry entry{};
    const uint64_t result = Files::ReadDirectory("/etc/fake/pub", 0, &entry, stranger.Caller());
    Unhook();
    REQUIRE(((result == Refused) || std::string(entry.name) == "old.txt"));
    REQUIRE(std::string(entry.name) != "secret.txt");
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("T5 9: a node swapped after the walk is acted on as it is checked, or not at all",
          "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    Make("/etc/fake/priv", 0700);
    MakeFile("/etc/fake/priv/f", 0644, "secret");
    Make("/etc/fake/d", 0755);
    MakeFile("/etc/fake/d/f", 0644, "plain");
    const auto open = [&](const char* path)
    {
        Files::Table table{};
        const uint64_t descriptor = Files::Open(&table, path, User::OpenRead, stranger.Caller());
        char buffer[8] = {};
        uint64_t read = 0;
        if (!User::IsSyscallError(descriptor))
        {
            read = Files::Read(&table, descriptor, buffer, sizeof(buffer));
        }
        Files::CloseAll(&table);
        return std::pair<uint64_t, std::string>{descriptor, std::string(buffer, read)};
    };

    SECTION("a directory swapped for a link out of it")
    {
        Once("enter.walked",
             []
             {
                 REQUIRE(Files::Rename("/etc/fake/d", "/etc/fake/d.old", Root()) == 0);
                 REQUIRE(Files::SymbolicLink("priv", "/etc/fake/d", Root()) == 0);
             });
        const auto [descriptor, text] = open("/etc/fake/d/f");
        Unhook();
        REQUIRE(User::IsSyscallError(descriptor));
        REQUIRE(text.empty());
    }
    SECTION("a directory renamed away")
    {
        Once("enter.walked",
             [] { REQUIRE(Files::Rename("/etc/fake/d", "/etc/fake/d.old", Root()) == 0); });
        const auto [descriptor, text] = open("/etc/fake/d/f");
        Unhook();
        REQUIRE(User::IsSyscallError(descriptor));
    }
    SECTION("a file replaced by one the caller may not open")
    {
        Once("enter.walked",
             []
             {
                 REQUIRE(Files::Remove("/etc/fake/d/f", Root()) == 0);
                 MakeFile("/etc/fake/d/f", 0600, "secret");
             });
        const auto [descriptor, text] = open("/etc/fake/d/f");
        Unhook();
        REQUIRE(descriptor == Refused);
        REQUIRE(text.empty());
    }
    SECTION("a link replaced by one into a refused directory")
    {
        REQUIRE(Files::SymbolicLink("d", "/etc/fake/l", Root()) == 0);
        Once("walk.link",
             []
             {
                 REQUIRE(Files::Remove("/etc/fake/l", Root()) == 0);
                 REQUIRE(Files::SymbolicLink("priv", "/etc/fake/l", Root()) == 0);
             });
        const auto [descriptor, text] = open("/etc/fake/l/f");
        Unhook();
        REQUIRE(descriptor == Refused);
        REQUIRE(text.empty());
    }
    SECTION("a link replaced by a directory")
    {
        REQUIRE(Files::SymbolicLink("d", "/etc/fake/l", Root()) == 0);
        Once("walk.link",
             []
             {
                 REQUIRE(Files::Remove("/etc/fake/l", Root()) == 0);
                 Make("/etc/fake/l", 0755);
             });
        const auto [descriptor, text] = open("/etc/fake/l/f");
        Unhook();
        REQUIRE(User::IsSyscallError(descriptor));
        REQUIRE(text.empty());
    }
    REQUIRE(TestScheduler::volume_violations == 0);
}

// A swap cannot be made inside a hold (the swap takes the same lock), so these points show that the
// lock is held there: a task that holds one volume's lock and touches another is a violation.
TEST_CASE("T5 8: the volume is held where the call reads what it checked", "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    Make("/etc/fake/pub", 0755);
    MakeFile("/etc/fake/pub/old.txt", 0644);
    REQUIRE(Files::SymbolicLink("pub", "/etc/fake/l", Root()) == 0);

    const auto held_at = [&](const char* point, const std::function<void()>& call)
    {
        bool probed = false;
        int seen = 0;
        Once(point,
             [&]
             {
                 probed = true;
                 const int before = TestScheduler::volume_violations;
                 User::FileStatus status{};
                 REQUIRE(Files::Stat("/proc", &status, Root()) == 0);
                 seen = TestScheduler::volume_violations - before;
             });
        call();
        Unhook();
        TestScheduler::volume_violations = 0;
        REQUIRE(probed);
        return seen;
    };

    SECTION("after the check of a path")
    {
        REQUIRE(held_at("enter.held",
                        []
                        {
                            Files::Table table{};
                            const uint64_t opened =
                                Files::Open(&table, "/etc/fake/pub/old.txt", User::OpenRead, Root());
                            Files::CloseAll(&table);
                            REQUIRE_FALSE(User::IsSyscallError(opened));
                        }) == 1);
    }
    SECTION("before the names of a directory are read")
    {
        REQUIRE(held_at("list.held",
                        [&]
                        {
                            User::DirectoryEntry entry{};
                            REQUIRE(Files::ReadDirectory("/etc/fake/pub", 0, &entry, stranger.Caller()) == 0);
                        }) == 1);
    }
    SECTION("before the target of a link is read")
    {
        REQUIRE(held_at("link.held",
                        [&]
                        {
                            User::FileStatus status{};
                            REQUIRE(Files::Stat("/etc/fake/l/old.txt", &status, stranger.Caller()) == 0);
                        }) == 1);
    }
}

TEST_CASE("T5 10: a path through two mounts takes one volume lock at a time",
          "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    Files::Table table{};
    const uint64_t descriptor = Files::Open(&table, Target, User::OpenRead, stranger.Caller());
    REQUIRE_FALSE(User::IsSyscallError(descriptor));
    Files::CloseAll(&table);
    User::FileStatus status{};
    REQUIRE(Files::Stat(Target, &status, stranger.Caller()) == 0);
    REQUIRE(Files::Mount("recording0", Deep, "recording", stranger.Caller()) ==
            User::SyscallErrorBusy);
    REQUIRE(Files::Rename(Target, "/etc/fake/d1/d2/g", stranger.Caller()) == 0);
    // The fake's root is /tmp's: the caller may write there once it is opened up.
    REQUIRE(Files::ChangeMode(Base, 0777, 0, Root()) == 0);
    REQUIRE(Files::Rename("/etc/fake/d1/d2/g", "/tmp/moved", stranger.Caller()) ==
            User::SyscallErrorCrossDevice);
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("T5 5: a symbolic link asks the place, then the directory's write, then the volume",
          "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    constexpr char Name[] = "/etc/fake/d1/d2/new";
    REQUIRE(Files::ChangeMode(Deep, 0555, 0, Root()) == 0);

    SECTION("a read-only volume")
    {
        rig.driver.SetReadOnly(true);
        REQUIRE(Files::SymbolicLink("f", Name, who) == Refused);
        REQUIRE(Files::SymbolicLink("f", Name, Root()) == User::SyscallErrorReadOnly);
        REQUIRE(Files::SymbolicLink("f", "/etc/fake/d1/d2/l", who) == User::SyscallErrorExists);
        REQUIRE(Files::SymbolicLink("f", "/etc/fake/d1/d2/none/x", who) == User::SyscallErrorNotFound);
    }
    SECTION("a volume without links")
    {
        rig.driver.SetLinksSupported(false);
        REQUIRE(Files::SymbolicLink("f", Name, who) == Refused);
        REQUIRE(Files::SymbolicLink("f", Name, Root()) == User::SyscallErrorNotPermitted);
        REQUIRE(Files::SymbolicLink("f", "/etc/fake/d1/d2/l", who) == User::SyscallErrorExists);
    }
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("T5 5: two volumes: a refused chain on either side is EACCES before EXDEV",
          "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    MakeFile("/tmp/srcf", 0666);
    REQUIRE(Files::ChangeMode("/etc/fake/d1", 0700, 0, Root()) == 0);

    SECTION("the source's chain")
    {
        REQUIRE(Files::Rename(Target, "/tmp/moved", who) == Refused);
        REQUIRE(Files::Link(Target, "/tmp/linked", who) == Refused);
    }
    SECTION("the destination's chain")
    {
        REQUIRE(Files::Rename("/tmp/srcf", "/etc/fake/d1/moved", who) == Refused);
        REQUIRE(Files::Link("/tmp/srcf", "/etc/fake/d1/linked", who) == Refused);
    }
    SECTION("neither refused is EXDEV")
    {
        REQUIRE(Files::ChangeMode("/etc/fake/d1", 0777, 0, Root()) == 0);
        REQUIRE(Files::Rename("/tmp/srcf", "/etc/fake/d1/moved", Root()) ==
                User::SyscallErrorCrossDevice);
        REQUIRE(Files::Link("/tmp/srcf", "/etc/fake/d1/linked", Root()) ==
                User::SyscallErrorCrossDevice);
    }
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("T5 12: a dead volume can be unmounted and remounted by a restricted identity",
          "[files][security]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    rig.driver.SetChainFails(true);

    User::FileStatus status{};
    REQUIRE(Files::Stat(Target, &status, who) == User::SyscallErrorInputOutput);
    REQUIRE(Files::Stat(Base, &status, who) == User::SyscallErrorInputOutput);

    REQUIRE(Files::Remount(Base, FeatherOS::Filesystem::MountMode::ReadOnly, who) !=
            User::SyscallErrorInputOutput);
    REQUIRE(Files::Unmount(Base, NoWorkingDirectory, who) == 0);

    rig.driver.SetChainFails(false);
    REQUIRE(Files::Mount("recording0", Base, "recording", Root()) == 0);
    REQUIRE(TestScheduler::volume_violations == 0);
}

namespace
{

Security::Snapshot Identity(uint32_t user, uint32_t group, uint32_t real_user, uint32_t real_group)
{
    Security::Fields fields{};
    fields.user = fields.saved_user = user;
    fields.group = fields.saved_group = group;
    fields.real_user = real_user;
    fields.real_group = real_group;
    fields.permitted = fields.base = User::RightsAll;
    Security::Snapshot snapshot(Security::Create(fields));
    REQUIRE(snapshot);
    return snapshot;
}

uint64_t Open(const char* path, const Files::Caller& who)
{
    Files::ProgramFile program;
    return program.Open(path, who);
}

} // namespace

TEST_CASE("S3b-5 18: a program needs the execute bit of its class, uid 0 needs none",
          "[files][security][execute]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();

    SECTION("a user")
    {
        // Owner 0, group 0: the user is in the others' class.
        REQUIRE(Files::ChangeMode(Target, 0766, 0, Root()) == 0);
        REQUIRE(Open(Target, who) == Refused);
        REQUIRE(Files::ChangeMode(Target, 0661, 0, Root()) == 0);
        REQUIRE(Open(Target, who) == 0);
        REQUIRE(Files::ChangeMode(Target, 0770, 0, Root()) == 0);
        REQUIRE(Open(Target, who) == Refused);
        REQUIRE(Open("/etc/fake/d1/d2/absent", who) == User::SyscallErrorNotFound);
    }
    SECTION("the owner's class decides for the owner, not the others'")
    {
        REQUIRE(Files::ChangeOwner(Target, 1000 | (uint64_t{100} << 32), 0, Root()) == 0);
        REQUIRE(Files::ChangeMode(Target, 0077, 0, Root()) == 0);
        REQUIRE(Open(Target, who) == Refused);
        REQUIRE(Files::ChangeMode(Target, 0177, 0, Root()) == 0);
        REQUIRE(Open(Target, who) == 0);
    }
    SECTION("uid 0 tries a file with no bit at all")
    {
        REQUIRE(Files::ChangeMode(Target, 0000, 0, Root()) == 0);
        REQUIRE(Open(Target, Root()) == 0);
        REQUIRE(Open(Target, who) == Refused);
    }
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("S3b-5 18: a noexec mount refuses every caller, after the mode", "[files][security][execute]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    REQUIRE(Files::ChangeMode(Target, 0755, 0, Root()) == 0);
    REQUIRE(FeatherOS::VFS::SetNoExecute(Base, true));

    REQUIRE(Open(Target, who) == Refused);
    REQUIRE(Open(Target, Root()) == Refused);
    // The mount's flag is no reason to tell a missing file from another.
    REQUIRE(Open("/etc/fake/d1/d2/absent", Root()) == User::SyscallErrorNotFound);
    // Another mount runs programs.
    MakeFile("/tmp/prog", 0755);
    REQUIRE(Open("/tmp/prog", who) == 0);

    REQUIRE(FeatherOS::VFS::SetNoExecute(Base, false));
    REQUIRE(Open(Target, who) == 0);
    REQUIRE(Open(Target, Root()) == 0);
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("S3b-5 18: on a squashed volume the mount decides, not a bit", "[files][security][execute]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    constexpr uint64_t X = User::AccessExecute;
    REQUIRE(Files::ChangeMode(Target, 0600, 0, Root()) == 0);
    REQUIRE(Open(Target, who) == Refused);
    REQUIRE(Files::Access(Target, X, who) == Refused);

    rig.driver.SetSquashed(true);
    REQUIRE(Open(Target, who) == 0);
    REQUIRE(Open(Target, Root()) == 0);
    REQUIRE(Files::Access(Target, X, who) == 0);
    REQUIRE(Open("/etc/fake/d1/d2/absent", who) == User::SyscallErrorNotFound);
    // A directory keeps its search right, squashed or not.
    REQUIRE(Files::ChangeMode("/etc/fake/d1/d2/sub", 0700, 0, Root()) == 0);
    REQUIRE(Files::Access("/etc/fake/d1/d2/sub", X, who) == Refused);

    REQUIRE(FeatherOS::VFS::SetNoExecute(Base, true));
    REQUIRE(Open(Target, who) == Refused);
    REQUIRE(Open(Target, Root()) == Refused);
    REQUIRE(Files::Access(Target, X, who) == Refused);
    REQUIRE(FeatherOS::VFS::SetNoExecute(Base, false));

    rig.driver.SetSquashed(false);
    REQUIRE(Open(Target, who) == Refused);
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("S3b-5 18: noexec stops files, not directories", "[files][security][execute]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    constexpr char Directory[] = "/etc/fake/d1/d2/sub";
    constexpr uint64_t X = User::AccessExecute;
    REQUIRE(FeatherOS::VFS::SetNoExecute(Base, true));

    REQUIRE(Files::Access(Directory, X, who) == 0);
    REQUIRE(Files::Access(Directory, X, Root()) == 0);
    REQUIRE(Open(Directory, who) == User::SyscallErrorIsDirectory);
    REQUIRE(Open(Directory, Root()) == User::SyscallErrorIsDirectory);

    // The mode still comes first.
    REQUIRE(Files::ChangeMode(Directory, 0700, 0, Root()) == 0);
    REQUIRE(Files::Access(Directory, X, who) == Refused);
    REQUIRE(Open(Directory, who) == Refused);
    REQUIRE(FeatherOS::VFS::SetNoExecute(Base, false));
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("S3b-5 19: a SpawnWith directory is searched as the child, not the parent",
          "[files][security][execute]")
{
    Rig rig;
    const Stranger stranger;
    REQUIRE(Files::ChangeMode("/etc/fake/d1/d2/sub", 0700, 0, Root()) == 0);
    // Process::Spawn asks this of the credentials Derive gave the child, before any record exists.
    REQUIRE(Files::CheckDirectory("/etc/fake/d1/d2/sub", Root()) == 0);
    REQUIRE(Files::CheckDirectory("/etc/fake/d1/d2/sub", stranger.Caller()) == Refused);
    REQUIRE(Files::CheckDirectory("/etc/fake/d1/d2", stranger.Caller()) == 0);
    REQUIRE(TestScheduler::volume_violations == 0);
}

TEST_CASE("S3b-5 20: Access judges by the real ids and by the same rules as the calls",
          "[files][security][execute]")
{
    Rig rig;
    const Stranger stranger;
    const Files::Caller who = stranger.Caller();
    constexpr uint64_t R = User::AccessRead;
    constexpr uint64_t W = User::AccessWrite;
    constexpr uint64_t X = User::AccessExecute;

    REQUIRE(Files::ChangeMode(Target, 0645, 0, Root()) == 0);
    REQUIRE(Files::Access(Target, 0, who) == 0);
    REQUIRE(Files::Access(Target, R, who) == 0);
    REQUIRE(Files::Access(Target, R | X, who) == 0);
    REQUIRE(Files::Access(Target, W, who) == Refused);
    REQUIRE(Files::Access(Target, R | W, who) == Refused);
    REQUIRE(Files::Access(Target, R | W | X, Root()) == 0);
    REQUIRE(Files::Access(Target, 8, who) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Access("/etc/fake/d1/d2/absent", R, who) == User::SyscallErrorNotFound);
    REQUIRE(Files::Access("/etc/fake/d1/d2/absent", 0, who) == User::SyscallErrorNotFound);
    User::FileStatus status{};
    REQUIRE(Files::Access("/etc/fake/d1/d2/f/x", 0, who) ==
            Files::Stat("/etc/fake/d1/d2/f/x", &status, who));

    SECTION("a directory without search on the way")
    {
        REQUIRE(Files::ChangeMode("/etc/fake/d1", 0600, 0, Root()) == 0);
        REQUIRE(Files::Access(Target, 0, who) == Refused);
    }
    SECTION("the user's real ids, not a setuid program's effective ones")
    {
        REQUIRE(Files::ChangeMode(Target, 0600, 0, Root()) == 0);
        const Security::Snapshot elevated = Identity(0, 0, 1000, 100);
        const Files::Caller setuid = {elevated.Get(), 0};
        // The call itself sees uid 0; the question of access asks as the real user.
        Files::Table table{};
        const uint64_t opened = Files::Open(&table, Target, User::OpenRead, setuid);
        REQUIRE_FALSE(User::IsSyscallError(opened));
        Files::CloseAll(&table);
        REQUIRE(Files::Access(Target, R, setuid) == Refused);
        REQUIRE(Files::Access(Target, 0, setuid) == 0);
        const Security::Snapshot dropped = Identity(1000, 100, 0, 0);
        REQUIRE(Files::Access(Target, R, {dropped.Get(), 0}) == 0);
    }
    SECTION("a read-only mount and a noexec one")
    {
        REQUIRE(Files::ChangeMode(Target, 0777, 0, Root()) == 0);
        rig.driver.SetReadOnly(true);
        REQUIRE(Files::Access(Target, R | X, who) == 0);
        REQUIRE(Files::Access(Target, W, who) == User::SyscallErrorReadOnly);
        REQUIRE(Files::Access(Target, W, Root()) == User::SyscallErrorReadOnly);
        rig.driver.SetReadOnly(false);
        REQUIRE(FeatherOS::VFS::SetNoExecute(Base, true));
        REQUIRE(Files::Access(Target, R | W, who) == 0);
        REQUIRE(Files::Access(Target, X, who) == Refused);
        REQUIRE(Files::Access(Target, X, Root()) == Refused);
        REQUIRE(FeatherOS::VFS::SetNoExecute(Base, false));
    }
    REQUIRE(TestScheduler::volume_violations == 0);
}

namespace
{

constexpr uint32_t VR = User::ViewRead;
constexpr uint32_t VW = User::ViewWrite;
constexpr uint32_t VX = User::ViewExecute;
constexpr uint32_t VAll = VR | VW | VX;

struct ViewEntry
{
    std::string path;
    uint32_t access;
};

class ConfinedStranger
{
public:
    explicit ConfinedStranger(const std::vector<ViewEntry>& entries)
    {
        std::vector<Security::ViewPath> paths;
        for (const ViewEntry& entry : entries)
        {
            paths.push_back({entry.path.c_str(), static_cast<uint32_t>(entry.path.size()),
                             entry.access});
        }
        const Security::View* view =
            Security::MakeView(paths.data(), static_cast<uint32_t>(paths.size()));
        REQUIRE(view != nullptr);
        Security::Fields fields{};
        fields.user = fields.real_user = fields.saved_user = 1000;
        fields.group = fields.real_group = fields.saved_group = 100;
        fields.permitted = fields.base = User::RightsAll;
        fields.view = view;
        snapshot = Security::Snapshot(Security::Create(fields));
        Security::Release(view);
        REQUIRE(snapshot);
    }

    Files::Caller Caller() const
    {
        return {snapshot.Get(), 0};
    }

private:
    Security::Snapshot snapshot;
};

void MakeOwned(const std::string& path, const char* bytes)
{
    MakeFile(path.c_str(), 0777, bytes);
    REQUIRE(Files::ChangeOwner(path.c_str(), 1000 | (uint64_t{100} << 32), 0, Root()) == 0);
}

// Everything under base the view tests act on, owned by the stranger with open modes, so only the
// view can refuse.
void Lay(const std::string& base)
{
    Make(base.c_str(), 0777);
    MakeOwned(base + "/f", "data");
    Make((base + "/sub").c_str(), 0777);
    MakeFile((base + "/sub/x").c_str(), 0666);
    Make((base + "/emp").c_str(), 0777);
    Make((base + "/src").c_str(), 0777);
    Make((base + "/dst").c_str(), 0777);
    MakeOwned(base + "/src/f", "data");
    REQUIRE(Files::SymbolicLink("f", (base + "/l").c_str(), Root()) == 0);
}

uint64_t Opened(const std::string& path, uint64_t flags, const Files::Caller& who)
{
    Files::Table table{};
    const uint64_t descriptor = Files::Open(&table, path.c_str(), flags, who, {}, User::ModeGiven | 0666);
    Files::CloseAll(&table);
    return User::IsSyscallError(descriptor) ? descriptor : 0;
}

struct ViewOperation
{
    const char* name;
    uint32_t bits;
    std::function<uint64_t(const std::string&, const Files::Caller&)> run;
};

std::vector<ViewOperation> ViewOperations()
{
    return {
        {"open read", VR,
         [](const std::string& b, const Files::Caller& who)
         { return Opened(b + "/f", User::OpenRead, who); }},
        {"open write", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Opened(b + "/f", User::OpenWrite, who); }},
        {"open create", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Opened(b + "/new", User::OpenWrite | User::OpenCreate, who); }},
        {"mkdir", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::MakeDirectory((b + "/nd").c_str(), who); }},
        {"symlink", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::SymbolicLink("f", (b + "/l2").c_str(), who); }},
        {"link", VR | VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::Link((b + "/f").c_str(), (b + "/h").c_str(), who); }},
        {"rename", VR | VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::Rename((b + "/f").c_str(), (b + "/g").c_str(), who); }},
        {"unlink", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::Remove((b + "/f").c_str(), who); }},
        {"rmdir", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::RemoveDirectory((b + "/emp").c_str(), who); }},
        {"chmod", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::ChangeMode((b + "/f").c_str(), 0600, 0, who); }},
        {"chown", VW,
         [](const std::string& b, const Files::Caller& who)
         { return Files::ChangeOwner((b + "/f").c_str(), 1000 | (uint64_t{100} << 32), 0, who); }},
        {"stat", 0,
         [](const std::string& b, const Files::Caller& who)
         {
             User::FileStatus status{};
             return Files::Stat((b + "/f").c_str(), &status, who);
         }},
        {"access", VR,
         [](const std::string& b, const Files::Caller& who)
         { return Files::Access((b + "/f").c_str(), User::AccessRead, who); }},
        {"readlink", 0,
         [](const std::string& b, const Files::Caller& who)
         {
             char buffer[16];
             const uint64_t length = Files::ReadLink((b + "/l").c_str(), buffer, sizeof(buffer), who);
             return User::IsSyscallError(length) ? length : 0;
         }},
        {"opendir", VR,
         [](const std::string& b, const Files::Caller& who)
         {
             User::DirectoryEntry entry{};
             return Files::ReadDirectory(b.c_str(), 0, &entry, who);
         }},
        {"chdir", 0,
         [](const std::string& b, const Files::Caller& who)
         {
             char directory[User::MaximumPathLength] = {};
             return Files::ChangeDirectory((b + "/sub").c_str(), directory, who);
         }},
        {"spawn program", VX,
         [](const std::string& b, const Files::Caller& who)
         {
             Files::ProgramFile program;
             return program.Open((b + "/f").c_str(), who);
         }},
    };
}

struct Ground
{
    std::optional<Rig> rig;
    std::string base;

    explicit Ground(bool recording)
    {
        if (recording)
        {
            rig.emplace();
            base = std::string(Deep) + "/v";
        }
        else
        {
            TestScheduler::Reset();
            FeatherOS::Tmpfs::Reset();
            base = "/tmp/v";
        }
        Lay(base);
    }

    ~Ground()
    {
        if (!rig)
        {
            FeatherOS::Tmpfs::Reset();
        }
    }

    Ground(const Ground&) = delete;
    Ground& operator=(const Ground&) = delete;
};

constexpr uint64_t Missing = User::SyscallErrorNotFound;

// A refusal changes nothing: only the reads the checks make reach the volume.
void RequireOnlyReads(Ground& ground)
{
    if (ground.rig)
    {
        for (const RecordedCall& call : ground.rig->driver.Calls())
        {
            INFO(call.call << " " << call.path);
            REQUIRE((IsRead(call) || call.call == "IsDirectory"));
        }
    }
}

} // namespace

TEST_CASE("S4-2 10: every call outside the view is ENOENT, without the bit EACCES, with it runs",
          "[files][security][view]")
{
    for (const bool recording : {true, false})
    {
        for (const ViewOperation& operation : ViewOperations())
        {
            INFO(operation.name << (recording ? " on the recording driver" : " on tmpfs"));
            uint64_t expected = 0;
            {
                Ground ground(recording);
                const Stranger plain;
                expected = operation.run(ground.base, plain.Caller());
                REQUIRE(expected != Refused);
                REQUIRE(expected != Missing);
            }
            {
                Ground ground(recording);
                const ConfinedStranger outside({{"/elsewhere", VAll}});
                if (ground.rig)
                {
                    ground.rig->driver.Clear();
                }
                REQUIRE(operation.run(ground.base, outside.Caller()) == Missing);
                RequireOnlyReads(ground);
            }
            {
                Ground ground(recording);
                const ConfinedStranger inside({{ground.base, operation.bits != 0 ? operation.bits : VX}});
                REQUIRE(operation.run(ground.base, inside.Caller()) == expected);
                REQUIRE(TestScheduler::volume_violations == 0);
            }
            for (uint32_t bit : {VR, VW, VX})
            {
                if ((operation.bits & bit) == 0)
                {
                    continue;
                }
                Ground ground(recording);
                const ConfinedStranger without({{ground.base, VAll & ~bit}});
                if (ground.rig)
                {
                    ground.rig->driver.Clear();
                }
                REQUIRE(operation.run(ground.base, without.Caller()) == Refused);
                RequireOnlyReads(ground);
            }
        }
    }
}

TEST_CASE("S4-2 10: the view of a source and of a target are asked apart for link and rename",
          "[files][security][view]")
{
    for (const bool recording : {true, false})
    {
        INFO((recording ? "recording driver" : "tmpfs"));
        const auto link = [](const Ground& g, const Files::Caller& who)
        {
            return Files::Link((g.base + "/src/f").c_str(), (g.base + "/dst/h").c_str(), who);
        };
        const auto rename = [](const Ground& g, const Files::Caller& who)
        {
            return Files::Rename((g.base + "/src/f").c_str(), (g.base + "/dst/g").c_str(), who);
        };
        uint64_t linked = 0;
        {
            Ground ground(recording);
            const Stranger plain;
            linked = link(ground, plain.Caller());
            REQUIRE(linked != Refused);
        }
        struct Case
        {
            uint32_t source;
            uint32_t target;
            bool link_ok;
            bool rename_ok;
        };
        const Case cases[] = {
            {VR | VW, VW, true, true},
            {VR | VW, VR | VW, true, true},
            // A source given only r cannot get a name in a writable folder (V1).
            {VR, VW, false, false},
            {VW, VW, false, false},
            {VR | VW, VR, false, false},
            {VR, VR, false, false},
        };
        for (const Case& item : cases)
        {
            INFO(item.source << " " << item.target);
            {
                Ground ground(recording);
                const ConfinedStranger who(
                    {{ground.base + "/src", item.source}, {ground.base + "/dst", item.target}});
                const uint64_t result = link(ground, who.Caller());
                REQUIRE(result == (item.link_ok ? linked : Refused));
            }
            {
                Ground ground(recording);
                const ConfinedStranger who(
                    {{ground.base + "/src", item.source}, {ground.base + "/dst", item.target}});
                const uint64_t result = rename(ground, who.Caller());
                REQUIRE(result == (item.rename_ok ? 0 : Refused));
            }
        }
    }
}

TEST_CASE("S4-2 11: leaving the view and coming back, links in and out, above an entry",
          "[files][security][view]")
{
    for (const bool recording : {true, false})
    {
        INFO((recording ? "recording driver" : "tmpfs"));
        Ground ground(recording);
        const std::string& b = ground.base;
        REQUIRE(Files::SymbolicLink("../f", (b + "/sub/out").c_str(), Root()) == 0);
        REQUIRE(Files::SymbolicLink("sub/x", (b + "/inl").c_str(), Root()) == 0);
        const ConfinedStranger who({{b + "/sub", VR | VW}});
        const Files::Caller caller = who.Caller();
        User::FileStatus status{};

        REQUIRE(Opened(b + "/sub/x", User::OpenRead, caller) == 0);
        REQUIRE(Opened(b + "/sub/../sub/x", User::OpenRead, caller) == 0);
        REQUIRE(Opened(b + "/sub/../f", User::OpenRead, caller) == Missing);
        // Out through a directory of the walk that is not in the view and back into it.
        REQUIRE(Opened(b + "/emp/../sub/x", User::OpenRead, caller) == Missing);
        REQUIRE(Opened(b + "/sub/../sub/../f", User::OpenRead, caller) == Missing);
        // A link inside that points out, and one outside that points in.
        REQUIRE(Opened(b + "/sub/out", User::OpenRead, caller) == Missing);
        REQUIRE(Files::Stat((b + "/sub/out").c_str(), &status, caller) == Missing);
        REQUIRE(Files::LinkStat((b + "/sub/out").c_str(), &status, caller) == 0);
        REQUIRE(Opened(b + "/inl", User::OpenRead, caller) == Missing);
        char text[16];
        REQUIRE(Files::ReadLink((b + "/sub/out").c_str(), text, sizeof(text), caller) == 4);
        REQUIRE(Files::ReadLink((b + "/inl").c_str(), text, sizeof(text), caller) == Missing);
        REQUIRE(Files::ReadLink((b + "/l").c_str(), text, sizeof(text), caller) == Missing);
        // Above the entry: seen and entered, not listed.
        REQUIRE(Files::Stat(b.c_str(), &status, caller) == 0);
        char directory[User::MaximumPathLength] = {};
        REQUIRE(Files::ChangeDirectory(b.c_str(), directory, caller) == 0);
        User::DirectoryEntry entry{};
        REQUIRE(Files::ReadDirectory(b.c_str(), 0, &entry, caller) == Refused);
        REQUIRE(Files::ReadDirectory((b + "/sub").c_str(), 0, &entry, caller) == 0);
        REQUIRE(Files::Stat((b + "/f").c_str(), &status, caller) == Missing);
        REQUIRE(TestScheduler::volume_violations == 0);
    }
}

TEST_CASE("S4-2 12: an entry cannot be removed, renamed or replaced, a file entry can be written",
          "[files][security][view]")
{
    for (const bool recording : {true, false})
    {
        INFO((recording ? "recording driver" : "tmpfs"));
        Ground ground(recording);
        const std::string& b = ground.base;
        const ConfinedStranger dir({{b + "/emp", VR | VW}, {b + "/sub", VR | VW}});
        const Files::Caller caller = dir.Caller();
        REQUIRE(Files::RemoveDirectory((b + "/emp").c_str(), caller) == Refused);
        REQUIRE(Files::Rename((b + "/emp").c_str(), (b + "/emp2").c_str(), caller) == Refused);
        REQUIRE(Files::Rename((b + "/sub/x").c_str(), (b + "/emp").c_str(), caller) == Refused);
        REQUIRE(Files::Rename((b + "/sub/x").c_str(), (b + "/sub/y").c_str(), caller) == 0);
        REQUIRE(Files::Rename((b + "/sub/y").c_str(), (b + "/emp/y").c_str(), caller) == 0);

        const ConfinedStranger file({{b + "/f", VR | VW}});
        const Files::Caller owner = file.Caller();
        REQUIRE(Opened(b + "/f", User::OpenWrite, owner) == 0);
        REQUIRE(Files::Remove((b + "/f").c_str(), owner) == Refused);
        REQUIRE(Files::Rename((b + "/f").c_str(), (b + "/g").c_str(), owner) == Refused);
        REQUIRE(Opened(b + "/g", User::OpenWrite | User::OpenCreate, owner) == Missing);
        REQUIRE(TestScheduler::volume_violations == 0);
    }
}

TEST_CASE("S4-2 13: the view comes before the mode: outside is ENOENT even where search is refused",
          "[files][security][view]")
{
    for (const bool recording : {true, false})
    {
        INFO((recording ? "recording driver" : "tmpfs"));
        Ground ground(recording);
        const std::string& b = ground.base;
        const std::string closed = recording ? "/etc/fake/d1" : "/tmp";
        const uint32_t mode = ModeOf(closed.c_str());
        REQUIRE(Files::ChangeMode(closed.c_str(), 0700, 0, Root()) == 0);
        User::FileStatus status{};
        const Stranger plain;
        const ConfinedStranger outside({{"/elsewhere", VAll}});
        const ConfinedStranger inside({{b, VR}});
        const ConfinedStranger blind({{b, VW}});

        REQUIRE(Files::Stat((b + "/f").c_str(), &status, plain.Caller()) == Refused);
        REQUIRE(Files::Stat((b + "/f").c_str(), &status, outside.Caller()) == Missing);
        REQUIRE(Opened(b + "/f", User::OpenRead, outside.Caller()) == Missing);
        // Inside the view the walk's own search check still applies, after the view's.
        REQUIRE(Files::Stat((b + "/f").c_str(), &status, inside.Caller()) == Refused);
        REQUIRE(Files::ChangeMode(closed.c_str(), mode, 0, Root()) == 0);

        REQUIRE(Opened(b + "/f", User::OpenRead, blind.Caller()) == Refused);
        REQUIRE(Opened(b + "/absent", User::OpenRead, blind.Caller()) == Refused);
        REQUIRE(Opened(b + "/absent", User::OpenRead, inside.Caller()) == Missing);
        REQUIRE(Opened(b + "/f", User::OpenRead, inside.Caller()) == 0);
        REQUIRE(Opened(b + "/f", User::OpenWrite, inside.Caller()) == Refused);
        REQUIRE(TestScheduler::volume_violations == 0);
    }
}
