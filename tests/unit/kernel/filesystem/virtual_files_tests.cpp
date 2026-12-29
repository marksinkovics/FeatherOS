#include <catch2/catch_test_macros.hpp>

#include "kernel/files_caller.h"
#include "kernel/accounts.h"
#include "kernel/files.h"
#include "kernel/filesystem/devices.h"
#include "kernel/filesystem/procfs.h"
#include "kernel/log_ring.h"
#include "kernel/filesystem/tmpfs.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/input/pointer.h"
#include "kernel/memory/heap.h"
#include "kernel/random.h"
#include "kernel/security/view.h"
#include "kernel/terminal/pseudo_terminal.h"
#include "kernel/terminal/terminal.h"
#include "support/heap_failure.h"
#include "support/scheduler_stubs.h"
#include "support/terminal_device.h"

#include <algorithm>
#include <string_view>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <random>
#include <set>
#include <map>
#include <string>
#include <vector>

using FeatherOS::Testing::Root;

// The kernel heap and random source, which the host tests do not build.
namespace FeatherOS::Memory
{

namespace Testing
{
std::size_t failing_zeroed_count = 0;
std::size_t failing_zeroed_size = 0;
std::size_t failing_plain_size = 0;
} // namespace Testing

void* Allocate(size_t size)
{
    if (Testing::failing_plain_size != 0 && size == Testing::failing_plain_size)
    {
        return nullptr;
    }
    return std::malloc(size);
}

bool Deallocate(void* pointer)
{
    std::free(pointer);
    return true;
}

void* AllocateZeroed(size_t count, size_t size)
{
    if (Testing::failing_zeroed_count != 0 && count == Testing::failing_zeroed_count &&
        size == Testing::failing_zeroed_size)
    {
        return nullptr;
    }
    return std::calloc(count, size);
}

} // namespace FeatherOS::Memory

namespace FeatherOS::Random
{

uint64_t Next()
{
    static uint64_t counter = 0;
    return 0x0123456789ABCDEF + ++counter;
}

void Fill(void* buffer, size_t length)
{
    auto* bytes = static_cast<uint8_t*>(buffer);
    for (size_t index = 0; index < length; ++index)
    {
        bytes[index] = static_cast<uint8_t>(Next() >> 8 * (index % 8));
    }
}

} // namespace FeatherOS::Random

namespace
{

// As the kernel does at boot.
[[maybe_unused]] const bool built_in_mounted = FeatherOS::VFS::MountBuiltIn();

using FeatherOS::User::OpenAppend;
using FeatherOS::User::OpenCreate;
using FeatherOS::User::OpenRead;
using FeatherOS::User::OpenTruncate;
using FeatherOS::User::OpenWrite;

constexpr FeatherOS::Tmpfs::Root Tmp = FeatherOS::Tmpfs::Root::Tmp;
constexpr FeatherOS::Tmpfs::Root Etc = FeatherOS::Tmpfs::Root::Etc;

std::vector<std::string> List(const char* path)
{
    std::vector<std::string> names;
    FeatherOS::Filesystem::DirectoryEntry entry{};
    for (uint32_t index = 0; FeatherOS::VFS::ReadDirectory(path, index, &entry); ++index)
    {
        names.push_back(std::string(entry.name) +
                        (entry.type == FeatherOS::User::ModeDirectory ? "/" : ""));
    }
    return names;
}

std::string ReadAll(const char* path)
{
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open(path, &file));
    std::string contents(file.size, '\0');
    uint64_t bytes_read = 0;
    REQUIRE(FeatherOS::VFS::Read(&file, contents.data(), contents.size(), &bytes_read));
    REQUIRE(bytes_read == contents.size());
    FeatherOS::VFS::Close(&file);
    return contents;
}

bool FakeProcessAt(uint32_t index, uint64_t* process_id)
{
    const uint64_t ids[] = {1, 4, 12};
    if (index >= 3)
    {
        return false;
    }
    *process_id = ids[index];
    return true;
}

bool FakeProcessStatus(uint64_t process_id, FeatherOS::Procfs::ProcessStatus* status)
{
    if (process_id != 1 && process_id != 4 && process_id != 12)
    {
        return false;
    }
    std::strcpy(status->name, process_id == 1 ? "init" : "shell");
    status->state = process_id == 12 ? 'R' : 'S';
    status->process_id = process_id;
    status->parent_id = process_id == 1 ? 0 : 1;
    status->group = process_id == 12 ? 4 : process_id;
    status->pages = 37;
    status->object_pages = 5;
    status->page_limit = 1024;
    status->open_files = 2;
    status->cpu_milliseconds = process_id * 10;
    status->last_cpu = 3;
    status->start_milliseconds = 1500;
    status->threads = 3;
    status->owner = process_id == 4 ? 1000 : 0;
    status->owner_group = process_id == 4 ? 100 : 0;
    // 1 is uid 0 with every right, 4 a confined user with no groups, 12 a set-id process.
    if (process_id == 1)
    {
        status->rights = 0xFFF;
    }
    else if (process_id == 4)
    {
        status->real_user = status->user = status->saved_user = 1000;
        status->real_group = status->effective_group = status->saved_group = 100;
        status->rights = 0;
        status->confined = true;
        status->view_origin = 4;
    }
    else
    {
        status->real_user = 1000;
        status->user = 0;
        status->saved_user = 0;
        status->real_group = 100;
        status->effective_group = 7;
        status->saved_group = 7;
        status->group_count = 2;
        status->groups[0] = 100;
        status->groups[1] = 4000000000U;
        status->rights = 0xA5C;
        status->set_id = true;
    }
    return true;
}

void FakeMemoryStatus(FeatherOS::Procfs::MemoryStatus* status)
{
    status->total_bytes = 256 * 1024 * 1024;
    status->free_bytes = 200 * 1024 * 1024;
    status->kernel_heap_bytes = 64 * 1024;
    status->tmp_bytes = FeatherOS::Tmpfs::UsedBytes();
    status->cached_bytes = 12 * 1024 + 512;
    status->shared_bytes = 20 * 1024;
}

void FakeSystemStatus(FeatherOS::Procfs::SystemStatus* status)
{
    status->uptime_milliseconds = 61000;
    status->cpu_count = 2;
    status->busy_milliseconds[0] = 700;
    status->busy_milliseconds[1] = 30;
    status->credential_objects = 9;
}

bool FakeMountAt(uint32_t index, FeatherOS::Procfs::MountStatus* status)
{
    if (index >= 2)
    {
        return false;
    }
    *status = index == 0 ? FeatherOS::Procfs::MountStatus{"initramfs", "initramfs", "/system", true}
                         : FeatherOS::Procfs::MountStatus{"vda1", "fat16", "/", false};
    return true;
}

void UseFakeProcesses()
{
    FeatherOS::Procfs::SetSource(
        {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus, FakeSystemStatus, FakeMountAt});
}

bool NoWorkingDirectory(const char* /*point*/)
{
    return false;
}

bool EveryWorkingDirectory(const char* /*point*/)
{
    return true;
}

} // namespace

TEST_CASE("tmpfs files grow, shrink, and keep their contents")
{
    FeatherOS::Tmpfs::Reset();
    uint32_t node = 0;
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "a.txt", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, "a.txt", &node));
    std::string text(5000, '\0');
    for (size_t index = 0; index < text.size(); ++index)
    {
        text[index] = static_cast<char>('a' + index % 26);
    }
    uint64_t count = 0;
    REQUIRE(FeatherOS::Tmpfs::Write(node, 0, text.data(), 3000, &count));
    REQUIRE(FeatherOS::Tmpfs::Write(node, 3000, text.data() + 3000, 2000, &count));
    REQUIRE(FeatherOS::Tmpfs::Size(node) == 5000);
    REQUIRE_FALSE(FeatherOS::Tmpfs::Write(node, 5001, "x", 1, &count));
    std::string back(5000, '\0');
    REQUIRE(FeatherOS::Tmpfs::Read(node, 0, back.data(), back.size(), &count));
    REQUIRE(count == 5000);
    REQUIRE(back == text);
    REQUIRE(FeatherOS::Tmpfs::Truncate(node, 10));
    REQUIRE(FeatherOS::Tmpfs::Size(node) == 10);
    REQUIRE_FALSE(FeatherOS::Tmpfs::Truncate(node, 20));
    REQUIRE(FeatherOS::Tmpfs::Truncate(node, 0));
    REQUIRE(FeatherOS::Tmpfs::UsedBytes() == 0);
    REQUIRE(FeatherOS::Tmpfs::Remove(Tmp, "a.txt"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Open(Tmp, "a.txt", &node));
}

TEST_CASE("tmpfs directories nest, and names are case-sensitive")
{
    FeatherOS::Tmpfs::Reset();
    uint32_t node = 0;
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "docs"));
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "docs/old"));
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "docs/Plan.txt", &node));
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "docs/plan.txt", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, "missing/plan.txt", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, "docs/Plan.txt/x", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, "docs/..", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, std::string(256, 'n').c_str(), &node));
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, std::string(255, 'n').c_str(), &node));
    REQUIRE(FeatherOS::Tmpfs::Remove(Tmp, std::string(255, 'n').c_str()));
    REQUIRE(FeatherOS::Tmpfs::IsDirectory(Tmp, ""));
    REQUIRE(FeatherOS::Tmpfs::IsDirectory(Tmp, "docs/old"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::IsDirectory(Tmp, "docs/plan.txt"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Open(Tmp, "docs", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::RemoveDirectory(Tmp, "docs"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::RemoveDirectory(Tmp, ""));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Remove(Tmp, "docs/old"));
    REQUIRE(FeatherOS::Tmpfs::RemoveDirectory(Tmp, "docs/old"));
    REQUIRE(FeatherOS::Tmpfs::Remove(Tmp, "docs/Plan.txt"));
    REQUIRE(FeatherOS::Tmpfs::Remove(Tmp, "docs/plan.txt"));
    REQUIRE(FeatherOS::Tmpfs::RemoveDirectory(Tmp, "docs"));
}

TEST_CASE("tmpfs renames move nodes, but never into themselves")
{
    FeatherOS::Tmpfs::Reset();
    uint32_t node = 0;
    uint32_t moved = 0;
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "docs"));
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "docs/old"));
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "docs/old/a.txt", &node));
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "b.txt", &moved));
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "docs/old", "archive"));
    REQUIRE(FeatherOS::Tmpfs::Open(Tmp, "archive/a.txt", &moved));
    REQUIRE(moved == node);
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "archive", "docs/archive"));
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "b.txt", "docs/B.txt"));
    std::vector<std::string> names = List("/tmp/docs");
    std::sort(names.begin(), names.end());
    REQUIRE(names == std::vector<std::string>{"B.txt", "archive/"});
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "docs", "docs/archive/inner"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "docs/B.txt", "docs/archive"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "docs/B.txt", "missing/B.txt"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "", "root"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "gone", "here"));
}

namespace
{

std::vector<std::string> Sorted(std::vector<std::string> names)
{
    std::sort(names.begin(), names.end());
    return names;
}

std::string Contents(uint32_t node)
{
    std::string bytes(FeatherOS::Tmpfs::Size(node), '\0');
    uint64_t count = 0;
    REQUIRE(FeatherOS::Tmpfs::Read(node, 0, bytes.data(), bytes.size(), &count));
    return bytes;
}

uint32_t Put(const char* path, const std::string& bytes)
{
    uint32_t node = 0;
    uint64_t count = 0;
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, path, &node));
    REQUIRE(FeatherOS::Tmpfs::Write(node, 0, bytes.data(), bytes.size(), &count));
    return node;
}

} // namespace

TEST_CASE("tmpfs replaces a file, a link or an empty directory, and returns the old node's bytes")
{
    FeatherOS::Tmpfs::Reset();
    Put("old.txt", std::string(1000, 'o'));
    const uint32_t fresh = Put("new.txt", "new");
    const uint64_t before = FeatherOS::Tmpfs::UsedBytes();
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "new.txt", "old.txt"));
    uint32_t found = 0;
    REQUIRE(FeatherOS::Tmpfs::Find(Tmp, "old.txt", &found));
    REQUIRE(found == fresh);
    REQUIRE(Contents(found) == "new");
    REQUIRE_FALSE(FeatherOS::Tmpfs::Find(Tmp, "new.txt", &found));
    REQUIRE(FeatherOS::Tmpfs::UsedBytes() <= before - 1000);
    REQUIRE(List("/tmp") == std::vector<std::string>{"old.txt"});

    uint32_t link = 0;
    REQUIRE(FeatherOS::Tmpfs::SymbolicLink(Tmp, "ln", "old.txt", &link));
    Put("plain", "plain");
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "plain", "ln"));
    REQUIRE(FeatherOS::Tmpfs::Find(Tmp, "ln", &found));
    REQUIRE_FALSE(FeatherOS::Tmpfs::IsLinkNode(found));
    REQUIRE(Contents(found) == "plain");

    REQUIRE(FeatherOS::Tmpfs::SymbolicLink(Tmp, "ln2", "x", &link));
    Put("target", "t");
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "ln2", "target"));
    REQUIRE(FeatherOS::Tmpfs::Find(Tmp, "target", &found));
    REQUIRE(FeatherOS::Tmpfs::IsLinkNode(found));

    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "from"));
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "from/inner"));
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "to"));
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "to/empty"));
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "from/inner", "to/empty"));
    REQUIRE(FeatherOS::Tmpfs::IsDirectory(Tmp, "to/empty"));
    REQUIRE(List("/tmp/from").empty());
    REQUIRE(List("/tmp/to") == std::vector<std::string>{"empty/"});
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "to/empty", "to/empty"));
}

TEST_CASE("a refused tmpfs rename leaves both nodes and every byte as they were")
{
    FeatherOS::Tmpfs::Reset();
    const uint32_t file = Put("file", "file bytes");
    const uint32_t other = Put("other", "other bytes");
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "full"));
    Put("full/child", "child");
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "empty"));
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Tmp, "full/in"));
    const uint64_t used = FeatherOS::Tmpfs::UsedBytes();
    const std::vector<std::string> root = List("/tmp");

    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "empty", "full"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "file", "full"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "file", "empty"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "empty", "file"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "full/in", "full"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "full", "full/in/deeper"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Tmp, "file", ""));

    uint32_t found = 0;
    REQUIRE(FeatherOS::Tmpfs::Find(Tmp, "file", &found));
    REQUIRE(found == file);
    REQUIRE(Contents(found) == "file bytes");
    REQUIRE(FeatherOS::Tmpfs::Find(Tmp, "other", &found));
    REQUIRE(found == other);
    REQUIRE(Contents(found) == "other bytes");
    REQUIRE(FeatherOS::Tmpfs::Find(Tmp, "full/child", &found));
    REQUIRE(Contents(found) == "child");
    REQUIRE(FeatherOS::Tmpfs::UsedBytes() == used);
    REQUIRE(Sorted(List("/tmp")) == Sorted(root));
    REQUIRE(Sorted(List("/tmp/full")) == std::vector<std::string>{"child", "in/"});
}

TEST_CASE("a tmpfs replacement frees its entry, so a full table takes another create")
{
    FeatherOS::Tmpfs::Reset();
    uint32_t node = 0;
    for (uint32_t index = 0; index < FeatherOS::Tmpfs::MaximumEntries; ++index)
    {
        REQUIRE(FeatherOS::Tmpfs::Create(Tmp, ("f" + std::to_string(index)).c_str(), &node));
    }
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, "one-too-many", &node));
    REQUIRE(FeatherOS::Tmpfs::Rename(Tmp, "f1", "f2"));
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "one-more", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, "and-one-too-many", &node));
}

