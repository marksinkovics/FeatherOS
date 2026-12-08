#include <catch2/catch_test_macros.hpp>

#include "kernel/filesystem/filesystem.h"
#include "kernel/filesystem/mount_table.h"
#include "kernel/filesystem/type_registry.h"

#include <array>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Filesystem::Driver;
using FeatherOS::VFS::MountFlags;
using FeatherOS::VFS::MountResult;
using FeatherOS::VFS::MountTable;
using FeatherOS::VFS::TypeRegistry;

class FakeDriver final : public Driver
{
public:
    FakeDriver() : Driver({}) {}
};

std::string Inner(const MountTable& table, const char* path, Driver* expected)
{
    const char* inner = nullptr;
    REQUIRE(table.Resolve(path, &inner) == expected);
    return inner;
}

std::vector<std::string> Children(MountTable& table, const char* directory)
{
    std::vector<std::string> names;
    FeatherOS::Filesystem::DirectoryEntry entry{};
    Driver* driver = nullptr;
    for (uint32_t index = 0; table.AcquireChild(directory, index, &entry, &driver); ++index)
    {
        REQUIRE(entry.type == FeatherOS::User::ModeDirectory);
        REQUIRE(driver != nullptr);
        table.Release(driver);
        names.emplace_back(entry.name);
    }
    REQUIRE(names.size() == table.ChildCount(directory));
    return names;
}

} // namespace

TEST_CASE("the mount table picks the longest mount point on whole components")
{
    FakeDriver root;
    FakeDriver tmp;
    FakeDriver nested;
    MountTable table;
    REQUIRE(table.Add("/", &root));
    REQUIRE(table.Add("/tmp", &tmp));
    REQUIRE(table.Add("/tmp/cache", &nested));

    REQUIRE(Inner(table, "/", &root).empty());
    REQUIRE(Inner(table, "/home/docs/a.txt", &root) == "home/docs/a.txt");
    REQUIRE(Inner(table, "/tmp", &tmp).empty());
    REQUIRE(Inner(table, "/tmp/", &tmp).empty());
    REQUIRE(Inner(table, "/tmp/notes.txt", &tmp) == "notes.txt");
    REQUIRE(Inner(table, "/tmp//notes.txt", &tmp) == "notes.txt");
    REQUIRE(Inner(table, "/tmpx", &root) == "tmpx");
    REQUIRE(Inner(table, "/tmpx/a", &root) == "tmpx/a");
    REQUIRE(Inner(table, "/tmp/cache", &nested).empty());
    REQUIRE(Inner(table, "/tmp/cache/a/b", &nested) == "a/b");
    REQUIRE(Inner(table, "/tmp/cached", &tmp) == "cached");
}

TEST_CASE("the mount table resolves nothing without a matching mount")
{
    FakeDriver tmp;
    MountTable table;
    const char* inner = nullptr;
    REQUIRE(table.Resolve("/tmp", &inner) == nullptr);
    REQUIRE(table.Add("/tmp", &tmp));
    REQUIRE(table.Resolve("/", &inner) == nullptr);
    REQUIRE(table.Resolve("/home", &inner) == nullptr);
    REQUIRE(table.Resolve("tmp", &inner) == nullptr);
    REQUIRE(Inner(table, "/tmp/a", &tmp) == "a");
}

TEST_CASE("the mount table refuses malformed, taken and excess mount points")
{
    std::array<FakeDriver, MountTable::Capacity + 1> drivers;
    FakeDriver& driver = drivers[0];
    MountTable table;
    REQUIRE_FALSE(table.Add("tmp", &driver));
    REQUIRE_FALSE(table.Add("", &driver));
    REQUIRE_FALSE(table.Add("/tmp/", &driver));
    REQUIRE_FALSE(table.Add("//tmp", &driver));
    REQUIRE_FALSE(table.Add("/a/./b", &driver));
    REQUIRE_FALSE(table.Add("/a/..", &driver));
    REQUIRE_FALSE(table.Add("/tmp", nullptr));
    REQUIRE(table.Add("/tmp", &driver));
    REQUIRE_FALSE(table.Add("/tmp", &driver));
    REQUIRE(table.Find("/tmp") == &driver);
    REQUIRE(table.Find("/tm") == nullptr);

    REQUIRE_FALSE(table.Add("/elsewhere", &driver));
    REQUIRE(table.Holds(&driver));

    for (uint32_t index = 1; index < MountTable::Capacity; ++index)
    {
        const std::string point = "/m" + std::to_string(index);
        REQUIRE(table.Add(point.c_str(), &drivers[index]));
    }
    REQUIRE(table.Count() == MountTable::Capacity);
    REQUIRE_FALSE(table.Add("/full", &drivers[MountTable::Capacity]));
    REQUIRE(table.Remove("/m3"));
    REQUIRE_FALSE(table.Remove("/m3"));
    REQUIRE(table.Find("/m3") == nullptr);
    REQUIRE_FALSE(table.Holds(&drivers[3]));
    REQUIRE(table.Add("/full", &drivers[MountTable::Capacity]));
}

