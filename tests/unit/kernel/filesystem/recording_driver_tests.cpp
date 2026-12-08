#include <catch2/catch_test_macros.hpp>

#include "kernel/files_caller.h"
#include "recording_driver.h"

#include "kernel/files.h"
#include "kernel/filesystem/drivers.h"
#include "kernel/filesystem/tmpfs.h"
#include "kernel/filesystem/vfs.h"

#include <string>
#include <vector>

using FeatherOS::Testing::Root;

namespace
{

namespace User = FeatherOS::User;
using FeatherOS::Testing::RecordedCall;
using FeatherOS::Testing::RecordingDriver;

[[maybe_unused]] const bool built_in_mounted = FeatherOS::VFS::MountBuiltIn();

// The fake forwards to the /tmp filesystem, so a file made under /tmp shows at its root.
struct FakeMount
{
    RecordingDriver driver{FeatherOS::Filesystem::Drivers::Tmp()};

    FakeMount()
    {
        FeatherOS::Tmpfs::Reset();
        REQUIRE(FeatherOS::Files::MakeDirectory("/etc/fake", Root()) == 0);
        REQUIRE(FeatherOS::VFS::RegisterVolume(driver, "recording", "recording0"));
        REQUIRE(FeatherOS::Files::Mount("recording0", "/etc/fake", "recording", Root()) == 0);
    }

    ~FakeMount()
    {
        REQUIRE(FeatherOS::VFS::Unmount("/etc/fake") == FeatherOS::VFS::MountResult::Done);
        REQUIRE(FeatherOS::VFS::UnregisterVolumeIfUnmounted(&driver));
    }
};

bool Has(const std::vector<RecordedCall>& calls, const char* call, const char* path)
{
    for (const RecordedCall& entry : calls)
    {
        if (entry.call == call && entry.path == path)
        {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("a recording fake driver mounts and sees the calls of the files layer")
{
    FakeMount mount;
    REQUIRE(FeatherOS::Files::MakeDirectory("/tmp/dir", Root()) == 0);
    {
        FeatherOS::Files::Table table{};
        REQUIRE_FALSE(User::IsSyscallError(
            FeatherOS::Files::Open(&table, "/tmp/dir/a.txt", User::OpenWrite | User::OpenCreate, Root())));
        FeatherOS::Files::CloseAll(&table);
    }
    mount.driver.Clear();

    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/etc/fake/dir/a.txt", &status, Root()) == 0);
    const std::vector<RecordedCall> stat_calls = mount.driver.Calls();
    REQUIRE(stat_calls.size() >= 3);
    REQUIRE(stat_calls[0] == RecordedCall{"FindLink", "dir/a.txt", ""});
    REQUIRE(stat_calls[1] == RecordedCall{"StatChain", "dir/a.txt", ""});
    REQUIRE(stat_calls[2] == RecordedCall{"Stat", "dir/a.txt", ""});

    mount.driver.Clear();
    FeatherOS::Files::Table table{};
    const uint64_t descriptor = FeatherOS::Files::Open(&table, "/etc/fake/dir/a.txt", User::OpenRead, Root());
    REQUIRE_FALSE(User::IsSyscallError(descriptor));
    REQUIRE(Has(mount.driver.Calls(), "Open", "dir/a.txt"));
    FeatherOS::Files::CloseAll(&table);

    mount.driver.Clear();
    User::DirectoryEntry entry{};
    REQUIRE(FeatherOS::Files::ReadDirectory("/etc/fake/dir", 0, &entry, Root()) == 0);
    REQUIRE(std::string(entry.name) == "a.txt");
    REQUIRE(Has(mount.driver.Calls(), "ReadDirectory", "dir"));
}

TEST_CASE("the recording fake driver's hook runs before the call it names")
{
    FakeMount mount;
    REQUIRE(FeatherOS::Files::MakeDirectory("/tmp/dir", Root()) == 0);

    std::vector<std::string> seen;
    mount.driver.SetHook([&](const RecordedCall& call) { seen.push_back(call.call); });
    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/etc/fake/dir", &status, Root()) == 0);
    REQUIRE_FALSE(seen.empty());
    REQUIRE(seen.size() == mount.driver.Calls().size());
    mount.driver.SetHook(nullptr);
}