TEST_CASE("tmpfs stops at its node and byte limits")
{
    FeatherOS::Tmpfs::Reset();
    uint32_t node = 0;
    for (uint32_t index = 0; index < FeatherOS::Tmpfs::MaximumEntries; ++index)
    {
        REQUIRE(FeatherOS::Tmpfs::Create(Tmp, ("f" + std::to_string(index)).c_str(), &node));
    }
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Tmp, "one-too-many", &node));
    REQUIRE(FeatherOS::Tmpfs::Open(Tmp, "f1", &node));
    std::vector<char> large(FeatherOS::Tmpfs::MaximumBytes - 100, 'x');
    uint64_t count = 0;
    REQUIRE(FeatherOS::Tmpfs::Write(node, 0, large.data(), large.size(), &count));
    REQUIRE(FeatherOS::Tmpfs::Open(Tmp, "f2", &node));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Write(node, 0, large.data(), 1000, &count));
    REQUIRE(count == 100);
    REQUIRE(FeatherOS::Tmpfs::UsedBytes() == FeatherOS::Tmpfs::MaximumBytes);
    FeatherOS::Tmpfs::Reset();
    REQUIRE(FeatherOS::Tmpfs::UsedBytes() == 0);
}

TEST_CASE("tmpfs roots keep separate trees but share the limits")
{
    FeatherOS::Tmpfs::Reset();
    uint32_t tmp_node = 0;
    uint32_t etc_node = 0;
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "hosts", &tmp_node));
    REQUIRE(FeatherOS::Tmpfs::Create(Etc, "hosts", &etc_node));
    REQUIRE(tmp_node != etc_node);
    REQUIRE(FeatherOS::Tmpfs::MakeDirectory(Etc, "conf"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::IsDirectory(Tmp, "conf"));
    REQUIRE_FALSE(FeatherOS::Tmpfs::RemoveDirectory(Etc, ""));
    REQUIRE_FALSE(FeatherOS::Tmpfs::Rename(Etc, "", "root"));
    REQUIRE(FeatherOS::Tmpfs::Rename(Etc, "hosts", "conf/hosts"));
    REQUIRE(List("/etc") == std::vector<std::string>{"conf/"});
    REQUIRE(List("/etc/conf") == std::vector<std::string>{"hosts"});
    REQUIRE(List("/tmp") == std::vector<std::string>{"hosts"});
    REQUIRE_FALSE(FeatherOS::VFS::IsReadOnly("/etc/conf/hosts"));
    REQUIRE(FeatherOS::Files::Rename("/etc/conf/hosts", "/tmp/moved", Root()) ==
            FeatherOS::User::SyscallErrorCrossDevice);

    uint32_t node = 0;
    for (uint32_t index = 3; index < FeatherOS::Tmpfs::MaximumEntries; ++index)
    {
        REQUIRE(FeatherOS::Tmpfs::Create(Tmp, ("f" + std::to_string(index)).c_str(), &node));
    }
    REQUIRE_FALSE(FeatherOS::Tmpfs::Create(Etc, "full", &node));
    REQUIRE(FeatherOS::Tmpfs::Remove(Tmp, "hosts"));
    REQUIRE(FeatherOS::Tmpfs::Create(Etc, "full", &node));
}

TEST_CASE("/tmp works through file descriptors with the disk's sharing rules")
{
    FeatherOS::Tmpfs::Reset();
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    REQUIRE(FeatherOS::Files::CheckDirectory("/tmp", Root()) == 0);
    REQUIRE(FeatherOS::Files::MakeDirectory("/tmp/work", Root()) == 0);
    const uint64_t writer =
        FeatherOS::Files::Open(&table, "/tmp/work/Notes.txt", OpenWrite | OpenCreate, Root());
    REQUIRE(writer == FeatherOS::User::StandardError + 1);
    REQUIRE(FeatherOS::Files::Write(&table, writer, "hello tmp", 9) == 9);
    REQUIRE(FeatherOS::Files::Open(&table, "/tmp/work/Notes.txt", OpenRead, Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Remove("/tmp/work/Notes.txt", Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Close(&table, writer) == 0);
    REQUIRE(ReadAll("/tmp/work/Notes.txt") == "hello tmp");
    REQUIRE(FeatherOS::Files::Open(&table, "/tmp/work/notes.txt", OpenRead, Root()) ==
            FeatherOS::User::SyscallErrorNotFound);

    const uint64_t appender =
        FeatherOS::Files::Open(&table, "/tmp/work/Notes.txt", OpenWrite | OpenAppend, Root());
    REQUIRE(FeatherOS::Files::Write(&table, appender, "!", 1) == 1);
    REQUIRE(FeatherOS::Files::Close(&table, appender) == 0);
    const uint64_t truncator =
        FeatherOS::Files::Open(&table, "/tmp/work/Notes.txt", OpenWrite | OpenTruncate, Root());
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, truncator, &status) == 0);
    REQUIRE(status.size == 0);
    REQUIRE_FALSE(status.read_only);
    REQUIRE(FeatherOS::Files::Close(&table, truncator) == 0);

    REQUIRE(List("/tmp") == std::vector<std::string>{"work/"});
    REQUIRE(List("/tmp/work") == std::vector<std::string>{"Notes.txt"});
    REQUIRE(FeatherOS::Files::RemoveDirectory("/tmp/work", Root()) ==
            FeatherOS::User::SyscallErrorNotEmpty);
    REQUIRE(FeatherOS::Files::Remove("/tmp/work/Notes.txt", Root()) == 0);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/tmp/work", Root()) == 0);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/tmp", Root()) == FeatherOS::User::SyscallErrorBusy);

    const uint64_t open_file =
        FeatherOS::Files::Open(&table, "/tmp/a.txt", OpenWrite | OpenCreate, Root());
    REQUIRE(FeatherOS::Files::Rename("/tmp/a.txt", "/tmp/b.txt", Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Close(&table, open_file) == 0);
    REQUIRE(FeatherOS::Files::Rename("/tmp/a.txt", "/tmp/b.txt", Root()) == 0);
    REQUIRE(List("/tmp") == std::vector<std::string>{"b.txt"});
}

TEST_CASE("/tmp holds 200-byte names and paths near PATH_MAX, listed whole")
{
    namespace User = FeatherOS::User;
    FeatherOS::Tmpfs::Reset();
    const std::string name(200, 'n');
    std::string path = "/tmp";
    for (int level = 0; level < 4; ++level)
    {
        path += "/" + name;
        REQUIRE(FeatherOS::Files::MakeDirectory(path.c_str(), Root()) == 0);
    }
    const std::string directory = path;
    path += "/" + name;
    REQUIRE(path.size() == 1009);
    FeatherOS::Files::Table table{};
    const uint64_t file =
        FeatherOS::Files::Open(&table, path.c_str(), OpenWrite | OpenCreate | OpenTruncate, Root());
    REQUIRE_FALSE(User::IsSyscallError(file));
    REQUIRE(FeatherOS::Files::Write(&table, file, "far", 3) == 3);
    FeatherOS::Files::CloseAll(&table);
    REQUIRE(ReadAll(path.c_str()) == "far");
    REQUIRE(List(directory.c_str()) == std::vector<std::string>{name});

    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat(path.c_str(), &status, Root()) == 0);
    // The kernel's own caller has no file mask, so the node keeps the 0666 that open asks for.
    REQUIRE(status.mode == (User::ModeRegular | 0666));
    REQUIRE(status.size == 3);
    REQUIRE(status.link_count == 1);
    User::DirectoryEntry entry{};
    REQUIRE(FeatherOS::Files::ReadDirectory(directory.c_str(), 0, &entry, Root()) == 0);
    REQUIRE(std::string(entry.name) == name);
    REQUIRE(entry.node == status.node);
    REQUIRE(entry.type == User::ModeRegular >> User::EntryTypeShift);
    REQUIRE(entry.size == 3);
    REQUIRE(FeatherOS::Files::Stat(directory.c_str(), &status, Root()) == 0);
    REQUIRE(status.mode == (User::ModeDirectory | 0777));
    // Five more characters would pass PATH_MAX.
    REQUIRE(FeatherOS::Files::MakeDirectory((path.substr(0, 1004) + "/xxxxxxxxxxxxxxx").c_str(),
                                            Root()) != 0);
    FeatherOS::Tmpfs::Reset();
}

TEST_CASE("the virtual filesystems report fixed modes, and mount points their roots' nodes")
{
    namespace User = FeatherOS::User;
    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/dev/null", &status, Root()) == 0);
    REQUIRE(status.mode == (User::ModeCharacterDevice | 0666));
    REQUIRE(status.node != 0);
    const uint64_t dev_device = status.device;
    REQUIRE(dev_device != 0);
    REQUIRE(FeatherOS::Files::Stat("/dev/zero", &status, Root()) == 0);
    REQUIRE(status.device == dev_device);
    REQUIRE(FeatherOS::Files::Stat("/proc", &status, Root()) == 0);
    REQUIRE(status.mode == (User::ModeDirectory | 0555));
    REQUIRE(status.device != dev_device);
    REQUIRE(FeatherOS::Files::Stat("/proc/mounts", &status, Root()) == 0);
    REQUIRE(status.mode == (User::ModeRegular | 0444));
    REQUIRE(FeatherOS::Files::Stat("/tmp", &status, Root()) == 0);
    REQUIRE(status.mode == (User::ModeDirectory | 01777));

    std::map<std::string, uint64_t> nodes;
    User::DirectoryEntry entry{};
    for (uint64_t index = 0; FeatherOS::Files::ReadDirectory("/", index, &entry, Root()) == 0;
         ++index)
    {
        nodes[entry.name] = entry.node;
    }
    for (const char* point : {"dev", "proc", "tmp", "etc"})
    {
        REQUIRE(FeatherOS::Files::Stat((std::string("/") + point).c_str(), &status, Root()) == 0);
        REQUIRE(nodes.at(point) == status.node);
    }
    REQUIRE(FeatherOS::Files::ReadDirectory("/dev", 0, &entry, Root()) == 0);
    REQUIRE(std::string(entry.name) == "null");
    REQUIRE(entry.type == User::ModeCharacterDevice >> User::EntryTypeShift);
    REQUIRE(FeatherOS::Files::Stat("/dev/null", &status, Root()) == 0);
    REQUIRE(entry.node == status.node);
}

TEST_CASE("Spawn reads program files in pieces and keeps them from changing meanwhile")
{
    FeatherOS::Tmpfs::Reset();
    FeatherOS::Files::Table table{};
    std::string contents(5000, 'p');
    contents[4000] = 'q';
    const uint64_t writer =
        FeatherOS::Files::Open(&table, "/tmp/tool", OpenWrite | OpenCreate, Root());
    REQUIRE(FeatherOS::Files::Write(&table, writer, contents.data(), contents.size()) ==
            contents.size());
    {
        FeatherOS::Files::ProgramFile program;
        REQUIRE(program.Open("/tmp/tool", Root()) == FeatherOS::User::SyscallErrorBusy);
    }
    REQUIRE(FeatherOS::Files::Close(&table, writer) == 0);
    {
        FeatherOS::Files::ProgramFile program;
        REQUIRE(program.Open("/tmp/tool", Root()) == 0);
        REQUIRE(program.Size() == contents.size());
        char piece[3] = {};
        REQUIRE(program.ReadAt(3999, piece, sizeof(piece)));
        REQUIRE(std::string(piece, sizeof(piece)) == "pqp");
        REQUIRE(program.ReadAt(0, piece, sizeof(piece)));
        REQUIRE(std::string(piece, sizeof(piece)) == "ppp");
        REQUIRE_FALSE(program.ReadAt(contents.size() - 1, piece, sizeof(piece)));
        REQUIRE(FeatherOS::Files::Remove("/tmp/tool", Root()) == FeatherOS::User::SyscallErrorBusy);
        REQUIRE(FeatherOS::User::IsSyscallError(
            FeatherOS::Files::Open(&table, "/tmp/tool", OpenWrite, Root())));
    }
    REQUIRE(FeatherOS::Files::Remove("/tmp/tool", Root()) == 0);

    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(
        FeatherOS::Files::Open(&table, "/tmp/empty", OpenWrite | OpenCreate, Root())));
    FeatherOS::Files::CloseAll(&table);
    FeatherOS::Files::ProgramFile program;
    REQUIRE(program.Open("/tmp/empty", Root()) == FeatherOS::User::SyscallErrorNotExecutable);
    REQUIRE(program.Open("/tmp/missing", Root()) == FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(program.Open("/tmp", Root()) == FeatherOS::User::SyscallErrorIsDirectory);
    REQUIRE(program.Open("/dev/zero", Root()) == FeatherOS::User::SyscallErrorNotExecutable);
    REQUIRE(program.Size() == 0);
}