TEST_CASE("the mount table lists the mount points directly inside a directory in mount order")
{
    std::array<FakeDriver, 6> drivers;
    MountTable table;
    REQUIRE(table.Add("/", &drivers[0]));
    REQUIRE(table.Add("/system", &drivers[1]));
    REQUIRE(table.Add("/etc", &drivers[2]));
    REQUIRE(table.Add("/mnt/usb", &drivers[3]));
    REQUIRE(table.Add("/dev", &drivers[4]));
    REQUIRE(table.Add("/mnt/usb/part1", &drivers[5]));

    REQUIRE(Children(table, "/") == std::vector<std::string>{"system", "etc", "dev"});
    REQUIRE(Children(table, "/mnt") == std::vector<std::string>{"usb"});
    REQUIRE(Children(table, "/mnt/") == std::vector<std::string>{"usb"});
    REQUIRE(Children(table, "/mnt/usb") == std::vector<std::string>{"part1"});
    REQUIRE(Children(table, "/mn").empty());
    REQUIRE(Children(table, "/etc").empty());
    REQUIRE(Children(table, "system").empty());

    REQUIRE(table.Remove("/etc"));
    REQUIRE(Children(table, "/") == std::vector<std::string>{"system", "dev"});
}

TEST_CASE("the mount table finds a named child and a mount inside a path")
{
    std::array<FakeDriver, 4> drivers;
    MountTable table;
    REQUIRE(table.Add("/", &drivers[0]));
    REQUIRE(table.Add("/etc", &drivers[1]));
    REQUIRE(table.Add("/mnt/usb", &drivers[2]));
    REQUIRE(table.Add("/mnt/usb/part1", &drivers[3]));

    REQUIRE(table.HasChildNamed("/", "etc"));
    REQUIRE_FALSE(table.HasChildNamed("/", "et"));
    REQUIRE_FALSE(table.HasChildNamed("/", "usb"));
    REQUIRE(table.HasChildNamed("/mnt", "usb"));
    REQUIRE(table.HasChildNamed("/mnt/usb/", "part1"));
    REQUIRE_FALSE(table.HasChildNamed("/mnt/usb", "usb"));

    REQUIRE(table.HasInside("/"));
    REQUIRE(table.HasInside("/mnt"));
    REQUIRE(table.HasInside("/mnt/usb"));
    REQUIRE_FALSE(table.HasInside("/mnt/usb/part1"));
    REQUIRE_FALSE(table.HasInside("/etc"));
    REQUIRE_FALSE(table.HasInside("/mn"));
    REQUIRE_FALSE(table.HasInside("/mnt/usb/part2"));
    REQUIRE_FALSE(table.HasInside("mnt"));
}

TEST_CASE("the mount table lists every mount in mount order")
{
    FakeDriver root;
    FakeDriver tmp;
    MountTable table;
    REQUIRE(table.Add("/tmp", &tmp));
    REQUIRE(table.Add("/", &root));
    const char* point = nullptr;
    Driver* driver = nullptr;
    REQUIRE(table.At(0, &point, &driver));
    REQUIRE(std::string(point) == "/tmp");
    REQUIRE(driver == &tmp);
    REQUIRE(table.At(1, &point, &driver));
    REQUIRE(std::string(point) == "/");
    REQUIRE(driver == &root);
    REQUIRE_FALSE(table.At(2, &point, &driver));
}

