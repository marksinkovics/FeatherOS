#include <catch2/catch_test_macros.hpp>

#include "kernel/accounts.h"
#include "kernel/files.h"
#include "kernel/filesystem/tmpfs.h"
#include "kernel/pipe.h"
#include "kernel/terminal/pseudo_terminal.h"
#include "support/scheduler_stubs.h"
#include "user/syscall_abi.h"

#include <string>

namespace
{

namespace Accounts = FeatherOS::Accounts;
namespace Tmpfs = FeatherOS::Tmpfs;
namespace Pipes = FeatherOS::Pipes;
namespace PseudoTerminals = FeatherOS::PseudoTerminals;
namespace Files = FeatherOS::Files;
namespace User = FeatherOS::User;
using Accounts::Resource;

constexpr Accounts::Payer Tenant{1000, false, false};
constexpr Accounts::Payer Neighbour{1001, false, false};

uint64_t Charged(const Accounts::Payer& payer, Resource resource)
{
    return Accounts::Charged(payer.user, resource);
}

struct Pools
{
    Pools(uint64_t tmp_bytes, uint64_t tmp_entries, uint64_t ptys, uint64_t ram = 1ULL << 40)
    {
        Accounts::Reset();
        Tmpfs::Reset();
        uint64_t pools[Accounts::ResourceCount] = {};
        pools[static_cast<size_t>(Resource::TmpBytes)] = tmp_bytes;
        pools[static_cast<size_t>(Resource::TmpEntries)] = tmp_entries;
        pools[static_cast<size_t>(Resource::PseudoTerminals)] = ptys;
        Accounts::Configure(1000, ram, pools);
    }
    ~Pools()
    {
        Tmpfs::Reset();
        Accounts::Reset();
    }
};

bool WriteText(uint32_t node, const std::string& text, uint64_t* written)
{
    return Tmpfs::Write(node, 0, text.data(), text.size(), written);
}

} // namespace

TEST_CASE("tmpfs S5: entries are charged at creation and given back by every way out",
          "[tmpfs_charge]")
{
    Pools pools(16384, 8, 0);
    uint32_t node = 0;
    REQUIRE(Tmpfs::Create(Tmpfs::Root::Tmp, "a", &node, Tmpfs::DefaultFile, Tenant));
    REQUIRE(Tmpfs::MakeDirectory(Tmpfs::Root::Tmp, "d", Tmpfs::DefaultDirectory, Tenant));
    CHECK(Charged(Tenant, Resource::TmpEntries) == 2);
    // The user's quarter of 8 is 2: a third entry is refused and takes no slot.
    CHECK_FALSE(Tmpfs::Create(Tmpfs::Root::Tmp, "b", &node, Tmpfs::DefaultFile, Tenant));
    CHECK_FALSE(Tmpfs::SymbolicLink(Tmpfs::Root::Tmp, "l", "a", &node, Tmpfs::DefaultLink, Tenant));
    CHECK(Charged(Tenant, Resource::TmpEntries) == 2);
    CHECK(Tmpfs::UsedEntries() == 2);
    CHECK(Charged(Tenant, Resource::TmpBytes) == 0);

    CHECK(Tmpfs::Remove(Tmpfs::Root::Tmp, "a"));
    CHECK(Tmpfs::RemoveDirectory(Tmpfs::Root::Tmp, "d"));
    CHECK(Charged(Tenant, Resource::TmpEntries) == 0);

    // A link takes an entry and its target's bytes, and both go back with it.
    REQUIRE(Tmpfs::SymbolicLink(Tmpfs::Root::Tmp, "l", "target", &node, Tmpfs::DefaultLink, Tenant));
    CHECK(Charged(Tenant, Resource::TmpEntries) == 1);
    CHECK(Charged(Tenant, Resource::TmpBytes) > 0);
    CHECK(Tmpfs::Remove(Tmpfs::Root::Tmp, "l"));
    CHECK(Charged(Tenant, Resource::TmpEntries) == 0);
    CHECK(Charged(Tenant, Resource::TmpBytes) == 0);

    // Reset gives back what is still there.
    REQUIRE(Tmpfs::Create(Tmpfs::Root::Tmp, "a", &node, Tmpfs::DefaultFile, Tenant));
    uint64_t written = 0;
    REQUIRE(WriteText(node, "hello", &written));
    CHECK(Charged(Tenant, Resource::TmpBytes) > 0);
    Tmpfs::Reset();
    CHECK(Charged(Tenant, Resource::TmpEntries) == 0);
    CHECK(Charged(Tenant, Resource::TmpBytes) == 0);
}