TEST_CASE("/dev devices read, take writes, and cannot be created or removed")
{
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    REQUIRE(List("/dev") == std::vector<std::string>{"null", "zero", "random", "urandom", "tty",
                                                     "ptmx", "mouse", "audio", "kmsg", "pts/"});
    const uint64_t null_device =
        FeatherOS::Files::Open(&table, "/dev/null", OpenRead | OpenWrite | OpenTruncate, Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(null_device));
    char buffer[32];
    REQUIRE(FeatherOS::Files::Write(&table, null_device, "discarded", 9) == 9);
    REQUIRE(FeatherOS::Files::Read(&table, null_device, buffer, sizeof(buffer)) == 0);
    REQUIRE(FeatherOS::Files::Seek(&table, null_device, 100, FeatherOS::User::SeekFromStart) ==
            100);

    const uint64_t zero = FeatherOS::Files::Open(&table, "/dev/zero", OpenRead, Root());
    std::memset(buffer, 0x55, sizeof(buffer));
    REQUIRE(FeatherOS::Files::Read(&table, zero, buffer, sizeof(buffer)) == sizeof(buffer));
    REQUIRE(std::all_of(buffer, buffer + sizeof(buffer), [](char byte) { return byte == 0; }));

    const uint64_t random = FeatherOS::Files::Open(&table, "/dev/random", OpenRead, Root());
    char first[16];
    char second[16];
    REQUIRE(FeatherOS::Files::Read(&table, random, first, sizeof(first)) == sizeof(first));
    REQUIRE(FeatherOS::Files::Read(&table, random, second, sizeof(second)) == sizeof(second));
    REQUIRE(std::memcmp(first, second, sizeof(first)) != 0);

    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/dev/zero", &status, Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Device);
    REQUIRE_FALSE(status.read_only);
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, random, &status) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Device);
    REQUIRE(FeatherOS::Files::Stat("/dev", &status, Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Directory);
    REQUIRE(status.read_only);
    REQUIRE(FeatherOS::Files::Open(&table, "/dev/new", OpenWrite | OpenCreate, Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Remove("/dev/null", Root()) == FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::MakeDirectory("/dev/sub", Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/dev", Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("/dev/tty opens the controlling terminal, and terminal descriptors name their terminal")
{
    TestTerminalDevice device;
    FeatherOS::Terminals::Terminal console(device.Device());
    FeatherOS::Terminals::Terminal controlling(device.Device());
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, &console);
    FeatherOS::Terminals::Terminal* found = nullptr;
    REQUIRE(FeatherOS::Files::FindTerminal(&table, 2, &found) == 0);
    REQUIRE(found == &console);

    REQUIRE(FeatherOS::Files::Open(&table, "/dev/tty", OpenRead | OpenWrite, Root()) ==
            FeatherOS::User::SyscallErrorNoDevice);
    const uint64_t tty =
        FeatherOS::Files::Open(&table, "/dev/tty", OpenRead | OpenWrite, Root(), &controlling);
    REQUIRE(tty == 3);
    REQUIRE(FeatherOS::Files::KindOf(&table, tty) == FeatherOS::Files::Kind::Terminal);
    REQUIRE(FeatherOS::Files::FindTerminal(&table, tty, &found) == 0);
    REQUIRE(found == &controlling);
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, tty, &status) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Terminal);
    REQUIRE(FeatherOS::Files::Seek(&table, tty, 0, FeatherOS::User::SeekFromStart) ==
            FeatherOS::User::SyscallErrorNotSeekable);
    REQUIRE(FeatherOS::Files::StatusFlags(&table, tty, true, FeatherOS::User::OpenNonBlocking) ==
            FeatherOS::User::SyscallErrorInvalidArgument);

    FeatherOS::Files::Table child{};
    FeatherOS::Files::Inherit(&child, &table);
    REQUIRE(FeatherOS::Files::Close(&table, tty) == 0);
    REQUIRE(FeatherOS::Files::FindTerminal(&child, tty, &found) == 0);
    REQUIRE(found == &controlling);

    const uint64_t null_device = FeatherOS::Files::Open(&table, "/dev/null", OpenRead, Root());
    REQUIRE(FeatherOS::Files::FindTerminal(&table, null_device, &found) ==
            FeatherOS::User::SyscallErrorNotTerminal);
    REQUIRE(FeatherOS::Files::FindTerminal(&table, 20, &found) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
    FeatherOS::Files::CloseAll(&child);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("/dev/ttyN opens a virtual console's terminal")
{
    TestTerminalDevice device;
    FeatherOS::Terminals::Terminal first(device.Device());
    FeatherOS::Terminals::Terminal second(device.Device());
    FeatherOS::Terminals::Terminal* const consoles[] = {&first, &second};
    FeatherOS::Devices::SetConsoles(consoles, 2);
    REQUIRE(List("/dev") == std::vector<std::string>{"null", "zero", "random", "urandom", "tty",
                                                     "ptmx", "mouse", "audio", "kmsg", "tty1", "tty2",
                                                     "pts/"});
    FeatherOS::Files::Table table{};
    const uint64_t opened =
        FeatherOS::Files::Open(&table, "/dev/tty2", OpenRead | OpenWrite, Root());
    REQUIRE(opened == 0);
    REQUIRE(FeatherOS::Files::KindOf(&table, opened) == FeatherOS::Files::Kind::Terminal);
    FeatherOS::Terminals::Terminal* found = nullptr;
    REQUIRE(FeatherOS::Files::FindTerminal(&table, opened, &found) == 0);
    REQUIRE(found == &second);
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/dev/tty1", &status, Root()) == 0);
    for (const char* missing : {"/dev/tty0", "/dev/tty3", "/dev/tty12", "/dev/ttyx"})
    {
        REQUIRE(FeatherOS::Files::Open(&table, missing, OpenRead, Root()) ==
                FeatherOS::User::SyscallErrorNotFound);
    }
    FeatherOS::Files::CloseAll(&table);
    FeatherOS::Devices::SetConsoles(nullptr, 0);
    REQUIRE(List("/dev") == std::vector<std::string>{"null", "zero", "random", "urandom", "tty",
                                                     "ptmx", "mouse", "audio", "kmsg", "pts/"});
}

TEST_CASE("/dev/mouse reads whole pointer events from its own cursor and discards writes")
{
    namespace Pointer = FeatherOS::Input::Pointer;
    namespace User = FeatherOS::User;
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t blocking = FeatherOS::Files::Open(&table, "/dev/mouse", OpenRead, Root());
    const uint64_t nonblocking = FeatherOS::Files::Open(
        &table, "/dev/mouse", OpenRead | OpenWrite | User::OpenNonBlocking, Root());
    const uint64_t write_only = FeatherOS::Files::Open(&table, "/dev/mouse", OpenWrite, Root());
    REQUIRE_FALSE(User::IsSyscallError(blocking));
    REQUIRE_FALSE(User::IsSyscallError(nonblocking));
    REQUIRE_FALSE(User::IsSyscallError(write_only));
    REQUIRE(FeatherOS::Files::KindOf(&table, blocking) == FeatherOS::Files::Kind::PointerEvents);

    User::InputEvent events[4];
    REQUIRE(FeatherOS::Files::Read(&table, nonblocking, events, sizeof(events)) ==
            User::SyscallErrorWouldBlock);
    REQUIRE(FeatherOS::Files::PollEvents(&table, nonblocking) == User::PollWritable);
    const User::InputEvent report[] = {{0, 0, User::InputEventRelative, User::InputRelativeX, 4},
                                       {0, 0, User::InputEventSync, User::InputSyncReport, 0}};
    Pointer::Submit(report, 2);
    REQUIRE(FeatherOS::Files::PollEvents(&table, nonblocking) ==
            (User::PollReadable | User::PollWritable));
    REQUIRE(FeatherOS::Files::PollEvents(&table, blocking) == User::PollReadable);
    REQUIRE(FeatherOS::Files::Read(&table, nonblocking, events, 10) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Read(&table, nonblocking, events, sizeof(events)) ==
            2 * sizeof(User::InputEvent));
    REQUIRE(events[0].value == 4);
    REQUIRE(FeatherOS::Files::PollEvents(&table, nonblocking) == User::PollWritable);
    // The other open file has its own cursor.
    REQUIRE(FeatherOS::Files::Read(&table, blocking, events, sizeof(User::InputEvent)) ==
            sizeof(User::InputEvent));
    REQUIRE(FeatherOS::Files::Read(&table, write_only, events, sizeof(events)) ==
            User::SyscallErrorBadDescriptor);

    REQUIRE(FeatherOS::Files::Write(&table, nonblocking, "ignored", 7) == 7);
    REQUIRE(FeatherOS::Files::Write(&table, blocking, "ignored", 7) ==
            User::SyscallErrorBadDescriptor);
    REQUIRE(FeatherOS::Files::Seek(&table, blocking, 0, User::SeekFromStart) ==
            User::SyscallErrorNotSeekable);
    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, blocking, &status) == 0);
    REQUIRE(status.type == User::FileType::Device);
    REQUIRE(FeatherOS::Files::Stat("/dev/mouse", &status, Root()) == 0);
    REQUIRE(status.type == User::FileType::Device);
    const uint64_t copy = FeatherOS::Files::Duplicate(&table, nonblocking, 0, 0);
    REQUIRE_FALSE(User::IsSyscallError(copy));
    REQUIRE(FeatherOS::Files::Close(&table, nonblocking) == 0);
    REQUIRE(FeatherOS::Files::Read(&table, copy, events, sizeof(events)) ==
            User::SyscallErrorWouldBlock);
    FeatherOS::Files::CloseAll(&table);
}

namespace
{

int framebuffer_releases = 0;
const void* last_released = nullptr;

void CountRelease(const void* owner)
{
    ++framebuffer_releases;
    last_released = owner;
}

struct FramebufferDevice
{
    FramebufferDevice()
    {
        framebuffer_releases = 0;
        last_released = nullptr;
        FeatherOS::Devices::SetFramebuffer(true);
        FeatherOS::Files::SetFramebufferRelease(CountRelease);
    }
    ~FramebufferDevice()
    {
        FeatherOS::Devices::SetFramebuffer(false);
        FeatherOS::Files::SetFramebufferRelease(nullptr);
    }
    FramebufferDevice(const FramebufferDevice&) = delete;
    FramebufferDevice& operator=(const FramebufferDevice&) = delete;
};

} // namespace

TEST_CASE("/dev/fb0 exists only with a framebuffer, and is listed before the consoles")
{
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead | OpenWrite, Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    {
        TestTerminalDevice device;
        FeatherOS::Terminals::Terminal first(device.Device());
        FeatherOS::Terminals::Terminal second(device.Device());
        FeatherOS::Terminals::Terminal* const consoles[] = {&first, &second};
        FeatherOS::Devices::SetConsoles(consoles, 2);
        const FramebufferDevice framebuffer;
        REQUIRE(List("/dev") == std::vector<std::string>{"null", "zero", "random", "urandom", "tty",
                                                         "ptmx", "mouse", "audio", "kmsg", "fb0", "tty1",
                                                         "tty2", "pts/"});
        const uint64_t opened = FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead, Root());
        REQUIRE_FALSE(FeatherOS::User::IsSyscallError(opened));
        REQUIRE(FeatherOS::Files::KindOf(&table, opened) == FeatherOS::Files::Kind::Framebuffer);
        FeatherOS::Terminals::Terminal* found = nullptr;
        REQUIRE(FeatherOS::Files::FindTerminal(&table, opened, &found) ==
                FeatherOS::User::SyscallErrorNotTerminal);
        const uint64_t terminal = FeatherOS::Files::Open(&table, "/dev/tty2", OpenRead, Root());
        REQUIRE(FeatherOS::Files::KindOf(&table, terminal) == FeatherOS::Files::Kind::Terminal);
        FeatherOS::Files::CloseAll(&table);
        FeatherOS::Devices::SetConsoles(nullptr, 0);
    }
    REQUIRE(List("/dev") == std::vector<std::string>{"null", "zero", "random", "urandom", "tty",
                                                     "ptmx", "mouse", "audio", "kmsg", "pts/"});
    REQUIRE(FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead, Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
}

TEST_CASE("pin T15: the framebuffer is refused, other devices pass")
{
    const FramebufferDevice framebuffer;
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::OpenConsole(&table, nullptr));
    const uint64_t pins = FeatherOS::Files::PinnedCount();
    const uint64_t screen =
        FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead | OpenWrite, Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(screen));
    FeatherOS::Files::OpenFile* file = nullptr;
    REQUIRE(FeatherOS::Files::Pin(&table, screen, &file) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::PinnedCount() == pins);
    const uint64_t mouse = FeatherOS::Files::Open(&table, "/dev/mouse", OpenRead, Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(mouse));
    REQUIRE(FeatherOS::Files::Pin(&table, mouse, &file) == 0);
    FeatherOS::Files::Unpin(file);
    REQUIRE(FeatherOS::Files::PinnedCount() == pins);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("the framebuffer's open file releases once, when its last reference goes")
{
    const FramebufferDevice framebuffer;
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::OpenConsole(&table, nullptr));
    const uint64_t first = FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead | OpenWrite, Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(first));
    REQUIRE((FeatherOS::Files::DescriptorFlags(&table, first, false, 0) &
             FeatherOS::User::DescriptorCloseOnExec) != 0);

    const uint64_t second = FeatherOS::Files::Duplicate(&table, first, 0, 0);
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(second));
    REQUIRE(FeatherOS::Files::Close(&table, first) == 0);
    REQUIRE(framebuffer_releases == 0);
    const void* owner = nullptr;
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, second, &owner) == 0);
    REQUIRE(owner != nullptr);
    REQUIRE(FeatherOS::Files::Close(&table, second) == 0);
    REQUIRE(framebuffer_releases == 0);
    FeatherOS::Files::DropFramebuffer(owner);
    REQUIRE(framebuffer_releases == 1);
    REQUIRE(last_released == owner);

    const uint64_t third = FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead, Root());
    const uint64_t fourth = FeatherOS::Files::Duplicate(&table, third, 0, 0);
    const uint64_t fifth = FeatherOS::Files::Duplicate(&table, third, 0, 0);
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, fifth, &owner) == 0);
    REQUIRE(FeatherOS::Files::Close(&table, fourth) == 0);
    FeatherOS::Files::DropFramebuffer(owner);
    REQUIRE(framebuffer_releases == 1);
    FeatherOS::Files::CloseAll(&table);
    REQUIRE(framebuffer_releases == 2);
    REQUIRE(last_released == owner);
}

TEST_CASE("a duplicate that replaces the last descriptor of a framebuffer file releases it")
{
    const FramebufferDevice framebuffer;
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::OpenConsole(&table, nullptr));
    const uint64_t opened = FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead, Root());
    REQUIRE(FeatherOS::Files::Duplicate(&table, 1, opened, FeatherOS::User::DuplicateExact) ==
            opened);
    REQUIRE(framebuffer_releases == 1);
    FeatherOS::Files::CloseAll(&table);
    REQUIRE(framebuffer_releases == 1);
}

TEST_CASE("a child never inherits the framebuffer's file, even without close-on-exec")
{
    const FramebufferDevice framebuffer;
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::OpenConsole(&table, nullptr));
    const uint64_t opened = FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead, Root());
    REQUIRE(FeatherOS::Files::DescriptorFlags(&table, opened, true, 0) == 0);
    const uint64_t file = FeatherOS::Files::Open(&table, "/tmp/fb-file.txt",
                                                 OpenRead | OpenWrite | OpenCreate, Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(file));

    FeatherOS::Files::Table child{};
    REQUIRE(FeatherOS::Files::Inherit(&child, &table));
    REQUIRE(FeatherOS::Files::KindOf(&child, opened) == FeatherOS::Files::Kind::None);
    REQUIRE(FeatherOS::Files::KindOf(&child, file) == FeatherOS::Files::Kind::File);
    FeatherOS::Files::CloseAll(&child);
    REQUIRE(framebuffer_releases == 0);
    FeatherOS::Files::CloseAll(&table);
    REQUIRE(framebuffer_releases == 1);
    REQUIRE(FeatherOS::Files::Remove("/tmp/fb-file.txt", Root()) == 0);
}

TEST_CASE("the framebuffer's file cannot be read, written or sought, and is a character device")
{
    const FramebufferDevice framebuffer;
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::OpenConsole(&table, nullptr));
    const uint64_t opened =
        FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead | OpenWrite, Root());
    char buffer[8];
    REQUIRE(FeatherOS::Files::Read(&table, opened, buffer, sizeof(buffer)) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Write(&table, opened, buffer, sizeof(buffer)) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Seek(&table, opened, 0, FeatherOS::User::SeekFromStart) ==
            FeatherOS::User::SyscallErrorNotSeekable);
    REQUIRE(FeatherOS::Files::PollEvents(&table, opened) == 0);
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, opened, &status) == 0);
    REQUIRE((status.mode & FeatherOS::User::ModeTypeMask) == FeatherOS::User::ModeCharacterDevice);
    REQUIRE(status.type == FeatherOS::User::FileType::Device);

    const void* owner = nullptr;
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, 1, &owner) ==
            FeatherOS::User::SyscallErrorNotTerminal);
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, 99, &owner) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
    const uint64_t file = FeatherOS::Files::Open(&table, "/tmp/fb-file.txt",
                                                 OpenRead | OpenWrite | OpenCreate, Root());
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, file, &owner) ==
            FeatherOS::User::SyscallErrorNotTerminal);
    FeatherOS::Files::CloseAll(&table);
    REQUIRE(framebuffer_releases == 1);
    REQUIRE(FeatherOS::Files::Remove("/tmp/fb-file.txt", Root()) == 0);
}