TEST_CASE("unmounting waits for a mount's users and for mount points inside it")
{
    FakeDriver root;
    FakeDriver tmp;
    FakeDriver cache;
    MountTable table;
    REQUIRE(table.Add("/", &root));
    REQUIRE(table.Add("/tmp", &tmp));
    REQUIRE(table.Add("/tmp/cache", &cache));
    Driver* driver = nullptr;

    REQUIRE(table.BeginUnmount("/home", &driver) == MountResult::NotFound);
    REQUIRE(table.BeginUnmount("/", &driver) == MountResult::Busy);
    REQUIRE(table.BeginUnmount("/tmp", &driver) == MountResult::Busy);

    const char* inner = nullptr;
    REQUIRE(table.Acquire("/tmp/cache/a", &inner) == &cache);
    REQUIRE(std::string(inner) == "a");
    REQUIRE(table.BeginUnmount("/tmp/cache", &driver) == MountResult::Busy);
    table.Release(&cache);
    REQUIRE(table.AcquirePoint("/tmp/cache") == &cache);
    REQUIRE(table.BeginUnmount("/tmp/cache", &driver) == MountResult::Busy);
    table.Release(&cache);

    REQUIRE(table.BeginUnmount("/tmp/cache", &driver) == MountResult::Done);
    REQUIRE(driver == &cache);
    // Lookups neither use a mount being unmounted nor fall through to its parent.
    REQUIRE(table.Acquire("/tmp/cache/a", &inner) == nullptr);
    REQUIRE(table.AcquirePoint("/tmp/cache") == nullptr);
    REQUIRE(table.BeginUnmount("/tmp/cache", &driver) == MountResult::Busy);
    REQUIRE(table.Acquire("/tmp/a", &inner) == &tmp);
    table.Release(&tmp);

    table.CancelUnmount("/tmp/cache");
    REQUIRE(table.Acquire("/tmp/cache/a", &inner) == &cache);
    table.Release(&cache);
    REQUIRE(table.BeginUnmount("/tmp/cache", &driver) == MountResult::Done);
    table.FinishUnmount("/tmp/cache");
    REQUIRE(table.Find("/tmp/cache") == nullptr);
    REQUIRE(table.Acquire("/tmp/cache/a", &inner) == &tmp);
    REQUIRE(std::string(inner) == "cache/a");
    table.Release(&tmp);

    REQUIRE(table.BeginUnmount("/tmp", &driver) == MountResult::Done);
    table.FinishUnmount("/tmp");
    REQUIRE(table.BeginUnmount("/", &driver) == MountResult::Done);
    table.FinishUnmount("/");
    REQUIRE(table.Count() == 0);
}

TEST_CASE("releasing a driver that is not mounted, or has no users, changes nothing")
{
    FakeDriver root;
    FakeDriver other;
    MountTable table;
    REQUIRE(table.Add("/", &root));
    table.Release(&other);
    table.Release(&root);
    Driver* driver = nullptr;
    REQUIRE(table.BeginUnmount("/", &driver) == MountResult::Done);
}

TEST_CASE("the type registry finds instances by type and source")
{
    FakeDriver etc;
    FakeDriver tmp;
    FakeDriver disk;
    TypeRegistry types;
    REQUIRE(types.Register("tmpfs", "etc", &etc));
    REQUIRE(types.Register("tmpfs", "tmp", &tmp));
    REQUIRE(types.Register("fat16", "vda1", &disk));
    REQUIRE(types.Register("tmpfs", "tmp", &tmp));
    REQUIRE_FALSE(types.Register("tmpfs", "tmp", &disk));
    REQUIRE_FALSE(types.Register("ext2", "vda2", &tmp));
    REQUIRE_FALSE(types.Register("tmpfs", "vda1", &disk));
    REQUIRE_FALSE(types.Register("", "x", &disk));
    REQUIRE_FALSE(types.Register("ext2", "", &disk));

    Driver* driver = nullptr;
    REQUIRE(types.Find("tmpfs", "tmp", &driver) == TypeRegistry::Lookup::Found);
    REQUIRE(driver == &tmp);
    REQUIRE(types.Find("tmpfs", "etc", &driver) == TypeRegistry::Lookup::Found);
    REQUIRE(driver == &etc);
    REQUIRE(types.Find("tmpfs", "vda1", &driver) == TypeRegistry::Lookup::UnknownSource);
    REQUIRE(types.Find("ext2", "vda1", &driver) == TypeRegistry::Lookup::UnknownType);
    REQUIRE(types.Find("tmp", "tmp", &driver) == TypeRegistry::Lookup::UnknownType);

    const char* type = nullptr;
    const char* source = nullptr;
    REQUIRE(types.Describe(&disk, &type, &source));
    REQUIRE(std::string(type) == "fat16");
    REQUIRE(std::string(source) == "vda1");
    FakeDriver unknown;
    REQUIRE_FALSE(types.Describe(&unknown, &type, &source));
}

