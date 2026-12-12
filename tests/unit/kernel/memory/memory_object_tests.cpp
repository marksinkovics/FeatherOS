#include <catch2/catch_test_macros.hpp>

#include "kernel/files.h"
#include "kernel/memory/memory_object.h"
#include "kernel/memory/page_allocator.h"
#include "user/syscall_abi.h"

#include "support/heap_failure.h"
#include "support/page_cache_host.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace
{

namespace Memory = FeatherOS::Memory;
namespace Accounts = FeatherOS::Accounts;
namespace Files = FeatherOS::Files;
namespace User = FeatherOS::User;

constexpr std::uint64_t PageSize = Memory::PageSize;

std::uint8_t* FrameBytes(std::uint64_t frame)
{
    return reinterpret_cast<std::uint8_t*>(Memory::HhdmOffset() + frame);
}

bool IsError(std::uint64_t value)
{
    return User::IsSyscallError(value);
}

// The owners the hooks know: a limit and a charge each. A process that ended is erased, as the
// kernel's hooks find nothing for it.
struct FakeOwners
{
    std::mutex lock;
    std::map<std::uint64_t, std::uint64_t> limit;
    std::map<std::uint64_t, std::uint64_t> charged;
    std::atomic<int> charge_calls{0};
    std::atomic<int> uncharge_calls{0};
    std::atomic<int> uncharge_of_missing{0};
    std::atomic<int> charges_taken{0};
    // The most frames the allocator had out, over the test's start, when charge was called.
    std::atomic<std::uint64_t> held_at_charge{0};
};

FakeOwners owners;

std::uint64_t free_at_start = 0;

bool FakeCharge(std::uint64_t owner, std::uint64_t pages, Accounts::Payer* payer)
{
    const std::uint64_t held = free_at_start - Memory::FreeFrameCount();
    std::uint64_t seen = owners.held_at_charge.load();
    while (held > seen && !owners.held_at_charge.compare_exchange_weak(seen, held))
    {
    }
    std::lock_guard guard(owners.lock);
    ++owners.charge_calls;
    const auto found = owners.limit.find(owner);
    if (found == owners.limit.end() || owners.charged[owner] + pages > found->second)
    {
        return false;
    }
    const Accounts::Payer who = {static_cast<std::uint32_t>(1000 + owner), false, false};
    if (!Accounts::Charge(who, Accounts::Resource::UserPages, pages))
    {
        return false;
    }
    *payer = who;
    owners.charged[owner] += pages;
    ++owners.charges_taken;
    return true;
}

void FakeUncharge(std::uint64_t owner, std::uint64_t pages, const Accounts::Payer& payer)
{
    Accounts::Uncharge(payer, Accounts::Resource::UserPages, pages);
    std::lock_guard guard(owners.lock);
    ++owners.uncharge_calls;
    if (owners.limit.find(owner) == owners.limit.end())
    {
        ++owners.uncharge_of_missing;
        return;
    }
    owners.charged[owner] -= pages;
}

// Leaves the host allocator and the hooks as they were, and checks no test leaked a frame.
class Setup
{
public:
    explicit Setup(std::uint64_t first_limit = 1000, std::uint64_t second_limit = 1000)
    {
        REQUIRE(HostPageCache::EnsureAllocator());
        Memory::SetFrameReclaimer(nullptr);
        free_before = Memory::FreeFrameCount();
        free_at_start = free_before;
        owners.held_at_charge = 0;
        owners.limit = {{1, first_limit}, {2, second_limit}};
        owners.charged.clear();
        owners.charge_calls = 0;
        owners.charges_taken = 0;
        owners.uncharge_calls = 0;
        owners.uncharge_of_missing = 0;
        Memory::SetObjectOwnerHooks({FakeCharge, FakeUncharge});
        Memory::SetObjectPageCap(0);
        Accounts::Reset();
    }

    ~Setup()
    {
        Memory::SetObjectPageCap(0);
        Memory::SetObjectOwnerHooks({});
    }

    Setup(const Setup&) = delete;
    Setup& operator=(const Setup&) = delete;

    void RequireNoLeak() const
    {
        REQUIRE(Accounts::Charged(1001, Accounts::Resource::UserPages) == 0);
        REQUIRE(Accounts::Charged(1002, Accounts::Resource::UserPages) == 0);
        REQUIRE(Memory::FreeFrameCount() == free_before);
        REQUIRE(Memory::SharedObjectPages() == 0);
    }

    std::uint64_t free_before = 0;
};

std::uint64_t Charged(std::uint64_t owner)
{
    std::lock_guard guard(owners.lock);
    return owners.charged[owner];
}

// Takes every free frame but `keep` of them and fills those taken with value.
std::vector<std::uint64_t> TakeAllFramesBut(std::uint64_t keep, std::uint8_t value)
{
    std::vector<std::uint64_t> held;
    std::uint64_t frame;
    while (Memory::FreeFrameCount() > keep && Memory::AllocatePageFrame(&frame))
    {
        std::memset(FrameBytes(frame), value, PageSize);
        held.push_back(frame);
    }
    return held;
}

void GiveBack(const std::vector<std::uint64_t>& frames)
{
    for (const std::uint64_t frame : frames)
    {
        REQUIRE(Memory::FreePageFrame(frame));
    }
}

bool IsZero(std::uint64_t frame)
{
    const std::uint8_t* bytes = FrameBytes(frame);
    for (std::uint64_t offset = 0; offset < PageSize; ++offset)
    {
        if (bytes[offset] != 0)
        {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("memory object T6: create, size, retain and release", "[memory_object]")
{
    Setup setup;
    GiveBack(TakeAllFramesBut(0, 0xA5));

    Memory::Object* object = Memory::CreateObject();
    REQUIRE(object != nullptr);
    REQUIRE(Memory::ObjectPages(object) == 0);
    REQUIRE(Memory::SharedObjectPages() == 0);

    REQUIRE(Memory::SizeObject(object, 3, 1) == 0);
    REQUIRE(Memory::ObjectPages(object) == 3);
    REQUIRE(Memory::SharedObjectPages() == 3);
    REQUIRE(Charged(1) == 3);
    REQUIRE(Memory::FreeFrameCount() == setup.free_before - 3);
    for (std::uint64_t page = 0; page < 3; ++page)
    {
        REQUIRE(IsZero(Memory::ObjectFrame(object, page)));
    }

    Memory::RetainObject(object);
    Memory::ReleaseObject(object);
    REQUIRE(Memory::ObjectPages(object) == 3);
    REQUIRE(Memory::SharedObjectPages() == 3);
    REQUIRE(owners.uncharge_calls == 0);

    Memory::ReleaseObject(object);
    REQUIRE(Charged(1) == 0);
    REQUIRE(owners.uncharge_calls == 1);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: an object that is never sized frees nothing and gives nothing back",
          "[memory_object]")
{
    Setup setup;
    Memory::Object* object = Memory::CreateObject();
    REQUIRE(object != nullptr);
    REQUIRE(Memory::SizeObject(object, 0, 1) == 0);
    REQUIRE(Memory::ObjectPages(object) == 0);
    Memory::ReleaseObject(object);
    REQUIRE(owners.charge_calls == 0);
    REQUIRE(owners.uncharge_calls == 0);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: sizing twice, with the same and with another size (I9)",
          "[memory_object]")
{
    Setup setup;
    Memory::Object* object = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(object, 4, 1) == 0);
    const std::uint64_t first_frame = Memory::ObjectFrame(object, 0);
    const std::uint64_t last_frame = Memory::ObjectFrame(object, 3);

    REQUIRE(Memory::SizeObject(object, 4, 2) == 0);
    REQUIRE(Memory::SizeObject(object, 5, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(Memory::SizeObject(object, 3, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(Memory::SizeObject(object, 0, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(Memory::ObjectPages(object) == 4);
    REQUIRE(Memory::ObjectFrame(object, 0) == first_frame);
    REQUIRE(Memory::ObjectFrame(object, 3) == last_frame);
    // Only the first sizing took frames and a charge, and the second owner paid nothing.
    REQUIRE(owners.charge_calls == 1);
    REQUIRE(Charged(1) == 4);
    REQUIRE(Charged(2) == 0);
    REQUIRE(Memory::FreeFrameCount() == setup.free_before - 4);
    REQUIRE(Memory::SharedObjectPages() == 4);

    Memory::ReleaseObject(object);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: the per-object, system and owner limits", "[memory_object]")
{
    Setup setup(10, 1000);
    Memory::Object* object = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(object, User::MaximumObjectPages + 1, 1) ==
            User::SyscallErrorFileTooLarge);
    REQUIRE(Memory::SizeObject(object, UINT64_MAX, 1) == User::SyscallErrorFileTooLarge);
    REQUIRE(Memory::SizeObject(object, User::MaximumObjectPages, 1) ==
            User::SyscallErrorNoMemory);

    // The owner's limit is its own count, over all its objects.
    REQUIRE(Memory::SizeObject(object, 11, 1) == User::SyscallErrorNoMemory);
    REQUIRE(Memory::ObjectPages(object) == 0);
    REQUIRE(Charged(1) == 0);
    REQUIRE(Memory::SizeObject(object, 6, 1) == 0);
    Memory::Object* second = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(second, 5, 1) == User::SyscallErrorNoMemory);
    REQUIRE(Memory::SizeObject(second, 4, 1) == 0);
    REQUIRE(Charged(1) == 10);
    // An owner that does not exist cannot be charged.
    Memory::Object* orphan = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(orphan, 1, 99) == User::SyscallErrorNoMemory);

    // The system cap counts every object's pages, whoever owns them.
    Memory::SetObjectPageCap(15);
    Memory::Object* third = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(third, 6, 2) == User::SyscallErrorNoMemory);
    REQUIRE(Memory::SizeObject(third, 5, 2) == 0);
    REQUIRE(Memory::SharedObjectPages() == 15);
    REQUIRE(Charged(2) == 5);

    // Destroying one gives its share back to the cap and to its owner.
    Memory::ReleaseObject(second);
    REQUIRE(Memory::SharedObjectPages() == 11);
    REQUIRE(Charged(1) == 6);
    REQUIRE(Memory::SizeObject(orphan, 4, 2) == 0);
    Memory::ReleaseObject(orphan);
    Memory::ReleaseObject(third);
    Memory::ReleaseObject(object);
    REQUIRE(Charged(1) == 0);
    REQUIRE(Charged(2) == 0);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: a missing frame at each page leaves size 0 and no charge (I11)",
          "[memory_object]")
{
    Setup setup;
    for (std::uint64_t available = 0; available < 8; ++available)
    {
        Memory::Object* object = Memory::CreateObject();
        const std::vector<std::uint64_t> held = TakeAllFramesBut(available, 0xA5);
        REQUIRE(Memory::FreeFrameCount() == available);

        REQUIRE(Memory::SizeObject(object, available + 1, 1) == User::SyscallErrorNoMemory);
        REQUIRE(Memory::ObjectPages(object) == 0);
        REQUIRE(Memory::SharedObjectPages() == 0);
        REQUIRE(Charged(1) == 0);
        // The reservation was taken and given back once.
        REQUIRE(owners.charge_calls == 1);
        REQUIRE(owners.uncharge_calls == 1);
        // Every frame it did take went back.
        REQUIRE(Memory::FreeFrameCount() == available);

        GiveBack(held);
        // The failure left the object usable, and the retry takes and zeroes its frames.
        REQUIRE(Memory::SizeObject(object, available + 1, 1) == 0);
        REQUIRE(Memory::ObjectPages(object) == available + 1);
        Memory::ReleaseObject(object);
        setup.RequireNoLeak();
        owners.charge_calls = 0;
        owners.uncharge_calls = 0;
    }
}

TEST_CASE("memory object T6: a failed array allocation and a refused charge leave nothing",
          "[memory_object]")
{
    Setup setup(3, 1000);
    Memory::Object* object = Memory::CreateObject();
    {
        Memory::Testing::FailZeroedAllocations array_fails(3, sizeof(std::uint64_t));
        REQUIRE(Memory::SizeObject(object, 3, 1) == User::SyscallErrorNoMemory);
    }
    REQUIRE(Memory::ObjectPages(object) == 0);
    REQUIRE(Charged(1) == 0);
    REQUIRE(Memory::FreeFrameCount() == setup.free_before);

    // The owner's limit refuses before any frame is taken, and there is nothing to give back.
    owners.charge_calls = 0;
    owners.uncharge_calls = 0;
    REQUIRE(Memory::SizeObject(object, 4, 1) == User::SyscallErrorNoMemory);
    REQUIRE(owners.charge_calls == 1);
    REQUIRE(owners.held_at_charge == 0);
    REQUIRE(owners.uncharge_calls == 0);
    REQUIRE(Memory::ObjectPages(object) == 0);
    REQUIRE(Charged(1) == 0);
    REQUIRE(Memory::SharedObjectPages() == 0);
    REQUIRE(Memory::FreeFrameCount() == setup.free_before);
    REQUIRE(Memory::SizeObject(object, 3, 1) == 0);
    Memory::ReleaseObject(object);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: the charge goes back once, and not at all for an owner that ended",
          "[memory_object]")
{
    Setup setup;
    Memory::Object* kept = Memory::CreateObject();
    Memory::Object* orphaned = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(kept, 2, 1) == 0);
    REQUIRE(Memory::SizeObject(orphaned, 3, 2) == 0);
    REQUIRE(Memory::SharedObjectPages() == 5);

    // The owner exits while others hold the object: it lives on, its charge went with the process.
    {
        std::lock_guard guard(owners.lock);
        owners.limit.erase(2);
        owners.charged.erase(2);
    }
    Memory::RetainObject(orphaned);
    Memory::ReleaseObject(orphaned);
    REQUIRE(Memory::SharedObjectPages() == 5);
    REQUIRE(Memory::ObjectPages(orphaned) == 3);
    REQUIRE(owners.uncharge_calls == 0);

    Memory::ReleaseObject(orphaned);
    // The hook ran for an owner it does not know and changed nothing; the system total is back.
    REQUIRE(owners.uncharge_calls == 1);
    REQUIRE(owners.uncharge_of_missing == 1);
    REQUIRE(Memory::SharedObjectPages() == 2);
    REQUIRE(Charged(1) == 2);

    Memory::ReleaseObject(kept);
    REQUIRE(owners.uncharge_calls == 2);
    REQUIRE(Charged(1) == 0);
    setup.RequireNoLeak();
}

TEST_CASE("accounts S5-2 T5: an object freed after its owner is gone gives back its user's pages",
          "[memory_object][accounts]")
{
    Setup setup;
    Memory::Object* object = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(object, 3, 2) == 0);
    REQUIRE(Accounts::Charged(1002, Accounts::Resource::UserPages) == 3);
    {
        std::lock_guard guard(owners.lock);
        owners.limit.erase(2);
        owners.charged.erase(2);
    }
    Memory::RetainObject(object);
    Memory::ReleaseObject(object);
    REQUIRE(Accounts::Charged(1002, Accounts::Resource::UserPages) == 3);
    Memory::ReleaseObject(object);
    REQUIRE(Accounts::Charged(1002, Accounts::Resource::UserPages) == 0);
    setup.RequireNoLeak();
}

TEST_CASE("accounts S5-2 T5: an account that refuses leaves the object unsized and nothing charged",
          "[memory_object][accounts]")
{
    Setup setup;
    const std::uint64_t pools[Accounts::ResourceCount] = {};
    Accounts::Configure(40, 1 << 20, pools);
    Memory::Object* object = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(object, 21, 1) == User::SyscallErrorNoMemory);
    REQUIRE(Memory::ObjectPages(object) == 0);
    REQUIRE(Charged(1) == 0);
    REQUIRE(Memory::SharedObjectPages() == 0);
    REQUIRE(Memory::SizeObject(object, 20, 1) == 0);
    Memory::ReleaseObject(object);
    Accounts::Reset();
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: without hooks nothing is charged", "[memory_object]")
{
    Setup setup;
    Memory::SetObjectOwnerHooks({});
    Memory::Object* object = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(object, 2, 1) == 0);
    Memory::ReleaseObject(object);
    REQUIRE(owners.charge_calls == 0);
    REQUIRE(owners.uncharge_calls == 0);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: a descriptor over a memory object", "[memory_object]")
{
    Setup setup;
    GiveBack(TakeAllFramesBut(0, 0xA5));
    Files::Table table{};
    const std::uint64_t descriptor = Files::CreateMemoryObject(&table, 0);
    REQUIRE_FALSE(IsError(descriptor));
    REQUIRE(Files::KindOf(&table, descriptor) == Files::Kind::Memory);
    REQUIRE(Files::CreateMemoryObject(&table, 2) == User::SyscallErrorInvalidArgument);

    User::FileStatus status = {};
    REQUIRE(Files::StatDescriptor(&table, descriptor, &status) == 0);
    REQUIRE(status.type == User::FileType::Regular);
    REQUIRE((status.mode & User::ModeTypeMask) == User::ModeRegular);
    REQUIRE(status.size == 0);

    // Negative lengths, other kinds and bad descriptors.
    REQUIRE(Files::Truncate(&table, descriptor, static_cast<std::uint64_t>(-1), 1) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Truncate(&table, descriptor, UINT64_MAX / 2 + 1, 1) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Truncate(&table, 77, 4096, 1) == User::SyscallErrorBadDescriptor);
    REQUIRE(Files::Truncate(&table, descriptor, 0, 1) == 0);
    REQUIRE(Memory::SharedObjectPages() == 0);

    // A length rounds up to pages; near 2^63 it is too large, not wrapped.
    REQUIRE(Files::Truncate(&table, descriptor, INT64_MAX, 1) == User::SyscallErrorFileTooLarge);
    REQUIRE(Files::Truncate(&table, descriptor, User::MaximumObjectPages * PageSize + 1, 1) ==
            User::SyscallErrorFileTooLarge);
    REQUIRE(Files::Truncate(&table, descriptor, 5000, 1) == 0);
    REQUIRE(Memory::SharedObjectPages() == 2);
    REQUIRE(Files::StatDescriptor(&table, descriptor, &status) == 0);
    REQUIRE(status.size == 2 * PageSize);
    REQUIRE(Files::Truncate(&table, descriptor, 8192, 1) == 0);
    REQUIRE(Files::Truncate(&table, descriptor, 8193, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Truncate(&table, descriptor, 0, 1) == User::SyscallErrorInvalidArgument);

    // read, write and seek never reach the frames.
    std::uint8_t byte = 0;
    REQUIRE(Files::Read(&table, descriptor, &byte, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Read(&table, descriptor, nullptr, 0) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Write(&table, descriptor, &byte, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Seek(&table, descriptor, 0, User::SeekFromStart) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Files::PollEvents(&table, descriptor) ==
            (User::PollReadable | User::PollWritable));

    // Another kind of descriptor is EINVAL for Truncate.
    std::uint64_t read_end = 0;
    std::uint64_t write_end = 0;
    REQUIRE(Files::CreatePipe(&table, 0, &read_end, &write_end) == 0);
    REQUIRE(Files::Truncate(&table, read_end, 4096, 1) == User::SyscallErrorInvalidArgument);
    Memory::Object* object = nullptr;
    REQUIRE(Files::FindMemoryObject(&table, read_end, &object) == User::SyscallErrorNoDevice);
    REQUIRE(Files::FindMemoryObject(&table, 77, &object) == User::SyscallErrorBadDescriptor);

    Files::CloseAll(&table);
    REQUIRE(owners.uncharge_calls == 1);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: dup and inheritance share the object, the last close releases it",
          "[memory_object]")
{
    Setup setup;
    Files::Table parent{};
    const std::uint64_t kept = Files::CreateMemoryObject(&parent, 0);
    const std::uint64_t closing = Files::CreateMemoryObject(&parent, User::MemoryObjectCloseOnExec);
    REQUIRE(Files::Truncate(&parent, kept, 3 * PageSize, 1) == 0);
    REQUIRE(Files::Truncate(&parent, closing, 2 * PageSize, 1) == 0);
    REQUIRE(Memory::SharedObjectPages() == 5);

    Files::Table child{};
    REQUIRE(Files::Inherit(&child, &parent));
    REQUIRE(Files::KindOf(&child, kept) == Files::Kind::Memory);
    REQUIRE(Files::KindOf(&child, closing) == Files::Kind::None);

    const std::uint64_t copy = Files::Duplicate(&parent, kept, 0, 0);
    REQUIRE_FALSE(IsError(copy));
    Memory::Object* seen = nullptr;
    Memory::Object* seen_copy = nullptr;
    REQUIRE(Files::FindMemoryObject(&parent, kept, &seen) == 0);
    REQUIRE(Files::FindMemoryObject(&child, kept, &seen_copy) == 0);
    REQUIRE(seen == seen_copy);
    Memory::ReleaseObject(seen);
    Memory::ReleaseObject(seen_copy);

    // The close-on-exec object goes with its only descriptor, the shared one with its last.
    REQUIRE(Files::Close(&parent, closing) == 0);
    REQUIRE(Memory::SharedObjectPages() == 3);
    REQUIRE(Files::Close(&parent, kept) == 0);
    REQUIRE(Files::Close(&parent, copy) == 0);
    REQUIRE(Memory::SharedObjectPages() == 3);
    REQUIRE(Files::Truncate(&child, kept, 3 * PageSize, 2) == 0);
    Files::CloseAll(&parent);
    REQUIRE(Memory::SharedObjectPages() == 3);
    REQUIRE(Charged(1) == 3);
    Files::CloseAll(&child);
    REQUIRE(Memory::SharedObjectPages() == 0);
    REQUIRE(Charged(1) == 0);
    REQUIRE(owners.uncharge_calls == 2);
    setup.RequireNoLeak();
}

TEST_CASE("memory object T6: a held reference outlives the descriptor's close", "[memory_object]")
{
    Setup setup;
    Files::Table table{};
    const std::uint64_t descriptor = Files::CreateMemoryObject(&table, 0);
    REQUIRE(Files::Truncate(&table, descriptor, PageSize, 1) == 0);
    Memory::Object* object = nullptr;
    REQUIRE(Files::FindMemoryObject(&table, descriptor, &object) == 0);
    REQUIRE(Files::Close(&table, descriptor) == 0);
    REQUIRE(Memory::ObjectPages(object) == 1);
    REQUIRE(IsZero(Memory::ObjectFrame(object, 0)));
    REQUIRE(Memory::SharedObjectPages() == 1);
    Memory::ReleaseObject(object);
    setup.RequireNoLeak();
    Files::CloseAll(&table);
}

TEST_CASE("memory object T6: two threads sizing one object, exactly one wins", "[memory_object][concurrency]")
{
    Setup setup;
    for (int round = 0; round < 200; ++round)
    {
        Memory::Object* object = Memory::CreateObject();
        std::atomic<int> start{0};
        std::uint64_t results[4] = {};
        // Two sizes, two owners, two threads each.
        const std::uint64_t pages[4] = {2, 3, 2, 3};
        const std::uint64_t who[4] = {1, 2, 1, 2};
        std::vector<std::thread> threads;
        for (int index = 0; index < 4; ++index)
        {
            threads.emplace_back(
                [&, index]
                {
                    start.fetch_add(1);
                    while (start.load() < 4)
                    {
                    }
                    results[index] = Memory::SizeObject(object, pages[index], who[index]);
                });
        }
        for (std::thread& thread : threads)
        {
            thread.join();
        }
        const std::uint64_t size = Memory::ObjectPages(object);
        REQUIRE((size == 2 || size == 3));
        int wins = 0;
        for (int index = 0; index < 4; ++index)
        {
            wins += results[index] == 0 ? 1 : 0;
            REQUIRE((results[index] == 0) == (pages[index] == size));
        }
        REQUIRE(wins == 2);
        // A loser that got as far as reserving gave it back.
        REQUIRE(owners.charge_calls - owners.uncharge_calls == 1);
        REQUIRE(Charged(1) + Charged(2) == size);
        REQUIRE(Memory::SharedObjectPages() == size);
        Memory::ReleaseObject(object);
        REQUIRE(Charged(1) + Charged(2) == 0);
        REQUIRE(owners.charge_calls == owners.uncharge_calls);
        owners.charge_calls = 0;
        owners.uncharge_calls = 0;
        setup.RequireNoLeak();
    }
}

namespace
{

// Several threads size several objects against a cap and two owner limits that fit one object at a
// time each. `bound` is the most frames those allow at once; a call that took frames before it had
// a share would pass it.
void SizeAgainstTightLimits(std::uint64_t cap, std::uint64_t limit_one, std::uint64_t limit_two,
                            std::uint64_t bound)
{
    Setup setup(limit_one, limit_two);
    Memory::SetObjectPageCap(cap);
    constexpr int ThreadCount = 8;
    constexpr int Rounds = 40;
    constexpr std::uint64_t ObjectPagesWanted = 200;
    std::atomic<int> start{0};
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> sizings{0};
    std::atomic<std::uint64_t> wrong_results{0};
    std::atomic<std::uint64_t> min_free{setup.free_before};
    std::atomic<bool> cap_exceeded{false};
    std::thread sampler(
        [&]
        {
            while (!stop.load())
            {
                const std::uint64_t free = Memory::FreeFrameCount();
                std::uint64_t seen = min_free.load();
                while (free < seen && !min_free.compare_exchange_weak(seen, free))
                {
                }
                if (Memory::SharedObjectPages() > cap)
                {
                    cap_exceeded = true;
                }
            }
        });
    std::vector<std::thread> threads;
    for (int index = 0; index < ThreadCount; ++index)
    {
        threads.emplace_back(
            [&, index]
            {
                start.fetch_add(1);
                while (start.load() < ThreadCount)
                {
                }
                for (int round = 0; round < Rounds; ++round)
                {
                    Memory::Object* object = Memory::CreateObject();
                    const std::uint64_t result =
                        Memory::SizeObject(object, ObjectPagesWanted, 1 + index % 2);
                    if (result == 0)
                    {
                        ++sizings;
                        std::this_thread::yield();
                    }
                    else if (result != User::SyscallErrorNoMemory)
                    {
                        ++wrong_results;
                    }
                    Memory::ReleaseObject(object);
                }
            });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    stop = true;
    sampler.join();

    REQUIRE(wrong_results == 0);
    REQUIRE(sizings > 0);
    REQUIRE(setup.free_before - min_free <= bound);
    REQUIRE(owners.held_at_charge <= bound);
    REQUIRE_FALSE(cap_exceeded);
    // Every share taken went back once, on a failure or when its object was destroyed.
    REQUIRE(owners.charges_taken == owners.uncharge_calls);
    REQUIRE(owners.charges_taken >= static_cast<int>(sizings));
    REQUIRE(Charged(1) == 0);
    REQUIRE(Charged(2) == 0);
    setup.RequireNoLeak();
}

} // namespace

TEST_CASE("memory object T6: concurrent sizing never holds more frames than the cap allows",
          "[memory_object][concurrency]")
{
    SizeAgainstTightLimits(300, 1000, 1000, 300);
}

TEST_CASE("memory object T6: concurrent sizing never holds more frames than the owners' limits allow",
          "[memory_object][concurrency]")
{
    SizeAgainstTightLimits(2000, 250, 250, 500);
}

TEST_CASE("memory object T7: threads retain and release one object; it is freed once, after the last",
          "[memory_object][concurrency]")
{
    Setup setup;
    constexpr int ThreadCount = 8;
    constexpr int Rounds = 20000;
    Memory::Object* object = Memory::CreateObject();
    REQUIRE(Memory::SizeObject(object, 4, 1) == 0);

    {
        std::atomic<int> start{0};
        std::vector<std::thread> threads;
        for (int index = 0; index < ThreadCount; ++index)
        {
            threads.emplace_back(
                [&]
                {
                    start.fetch_add(1);
                    while (start.load() < ThreadCount)
                    {
                    }
                    for (int round = 0; round < Rounds; ++round)
                    {
                        Memory::RetainObject(object);
                        Memory::ReleaseObject(object);
                    }
                });
        }
        for (std::thread& thread : threads)
        {
            thread.join();
        }
    }
    // The creation reference is still held: nothing was freed or given back.
    REQUIRE(owners.uncharge_calls == 0);
    REQUIRE(Memory::SharedObjectPages() == 4);
    REQUIRE(Memory::FreeFrameCount() == setup.free_before - 4);
    REQUIRE(Memory::ObjectPages(object) == 4);
    for (std::uint64_t page = 0; page < 4; ++page)
    {
        REQUIRE(IsZero(Memory::ObjectFrame(object, page)));
    }

    // Every thread keeps its own reference and they let go at once; the last one frees.
    for (int round = 0; round < 50; ++round)
    {
        for (int index = 0; index < ThreadCount; ++index)
        {
            Memory::RetainObject(object);
        }
        std::atomic<int> start{0};
        std::vector<std::thread> threads;
        for (int index = 0; index < ThreadCount; ++index)
        {
            threads.emplace_back(
                [&]
                {
                    start.fetch_add(1);
                    while (start.load() < ThreadCount)
                    {
                    }
                    Memory::ReleaseObject(object);
                });
        }
        for (std::thread& thread : threads)
        {
            thread.join();
        }
        REQUIRE(owners.uncharge_calls == 0);
        REQUIRE(Memory::SharedObjectPages() == 4);
    }

    Memory::ReleaseObject(object);
    REQUIRE(owners.uncharge_calls == 1);
    REQUIRE(Charged(1) == 0);
    setup.RequireNoLeak();

    // Several objects, each released by whichever thread comes last: every one freed exactly once.
    constexpr int Objects = 64;
    std::vector<Memory::Object*> objects;
    for (int index = 0; index < Objects; ++index)
    {
        Memory::Object* created = Memory::CreateObject();
        REQUIRE(Memory::SizeObject(created, 1, 1) == 0);
        for (int extra = 1; extra < ThreadCount; ++extra)
        {
            Memory::RetainObject(created);
        }
        objects.push_back(created);
    }
    owners.uncharge_calls = 0;
    {
        std::atomic<int> start{0};
        std::vector<std::thread> threads;
        for (int index = 0; index < ThreadCount; ++index)
        {
            threads.emplace_back(
                [&]
                {
                    start.fetch_add(1);
                    while (start.load() < ThreadCount)
                    {
                    }
                    for (Memory::Object* each : objects)
                    {
                        Memory::ReleaseObject(each);
                    }
                });
        }
        for (std::thread& thread : threads)
        {
            thread.join();
        }
    }
    REQUIRE(owners.uncharge_calls == Objects);
    REQUIRE(Charged(1) == 0);
    setup.RequireNoLeak();
}