TEST_CASE("the framebuffer's file honors O_NONBLOCK from open and from F_SETFL, and reports it")
{
    const FramebufferDevice framebuffer;
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::OpenConsole(&table, nullptr));
    constexpr uint64_t NonBlocking = FeatherOS::User::OpenNonBlocking;
    const uint64_t plain = FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead | OpenWrite, Root());
    const uint64_t flagged =
        FeatherOS::Files::Open(&table, "/dev/fb0", OpenRead | OpenWrite | NonBlocking, Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(plain));
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(flagged));
    REQUIRE((FeatherOS::Files::StatusFlags(&table, plain, false, 0) & NonBlocking) == 0);
    REQUIRE((FeatherOS::Files::StatusFlags(&table, flagged, false, 0) & NonBlocking) != 0);

    const void* owner = nullptr;
    bool nonblocking = true;
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, plain, &owner, &nonblocking) == 0);
    REQUIRE_FALSE(nonblocking);
    FeatherOS::Files::DropFramebuffer(owner);

    const uint64_t flags = FeatherOS::Files::StatusFlags(&table, plain, false, 0);
    REQUIRE((FeatherOS::Files::StatusFlags(&table, plain, true, flags | NonBlocking) &
             NonBlocking) != 0);
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, plain, &owner, &nonblocking) == 0);
    REQUIRE(nonblocking);
    FeatherOS::Files::DropFramebuffer(owner);
    REQUIRE((FeatherOS::Files::StatusFlags(&table, plain, true, flags) & NonBlocking) == 0);
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, plain, &owner, &nonblocking) == 0);
    REQUIRE_FALSE(nonblocking);
    FeatherOS::Files::DropFramebuffer(owner);

    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, flagged, &owner, &nonblocking) == 0);
    REQUIRE(nonblocking);
    FeatherOS::Files::DropFramebuffer(owner);
    REQUIRE(FeatherOS::Files::HoldFramebuffer(&table, flagged, &owner) == 0);
    FeatherOS::Files::DropFramebuffer(owner);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("/proc lists processes and generates their status and meminfo")
{
    UseFakeProcesses();
    REQUIRE(List("/proc") ==
            std::vector<std::string>{"meminfo", "stat", "mounts", "usb", "kmsg", "partitions",
                                     "fsstat", "diskstats", "netstat", "accounts", "power", "acpi",
                                     "battery", "perf", "entropy", "clock", "crashes", "1/", "4/",
                                     "12/"});
    REQUIRE(List("/proc/4") == std::vector<std::string>{"status", "maps", "view"});
    REQUIRE(ReadAll("/proc/12/status") ==
            "Name:\tshell\nState:\tR (running)\nPid:\t12\nPPid:\t1\nPgid:\t4\nPages:\t37\nPeakPages:\t0\n"
            "ObjectPages:\t5\nPageLimit:\t1024\nOpenFiles:\t2\nCpuTimeMs:\t120\nLastCpu:\t3\n"
            "StartTimeMs:\t1500\nThreads:\t3\n"
            "Uid:\t1000\t0\t0\nGid:\t100\t7\t7\nGroups:\t100 4000000000\nRights:\t0xa5c\n"
            "Confined:\t0\nSetId:\t1\nViewOrigin:\t0\n");
    REQUIRE(ReadAll("/proc/1/status") ==
            "Name:\tinit\nState:\tS (sleeping)\nPid:\t1\nPPid:\t0\nPgid:\t1\nPages:\t37\nPeakPages:\t0\n"
            "ObjectPages:\t5\nPageLimit:\t1024\nOpenFiles:\t2\nCpuTimeMs:\t10\nLastCpu:\t3\n"
            "StartTimeMs:\t1500\nThreads:\t3\n"
            "Uid:\t0\t0\t0\nGid:\t0\t0\t0\nGroups:\t\nRights:\t0xfff\nConfined:\t0\nSetId:\t0\n"
            "ViewOrigin:\t0\n");
    REQUIRE(ReadAll("/proc/4/status") ==
            "Name:\tshell\nState:\tS (sleeping)\nPid:\t4\nPPid:\t1\nPgid:\t4\nPages:\t37\nPeakPages:\t0\n"
            "ObjectPages:\t5\nPageLimit:\t1024\nOpenFiles:\t2\nCpuTimeMs:\t40\nLastCpu:\t3\n"
            "StartTimeMs:\t1500\nThreads:\t3\n"
            "Uid:\t1000\t1000\t1000\nGid:\t100\t100\t100\nGroups:\t\nRights:\t0x0\n"
            "Confined:\t1\nSetId:\t0\nViewOrigin:\t4\n");
    REQUIRE(ReadAll("/proc/stat") ==
            "UptimeMs:\t61000\nCpus:\t2\nCredentials:\t9\nCpu0BusyMs:\t700\nCpu1BusyMs:\t30\n");
    REQUIRE(ReadAll("/proc/meminfo") ==
            "MemTotal:\t262144 kB\nMemFree:\t204800 kB\nKernelHeap:\t64 kB\nTmp:\t0 kB\n"
            "Cached:\t12 kB\nShared:\t20 kB\n");
    REQUIRE(FeatherOS::VFS::IsDirectory("/proc/1"));
    REQUIRE_FALSE(FeatherOS::VFS::IsDirectory("/proc/2"));
    REQUIRE_FALSE(FeatherOS::VFS::IsDirectory("/proc/01"));

    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/proc/1/status", &status, Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Regular);
    REQUIRE(status.read_only);
    REQUIRE(status.size == ReadAll("/proc/1/status").size());
    REQUIRE(FeatherOS::Files::Open(&table, "/proc/2/status", OpenRead, Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Open(&table, "/proc/meminfo", OpenWrite, Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Open(&table, "/proc/new", OpenWrite | OpenCreate, Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Remove("/proc/meminfo", Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    const uint64_t reader = FeatherOS::Files::Open(&table, "/proc/4/status", OpenRead, Root());
    char text[16] = {};
    REQUIRE(FeatherOS::Files::Read(&table, reader, text, 10) == 10);
    REQUIRE(std::string(text) == "Name:\tshel");
    REQUIRE(FeatherOS::Files::Close(&table, reader) == 0);
}

TEST_CASE("/proc status shows the rights checks see, with the ids of each kind")
{
    namespace Security = FeatherOS::Security;
    namespace User = FeatherOS::User;
    Security::Fields fields{};
    fields.real_user = 1000;
    fields.user = 1001;
    fields.saved_user = 1002;
    fields.real_group = 200;
    fields.group = 201;
    fields.saved_group = 202;
    fields.group_count = 2;
    fields.groups[0] = 5;
    fields.groups[1] = 6;
    fields.permitted = User::RightSignal | User::RightPower | User::RightMount;
    fields.base = User::RightSignal | User::RightIpc;
    const Security::Snapshot credentials(Security::Create(fields));
    REQUIRE(credentials);
    // Effective uid not 0: permitted & base, not permitted.
    REQUIRE(credentials->rights == User::RightSignal);

    FeatherOS::Procfs::ProcessStatus status = {};
    FeatherOS::Procfs::SetCredentials(&status, *credentials);
    CHECK(status.real_user == 1000);
    CHECK(status.user == 1001);
    CHECK(status.saved_user == 1002);
    CHECK(status.real_group == 200);
    CHECK(status.effective_group == 201);
    CHECK(status.saved_group == 202);
    CHECK(status.group_count == 2);
    CHECK(status.groups[0] == 5);
    CHECK(status.groups[1] == 6);
    CHECK(status.rights == User::RightSignal);
    CHECK_FALSE(status.confined);
    CHECK_FALSE(status.set_id);

    fields.flags = User::CredentialSetId;
    const Security::Snapshot set_id(Security::Create(fields));
    REQUIRE(set_id);
    FeatherOS::Procfs::SetCredentials(&status, *set_id);
    CHECK(status.set_id);
    fields.flags = 0;

    // Uid 0 sees all of permitted.
    fields.user = 0;
    const Security::Snapshot root(Security::Create(fields));
    REQUIRE(root);
    FeatherOS::Procfs::SetCredentials(&status, *root);
    CHECK(status.rights == (User::RightSignal | User::RightPower | User::RightMount));
}

namespace
{

bool FakeProcessMaps(uint64_t process_id, FeatherOS::Procfs::MapEntry* entries, uint32_t capacity,
                     uint32_t* count)
{
    using FeatherOS::Procfs::MapEntry;
    using FeatherOS::Procfs::MapKind;
    if (process_id != 4 || capacity < 6)
    {
        return false;
    }
    const MapEntry fake[] = {
        {0x400000, 0x403000, 0, MapKind::Image, true, true},
        {0x403000, 0x405000, 0, MapKind::Heap, true, false},
        {0x200000000000, 0x200000002000, 0, MapKind::Anonymous, true, false},
        {0x200000002000, 0x200000006000, 8, MapKind::Object, false, false},
        {0x6fffffff0000, 0x700000000000, 0, MapKind::Stack, true, false},
        {0x700000100000 - 0x3f000, 0x700000100000, 0, MapKind::Stack, true, false},
    };
    for (uint32_t index = 0; index < 6; ++index)
    {
        entries[index] = fake[index];
    }
    *count = 6;
    return true;
}

size_t FakePartitions(char* buffer, size_t capacity)
{
    constexpr std::string_view Text = "vda 1024 512 virtio\nvda1 512 512 ext4\n";
    const size_t length = std::min(Text.size(), capacity - 1);
    std::copy(Text.begin(), Text.begin() + static_cast<std::ptrdiff_t>(length), buffer);
    buffer[length] = '\0';
    return length;
}

} // namespace

TEST_CASE("/proc/<pid>/maps has a line per range and stats as empty")
{
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, nullptr,
                                  FakeProcessMaps});
    REQUIRE(ReadAll("/proc/4/maps") == "0000000000400000-0000000000403000 rwx image\n"
                                       "0000000000403000-0000000000405000 rw- heap\n"
                                       "0000200000000000-0000200000002000 rw- anonymous\n"
                                       "0000200000002000-0000200000006000 r-- object 8\n"
                                       "00006fffffff0000-0000700000000000 rw- stack\n"
                                       "00007000000c1000-0000700000100000 rw- stack\n");
    REQUIRE(List("/proc/4") == std::vector<std::string>{"status", "maps", "view"});
    REQUIRE_FALSE(FeatherOS::VFS::IsDirectory("/proc/4/maps"));

    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/proc/4/maps", &status, Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Regular);
    REQUIRE(status.read_only);
    REQUIRE(status.size == 0);
    const uint64_t reader = FeatherOS::Files::Open(&table, "/proc/4/maps", OpenRead, Root());
    char text[16] = {};
    REQUIRE(FeatherOS::Files::Read(&table, reader, text, 15) == 15);
    REQUIRE(std::string(text) == "000000000040000");
    REQUIRE(FeatherOS::Files::Close(&table, reader) == 0);
    REQUIRE(FeatherOS::Files::Open(&table, "/proc/4/maps", OpenWrite, Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    // A process the source does not know has no file.
    REQUIRE(FeatherOS::Files::Open(&table, "/proc/1/maps", OpenRead, Root()) ==
            FeatherOS::User::SyscallErrorNotFound);

    FeatherOS::Procfs::SetSource(
        {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus, FakeSystemStatus, FakeMountAt});
    REQUIRE(ReadAll("/proc/4/maps").empty());
    UseFakeProcesses();
}

TEST_CASE("/proc/partitions is what the storage layer formats")
{
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, FakePartitions});
    REQUIRE(ReadAll("/proc/partitions") == "vda 1024 512 virtio\nvda1 512 512 ext4\n");
    FeatherOS::Procfs::SetSource(
        {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus, FakeSystemStatus, FakeMountAt});
    REQUIRE(ReadAll("/proc/partitions").empty());
}

namespace
{

size_t FakeDiskStats(char* buffer, size_t capacity)
{
    constexpr std::string_view Text = "vda 512 10 9223372036854775808\nsda 4096 0 1\n";
    const size_t length = std::min(Text.size(), capacity - 1);
    std::copy(Text.begin(), Text.begin() + static_cast<std::ptrdiff_t>(length), buffer);
    buffer[length] = '\0';
    return length;
}

size_t FakeNetworkStats(char* buffer, size_t capacity)
{
    constexpr std::string_view Text = "eth0 1 100 2 300 4 0\n";
    const size_t length = std::min(Text.size(), capacity - 1);
    std::copy(Text.begin(), Text.begin() + static_cast<std::ptrdiff_t>(length), buffer);
    buffer[length] = '\0';
    return length;
}

} // namespace

TEST_CASE("/proc/diskstats and /proc/netstat are what the layers format, and stat as empty")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, nullptr, nullptr,
                                  nullptr, nullptr, FakeDiskStats, FakeNetworkStats});
    REQUIRE(ReadAll("/proc/diskstats") == "vda 512 10 9223372036854775808\nsda 4096 0 1\n");
    REQUIRE(ReadAll("/proc/netstat") == "eth0 1 100 2 300 4 0\n");
    Files::Table table{};
    Files::OpenConsole(&table, nullptr);
    User::FileStatus status{};
    REQUIRE(Files::Stat("/proc/diskstats", &status, Root()) == 0);
    REQUIRE(status.type == User::FileType::Regular);
    REQUIRE(status.read_only);
    REQUIRE(status.size == 0);
    REQUIRE(Files::Open(&table, "/proc/netstat", OpenWrite, Root()) == User::SyscallErrorReadOnly);

    FeatherOS::Procfs::SetSource(
        {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus, FakeSystemStatus, FakeMountAt});
    REQUIRE(ReadAll("/proc/diskstats").empty());
    REQUIRE(ReadAll("/proc/netstat").empty());
    UseFakeProcesses();
}

TEST_CASE("/proc/accounts lists uid 0 first, then each account with something charged, to anyone")
{
    namespace Accounts = FeatherOS::Accounts;
    namespace User = FeatherOS::User;
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, nullptr, nullptr,
                                  nullptr, nullptr, nullptr, nullptr, nullptr, Accounts::Format});
    Accounts::Reset();
    REQUIRE(ReadAll("/proc/accounts") == "0 0 0 0\n");

    const Accounts::Payer user{1000, false, false};
    const Accounts::Payer other{1001, false, false};
    REQUIRE(Accounts::Charge(user, Accounts::Resource::Processes, 3));
    REQUIRE(Accounts::Charge(user, Accounts::Resource::UserPages, 40));
    REQUIRE(Accounts::Charge(user, Accounts::Resource::KernelBytes, 5000));
    REQUIRE(Accounts::Charge(other, Accounts::Resource::Processes, 1));
    REQUIRE(Accounts::Charge({0, false, false}, Accounts::Resource::Processes, 2));
    REQUIRE(ReadAll("/proc/accounts") == "0 2 0 0\n1000 3 40 5000\n1001 1 0 0\n");

    Accounts::Uncharge(other, Accounts::Resource::Processes, 1);
    REQUIRE(ReadAll("/proc/accounts") == "0 2 0 0\n1000 3 40 5000\n");

    namespace Files = FeatherOS::Files;
    Files::Table table{};
    Files::OpenConsole(&table, nullptr);
    User::FileStatus status{};
    REQUIRE(Files::Stat("/proc/accounts", &status, Root()) == 0);
    REQUIRE(status.read_only);
    REQUIRE(Files::Open(&table, "/proc/accounts", OpenWrite, Root()) == User::SyscallErrorReadOnly);

    FeatherOS::Procfs::SetSource(
        {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus, FakeSystemStatus, FakeMountAt});
    REQUIRE(ReadAll("/proc/accounts").empty());
    Accounts::Reset();
    UseFakeProcesses();
}

TEST_CASE("/proc/accounts holds the lines of every account at their longest")
{
    namespace Accounts = FeatherOS::Accounts;
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, nullptr, nullptr,
                                  nullptr, nullptr, nullptr, nullptr, nullptr, Accounts::Format});
    Accounts::Reset();
    for (uint32_t user = 4000000001U; user < 4000000001U + Accounts::MaximumUserAccounts; ++user)
    {
        REQUIRE(Accounts::Open(user));
        REQUIRE(Accounts::Charge({user, false, false}, Accounts::Resource::Processes, 1));
    }
    const std::string text = ReadAll("/proc/accounts");
    REQUIRE(std::count(text.begin(), text.end(), '\n') == 33);
    REQUIRE(text.size() < FeatherOS::Procfs::FileCapacity("accounts"));
    Accounts::Reset();
    UseFakeProcesses();
}