TEST_CASE("the type registry gives a driver one name and forgets a driver")
{
    FakeDriver disk;
    FakeDriver other;
    TypeRegistry types;
    REQUIRE(types.Register("fat16", "vda1", &disk));
    REQUIRE(types.Register("fat16", "vda1", &disk));
    REQUIRE(types.Register("ext2", "vda2", &other));
    REQUIRE_FALSE(types.Register("fat16", "vda2", &other));
    REQUIRE_FALSE(types.Register("fat16", "vda3", &disk));
    REQUIRE_FALSE(types.Register("ext2", "vda1", &disk));
    Driver* driver = nullptr;
    REQUIRE(types.Find("fat16", "vda1", &driver) == TypeRegistry::Lookup::Found);
    REQUIRE(driver == &disk);
    REQUIRE(types.Find("fat16", "vda3", &driver) == TypeRegistry::Lookup::UnknownSource);

    types.Unregister(&disk);
    REQUIRE(types.Register("fat16", "vda3", &disk));
    REQUIRE(types.Find("fat16", "vda1", &driver) == TypeRegistry::Lookup::UnknownSource);
    REQUIRE(types.Find("fat16", "vda3", &driver) == TypeRegistry::Lookup::Found);
    REQUIRE(driver == &disk);

    types.Unregister(&disk);
    REQUIRE(types.Find("fat16", "vda3", &driver) == TypeRegistry::Lookup::UnknownType);
    REQUIRE(types.Find("ext2", "vda2", &driver) == TypeRegistry::Lookup::Found);
    REQUIRE(driver == &other);
    types.Unregister(&disk);
    REQUIRE(types.Register("fat16", "vda1", &disk));
}

TEST_CASE("the type registry holds five built-ins and thirty-two volumes and no more than its capacity")
{
    constexpr uint32_t Needed = 5 + 32;
    std::array<FakeDriver, TypeRegistry::Capacity + 1> drivers;
    std::array<std::string, TypeRegistry::Capacity + 1> sources;
    for (uint32_t index = 0; index < sources.size(); ++index)
    {
        sources[index] = "vda" + std::to_string(index);
    }
    TypeRegistry types;
    for (uint32_t index = 0; index < Needed; ++index)
    {
        REQUIRE(types.Register("ext4", sources[index].c_str(), &drivers[index]));
    }
    Driver* found = nullptr;
    REQUIRE(types.Find("ext4", "vda36", &found) == TypeRegistry::Lookup::Found);
    REQUIRE(found == &drivers[36]);

    for (uint32_t index = Needed; index < TypeRegistry::Capacity; ++index)
    {
        REQUIRE(types.Register("ext4", sources[index].c_str(), &drivers[index]));
    }
    REQUIRE_FALSE(types.Register("ext4", "extra", &drivers[TypeRegistry::Capacity]));
    types.Unregister(&drivers[3]);
    REQUIRE(types.Register("ext4", "extra", &drivers[TypeRegistry::Capacity]));
}

namespace
{

// Claims what it is told to, whatever it was asked for.
class ClaimingDriver final : public Driver
{
public:
    ClaimingDriver() : Driver({}) {}

    uint64_t ReadDirectoryFrom(const char* /*path*/, uint64_t* cursor,
                               FeatherOS::Filesystem::DirectoryEntry* /*entries*/,
                               uint32_t /*capacity*/, uint32_t* count) override
    {
        *cursor = next;
        *count = claimed;
        return 0;
    }

    uint64_t next = 1;
    uint32_t claimed = 0;
};

} // namespace

TEST_CASE("a driver's batch length and cursor are checked before use", "[directory-cursor]")
{
    using FeatherOS::Filesystem::ReadDirectoryChecked;
    ClaimingDriver driver;
    FeatherOS::Filesystem::DirectoryEntry entries[4] = {};
    uint64_t cursor = 7;
    uint32_t count = 99;
    driver.claimed = 4;
    REQUIRE(ReadDirectoryChecked(driver, "", &cursor, entries, 4, &count) == 0);
    REQUIRE(count == 4);
    REQUIRE(cursor == 1);
    for (const uint32_t claimed : {5U, 1000000U, UINT32_MAX})
    {
        driver.claimed = claimed;
        cursor = 7;
        REQUIRE(ReadDirectoryChecked(driver, "", &cursor, entries, 4, &count) ==
                FeatherOS::User::SyscallErrorInputOutput);
        REQUIRE(count == 0);
        REQUIRE(cursor == 7);
    }
    driver.claimed = 1;
    driver.next = FeatherOS::Filesystem::DirectoryCursorLimit;
    REQUIRE(ReadDirectoryChecked(driver, "", &cursor, entries, 4, &count) ==
            FeatherOS::User::SyscallErrorInputOutput);
    REQUIRE(cursor == 7);
}