TEST_CASE("tmpfs S5: bytes are charged as a file grows and a write past the account is short",
          "[tmpfs_charge]")
{
    Pools pools(16384, 128, 0);
    uint32_t node = 0;
    REQUIRE(Tmpfs::Create(Tmpfs::Root::Tmp, "a", &node, Tmpfs::DefaultFile, Tenant));
    uint64_t written = 0;
    REQUIRE(WriteText(node, std::string(3000, 'x'), &written));
    const uint64_t capacity = Charged(Tenant, Resource::TmpBytes);
    CHECK(capacity >= 3000);
    CHECK(capacity <= 4096);
    // The quarter of 16384 is 4096 bytes. A write that would pass it is short, at what the file
    // holds already; one that fits grows the file only as far as it needs.
    CHECK_FALSE(WriteText(node, std::string(10000, 'y'), &written));
    CHECK(written == 3000);
    CHECK(Charged(Tenant, Resource::TmpBytes) == 3000);
    const std::string more(1000, 'z');
    REQUIRE(Tmpfs::Write(node, 3000, more.data(), more.size(), &written));
    CHECK(Charged(Tenant, Resource::TmpBytes) == 4000);
    CHECK(Tmpfs::UsedBytes() == 4000);
    CHECK_FALSE(Tmpfs::Write(node, 4000, more.data(), more.size(), &written));
    CHECK(written == 0);
    CHECK(Charged(Tenant, Resource::TmpBytes) == 4000);

    // Another user is not held back by this one's account.
    uint32_t other = 0;
    REQUIRE(Tmpfs::Create(Tmpfs::Root::Tmp, "b", &other, Tmpfs::DefaultFile, Neighbour));
    REQUIRE(WriteText(other, std::string(100, 'z'), &written));
    CHECK(Charged(Neighbour, Resource::TmpBytes) >= 100);

    // Truncating to nothing gives the bytes back, and so does removing a file.
    REQUIRE(Tmpfs::Truncate(node, 0));
    CHECK(Charged(Tenant, Resource::TmpBytes) == 0);
    REQUIRE(WriteText(node, std::string(100, 'x'), &written));
    CHECK(Charged(Tenant, Resource::TmpBytes) > 0);
    CHECK(Tmpfs::Remove(Tmpfs::Root::Tmp, "a"));
    CHECK(Charged(Tenant, Resource::TmpBytes) == 0);
    CHECK(Tmpfs::Remove(Tmpfs::Root::Tmp, "b"));
    CHECK(Charged(Neighbour, Resource::TmpBytes) == 0);
    CHECK(Charged(Neighbour, Resource::TmpEntries) == 0);
}

TEST_CASE("tmpfs S5: a rename over a file gives that file's charges to its own payer",
          "[tmpfs_charge]")
{
    Pools pools(16384, 128, 0);
    uint32_t from = 0;
    uint32_t to = 0;
    REQUIRE(Tmpfs::Create(Tmpfs::Root::Tmp, "from", &from, Tmpfs::DefaultFile, Tenant));
    REQUIRE(Tmpfs::Create(Tmpfs::Root::Tmp, "to", &to, Tmpfs::DefaultFile, Neighbour));
    uint64_t written = 0;
    REQUIRE(WriteText(from, "one", &written));
    REQUIRE(WriteText(to, "two", &written));
    REQUIRE(Tmpfs::Rename(Tmpfs::Root::Tmp, "from", "to"));
    CHECK(Charged(Neighbour, Resource::TmpEntries) == 0);
    CHECK(Charged(Neighbour, Resource::TmpBytes) == 0);
    CHECK(Charged(Tenant, Resource::TmpEntries) == 1);
    CHECK(Charged(Tenant, Resource::TmpBytes) > 0);
}

TEST_CASE("pty S5: a pair is charged to its opener and given back when both ends close",
          "[pty_charge]")
{
    Pools pools(0, 0, 16);
    PseudoTerminals::Pair* pairs[5] = {};
    for (int index = 0; index < 4; ++index)
    {
        REQUIRE(PseudoTerminals::Create(&pairs[index], Tenant) == 0);
    }
    CHECK(Charged(Tenant, Resource::PseudoTerminals) == 4);
    const uint64_t bytes = Charged(Tenant, Resource::KernelBytes);
    CHECK(bytes > 0);
    // A quarter of 16 pairs is 4: the fifth fails as a full table does, and keeps nothing.
    CHECK(PseudoTerminals::Create(&pairs[4], Tenant) == User::SyscallErrorNoDevice);
    CHECK(Charged(Tenant, Resource::PseudoTerminals) == 4);
    CHECK(Charged(Tenant, Resource::KernelBytes) == bytes);
    PseudoTerminals::Pair* other = nullptr;
    REQUIRE(PseudoTerminals::Create(&other, Neighbour) == 0);

    for (int index = 0; index < 4; ++index)
    {
        PseudoTerminals::CloseMaster(pairs[index]);
    }
    PseudoTerminals::CloseMaster(other);
    CHECK(Charged(Tenant, Resource::PseudoTerminals) == 0);
    CHECK(Charged(Tenant, Resource::KernelBytes) == 0);
    CHECK(Charged(Neighbour, Resource::PseudoTerminals) == 0);
    CHECK(Charged(Neighbour, Resource::KernelBytes) == 0);
}

TEST_CASE("pipe S5: a pipe's bytes are charged and given back with its last end", "[pipe_charge]")
{
    Pools pools(0, 0, 0);
    Pipes::Pipe* pipe = Pipes::Create(Tenant);
    REQUIRE(pipe != nullptr);
    CHECK(Charged(Tenant, Resource::KernelBytes) >= Pipes::Capacity);
    Pipes::CloseEnd(pipe, false);
    CHECK(Charged(Tenant, Resource::KernelBytes) >= Pipes::Capacity);
    Pipes::CloseEnd(pipe, true);
    CHECK(Charged(Tenant, Resource::KernelBytes) == 0);
}

TEST_CASE("pipe S5: an account that cannot afford a pipe makes no pipe and no descriptors",
          "[pipe_charge]")
{
    Pools pools(0, 0, 0, 8 * 1000);
    CHECK(Pipes::Create(Tenant) == nullptr);
    CHECK(Charged(Tenant, Resource::KernelBytes) == 0);

    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    uint64_t reader = 0;
    uint64_t writer = 0;
    CHECK(Files::CreatePipe(&table, 0, &reader, &writer, Tenant) == User::SyscallErrorNoMemory);
    CHECK(Charged(Tenant, Resource::KernelBytes) == 0);
    // uid 0 is never refused.
    REQUIRE(Files::CreatePipe(&table, 0, &reader, &writer, {}) == 0);
    Files::CloseAll(&table);
    CHECK(Accounts::Charged(0, Resource::KernelBytes) == 0);
}