TEST_CASE("/proc/kmsg is a snapshot of the kernel log that stats as empty")
{
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr,
                                  FeatherOS::KernelLog::Snapshot});
    FeatherOS::KernelLog::Append("KERN/I: kmsg test first");
    const std::string before = ReadAll("/proc/kmsg");
    REQUIRE(before.size() >= 24);
    REQUIRE(before.substr(before.size() - 24) == "KERN/I: kmsg test first\n");
    FeatherOS::KernelLog::Append("KERN/I: kmsg test second");
    REQUIRE(ReadAll("/proc/kmsg").size() == before.size() + 25);

    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/proc/kmsg", &status, Root()) == 0);
    REQUIRE(status.size == 0);
    REQUIRE(status.read_only);
    const uint64_t reader = FeatherOS::Files::Open(&table, "/proc/kmsg", OpenRead, Root());
    char text[8] = {};
    REQUIRE(FeatherOS::Files::Read(&table, reader, text, 7) == 7);
    REQUIRE(FeatherOS::Files::Close(&table, reader) == 0);
    REQUIRE(FeatherOS::Files::Open(&table, "/proc/kmsg", OpenWrite, Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    UseFakeProcesses();
}

TEST_CASE("/proc/mounts has a line per mount, in mount order")
{
    UseFakeProcesses();
    REQUIRE(ReadAll("/proc/mounts") == "initramfs /system initramfs ro 0 0\nvda1 / fat16 rw 0 0\n");

    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FeatherOS::VFS::DescribeMount});
    const std::string mounts = ReadAll("/proc/mounts");
    for (const char* line :
         {"initramfs /system initramfs ro 0 0\n", "etc /etc tmpfs rw 0 0\n",
          "devfs /dev devfs rw 0 0\n", "procfs /proc procfs ro 0 0\n", "tmp /tmp tmpfs rw 0 0\n"})
    {
        REQUIRE(mounts.find(line) != std::string::npos);
    }
    REQUIRE(mounts.find("devfs") < mounts.find("procfs"));
    UseFakeProcesses();
}

namespace
{

bool FakeVolumeAt(uint32_t index, FeatherOS::Procfs::VolumeStatus* status)
{
    if (index >= 2)
    {
        return false;
    }
    *status = {};
    std::strcpy(status->point, index == 0 ? "/" : "/data");
    status->block_bytes = index == 0 ? 1024 : 4096;
    status->total_blocks = 1000 + index;
    status->free_blocks = 250 + index;
    status->total_nodes = index == 0 ? 512 : 0;
    status->free_nodes = index == 0 ? 100 : 0;
    status->read_only = index == 1;
    return true;
}

bool AwkwardVolumeAt(uint32_t index, FeatherOS::Procfs::VolumeStatus* status)
{
    if (index >= 1)
    {
        return false;
    }
    *status = {};
    std::strcpy(status->point, "/mnt/a b\tc\nd\\e");
    return true;
}

// Six points of 1000 spaces, each 4000 bytes escaped, of which five fit, then a short one.
bool CrowdedVolumeAt(uint32_t index, FeatherOS::Procfs::VolumeStatus* status)
{
    if (index >= 7)
    {
        return false;
    }
    *status = {};
    status->point[0] = '/';
    if (index < 6)
    {
        std::memset(status->point + 1, ' ', 1000);
    }
    else
    {
        std::strcpy(status->point + 1, "last");
    }
    return true;
}

// The fields of the line for point, after it.
std::string FsstatLine(const std::string& text, const std::string& point)
{
    const std::string key = "\n" + point + " ";
    const size_t at = ("\n" + text).find(key);
    if (at == std::string::npos)
    {
        return "";
    }
    const size_t from = at + key.size() - 1;
    return text.substr(from, text.find('\n', from) - from);
}

} // namespace

namespace
{

size_t FakePowerEvents(char* buffer, size_t capacity)
{
    return static_cast<size_t>(std::snprintf(buffer, capacity, "button 3\n"));
}

uint64_t FakeFirmwareTables(uint8_t* buffer, uint64_t capacity)
{
    constexpr uint8_t Tables[] = {'F', 'A', 'C', 'P', 0, 1, 0, 'x'};
    if (buffer != nullptr && capacity >= sizeof(Tables))
    {
        std::memcpy(buffer, Tables, sizeof(Tables));
        return sizeof(Tables);
    }
    return buffer == nullptr ? sizeof(Tables) : 0;
}

} // namespace

TEST_CASE("/proc/power counts presses and /proc/acpi copies the tables (M54.1)")
{
    FeatherOS::Procfs::Source source = {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                        FakeSystemStatus, FakeMountAt};
    source.power_events = FakePowerEvents;
    source.firmware_tables = FakeFirmwareTables;
    FeatherOS::Procfs::SetSource(source);
    REQUIRE(ReadAll("/proc/power") == "button 3\n");
    REQUIRE(ReadAll("/proc/acpi") == std::string("FACP\0\1\0x", 8));

    UseFakeProcesses();
    REQUIRE(ReadAll("/proc/power").empty());
    REQUIRE(ReadAll("/proc/acpi").empty());
}

TEST_CASE("/proc/fsstat has a line per mount with its counts (D22, T10)")
{
    FeatherOS::Procfs::Source source = {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                        FakeSystemStatus, FakeMountAt};
    source.volume_at = FakeVolumeAt;
    FeatherOS::Procfs::SetSource(source);
    REQUIRE(ReadAll("/proc/fsstat") == "/ 1024 1000 250 512 100 rw\n/data 4096 1001 251 0 0 ro\n");
    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat("/proc/fsstat", &info));
    REQUIRE(info.size == 0);

    UseFakeProcesses();
    REQUIRE(ReadAll("/proc/fsstat").empty());
}

TEST_CASE("/proc/fsstat escapes what would split a mount point's line")
{
    FeatherOS::Procfs::Source source = {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                        FakeSystemStatus, FakeMountAt};
    source.volume_at = AwkwardVolumeAt;
    FeatherOS::Procfs::SetSource(source);
    CHECK(ReadAll("/proc/fsstat") == "/mnt/a\\040b\\011c\\012d\\134e 0 0 0 0 0 rw\n");
    UseFakeProcesses();
}

TEST_CASE("/proc/fsstat leaves out a line that does not fit and keeps the others")
{
    FeatherOS::Procfs::Source source = {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                        FakeSystemStatus, FakeMountAt};
    source.volume_at = CrowdedVolumeAt;
    FeatherOS::Procfs::SetSource(source);
    const std::string text = ReadAll("/proc/fsstat");
    CHECK(std::count(text.begin(), text.end(), '\n') == 6);
    CHECK(FsstatLine(text, "/last") == "0 0 0 0 0 rw");
    CHECK(text.size() < FeatherOS::Procfs::MaximumFsstatFileSize);
    UseFakeProcesses();
}

TEST_CASE("/proc/fsstat reports every mount and tmpfs's limit and use (D22, T10)")
{
    FeatherOS::Tmpfs::Reset();
    FeatherOS::Procfs::Source source = {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                        FakeSystemStatus, FeatherOS::VFS::DescribeMount};
    source.volume_at = FeatherOS::VFS::DescribeVolume;
    FeatherOS::Procfs::SetSource(source);
    const std::string empty = ReadAll("/proc/fsstat");
    uint32_t mounts = 0;
    FeatherOS::Procfs::MountStatus status{};
    while (FeatherOS::VFS::DescribeMount(mounts, &status))
    {
        const std::string line = FsstatLine(empty, status.point);
        INFO(status.point << " in " << empty);
        REQUIRE_FALSE(line.empty());
        ++mounts;
    }
    REQUIRE(std::count(empty.begin(), empty.end(), '\n') == mounts);
    REQUIRE(FsstatLine(empty, "/tmp") == "4096 1024 1024 128 128 rw");
    REQUIRE(FsstatLine(empty, "/system") == "4096 0 0 0 0 ro");
    REQUIRE(FsstatLine(empty, "/proc") == "4096 0 0 0 0 ro");

    Put("count.bin", std::string(5000, 'x'));
    REQUIRE(FsstatLine(ReadAll("/proc/fsstat"), "/tmp") == "4096 1024 1022 128 127 rw");
    REQUIRE(FeatherOS::Tmpfs::Remove(Tmp, "count.bin"));
    REQUIRE(FsstatLine(ReadAll("/proc/fsstat"), "/tmp") == "4096 1024 1024 128 128 rw");
    UseFakeProcesses();
}

namespace
{

bool FakeFlaggedMount(uint32_t index, FeatherOS::Procfs::MountStatus* status)
{
    if (index > 1)
    {
        return false;
    }
    status->source = "sda1";
    status->type = index == 0 ? "ext2" : "fat16";
    std::strcpy(status->point, index == 0 ? "/media/sda1" : "/mnt");
    status->read_only = index == 1;
    status->no_execute = true;
    status->setuid = index == 0;
    status->owned = index == 1;
    status->owner = 1000;
    return true;
}

} // namespace

TEST_CASE("/proc/mounts adds noexec, suid and owner= to the options when they are set")
{
    FeatherOS::Procfs::SetSource(
        {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus, FakeSystemStatus, FakeFlaggedMount});
    REQUIRE(ReadAll("/proc/mounts") ==
            "sda1 /media/sda1 ext2 rw,noexec,suid 0 0\nsda1 /mnt fat16 ro,noexec,owner=1000 0 0\n");
    UseFakeProcesses();
}

TEST_CASE("unmounting /tmp waits for its users, and mounting it again keeps its files")
{
    using FeatherOS::User::SyscallErrorBusy;
    using FeatherOS::User::SyscallErrorInvalidArgument;
    using FeatherOS::User::SyscallErrorNotDirectory;
    using FeatherOS::User::SyscallErrorNotFound;
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t writer = FeatherOS::Files::Open(&table, "/tmp/mounted.txt",
                                                   OpenWrite | OpenCreate | OpenTruncate, Root());
    REQUIRE(FeatherOS::Files::Write(&table, writer, "kept", 4) == 4);

    REQUIRE(FeatherOS::Files::Unmount("/tmp", NoWorkingDirectory, Root()) == SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Close(&table, writer) == 0);
    REQUIRE(FeatherOS::Files::Unmount("/tmp", EveryWorkingDirectory, Root()) == SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Unmount("/nonexistent", NoWorkingDirectory, Root()) ==
            SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Unmount("/dev/null", NoWorkingDirectory, Root()) ==
            SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Unmount("/tmp", NoWorkingDirectory, Root()) == 0);
    REQUIRE(FeatherOS::Files::CheckDirectory("/tmp", Root()) != 0);
    REQUIRE(FeatherOS::Files::Open(&table, "/tmp/mounted.txt", OpenRead, Root()) ==
            SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Unmount("/tmp", NoWorkingDirectory, Root()) == SyscallErrorNotFound);

    REQUIRE(FeatherOS::Files::Mount("tmp", "/tmp", "nosuchfs", Root()) ==
            FeatherOS::User::SyscallErrorUnknownFilesystemType);
    REQUIRE(FeatherOS::Files::Mount("nosuch", "/tmp", "tmpfs", Root()) == SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Mount("tmp", "/no/such", "tmpfs", Root()) == SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Mount("tmp", "/dev/null", "tmpfs", Root()) ==
            SyscallErrorNotDirectory);
    REQUIRE(FeatherOS::Files::Mount("tmp", "/dev", "tmpfs", Root()) == SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Mount("etc", "/elsewhere", "tmpfs", Root()) == SyscallErrorBusy);

    // A mount inside another keeps the outer one mounted.
    REQUIRE(FeatherOS::Files::Mount("tmp", "/dev/scratch", "tmpfs", Root()) == 0);
    REQUIRE(ReadAll("/dev/scratch/mounted.txt") == "kept");
    REQUIRE(FeatherOS::Files::Unmount("/dev", NoWorkingDirectory, Root()) == SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Unmount("/dev/scratch", NoWorkingDirectory, Root()) == 0);

    REQUIRE(FeatherOS::Files::Mount("tmp", "/tmp", "tmpfs", Root()) == 0);
    REQUIRE(ReadAll("/tmp/mounted.txt") == "kept");
    REQUIRE(FeatherOS::Files::Mount("tmp", "/tmp", "tmpfs", Root()) == SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Remove("/tmp/mounted.txt", Root()) == 0);
}