TEST_CASE("a walk of mount points by device keeps its place when one goes", "[directory-cursor]")
{
    FakeDriver root;
    FakeDriver one;
    FakeDriver two;
    FakeDriver three;
    MountTable table;
    REQUIRE(table.Add("/", &root));
    REQUIRE(table.Add("/one", &one));
    REQUIRE(table.Add("/two", &two));
    REQUIRE(table.Add("/three", &three));
    FeatherOS::Filesystem::DirectoryEntry entry{};
    Driver* driver = nullptr;
    uint64_t device = 0;
    REQUIRE(table.AcquireChildFrom("/", 0, &entry, &driver, &device));
    REQUIRE(std::string(entry.name) == "one");
    table.Release(driver);
    REQUIRE(table.Remove("/one"));
    REQUIRE(table.AcquireChildFrom("/", device + 1, &entry, &driver, &device));
    REQUIRE(std::string(entry.name) == "two");
    table.Release(driver);
    REQUIRE(table.AcquireChildFrom("/", device + 1, &entry, &driver, &device));
    REQUIRE(std::string(entry.name) == "three");
    table.Release(driver);
    REQUIRE_FALSE(table.AcquireChildFrom("/", device + 1, &entry, &driver, &device));
}

TEST_CASE("the mount table keeps a noexec flag per mount, off when a mount is added")
{
    FakeDriver root;
    FakeDriver usb;
    MountTable table;
    REQUIRE(table.Add("/", &root));
    REQUIRE(table.Add("/media/usb", &usb));
    REQUIRE_FALSE(table.NoExecute("/media/usb/prog"));

    REQUIRE_FALSE(table.SetNoExecute("/media", true));
    REQUIRE(table.SetNoExecute("/media/usb", true));
    REQUIRE(table.NoExecute("/media/usb"));
    REQUIRE(table.NoExecute("/media/usb/dir/prog"));
    REQUIRE_FALSE(table.NoExecute("/media/usbx/prog"));
    REQUIRE_FALSE(table.NoExecute("/bin/prog"));
    REQUIRE_FALSE(table.NoExecute("prog"));

    REQUIRE(table.Remove("/media/usb"));
    REQUIRE(table.Add("/media/usb", &usb));
    REQUIRE_FALSE(table.NoExecute("/media/usb/prog"));
    REQUIRE(table.SetNoExecute("/media/usb", false));
}

TEST_CASE("the mount table keeps setuid, owner and noexec per mount from Add, and a remount sets two")
{
    FakeDriver root;
    FakeDriver usb;
    FakeDriver ext;
    MountTable table;
    REQUIRE(table.Add("/", &root));
    REQUIRE(table.Add("/media/sda1", &usb, {.no_execute = true, .owned = true, .owner = 1000}));
    REQUIRE(table.Add("/data", &ext, {.setuid = true}));

    REQUIRE_FALSE(table.Setuid("/bin/x"));
    REQUIRE(table.Setuid("/data/x"));
    REQUIRE_FALSE(table.NoExecute("/data/x"));
    REQUIRE(table.NoExecute("/media/sda1/x"));
    REQUIRE_FALSE(table.Setuid("/media/sda1/x"));

    const MountFlags first = table.FlagsAt(1);
    REQUIRE(first.no_execute);
    REQUIRE(first.owned);
    REQUIRE(first.owner == 1000);
    REQUIRE_FALSE(first.setuid);
    REQUIRE_FALSE(table.FlagsAt(0).no_execute);
    REQUIRE_FALSE(table.FlagsAt(9).owned);

    REQUIRE(table.SetSetuid("/data", false));
    REQUIRE(table.SetNoExecute("/data", true));
    REQUIRE_FALSE(table.Setuid("/data/x"));
    REQUIRE(table.NoExecute("/data/x"));
    REQUIRE_FALSE(table.SetSetuid("/dat", true));
    REQUIRE(table.FlagsAt(1).owner == 1000);
}