TEST_CASE("remount changes /tmp, and answers for the mounts that cannot change")
{
    namespace User = FeatherOS::User;
    using FeatherOS::Files::Remount;
    using FeatherOS::Filesystem::MountMode;
    REQUIRE(FeatherOS::Files::MakeDirectory("/tmp/inside", Root()) == 0);
    REQUIRE(Remount("/tmp/inside", MountMode::ReadOnly, Root()) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Remount("/no/such", MountMode::ReadOnly, Root()) == User::SyscallErrorNotFound);
    REQUIRE(Remount("/system", MountMode::ReadOnly, Root()) == 0);
    REQUIRE(Remount("/system", MountMode::ReadWrite, Root()) == User::SyscallErrorReadOnly);
    REQUIRE(Remount("/proc", MountMode::ReadOnly, Root()) == 0);
    REQUIRE(Remount("/proc", MountMode::ReadWrite, Root()) == User::SyscallErrorReadOnly);
    REQUIRE(Remount("/dev", MountMode::ReadOnly, Root()) == User::SyscallErrorInvalidArgument);
    REQUIRE(Remount("/dev", MountMode::ReadWrite, Root()) == User::SyscallErrorInvalidArgument);

    FeatherOS::Files::Table table{};
    const uint64_t writer = FeatherOS::Files::Open(&table, "/tmp/kept.txt",
                                                   OpenWrite | OpenCreate | OpenTruncate, Root());
    REQUIRE_FALSE(User::IsSyscallError(writer));
    REQUIRE(FeatherOS::Files::Write(&table, writer, "kept", 4) == 4);
    REQUIRE(Remount("/tmp", MountMode::ReadOnly, Root()) == User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Close(&table, writer) == 0);

    REQUIRE(Remount("/tmp", MountMode::ReadOnly, Root()) == 0);
    REQUIRE(Remount("/tmp", MountMode::ReadOnly, Root()) == 0);
    REQUIRE(FeatherOS::Files::Open(&table, "/tmp/new.txt", OpenWrite | OpenCreate, Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Remove("/tmp/kept.txt", Root()) == User::SyscallErrorReadOnly);
    REQUIRE(ReadAll("/tmp/kept.txt") == "kept");
    REQUIRE(Remount("/tmp", MountMode::ReadWrite, Root()) == 0);
    REQUIRE(Remount("/tmp", MountMode::ReadWrite, Root()) == 0);
    REQUIRE(ReadAll("/tmp/kept.txt") == "kept");
    REQUIRE(FeatherOS::Files::Remove("/tmp/kept.txt", Root()) == 0);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/tmp/inside", Root()) == 0);
}

namespace
{

class Subject
{
public:
    Subject(uint32_t user, uint32_t group, uint32_t mask) : mask(mask)
    {
        FeatherOS::Security::Fields fields{};
        fields.user = fields.real_user = fields.saved_user = user;
        fields.group = fields.real_group = fields.saved_group = group;
        snapshot = FeatherOS::Security::Snapshot(FeatherOS::Security::Create(fields));
        REQUIRE(snapshot);
    }

    FeatherOS::Files::Caller Caller() const
    {
        return {snapshot.Get(), mask};
    }

private:
    FeatherOS::Security::Snapshot snapshot;
    uint32_t mask;
};

void ExpectNode(const char* path, uint32_t mode, uint32_t owner, uint32_t group)
{
    FeatherOS::User::FileStatus status{};
    INFO(path);
    REQUIRE(FeatherOS::Files::LinkStat(path, &status, Root()) == 0);
    CHECK(status.mode == mode);
    CHECK(status.owner == owner);
    CHECK(status.group == group);
}

} // namespace

TEST_CASE("tmpfs nodes carry an owner, a group and a mode, and /tmp is 01777 (T11)")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    FeatherOS::Tmpfs::Reset();
    ExpectNode("/tmp", User::ModeDirectory | 01777, 0, 0);
    ExpectNode("/etc", User::ModeDirectory | 0755, 0, 0);

    const Subject alice(1000, 100, 077);
    const Subject bob(2000, 200, 022);
    const Subject root(0, 0, 022);
    FeatherOS::Files::Table table{};
    const uint64_t file =
        Files::Open(&table, "/tmp/a", OpenWrite | OpenCreate, alice.Caller(), nullptr);
    REQUIRE_FALSE(User::IsSyscallError(file));
    User::FileStatus status{};
    REQUIRE(Files::StatDescriptor(&table, file, &status) == 0);
    CHECK(status.mode == (User::ModeRegular | 0600));
    CHECK(status.owner == 1000);
    CHECK(status.group == 100);
    Files::CloseAll(&table);
    REQUIRE(Files::MakeDirectory("/tmp/d", alice.Caller(), User::ModeGiven | 0777) == 0);
    REQUIRE(Files::SymbolicLink("a", "/tmp/l", alice.Caller()) == 0);
    ExpectNode("/tmp/a", User::ModeRegular | 0600, 1000, 100);
    ExpectNode("/tmp/d", User::ModeDirectory | 0700, 1000, 100);
    ExpectNode("/tmp/l", User::ModeSymbolicLink | 0777, 1000, 100);

    REQUIRE(Files::ChangeMode("/tmp/a", 06755, 0, bob.Caller()) == User::SyscallErrorNotPermitted);
    ExpectNode("/tmp/a", User::ModeRegular | 0600, 1000, 100);
    // No set-id bit is kept, but the sticky bit is.
    REQUIRE(Files::ChangeMode("/tmp/a", 06755, 0, alice.Caller()) == 0);
    ExpectNode("/tmp/a", User::ModeRegular | 0755, 1000, 100);
    REQUIRE(Files::ChangeMode("/tmp/d", 01750, 0, alice.Caller()) == 0);
    ExpectNode("/tmp/d", User::ModeDirectory | 01750, 1000, 100);

    REQUIRE(Files::ChangeOwner("/tmp/a", 2000 | (uint64_t{300} << 32), 0, alice.Caller()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::ChangeOwner("/tmp/a", 2000 | (uint64_t{300} << 32), 0, root.Caller()) == 0);
    ExpectNode("/tmp/a", User::ModeRegular | 0755, 2000, 300);
    REQUIRE(Files::Rename("/tmp/a", "/tmp/d/b", Root()) == 0);
    ExpectNode("/tmp/d/b", User::ModeRegular | 0755, 2000, 300);

    FeatherOS::Tmpfs::Reset();
    ExpectNode("/tmp", User::ModeDirectory | 01777, 0, 0);
}

TEST_CASE("fchmod and fchown judge the open file by the path rules (T11)")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    FeatherOS::Tmpfs::Reset();
    const Subject alice(1000, 100, 077);
    const Subject bob(2000, 200, 022);
    const Subject root(0, 0, 022);
    FeatherOS::Files::Table table{};
    const uint64_t file =
        Files::Open(&table, "/tmp/a", OpenWrite | OpenCreate, alice.Caller(), nullptr);
    REQUIRE_FALSE(User::IsSyscallError(file));

    REQUIRE(Files::FileChangeMode(&table, file, 0640, bob.Caller()) ==
            User::SyscallErrorNotPermitted);
    ExpectNode("/tmp/a", User::ModeRegular | 0600, 1000, 100);
    REQUIRE(Files::FileChangeMode(&table, file, 0640, alice.Caller()) == 0);
    ExpectNode("/tmp/a", User::ModeRegular | 0640, 1000, 100);
    REQUIRE(Files::FileChangeMode(&table, file, 010000, alice.Caller()) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Files::FileChangeMode(&table, 99, 0600, alice.Caller()) ==
            User::SyscallErrorBadDescriptor);
    // Another writer is not allowed, so the open writer itself may not gain a set-ID bit.
    REQUIRE(Files::FileChangeMode(&table, file, 04755, alice.Caller()) == User::SyscallErrorBusy);
    ExpectNode("/tmp/a", User::ModeRegular | 0640, 1000, 100);

    const uint64_t both = 1000 | (uint64_t{300} << 32);
    REQUIRE(Files::FileChangeOwner(&table, file, both, alice.Caller()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::FileChangeOwner(&table, file, 2000 | (uint64_t{100} << 32), alice.Caller()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::FileChangeOwner(&table, file, both, bob.Caller()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::FileChangeOwner(&table, file, both, root.Caller()) == 0);
    ExpectNode("/tmp/a", User::ModeRegular | 0640, 1000, 300);
    REQUIRE(Files::FileChangeMode(&table, file, 02640, alice.Caller()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::FileChangeOwner(&table, file,
                                   uint64_t{User::KeepId} | (uint64_t{User::KeepId} << 32),
                                   bob.Caller()) == User::SyscallErrorNotPermitted);
    Files::CloseAll(&table);

    FeatherOS::Files::Table devices{};
    const uint64_t null = Files::Open(&devices, "/dev/null", OpenRead, Root(), nullptr);
    REQUIRE_FALSE(User::IsSyscallError(null));
    REQUIRE(Files::FileChangeMode(&devices, null, 0600, Root()) == User::SyscallErrorNotPermitted);
    Files::CloseAll(&devices);
    FeatherOS::Tmpfs::Reset();
}

TEST_CASE("file times resolve NOW, OMIT and explicit values by who asks (T11)")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    using FeatherOS::Filesystem::AttributeChange;
    using FeatherOS::Filesystem::Timestamp;
    const std::optional<Timestamp> now = Timestamp{5000, 7};
    const User::FileTime omit = {0, User::TimeOmit, 0};
    const User::FileTime present = {0, User::TimeNow, 0};

    AttributeChange change;
    REQUIRE(Files::ResolveFileTimes(nullptr, now, false, &change) == 0);
    REQUIRE(change.access_time->seconds == 5000);
    REQUIRE(change.modify_time->nanoseconds == 7);
    REQUIRE(change.change_time->seconds == 5000);

    const User::FileTimeChange explicit_times = {{10, 20, 0}, {30, 40, 0}};
    change = {};
    REQUIRE(Files::ResolveFileTimes(&explicit_times, now, true, &change) == 0);
    REQUIRE(change.access_time->seconds == 10);
    REQUIRE(change.access_time->nanoseconds == 20);
    REQUIRE(change.modify_time->seconds == 30);
    change = {};
    REQUIRE(Files::ResolveFileTimes(&explicit_times, now, false, &change) ==
            User::SyscallErrorNotPermitted);
    REQUIRE_FALSE(change.access_time);

    const User::FileTimeChange mixed = {omit, present};
    change = {};
    REQUIRE(Files::ResolveFileTimes(&mixed, now, false, &change) == 0);
    REQUIRE_FALSE(change.access_time);
    REQUIRE(change.modify_time->seconds == 5000);

    const User::FileTimeChange nothing = {omit, omit};
    change = {};
    REQUIRE(Files::ResolveFileTimes(&nothing, now, false, &change) == 0);
    REQUIRE_FALSE(change.access_time);
    REQUIRE_FALSE(change.modify_time);
    REQUIRE_FALSE(change.change_time);

    const User::FileTimeChange bad = {{0, 1000000000, 0}, omit};
    REQUIRE(Files::ResolveFileTimes(&bad, now, true, &change) == User::SyscallErrorInvalidArgument);
    const User::FileTimeChange reserved = {{0, 0, 1}, omit};
    REQUIRE(Files::ResolveFileTimes(&reserved, now, true, &change) ==
            User::SyscallErrorInvalidArgument);
    // No clock: NOW fails, an explicit time does not.
    change = {};
    REQUIRE(Files::ResolveFileTimes(nullptr, std::nullopt, true, &change) ==
            User::SyscallErrorFailed);
    REQUIRE(Files::ResolveFileTimes(&explicit_times, std::nullopt, true, &change) == 0);
}

TEST_CASE("tmpfs stores times set by path and by descriptor, and refuses non-owners (T11)")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    FeatherOS::Tmpfs::Reset();
    const Subject alice(1000, 100, 077);
    const Subject bob(2000, 200, 022);
    FeatherOS::Files::Table table{};
    const uint64_t file =
        Files::Open(&table, "/tmp/a", OpenWrite | OpenCreate, alice.Caller(), nullptr);
    REQUIRE_FALSE(User::IsSyscallError(file));
    const auto times = [](const char* path)
    {
        FeatherOS::VFS::FileInfo info;
        REQUIRE(FeatherOS::VFS::Stat(path, &info));
        return info;
    };
    REQUIRE(times("/tmp/a").modify_time.seconds == 0);

    const User::FileTimeChange stamp = {{1000, 0, 0}, {2000, 0, 0}};
    REQUIRE(Files::SetFileTimes("/tmp/a", &stamp, 0, alice.Caller()) == 0);
    REQUIRE(times("/tmp/a").access_time.seconds == 1000);
    REQUIRE(times("/tmp/a").modify_time.seconds == 2000);

    REQUIRE(Files::SetFileTimes("/tmp/a", &stamp, 0, bob.Caller()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::SetFileTimes("/tmp/a", nullptr, 0, bob.Caller()) ==
            User::SyscallErrorAccessDenied);
    REQUIRE(Files::ChangeMode("/tmp/a", 0666, 0, alice.Caller()) == 0);
    REQUIRE(Files::SetFileTimes("/tmp/a", nullptr, 0, bob.Caller()) == 0);
    REQUIRE(times("/tmp/a").modify_time.seconds != 2000);

    REQUIRE(Files::FileSetFileTimes(&table, file, &stamp, alice.Caller()) == 0);
    REQUIRE(times("/tmp/a").modify_time.seconds == 2000);
    REQUIRE(Files::FileSetFileTimes(&table, file, &stamp, bob.Caller()) ==
            User::SyscallErrorNotPermitted);
    // Opened for writing, so a non-owner may ask for now.
    REQUIRE(Files::FileSetFileTimes(&table, file, nullptr, bob.Caller()) == 0);
    REQUIRE(times("/tmp/a").modify_time.seconds != 2000);
    REQUIRE(Files::FileSetFileTimes(&table, 99, nullptr, alice.Caller()) ==
            User::SyscallErrorBadDescriptor);
    REQUIRE(Files::SetFileTimes("/tmp/missing", nullptr, 0, alice.Caller()) ==
            User::SyscallErrorNotFound);
    REQUIRE(Files::SetFileTimes("/tmp/a", nullptr, 4, alice.Caller()) ==
            User::SyscallErrorInvalidArgument);
    Files::CloseAll(&table);

    FeatherOS::Files::Table devices{};
    const uint64_t null = Files::Open(&devices, "/dev/null", OpenRead, Root(), nullptr);
    REQUIRE_FALSE(User::IsSyscallError(null));
    REQUIRE(Files::FileSetFileTimes(&devices, null, nullptr, Root()) ==
            User::SyscallErrorNotPermitted);
    Files::CloseAll(&devices);
    FeatherOS::Tmpfs::Reset();
}

TEST_CASE("/dev reports the device table of the design, and a pts belongs to its master's opener "
          "(T11)")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    for (const char* open : {"null", "zero", "random", "urandom", "tty", "ptmx"})
    {
        ExpectNode((std::string("/dev/") + open).c_str(), User::ModeCharacterDevice | 0666, 0, 0);
    }
    ExpectNode("/dev/mouse", User::ModeCharacterDevice | 0600, 0, 0);
    ExpectNode("/dev", User::ModeDirectory | 0755, 0, 0);
    ExpectNode("/dev/pts", User::ModeDirectory | 0755, 0, 0);
    {
        TestTerminalDevice device;
        FeatherOS::Terminals::Terminal first(device.Device());
        FeatherOS::Terminals::Terminal* const consoles[] = {&first};
        FeatherOS::Devices::SetConsoles(consoles, 1);
        const FramebufferDevice framebuffer;
        ExpectNode("/dev/tty1", User::ModeCharacterDevice | 0600, 0, 0);
        ExpectNode("/dev/fb0", User::ModeCharacterDevice | 0600, 0, 0);
        FeatherOS::Devices::SetConsoles(nullptr, 0);
    }

    const Subject alice(1000, 100, 022);
    FeatherOS::Files::Table table{};
    const uint64_t master =
        Files::Open(&table, "/dev/ptmx", OpenRead | OpenWrite, alice.Caller(), nullptr);
    REQUIRE_FALSE(User::IsSyscallError(master));
    const std::vector<std::string> slaves = List("/dev/pts");
    REQUIRE(slaves.size() == 1);
    const std::string slave = "/dev/pts/" + slaves[0];
    ExpectNode(slave.c_str(), User::ModeCharacterDevice | 0600, 1000, 100);
    Files::CloseAll(&table);
    REQUIRE(List("/dev/pts").empty());

    const Subject bob(2000, 200, 022);
    const uint64_t second =
        Files::Open(&table, "/dev/ptmx", OpenRead | OpenWrite, bob.Caller(), nullptr);
    REQUIRE_FALSE(User::IsSyscallError(second));
    ExpectNode(slave.c_str(), User::ModeCharacterDevice | 0600, 2000, 200);
    Files::CloseAll(&table);
}

TEST_CASE("/proc reports its owners and modes (D8, T10)")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    UseFakeProcesses();
    ExpectNode("/proc", User::ModeDirectory | 0555, 0, 0);
    for (const char* name : {"meminfo", "stat", "mounts", "usb", "partitions", "fsstat",
                             "diskstats", "netstat", "accounts", "power"})
    {
        ExpectNode((std::string("/proc/") + name).c_str(), User::ModeRegular | 0444, 0, 0);
    }
    ExpectNode("/proc/kmsg", User::ModeRegular | 0440, 0, 100);
    ExpectNode("/proc/acpi", User::ModeRegular | 0400, 0, 0);
    ExpectNode("/proc/1", User::ModeDirectory | 0555, 0, 0);
    ExpectNode("/proc/1/maps", User::ModeRegular | 0400, 0, 0);
    ExpectNode("/proc/4", User::ModeDirectory | 0555, 1000, 100);
    ExpectNode("/proc/4/status", User::ModeRegular | 0444, 1000, 100);
    ExpectNode("/proc/4/maps", User::ModeRegular | 0400, 1000, 100);
    ExpectNode("/proc/12/maps", User::ModeRegular | 0400, 0, 0);

    FeatherOS::Files::Table table{};
    const uint64_t status_file = Files::Open(&table, "/proc/4/maps", OpenRead, Root());
    REQUIRE_FALSE(User::IsSyscallError(status_file));
    User::FileStatus status{};
    REQUIRE(Files::StatDescriptor(&table, status_file, &status) == 0);
    CHECK(status.mode == (User::ModeRegular | 0400));
    CHECK(status.owner == 1000);
    CHECK(status.group == 100);
    const uint64_t status_text = Files::Open(&table, "/proc/4/status", OpenRead, Root());
    REQUIRE(Files::StatDescriptor(&table, status_text, &status) == 0);
    CHECK(status.mode == (User::ModeRegular | 0444));
    const uint64_t kernel_log = Files::Open(&table, "/proc/kmsg", OpenRead, Root());
    REQUIRE(Files::StatDescriptor(&table, kernel_log, &status) == 0);
    CHECK(status.mode == (User::ModeRegular | 0440));
    CHECK(status.group == 100);
    Files::CloseAll(&table);
}

namespace
{

const FeatherOS::Security::View* fake_view = nullptr;

bool FakeProcessView(uint64_t process_id, char* buffer, size_t capacity)
{
    if (process_id != 1 && process_id != 4 && process_id != 12)
    {
        return false;
    }
    buffer[0] = '\0';
    if (process_id == 4 && fake_view != nullptr)
    {
        buffer[FeatherOS::Security::FormatView(fake_view, buffer, capacity - 1)] = '\0';
    }
    return true;
}

} // namespace

TEST_CASE("/proc/<pid>/view is the process's view, empty for none, and its owner's alone (T10, V6)")
{
    namespace Files = FeatherOS::Files;
    namespace Security = FeatherOS::Security;
    namespace User = FeatherOS::User;
    const FeatherOS::Security::ViewPath entries[] = {
        {"/system", 7, User::ViewRead | User::ViewExecute},
        {"/home/u", 7, User::ViewRead | User::ViewWrite}};
    fake_view = Security::MakeView(entries, 2);
    REQUIRE(fake_view != nullptr);
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, nullptr, nullptr,
                                  nullptr, nullptr, nullptr, nullptr, FakeProcessView});

    CHECK(ReadAll("/proc/4/view") == "r-x /system\nrw- /home/u\n");
    CHECK(ReadAll("/proc/1/view").empty());
    CHECK(ReadAll("/proc/12/view").empty());
    CHECK(List("/proc/4") == std::vector<std::string>{"status", "maps", "view"});
    ExpectNode("/proc/4/view", User::ModeRegular | 0400, 1000, 100);
    ExpectNode("/proc/12/view", User::ModeRegular | 0400, 0, 0);

    Files::Table table{};
    const Subject owner(1000, 100, 022);
    const Subject other(2000, 200, 022);
    const Subject root(0, 0, 022);
    const uint64_t opened = Files::Open(&table, "/proc/4/view", OpenRead, owner.Caller());
    CHECK_FALSE(User::IsSyscallError(opened));
    CHECK(Files::Open(&table, "/proc/4/view", OpenRead, other.Caller()) ==
          User::SyscallErrorAccessDenied);
    const uint64_t as_root = Files::Open(&table, "/proc/4/view", OpenRead, root.Caller());
    CHECK_FALSE(User::IsSyscallError(as_root));
    CHECK(Files::Open(&table, "/proc/4/view", OpenWrite, root.Caller()) ==
          User::SyscallErrorReadOnly);
    CHECK(Files::Open(&table, "/proc/99/view", OpenRead, root.Caller()) ==
          User::SyscallErrorNotFound);
    Files::CloseAll(&table);

    FeatherOS::Procfs::SetSource(
        {FakeProcessAt, FakeProcessStatus, FakeMemoryStatus, FakeSystemStatus, FakeMountAt});
    CHECK(ReadAll("/proc/4/view").empty());
    UseFakeProcesses();
    Security::Release(fake_view);
    fake_view = nullptr;
}

TEST_CASE("a process belongs to uid 0 while any of its ids is 0 or a set-id program began it (D8)")
{
    namespace Security = FeatherOS::Security;
    namespace User = FeatherOS::User;
    Security::Fields fields{};
    fields.real_user = fields.user = fields.saved_user = 1000;
    fields.real_group = fields.group = fields.saved_group = 100;
    const auto owner_of = [](const Security::Fields& ids)
    {
        const Security::Snapshot credentials(Security::Create(ids));
        REQUIRE(credentials);
        FeatherOS::Procfs::ProcessStatus status = {};
        FeatherOS::Procfs::SetCredentials(&status, *credentials);
        return std::pair{status.owner, status.owner_group};
    };
    CHECK(owner_of(fields) == std::pair<uint32_t, uint32_t>{1000, 100});
    fields.user = 1001;
    CHECK(owner_of(fields) == std::pair<uint32_t, uint32_t>{1001, 100});
    // A daemon that used seteuid is not handed to its user.
    fields.saved_user = 0;
    CHECK(owner_of(fields) == std::pair<uint32_t, uint32_t>{0, 0});
    fields.saved_user = 1000;
    fields.real_user = 0;
    CHECK(owner_of(fields) == std::pair<uint32_t, uint32_t>{0, 0});
    fields.real_user = 1000;
    fields.user = 0;
    CHECK(owner_of(fields) == std::pair<uint32_t, uint32_t>{0, 0});
    fields.user = 1000;
    fields.flags = User::CredentialSetId;
    CHECK(owner_of(fields) == std::pair<uint32_t, uint32_t>{0, 0});
}

namespace
{

// A caller by its effective and real uid and the rights it may hold: uid 0 keeps all of
// `permitted`, any other user those of `base` too.
class Identity
{
public:
    Identity(uint32_t user, uint32_t real_user, uint64_t permitted, uint64_t base)
    {
        FeatherOS::Security::Fields fields{};
        fields.user = user;
        fields.real_user = fields.saved_user = real_user;
        fields.group = fields.real_group = fields.saved_group = user;
        fields.permitted = permitted;
        fields.base = base;
        snapshot = FeatherOS::Security::Snapshot(FeatherOS::Security::Create(fields));
        REQUIRE(snapshot);
    }

    FeatherOS::Files::Caller Caller() const
    {
        return {snapshot.Get(), 022};
    }

private:
    FeatherOS::Security::Snapshot snapshot;
};

constexpr uint64_t WithoutSeat = FeatherOS::User::RightsAll & ~FeatherOS::User::RightSeat;

} // namespace

namespace
{

void UnlockSlave(FeatherOS::Files::Table* table, uint64_t master)
{
    FeatherOS::PseudoTerminals::Pair* pair = nullptr;
    REQUIRE(FeatherOS::Files::FindPseudoTerminal(table, master, &pair) == 0);
    FeatherOS::PseudoTerminals::SetLocked(pair, false);
}

// First's session ends: its generation rises and every descriptor stamped before it is old.
void HangUpConsole(FeatherOS::Terminals::Terminal* terminal)
{
    REQUIRE(terminal->Acquire(3, 3));
    terminal->Release(3);
}

} // namespace

TEST_CASE("/dev/audio opens for the Sound right or uid 0 alone", "[terminal][devices][audio]")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    constexpr uint64_t WithoutSound = User::RightsAll & ~User::RightSound;
    // The host has no sound device: an allowed open gets as far as ENODEV.
    const Identity person(1000, 1000, User::RightsAll, User::RightSound);
    const Identity root(0, 0, WithoutSound, WithoutSound);
    const Identity other(2000, 2000, User::RightsAll, WithoutSound);
    const Identity seat_only(1000, 1000, User::RightsAll, User::RightSeat);

    Files::Table table{};
    const uint64_t before = Files::CountOpen(&table);
    for (const Identity* who : {&other, &seat_only})
    {
        CHECK(Files::Open(&table, "/dev/audio", OpenWrite, who->Caller(), {}) ==
              User::SyscallErrorNotPermitted);
    }
    for (const Identity* who : {&person, &root})
    {
        const uint64_t opened = Files::Open(&table, "/dev/audio", OpenWrite, who->Caller(), {});
        CHECK(opened != User::SyscallErrorNotPermitted);
        CHECK(opened != User::SyscallErrorAccessDenied);
    }
    CHECK(Files::CountOpen(&table) >= before);
    Files::CloseAll(&table);
}

TEST_CASE("T9b: devices open by the design's table, and a refusal changes nothing",
          "[terminal][devices]")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    TestTerminalDevice device;
    FeatherOS::Terminals::Terminal first(device.Device());
    FeatherOS::Terminals::Terminal* const consoles[] = {&first};
    FeatherOS::Devices::SetConsoles(consoles, 1);
    const FramebufferDevice framebuffer;
    const Identity user(1000, 1000, User::RightsAll, User::RightsAll);
    const Identity user_without_seat(1000, 1000, User::RightsAll, WithoutSeat);
    const Identity other(2000, 2000, User::RightsAll, User::RightsAll);
    const Identity root(0, 0, User::RightsAll, User::RightsAll);
    const Identity root_without_seat(0, 0, WithoutSeat, WithoutSeat);

    Files::Table table{};
    for (const Identity* who : {&user, &user_without_seat, &other, &root, &root_without_seat})
    {
        for (const char* path : {"/dev/null", "/dev/zero", "/dev/random", "/dev/ptmx"})
        {
            const uint64_t opened =
                Files::Open(&table, path, OpenRead | OpenWrite, who->Caller(), {});
            INFO(path);
            REQUIRE_FALSE(User::IsSyscallError(opened));
            REQUIRE(Files::Close(&table, opened) == 0);
        }
    }
    REQUIRE(List("/dev/pts").empty());

    const uint64_t before = Files::CountOpen(&table);
    for (const Identity* who : {&user, &user_without_seat, &other})
    {
        REQUIRE(Files::Open(&table, "/dev/tty1", OpenRead | OpenWrite, who->Caller(), {}) ==
                User::SyscallErrorAccessDenied);
    }
    // The mode (0600, root) refuses a user before the Seat right is looked at.
    for (const char* path : {"/dev/fb0", "/dev/mouse"})
    {
        INFO(path);
        REQUIRE(Files::Open(&table, path, OpenRead, user_without_seat.Caller(), {}) ==
                User::SyscallErrorAccessDenied);
        REQUIRE(Files::Open(&table, path, OpenRead, user.Caller(), {}) ==
                User::SyscallErrorAccessDenied);
    }
    REQUIRE(Files::Open(&table, "/dev/fb0", OpenRead, root_without_seat.Caller(), {}) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::Open(&table, "/dev/mouse", OpenRead, root_without_seat.Caller(), {}) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::CountOpen(&table) == before);

    for (const char* path : {"/dev/fb0", "/dev/mouse"})
    {
        INFO(path);
        REQUIRE_FALSE(User::IsSyscallError(Files::Open(&table, path, OpenRead, root.Caller(), {})));
    }
    // A device's mode cannot be changed, so a real user with Seat is one whose effective uid is 0.
    const Identity setuid_user(0, 1000, User::RightsAll, User::RightsAll);
    for (const char* path : {"/dev/fb0", "/dev/mouse"})
    {
        INFO(path);
        const uint64_t seated = Files::Open(&table, path, OpenRead, setuid_user.Caller(), {});
        REQUIRE_FALSE(User::IsSyscallError(seated));
        REQUIRE(Files::Close(&table, seated) == 0);
    }
    const uint64_t console =
        Files::Open(&table, "/dev/tty1", OpenRead | OpenWrite, root.Caller(), {});
    REQUIRE_FALSE(User::IsSyscallError(console));
    Files::CloseAll(&table);

    const uint64_t master =
        Files::Open(&table, "/dev/ptmx", OpenRead | OpenWrite, user.Caller(), {});
    REQUIRE_FALSE(User::IsSyscallError(master));
    UnlockSlave(&table, master);
    const std::vector<std::string> slaves = List("/dev/pts");
    REQUIRE(slaves.size() == 1);
    const std::string slave = "/dev/pts/" + slaves[0];
    const uint64_t held = Files::CountOpen(&table);
    REQUIRE(Files::Open(&table, slave.c_str(), OpenRead | OpenWrite, other.Caller(), {}) ==
            User::SyscallErrorAccessDenied);
    REQUIRE(Files::CountOpen(&table) == held);
    REQUIRE(List("/dev/pts").size() == 1);
    ExpectNode(slave.c_str(), User::ModeCharacterDevice | 0600, 1000, 1000);
    for (const Identity* who : {&user, &root, &root_without_seat})
    {
        const uint64_t opened =
            Files::Open(&table, slave.c_str(), OpenRead | OpenWrite, who->Caller(), {});
        REQUIRE_FALSE(User::IsSyscallError(opened));
    }
    // A refused open took no reference: closing every descriptor frees the pair.
    Files::CloseAll(&table);
    REQUIRE(List("/dev/pts").empty());
    FeatherOS::Devices::SetConsoles(nullptr, 0);
}

TEST_CASE(
    "T9b: a console descriptor keeps the generation it was opened at, through dup and Inherit",
    "[terminal][devices]")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    TestTerminalDevice device;
    FeatherOS::Terminals::Terminal first(device.Device());
    FeatherOS::Terminals::Terminal* const consoles[] = {&first};
    FeatherOS::Devices::SetConsoles(consoles, 1);
    const Identity root(0, 0, User::RightsAll, User::RightsAll);

    Files::Table table{};
    const uint64_t opened =
        Files::Open(&table, "/dev/tty1", OpenRead | OpenWrite, root.Caller(), {});
    REQUIRE_FALSE(User::IsSyscallError(opened));
    const uint64_t copy = Files::Duplicate(&table, opened, 0, 0);
    REQUIRE_FALSE(User::IsSyscallError(copy));
    Files::Table child{};
    REQUIRE(Files::Inherit(&child, &table));

    Files::TerminalUse use{};
    REQUIRE(Files::FindTerminal(&table, opened, &use) == 0);
    REQUIRE(use.terminal == &first);
    REQUIRE(use.generation == first.Generation());
    REQUIRE(use.generation == 1);
    REQUIRE(use.readable);

    HangUpConsole(&first);
    REQUIRE(first.Generation() == 2);
    for (Files::Table* from : {&table, &child})
    {
        for (const uint64_t descriptor : {opened, copy})
        {
            REQUIRE(Files::FindTerminal(from, descriptor, &use) == 0);
            REQUIRE(use.generation == 1);
            Files::TerminalUse held{};
            Files::FileHold hold;
            REQUIRE(Files::FindTerminal(from, descriptor, &held, &hold) == 0);
            REQUIRE(held.generation == 1);
        }
    }
    const uint64_t later =
        Files::Open(&table, "/dev/tty1", OpenRead | OpenWrite, root.Caller(), {});
    REQUIRE(Files::FindTerminal(&table, later, &use) == 0);
    REQUIRE(use.generation == 2);
    Files::CloseAll(&child);
    Files::CloseAll(&table);
    FeatherOS::Devices::SetConsoles(nullptr, 0);
}

TEST_CASE("T9b: which console descriptors no hang-up ends", "[terminal][devices]")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    using FeatherOS::Terminals::Exempt;
    TestTerminalDevice device;
    FeatherOS::Terminals::Terminal first(device.Device());
    FeatherOS::Terminals::Terminal* const consoles[] = {&first};
    FeatherOS::Devices::SetConsoles(consoles, 1);
    const Identity root(0, 0, User::RightsAll, User::RightsAll);
    const Identity user(1000, 1000, User::RightsAll, User::RightsAll);
    const Identity setuid(0, 1000, User::RightsAll, User::RightsAll);

    Files::Table table{};
    const auto stamp = [&table](const char* path, uint64_t flags,
                                const Files::Controlling& controlling, const Identity& who)
    {
        const uint64_t opened = Files::Open(&table, path, flags, who.Caller(), controlling);
        INFO(path);
        REQUIRE_FALSE(User::IsSyscallError(opened));
        Files::TerminalUse use{};
        REQUIRE(Files::FindTerminal(&table, opened, &use) == 0);
        return use.generation;
    };
    // The static console file, and a write-only open by a real uid of 0.
    REQUIRE(Files::OpenConsole(&table, &first));
    Files::TerminalUse use{};
    REQUIRE(Files::FindTerminal(&table, 1, &use) == 0);
    REQUIRE(use.generation == Exempt);
    REQUIRE(stamp("/dev/tty1", OpenWrite, {}, root) == Exempt);
    REQUIRE(stamp("/dev/tty", OpenWrite, &first, root) == Exempt);
    // Stamped: read access, or a real uid other than 0, effective 0 or not.
    REQUIRE(stamp("/dev/tty1", OpenRead | OpenWrite, {}, root) == 1);
    REQUIRE(stamp("/dev/tty1", OpenRead, {}, root) == 1);
    REQUIRE(stamp("/dev/tty1", OpenWrite, {}, setuid) == 1);
    REQUIRE(stamp("/dev/tty", OpenWrite, &first, user) == 1);
    REQUIRE(stamp("/dev/tty", OpenWrite, &first, setuid) == 1);
    // A pty is never stamped.
    const uint64_t master =
        Files::Open(&table, "/dev/ptmx", OpenRead | OpenWrite, user.Caller(), {});
    REQUIRE_FALSE(User::IsSyscallError(master));
    UnlockSlave(&table, master);
    const std::string slave = "/dev/pts/" + List("/dev/pts")[0];
    REQUIRE(stamp(slave.c_str(), OpenRead | OpenWrite, {}, user) == Exempt);
    Files::CloseAll(&table);
    FeatherOS::Devices::SetConsoles(nullptr, 0);
}

TEST_CASE("T9b: /dev/tty is stamped with the generation the caller saw", "[terminal][devices]")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    TestTerminalDevice device;
    FeatherOS::Terminals::Terminal first(device.Device());
    FeatherOS::Terminals::Terminal* const consoles[] = {&first};
    FeatherOS::Devices::SetConsoles(consoles, 1);
    const Identity user(1000, 1000, User::RightsAll, User::RightsAll);

    REQUIRE(first.Generation() == 1);
    HangUpConsole(&first);
    REQUIRE(first.Generation() == 2);
    Files::Table table{};
    const uint64_t seen = Files::Open(&table, "/dev/tty", OpenRead | OpenWrite, user.Caller(),
                                      Files::Controlling{&first, 1});
    REQUIRE_FALSE(User::IsSyscallError(seen));
    Files::TerminalUse use{};
    REQUIRE(Files::FindTerminal(&table, seen, &use) == 0);
    REQUIRE(use.generation == 1);
    char bytes[8];
    REQUIRE(first.Read({FeatherOS::Terminals::AnyGroup, use.generation}, bytes, sizeof(bytes)) ==
            User::SyscallErrorInputOutput);
    REQUIRE(first.Write("x", 1, use.generation) == User::SyscallErrorInputOutput);
    // A bare terminal stands for the present generation.
    const uint64_t bare =
        Files::Open(&table, "/dev/tty", OpenRead | OpenWrite, user.Caller(), &first);
    REQUIRE(Files::FindTerminal(&table, bare, &use) == 0);
    REQUIRE(use.generation == 2);
    Files::CloseAll(&table);
    FeatherOS::Devices::SetConsoles(nullptr, 0);
}

TEST_CASE("T9b: FindTerminal reports whether the descriptor can read", "[terminal][devices]")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    TestTerminalDevice device;
    FeatherOS::Terminals::Terminal first(device.Device());
    FeatherOS::Terminals::Terminal* const consoles[] = {&first};
    FeatherOS::Devices::SetConsoles(consoles, 1);
    const Identity root(0, 0, User::RightsAll, User::RightsAll);

    Files::Table table{};
    const uint64_t write_only = Files::Open(&table, "/dev/tty1", OpenWrite, root.Caller(), {});
    const uint64_t read_write =
        Files::Open(&table, "/dev/tty1", OpenRead | OpenWrite, root.Caller(), {});
    Files::TerminalUse use{};
    REQUIRE(Files::FindTerminal(&table, write_only, &use) == 0);
    REQUIRE_FALSE(use.readable);
    REQUIRE(Files::FindTerminal(&table, read_write, &use) == 0);
    REQUIRE(use.readable);
    // Its stamp is present but it is not readable, so it cannot become a controlling terminal.
    REQUIRE(Files::FindTerminal(&table, write_only, &use) == 0);
    REQUIRE_FALSE(first.Acquire(7, 7, use.generation, use.readable));
    REQUIRE(Files::FindTerminal(&table, read_write, &use) == 0);
    REQUIRE(first.Acquire(7, 7, use.generation, use.readable));
    Files::CloseAll(&table);
    FeatherOS::Devices::SetConsoles(nullptr, 0);
}

namespace
{

// Names as ls shows them ('/' after a directory), read by the cursor in batches.
std::vector<std::string> ListByCursor(const char* path, uint32_t batch)
{
    std::vector<std::string> names;
    std::vector<FeatherOS::User::DirectoryEntry> entries(batch);
    uint64_t cursor = 0;
    for (;;)
    {
        const uint64_t count = FeatherOS::Files::ReadDirectoryEntries(
            path, &cursor, entries.data(), batch, FeatherOS::Testing::Root());
        REQUIRE_FALSE(FeatherOS::User::IsSyscallError(count));
        REQUIRE(count <= std::min<uint64_t>(batch, FeatherOS::User::MaximumDirectoryBatch));
        if (count == 0)
        {
            return names;
        }
        for (uint64_t index = 0; index < count; ++index)
        {
            names.emplace_back(entries[index].name);
            if (entries[index].type ==
                FeatherOS::User::ModeDirectory >> FeatherOS::User::EntryTypeShift)
            {
                names.back() += '/';
            }
        }
        REQUIRE(names.size() < 10000);
    }
}

void CheckWalksAsByIndex(const char* path)
{
    INFO(path);
    const std::vector<std::string> expected = List(path);
    for (const uint32_t batch : {1U, 3U, 64U, 1U << 31})
    {
        INFO("batch " << batch);
        // A capacity of 2^31 is taken as 64; the buffer need not be larger.
        REQUIRE(ListByCursor(path, std::min(batch, 64U)) == expected);
    }
}

bool FakeProcessFrom(uint64_t minimum, uint64_t* process_id)
{
    for (uint32_t index = 0; FakeProcessAt(index, process_id); ++index)
    {
        if (*process_id >= minimum)
        {
            return true;
        }
    }
    return false;
}

std::vector<uint64_t> live_processes;

bool LiveProcessFrom(uint64_t minimum, uint64_t* process_id)
{
    for (const uint64_t id : live_processes)
    {
        if (id >= minimum)
        {
            *process_id = id;
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("the cursor walks every built-in folder as the index does", "[directory-cursor]")
{
    FeatherOS::Tmpfs::Reset();
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, nullptr, nullptr,
                                  FakeProcessFrom});
    for (const char* path :
         {"/", "/system", "/etc", "/dev", "/dev/pts", "/proc", "/proc/4", "/tmp"})
    {
        CheckWalksAsByIndex(path);
    }
    UseFakeProcesses();
    CheckWalksAsByIndex("/proc");
    for (const int names : {1, 64, 65})
    {
        FeatherOS::Tmpfs::Reset();
        for (int number = 0; number < names; ++number)
        {
            uint32_t node = 0;
            REQUIRE(FeatherOS::Tmpfs::Create(Tmp, ("f" + std::to_string(number)).c_str(), &node));
        }
        REQUIRE(List("/tmp").size() == static_cast<size_t>(names));
        CheckWalksAsByIndex("/tmp");
    }
    FeatherOS::Tmpfs::Reset();
}

TEST_CASE("the cursor call refuses what it cannot list", "[directory-cursor]")
{
    namespace User = FeatherOS::User;
    FeatherOS::Tmpfs::Reset();
    uint32_t node = 0;
    REQUIRE(FeatherOS::Tmpfs::Create(Tmp, "file", &node));
    User::DirectoryEntry entry{};
    uint64_t cursor = 0;
    const auto read = [&](const char* path, uint32_t capacity)
    {
        return FeatherOS::Files::ReadDirectoryEntries(path, &cursor, &entry, capacity,
                                                      FeatherOS::Testing::Root());
    };
    REQUIRE(read("/tmp", 0) == User::SyscallErrorInvalidArgument);
    REQUIRE(read("/tmp/file", 1) == User::SyscallErrorNotDirectory);
    REQUIRE(read("/dev/null", 1) == User::SyscallErrorNotDirectory);
    REQUIRE(read("/tmp/missing", 1) == User::SyscallErrorNotFound);
    REQUIRE(read("/proc/999", 1) == User::SyscallErrorNotFound);
    REQUIRE(cursor == 0);
    // Any cursor a program makes up gives entries or the end.
    for (const char* path : {"/", "/tmp", "/system", "/dev", "/dev/pts", "/proc"})
    {
        for (const uint64_t wild :
             {uint64_t{1}, uint64_t{1} << 31, uint64_t{1} << 32, (uint64_t{1} << 63) - 1,
              uint64_t{1} << 63, (uint64_t{1} << 63) | (uint64_t{1} << 32), UINT64_MAX})
        {
            INFO(path << " " << wild);
            cursor = wild;
            uint64_t count = 1;
            for (int calls = 0; count == 1; ++calls)
            {
                REQUIRE(calls < 200);
                count = read(path, 1);
            }
            REQUIRE(count == 0);
        }
    }
    FeatherOS::Tmpfs::Reset();
}

TEST_CASE("a tmpfs walk keeps its place while names come and go", "[directory-cursor]")
{
    std::mt19937 random(3);
    const auto below = [&](uint32_t bound) { return static_cast<uint32_t>(random()) % bound; };
    FeatherOS::Tmpfs::Reset();
    std::set<std::string> present;
    uint32_t made = 0;
    const auto add = [&]
    {
        const std::string name = "n" + std::to_string(made++);
        uint32_t node = 0;
        REQUIRE(FeatherOS::Tmpfs::Create(Tmp, name.c_str(), &node));
        present.insert(name);
        return name;
    };
    const auto remove = [&]
    {
        const auto victim =
            std::next(present.begin(), below(static_cast<uint32_t>(present.size())));
        const std::string name = *victim;
        REQUIRE(FeatherOS::Tmpfs::Remove(Tmp, name.c_str()));
        present.erase(victim);
        return name;
    };
    std::vector<FeatherOS::User::DirectoryEntry> entries(4);
    for (int schedule = 0; schedule < 10000; ++schedule)
    {
        while (present.size() < 10)
        {
            add();
        }
        std::set<std::string> stable = present;
        std::set<std::string> existed = present;
        std::map<std::string, int> seen;
        uint64_t cursor = 0;
        uint64_t count = 1;
        for (int calls = 0; count != 0; ++calls)
        {
            REQUIRE(calls < 500);
            count = FeatherOS::Files::ReadDirectoryEntries(
                "/tmp", &cursor, entries.data(), 1 + below(4), FeatherOS::Testing::Root());
            REQUIRE(count <= 4);
            for (uint64_t index = 0; index < count; ++index)
            {
                ++seen[entries[index].name];
            }
            for (uint32_t changes = calls < 20 ? below(4) : 0; changes > 0; --changes)
            {
                if (present.size() < 20 && (present.empty() || below(2) == 0))
                {
                    existed.insert(add());
                }
                else
                {
                    stable.erase(remove());
                }
            }
        }
        INFO("schedule " << schedule);
        for (const auto& [name, times] : seen)
        {
            REQUIRE(existed.contains(name));
        }
        for (const std::string& name : stable)
        {
            INFO(name);
            REQUIRE(seen[name] == 1);
        }
        while (present.size() > 10)
        {
            remove();
        }
    }
    FeatherOS::Tmpfs::Reset();
}

TEST_CASE("a process that exits during a walk of /proc makes it skip no other",
          "[directory-cursor]")
{
    live_processes = {1, 4, 12, 20};
    FeatherOS::Procfs::SetSource({FakeProcessAt, FakeProcessStatus, FakeMemoryStatus,
                                  FakeSystemStatus, FakeMountAt, nullptr, nullptr, nullptr, nullptr,
                                  LiveProcessFrom});
    std::vector<std::string> seen;
    FeatherOS::User::DirectoryEntry entry{};
    uint64_t cursor = 0;
    while (FeatherOS::Files::ReadDirectoryEntries("/proc", &cursor, &entry, 1,
                                                  FeatherOS::Testing::Root()) == 1)
    {
        seen.emplace_back(entry.name);
        if (seen.back() == "4")
        {
            live_processes = {12, 20};
        }
    }
    REQUIRE(seen == std::vector<std::string>{
                        "meminfo",   "stat",    "mounts",   "usb",   "kmsg", "partitions", "fsstat",
                        "diskstats", "netstat", "accounts", "power", "acpi", "battery",    "perf",
                        "entropy",   "clock",   "crashes",  "1",     "4",    "12",
                        "20"});
    UseFakeProcesses();
}

namespace
{

FeatherOS::Sync::VolumeMutex* listed_volume = nullptr;
bool held_while_listing = false;

void NoteListing(const char* point)
{
    if (std::string_view(point) == "list.held")
    {
        held_while_listing = listed_volume->HeldByCurrentTask();
    }
}

} // namespace

TEST_CASE("the cursor call holds the volume from its check on and nests no mount's lock",
          "[directory-cursor]")
{
    namespace Files = FeatherOS::Files;
    const auto& root = FeatherOS::Testing::Root();
    REQUIRE(Files::Unmount("/tmp", NoWorkingDirectory, root) == 0);
    REQUIRE(Files::Mount("tmp", "/dev/scratch", "tmpfs", root) == 0);
    const char* inner = nullptr;
    listed_volume = &FeatherOS::VFS::Locate("/dev", &inner)->VolumeLock();
    held_while_listing = false;
    FeatherOS::User::FileStatus mounted{};
    REQUIRE(Files::Stat("/dev/scratch", &mounted, root) == 0);
    const int violations = TestScheduler::volume_violations;

    Files::Testing::SetPauseHook(NoteListing);
    FeatherOS::User::DirectoryEntry entry{};
    uint64_t cursor = 0;
    const uint64_t count = Files::ReadDirectoryEntries("/dev", &cursor, &entry, 1, root);
    Files::Testing::SetPauseHook(nullptr);

    REQUIRE(count == 1);
    REQUIRE(std::string_view(entry.name) == "scratch");
    REQUIRE(entry.node == mounted.node);
    REQUIRE(held_while_listing);
    REQUIRE_FALSE(listed_volume->HeldByCurrentTask());
    REQUIRE(TestScheduler::volume_violations == violations);
    REQUIRE(Files::Unmount("/dev/scratch", NoWorkingDirectory, root) == 0);
    REQUIRE(Files::Mount("tmp", "/tmp", "tmpfs", root) == 0);
}

TEST_CASE("/dev/kmsg logs written lines and keeps a writer from forging one")
{
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t kmsg = FeatherOS::Files::Open(&table, "/dev/kmsg", OpenWrite, Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(kmsg));
    const char text[] = "build: demo Debug total=1.000\n\nsecond\x01line\n";
    REQUIRE(FeatherOS::Files::Write(&table, kmsg, text, sizeof(text) - 1) == sizeof(text) - 1);
    static char log[FeatherOS::KernelLog::Capacity];
    FeatherOS::KernelLog::Snapshot(log, sizeof(log));
    const std::string_view logged(log);
    REQUIRE(logged.find("KERN/I: build: demo Debug total=1.000\n") != std::string_view::npos);
    REQUIRE(logged.find("KERN/I: second?line\n") != std::string_view::npos);
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/dev/kmsg", &status, Root()) == 0);
    REQUIRE((status.mode & 0777) == 0622);
}
