#include <catch2/catch_test_macros.hpp>

#include "kernel/accounts.h"
#include "kernel/memory/memory_object.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/memory/regions.h"
#include "kernel/memory/user_copy.h"
#include "kernel/memory/user_mappings.h"
#include "kernel/process.h"
#include "kernel/thread_stacks.h"
#include "user/syscall_abi.h"

#include "support/heap_failure.h"
#include "support/page_cache_host.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{

namespace Memory = FeatherOS::Memory;
namespace Process = FeatherOS::Process;
namespace User = FeatherOS::User;
namespace UserCopy = FeatherOS::Memory::UserCopy;
using Memory::MappedRegion;
using Memory::PageFlags;
using Process::UserProgram;

constexpr std::uint64_t PageSize = Memory::PageSize;
constexpr std::uint64_t WindowBase = Process::MapWindowBase;
constexpr std::uint64_t WindowEnd = Process::MapWindowBase + Process::MapWindowSize;
constexpr PageFlags ReadWrite = PageFlags::Read | PageFlags::Write;
constexpr PageFlags UserReadWrite = ReadWrite | PageFlags::User;

struct FakePage
{
    std::uint64_t frame;
    PageFlags flags;
};

// What MapPage and UnmapUserPage change. The kernel's versions serialize on the page-table lock
// and are called under memory_lock; this one has no lock of its own, so a change made without
// memory_lock is a data race that ThreadSanitizer reports and unlocked_changes counts.
struct FakeTable
{
    std::unordered_map<std::uint64_t, FakePage> pages;
    const FeatherOS::Sync::SpinLock* lock = nullptr;
    int map_calls = 0;
    int fail_map_call = -1;
    std::atomic<int> unlocked_changes{0};
    std::atomic<int> shootdowns{0};
    // Single-threaded tests only: the free-frame count when the last page was unmapped, and what
    // a shootdown or a frame freed before one makes of it.
    bool check_order = false;
    std::uint64_t free_at_unmap = 0;
    int freed_before_shootdown = 0;
    int shootdown_under_lock = 0;
    // Single-threaded tests only: 'M' for each page mapped and 'S' for each shootdown, and a hook
    // that runs at the start of a shootdown, with no lock held, before the event is recorded.
    bool record_events = false;
    std::string events;
    std::function<void()> shootdown_hook;
};

FakeTable& TableOf(const Memory::AddressSpace& space)
{
    return *reinterpret_cast<FakeTable*>(space.root_physical_address);
}

std::uint64_t hhdm_offset = 0;

std::uint8_t* FrameBytes(std::uint64_t frame)
{
    return reinterpret_cast<std::uint8_t*>(hhdm_offset + frame);
}

volatile std::uint8_t* Resolve(void* context, std::uint64_t page_address, bool write)
{
    auto& table = *static_cast<FakeTable*>(context);
    const auto found = table.pages.find(page_address);
    if (found == table.pages.end() ||
        (write && (static_cast<std::uint8_t>(found->second.flags) &
                   static_cast<std::uint8_t>(PageFlags::Write)) == 0))
    {
        return nullptr;
    }
    return FrameBytes(found->second.frame);
}

} // namespace

namespace FeatherOS::Memory
{

bool MapPage(AddressSpace& space, std::uint64_t virtual_address, std::uint64_t physical_address,
             PageFlags flags)
{
    FakeTable& table = TableOf(space);
    if (!table.lock->IsLocked())
    {
        ++table.unlocked_changes;
    }
    if (table.map_calls++ == table.fail_map_call || table.pages.count(virtual_address) != 0)
    {
        return false;
    }
    table.pages[virtual_address] = {physical_address, flags};
    if (table.record_events)
    {
        table.events += 'M';
    }
    return true;
}

bool UnmapUserPage(AddressSpace& space, std::uint64_t virtual_address,
                   std::uint64_t* physical_address)
{
    FakeTable& table = TableOf(space);
    if (!table.lock->IsLocked())
    {
        ++table.unlocked_changes;
    }
    const auto found = table.pages.find(virtual_address);
    if (found == table.pages.end())
    {
        return false;
    }
    *physical_address = found->second.frame;
    table.pages.erase(found);
    if (table.check_order)
    {
        table.free_at_unmap = FreeFrameCount();
    }
    return true;
}

void ShootDownUserMappings(const AddressSpace& space)
{
    FakeTable& table = TableOf(space);
    if (table.shootdown_hook)
    {
        // A shootdown the hook causes must not run the hook again.
        std::function<void()> hook;
        hook.swap(table.shootdown_hook);
        hook();
        hook.swap(table.shootdown_hook);
    }
    ++table.shootdowns;
    if (table.record_events)
    {
        table.events += 'S';
    }
    if (table.check_order)
    {
        table.shootdown_under_lock += table.lock->IsLocked() ? 1 : 0;
        table.freed_before_shootdown += FreeFrameCount() != table.free_at_unmap ? 1 : 0;
    }
}

} // namespace FeatherOS::Memory

namespace
{

// Takes every free frame and gives them back filled with value, so frames that reach a mapping
// without being zeroed, or are used after being freed, show it.
void FillFreeFrames(std::uint8_t value, std::size_t limit = SIZE_MAX)
{
    std::vector<std::uint64_t> held;
    std::uint64_t frame;
    while (held.size() < limit && Memory::AllocatePageFrame(&frame))
    {
        std::memset(FrameBytes(frame), value, PageSize);
        held.push_back(frame);
    }
    for (const std::uint64_t taken : held)
    {
        REQUIRE(Memory::FreePageFrame(taken));
    }
}

class Space
{
public:
    explicit Space(std::uint32_t page_limit = 16384)
        : program(std::make_unique<UserProgram>()), free_before(0)
    {
        REQUIRE(HostPageCache::EnsureAllocator());
        Memory::SetFrameReclaimer(nullptr);
        hhdm_offset = Memory::HhdmOffset();
        free_before = Memory::FreeFrameCount();
        table.lock = &program->memory_lock;
        program->address_space.root_physical_address = reinterpret_cast<std::uint64_t>(&table);
        program->page_limit = page_limit;
        program->layout.map_base = WindowBase;
    }

    // The address-space teardown: the page tables own whatever is still mapped.
    ~Space()
    {
        Memory::RegionList::FreeArray(program->regions.Detach());
        for (const auto& [address, page] : table.pages)
        {
            (void)address;
            Memory::FreePageFrame(page.frame);
        }
    }

    Space(const Space&) = delete;
    Space& operator=(const Space&) = delete;

    std::uint64_t Map(std::uint64_t pages, PageFlags protection = ReadWrite)
    {
        return Memory::MapAnonymous(*program, pages, protection);
    }

    std::uint64_t Unmap(std::uint64_t address, std::uint64_t length,
                        std::uint64_t chunk_pages = Memory::UnmapChunkPages)
    {
        return Memory::Unmap(*program, address, length, chunk_pages);
    }

    UserCopy::Target Target()
    {
        return {&program->memory_lock, &table, &Resolve};
    }

    std::vector<MappedRegion> Regions()
    {
        FeatherOS::Sync::SpinLockGuard guard(program->memory_lock);
        std::vector<MappedRegion> regions;
        for (std::uint32_t index = 0; index < program->regions.Count(); ++index)
        {
            regions.push_back(program->regions.At(index));
        }
        return regions;
    }

    std::uint32_t Charged()
    {
        FeatherOS::Sync::SpinLockGuard guard(program->memory_lock);
        return program->mapped_page_count;
    }

    // Region list and fake page table must agree (I6), the charge must match what is mapped.
    void RequireConsistent()
    {
        FeatherOS::Sync::SpinLockGuard guard(program->memory_lock);
        std::uint64_t region_pages = 0;
        std::uint64_t anonymous_pages = 0;
        for (std::uint32_t index = 0; index < program->regions.Count(); ++index)
        {
            const MappedRegion& region = program->regions.At(index);
            region_pages += region.pages;
            // Object pages are not charged (D5).
            anonymous_pages += region.kind == Memory::RegionKind::Anonymous ? region.pages : 0;
            for (std::uint64_t page = 0; page < region.pages; ++page)
            {
                REQUIRE(table.pages.count(region.start + page * PageSize) == 1);
            }
        }
        REQUIRE(table.pages.size() == region_pages);
        REQUIRE(program->mapped_page_count == anonymous_pages);
        REQUIRE(program->unflushed_unmaps == 0);
        REQUIRE(table.unlocked_changes == 0);
    }

    void RequireEmpty()
    {
        RequireConsistent();
        REQUIRE(table.pages.empty());
        REQUIRE(Regions().empty());
        REQUIRE(Charged() == 0);
    }

    // For tests that map nothing at the end, or that hand every frame back by unmapping.
    void RequireNoLeak()
    {
        REQUIRE(Memory::FreeFrameCount() == free_before);
    }

    std::unique_ptr<UserProgram> program;
    FakeTable table;
    std::uint64_t free_before;
};

bool IsError(std::uint64_t value)
{
    return User::IsSyscallError(value);
}

// The page's first 4088 bytes, which the mapper writes in one copy; the last 8 are the copiers'.
constexpr std::size_t PayloadSize = PageSize - 8;

std::uint8_t PayloadByte(std::uint64_t stamp)
{
    return static_cast<std::uint8_t>(stamp & 0x7F);
}

void FillPayload(std::vector<std::uint8_t>& buffer, std::uint64_t stamp)
{
    buffer.assign(PayloadSize, PayloadByte(stamp));
}

} // namespace

TEST_CASE("user mappings T3: MapAnonymous maps exactly the region's pages, zeroed", "[user_mappings]")
{
    Space space;
    space.table.check_order = true;
    FillFreeFrames(0xA5);

    const std::uint64_t first = space.Map(3);
    REQUIRE(first == WindowBase);
    REQUIRE(space.table.pages.size() == 3);
    for (std::uint64_t page = 0; page < 3; ++page)
    {
        const auto found = space.table.pages.find(first + page * PageSize);
        REQUIRE(found != space.table.pages.end());
        REQUIRE(found->second.flags == UserReadWrite);
        for (std::size_t offset = 0; offset < PageSize; ++offset)
        {
            REQUIRE(FrameBytes(found->second.frame)[offset] == 0);
        }
    }
    const auto regions = space.Regions();
    REQUIRE(regions.size() == 1);
    REQUIRE(regions[0].start == first);
    REQUIRE(regions[0].pages == 3);
    REQUIRE(regions[0].protection == UserReadWrite);
    REQUIRE(regions[0].kind == Memory::RegionKind::Anonymous);
    REQUIRE(space.Charged() == 3);
    space.RequireConsistent();

    FillFreeFrames(0xA5);
    const std::uint64_t second = space.Map(2, PageFlags::Read);
    REQUIRE(second == first + 3 * PageSize);
    for (std::uint64_t page = 0; page < 2; ++page)
    {
        const FakePage& entry = space.table.pages.at(second + page * PageSize);
        REQUIRE(entry.flags == (PageFlags::Read | PageFlags::User));
        REQUIRE(FrameBytes(entry.frame)[0] == 0);
        REQUIRE(FrameBytes(entry.frame)[PageSize - 1] == 0);
    }
    REQUIRE(space.Charged() == 5);
    space.RequireConsistent();

    std::uint8_t byte = 0;
    REQUIRE(UserCopy::CopyIn(space.Target(), first, &byte, 1));
    REQUIRE(space.Unmap(first, 5 * PageSize) == 0);
    REQUIRE_FALSE(UserCopy::CopyIn(space.Target(), first, &byte, 1));
    REQUIRE_FALSE(UserCopy::CopyOut(space.Target(), second, &byte, 1));
    space.RequireEmpty();
    space.RequireNoLeak();
    REQUIRE(space.table.freed_before_shootdown == 0);
    REQUIRE(space.table.shootdown_under_lock == 0);
}

TEST_CASE("user mappings T3: the first mapping starts at the layout's base, later ones above it",
          "[user_mappings]")
{
    Space space;
    space.program->layout.map_base = WindowBase + 5000 * PageSize;
    const std::uint64_t first = space.Map(1);
    REQUIRE(first == WindowBase + 5000 * PageSize);
    const std::uint64_t second = space.Map(4);
    REQUIRE(second == first + PageSize);
    REQUIRE(space.Unmap(first, PageSize) == 0);
    // The freed page is the lowest gap again, but only if it is big enough.
    REQUIRE(space.Map(2) == second + 4 * PageSize);
    REQUIRE(space.Map(1) == first);
    REQUIRE(space.Unmap(first, 7 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: protection other than Read or Read and Write is refused",
          "[user_mappings]")
{
    Space space;
    for (const PageFlags bad : {static_cast<PageFlags>(0), PageFlags::Write,
                                PageFlags::Read | PageFlags::Execute,
                                ReadWrite | PageFlags::Execute, ReadWrite | PageFlags::Device,
                                ReadWrite | PageFlags::User})
    {
        REQUIRE(space.Map(1, bad) == User::SyscallErrorInvalidArgument);
    }
    REQUIRE(space.Map(0) == User::SyscallErrorInvalidArgument);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: the page limit refuses a mapping and charges nothing",
          "[user_mappings]")
{
    Space space(10);
    REQUIRE(space.Map(11) == User::SyscallErrorNoMemory);
    space.RequireEmpty();
    const std::uint64_t first = space.Map(6);
    REQUIRE_FALSE(IsError(first));
    REQUIRE(space.Map(5) == User::SyscallErrorNoMemory);
    REQUIRE(space.Charged() == 6);
    space.RequireConsistent();
    const std::uint64_t rest = space.Map(4);
    REQUIRE_FALSE(IsError(rest));
    REQUIRE(space.Map(1) == User::SyscallErrorNoMemory);
    REQUIRE(space.Charged() == 10);
    REQUIRE(space.Unmap(first, 6 * PageSize) == 0);
    REQUIRE(space.Charged() == 4);
    REQUIRE_FALSE(IsError(space.Map(6)));
    space.RequireConsistent();
    REQUIRE(space.Unmap(WindowBase, 10 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: a MapPage failure at each page leaves nothing behind (I8)",
          "[user_mappings]")
{
    constexpr std::uint64_t Pages = 6;
    for (int failing = 0; failing < static_cast<int>(Pages); ++failing)
    {
        INFO("failing MapPage call " << failing);
        Space space;
        space.table.check_order = true;
        space.table.fail_map_call = failing;
        REQUIRE(space.Map(Pages) == User::SyscallErrorNoMemory);
        space.RequireEmpty();
        space.RequireNoLeak();
        // The pages that were mapped meanwhile are shot down before their frames go back.
        REQUIRE(space.table.shootdowns == (failing > 0 ? 1 : 0));
        REQUIRE(space.table.freed_before_shootdown == 0);
        space.table.fail_map_call = -1;
        space.table.map_calls = 0;
        REQUIRE(space.Map(Pages) == WindowBase);
        space.RequireConsistent();
    }
}

TEST_CASE("user mappings T3: running out of frames or heap at each point leaves nothing behind",
          "[user_mappings]")
{
    for (const std::uint64_t spare_frames : {0UL, 1UL, 4UL, 7UL})
    {
        INFO("frames left " << spare_frames);
        Space space;
        std::vector<std::uint64_t> held;
        std::uint64_t frame;
        while (Memory::AllocatePageFrame(&frame))
        {
            held.push_back(frame);
        }
        REQUIRE(held.size() > spare_frames);
        for (std::uint64_t index = 0; index < spare_frames; ++index)
        {
            REQUIRE(Memory::FreePageFrame(held.back()));
            held.pop_back();
        }
        REQUIRE(space.Map(spare_frames + 1) == User::SyscallErrorNoMemory);
        space.RequireEmpty();
        REQUIRE(Memory::FreeFrameCount() == spare_frames);
        for (const std::uint64_t taken : held)
        {
            REQUIRE(Memory::FreePageFrame(taken));
        }
        space.RequireNoLeak();
    }

    Space space;
    {
        Memory::Testing::FailZeroedAllocations frames_fail(3, sizeof(std::uint64_t));
        REQUIRE(space.Map(3) == User::SyscallErrorNoMemory);
    }
    {
        Memory::Testing::FailZeroedAllocations regions_fail(8, sizeof(MappedRegion));
        REQUIRE(space.Map(3) == User::SyscallErrorNoMemory);
    }
    space.RequireEmpty();
    space.RequireNoLeak();
    REQUIRE_FALSE(IsError(space.Map(3)));
}

TEST_CASE("user mappings T3: the region array grows to 256 regions and then refuses",
          "[user_mappings]")
{
    Space space;
    for (std::uint32_t count = 1; count <= Memory::MaximumRegions; ++count)
    {
        REQUIRE(space.Map(1) == WindowBase + (count - 1) * PageSize);
    }
    space.RequireConsistent();
    REQUIRE(space.Regions().size() == Memory::MaximumRegions);
    REQUIRE(space.Map(1) == User::SyscallErrorNoMemory);
    REQUIRE(space.Charged() == Memory::MaximumRegions);
    space.RequireConsistent();
    // A hole makes room for exactly one more.
    REQUIRE(space.Unmap(WindowBase + 10 * PageSize, PageSize) == 0);
    REQUIRE(space.Map(1) == WindowBase + 10 * PageSize);
    REQUIRE(space.Unmap(WindowBase, Memory::MaximumRegions * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: Unmap of a whole region, a middle, an end, and across holes",
          "[user_mappings]")
{
    Space space;
    space.table.check_order = true;
    const std::uint64_t base = space.Map(10);
    REQUIRE(base == WindowBase);
    const std::uint64_t second = space.Map(4);
    REQUIRE(second == base + 10 * PageSize);

    // The middle: the region splits in two.
    REQUIRE(space.Unmap(base + 3 * PageSize, 2 * PageSize) == 0);
    auto regions = space.Regions();
    REQUIRE(regions.size() == 3);
    REQUIRE(regions[0].start == base);
    REQUIRE(regions[0].pages == 3);
    REQUIRE(regions[1].start == base + 5 * PageSize);
    REQUIRE(regions[1].pages == 5);
    REQUIRE(space.Charged() == 12);
    space.RequireConsistent();

    // The low end of the right half, and one byte past a page boundary rounds up.
    REQUIRE(space.Unmap(base + 5 * PageSize, 1) == 0);
    regions = space.Regions();
    REQUIRE(regions[1].start == base + 6 * PageSize);
    REQUIRE(regions[1].pages == 4);
    // The high end.
    REQUIRE(space.Unmap(base + 9 * PageSize, PageSize) == 0);
    REQUIRE(space.Regions()[1].pages == 3);
    space.RequireConsistent();

    // Across a hole and two regions, starting in the hole.
    REQUIRE(space.Unmap(base + 4 * PageSize, 8 * PageSize) == 0);
    regions = space.Regions();
    REQUIRE(regions.size() == 2);
    REQUIRE(regions[0].start == base);
    REQUIRE(regions[0].pages == 3);
    REQUIRE(regions[1].start == second + 2 * PageSize);
    REQUIRE(regions[1].pages == 2);
    space.RequireConsistent();

    // Nothing mapped there: success, nothing changes.
    const std::uint32_t charged = space.Charged();
    REQUIRE(space.Unmap(base + 100 * PageSize, 50 * PageSize) == 0);
    REQUIRE(space.Unmap(WindowEnd - PageSize, PageSize) == 0);
    REQUIRE(space.Charged() == charged);
    space.RequireConsistent();

    REQUIRE(space.Unmap(base, 20 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
    REQUIRE(space.table.freed_before_shootdown == 0);
    REQUIRE(space.table.shootdown_under_lock == 0);
}

TEST_CASE("user mappings T3: Unmap refuses a bad range", "[user_mappings]")
{
    Space space;
    const std::uint64_t base = space.Map(4);
    for (const std::uint64_t address :
         {base + 1, base + PageSize - 1, WindowBase - PageSize, WindowEnd, UINT64_MAX & ~4095UL})
    {
        REQUIRE(space.Unmap(address, PageSize) == User::SyscallErrorInvalidArgument);
    }
    REQUIRE(space.Unmap(base, 0) == User::SyscallErrorInvalidArgument);
    REQUIRE(space.Unmap(WindowEnd - PageSize, 2 * PageSize) == User::SyscallErrorInvalidArgument);
    REQUIRE(space.Unmap(base, UINT64_MAX) == User::SyscallErrorInvalidArgument);
    REQUIRE(space.Unmap(base + PageSize, Process::MapWindowSize) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(space.Charged() == 4);
    space.RequireConsistent();
    REQUIRE(space.Unmap(base, 4 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: Unmap works in chunks from the top and frees every frame once",
          "[user_mappings]")
{
    for (const std::uint64_t chunk : {1UL, 2UL, 7UL, 64UL})
    {
        INFO("chunk pages " << chunk);
        Space space;
        space.table.check_order = true;
        const std::uint64_t base = space.Map(40);
        const std::uint64_t other = space.Map(30);
        REQUIRE(other == base + 40 * PageSize);
        // From inside the first region to inside the second.
        REQUIRE(space.Unmap(base + 11 * PageSize, 45 * PageSize, chunk) == 0);
        const auto regions = space.Regions();
        REQUIRE(regions.size() == 2);
        REQUIRE(regions[0].start == base);
        REQUIRE(regions[0].pages == 11);
        REQUIRE(regions[1].start == base + 56 * PageSize);
        REQUIRE(regions[1].pages == 14);
        REQUIRE(space.Charged() == 25);
        space.RequireConsistent();
        REQUIRE(space.Unmap(base, 70 * PageSize, chunk) == 0);
        space.RequireEmpty();
        space.RequireNoLeak();
        REQUIRE(space.table.freed_before_shootdown == 0);
        REQUIRE(space.table.shootdown_under_lock == 0);
    }
}

TEST_CASE("user mappings T3: a large range with nothing mapped is walked in chunks",
          "[user_mappings]")
{
    Space space;
    const std::uint64_t base = space.Map(5);
    const int shootdowns = space.table.shootdowns;
    REQUIRE(space.Unmap(base + 6 * PageSize, Process::MapWindowSize - 6 * PageSize) == 0);
    REQUIRE(space.table.shootdowns == shootdowns);
    REQUIRE(space.Charged() == 5);
    REQUIRE(space.Unmap(WindowBase, Process::MapWindowSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: a cut that splits needs a free slot, a trimmed end does not",
          "[user_mappings]")
{
    Space space;
    const std::uint64_t big = space.Map(8);
    for (std::uint32_t count = 1; count < Memory::MaximumRegions; ++count)
    {
        REQUIRE_FALSE(IsError(space.Map(1)));
    }
    REQUIRE(space.Regions().size() == Memory::MaximumRegions);
    space.RequireConsistent();

    // A cut inside the region on a full list fails and changes nothing, in any chunking.
    for (const std::uint64_t chunk : {1UL, 2UL, 4096UL})
    {
        REQUIRE(space.Unmap(big + 2 * PageSize, 4 * PageSize, chunk) ==
                User::SyscallErrorNoMemory);
        REQUIRE(space.Charged() == 8 + Memory::MaximumRegions - 1);
        REQUIRE(space.Regions().size() == Memory::MaximumRegions);
        space.RequireConsistent();
    }
    // Trimming the end, over several chunks, never splits.
    REQUIRE(space.Unmap(big + 3 * PageSize, 5 * PageSize, 2) == 0);
    REQUIRE(space.Regions()[0].pages == 3);
    REQUIRE(space.Regions().size() == Memory::MaximumRegions);
    space.RequireConsistent();
    // Another region going away gives the slot a split needs.
    REQUIRE(space.Unmap(big + 8 * PageSize, PageSize) == 0);
    REQUIRE(space.Unmap(big + PageSize, PageSize) == 0);
    REQUIRE(space.Regions().size() == Memory::MaximumRegions);
    REQUIRE(space.Regions()[0].pages == 1);
    REQUIRE(space.Regions()[1].start == big + 2 * PageSize);
    space.RequireConsistent();
    REQUIRE(space.Unmap(WindowBase, 1000 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: Unmap cannot grow the list when the allocation fails",
          "[user_mappings]")
{
    Space space;
    const std::uint64_t big = space.Map(8);
    for (std::uint32_t count = 1; count < 8; ++count)
    {
        REQUIRE_FALSE(IsError(space.Map(1)));
    }
    // Eight regions fill the first array; the split needs a second.
    {
        Memory::Testing::FailZeroedAllocations regions_fail(16, sizeof(MappedRegion));
        REQUIRE(space.Unmap(big + 2 * PageSize, 2 * PageSize) == User::SyscallErrorNoMemory);
    }
    REQUIRE(space.Charged() == 15);
    space.RequireConsistent();
    REQUIRE(space.Unmap(big + 2 * PageSize, 2 * PageSize) == 0);
    REQUIRE(space.Regions().size() == 9);
    REQUIRE(space.Charged() == 13);
    space.RequireConsistent();
    {
        Memory::Testing::FailZeroedAllocations frames_fail(1, sizeof(std::uint64_t));
        REQUIRE(space.Unmap(WindowBase, PageSize) == User::SyscallErrorNoMemory);
    }
    space.RequireConsistent();
    REQUIRE(space.Unmap(WindowBase, 1000 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: a map that reuses an address an unmap has not shot down shoots down itself",
          "[user_mappings]")
{
    Space space;
    space.table.record_events = true;
    const std::uint64_t base = space.Map(3);
    REQUIRE(space.table.events == "MMM");
    space.table.events.clear();

    // Inside A's shootdown, its entries are cleared and its lock is free: thread B maps the same
    // address and must have shot down again, after installing its pages, before it returns.
    std::uint64_t reused = 0;
    std::string seen;
    bool pending_during = false;
    space.table.shootdown_hook = [&]
    {
        {
            FeatherOS::Sync::SpinLockGuard guard(space.program->memory_lock);
            pending_during = space.program->unflushed_unmaps == 1;
        }
        space.table.events.clear();
        reused = space.Map(3);
        seen = space.table.events;
    };
    REQUIRE(space.Unmap(base, 3 * PageSize) == 0);
    space.table.shootdown_hook = nullptr;
    REQUIRE(pending_during);
    REQUIRE(reused == base);
    REQUIRE(seen == "MMMS");
    space.RequireConsistent();
    // Nothing is pending afterwards, so a map shoots nothing down.
    space.table.events.clear();
    const std::uint64_t other = space.Map(1);
    REQUIRE_FALSE(IsError(other));
    REQUIRE(space.table.events == "M");
    REQUIRE(space.Unmap(WindowBase, 10 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

namespace
{

// The reclaimer runs inside AllocatePageFrame, between a map's charge and its install: no lock
// is held there, and the test uses it to run a second map at that point.
std::function<std::uint64_t(std::uint64_t)> reclaim_hook;

std::uint64_t Reclaim(std::uint64_t wanted)
{
    return reclaim_hook ? reclaim_hook(wanted) : 0;
}

} // namespace

TEST_CASE("user mappings T3: a map is charged before its frames and the charge goes back on failure",
          "[user_mappings]")
{
    for (const bool frame_comes : {true, false})
    {
        INFO("a frame turns up: " << frame_comes);
        Space space(10);
        std::vector<std::uint64_t> held;
        std::uint64_t frame;
        while (Memory::AllocatePageFrame(&frame))
        {
            held.push_back(frame);
        }
        // Five frames for a six-page map: the sixth allocation calls the reclaimer.
        for (int index = 0; index < 5; ++index)
        {
            REQUIRE(Memory::FreePageFrame(held.back()));
            held.pop_back();
        }
        std::uint64_t charged_during = 0;
        std::uint64_t second = 0;
        std::uint64_t third = 0;
        reclaim_hook = [&](std::uint64_t) -> std::uint64_t
        {
            charged_during = space.Charged();
            // Six pages are charged, so five more pass the limit; four would fit.
            second = space.Map(5);
            third = space.Map(0x7FFFFFFF);
            if (!frame_comes)
            {
                return 0;
            }
            REQUIRE(Memory::FreePageFrame(held.back()));
            held.pop_back();
            return 1;
        };
        Memory::SetFrameReclaimer(Reclaim);
        const std::uint64_t result = space.Map(6);
        Memory::SetFrameReclaimer(nullptr);
        reclaim_hook = nullptr;
        REQUIRE(charged_during == 6);
        REQUIRE(second == User::SyscallErrorNoMemory);
        REQUIRE(third == User::SyscallErrorNoMemory);
        if (frame_comes)
        {
            REQUIRE(result == WindowBase);
            REQUIRE(space.Charged() == 6);
            space.RequireConsistent();
            REQUIRE(space.Unmap(WindowBase, 6 * PageSize) == 0);
        }
        else
        {
            REQUIRE(result == User::SyscallErrorNoMemory);
        }
        space.RequireEmpty();
        for (const std::uint64_t taken : held)
        {
            REQUIRE(Memory::FreePageFrame(taken));
        }
        space.RequireNoLeak();
    }
}

TEST_CASE("user mappings T3: a heap failure returns the charge", "[user_mappings]")
{
    Space space(10);
    {
        Memory::Testing::FailZeroedAllocations frames_fail(4, sizeof(std::uint64_t));
        REQUIRE(space.Map(4) == User::SyscallErrorNoMemory);
    }
    space.RequireEmpty();
    {
        Memory::Testing::FailZeroedAllocations regions_fail(8, sizeof(MappedRegion));
        REQUIRE(space.Map(4) == User::SyscallErrorNoMemory);
    }
    space.RequireEmpty();
    space.table.fail_map_call = 2;
    REQUIRE(space.Map(4) == User::SyscallErrorNoMemory);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T3: the heap stops below the window and never starts in it",
          "[user_mappings]")
{
    constexpr std::uint64_t StackBase = Process::RandomStackWindowBase;
    REQUIRE(Memory::HeapCeiling(0x400000, StackBase) == WindowBase);
    REQUIRE(Memory::HeapCeiling(WindowBase - PageSize, StackBase) == WindowBase);
    REQUIRE(Memory::HeapCeiling(WindowBase, StackBase) == StackBase);
    REQUIRE(Memory::HeapCeiling(WindowEnd, StackBase) == StackBase);
    REQUIRE(Memory::HeapCeiling(0x400000, 0x800000) == 0x800000);
    REQUIRE(Memory::HeapStartOutsideWindow(WindowBase - PageSize) == WindowBase - PageSize);
    REQUIRE(Memory::HeapStartOutsideWindow(WindowBase) == WindowEnd);
    REQUIRE(Memory::HeapStartOutsideWindow(WindowBase + 12345 * PageSize) == WindowEnd);
    REQUIRE(Memory::HeapStartOutsideWindow(WindowEnd - PageSize) == WindowEnd);
    REQUIRE(Memory::HeapStartOutsideWindow(WindowEnd) == WindowEnd);
}

TEST_CASE("user mappings T4: Unmap changes the page tables under the lock, frees after the shootdown",
          "[user_mappings]")
{
    Space space;
    space.table.check_order = true;
    const std::uint64_t base = space.Map(6);
    REQUIRE(space.table.unlocked_changes == 0);
    REQUIRE(space.Unmap(base + PageSize, 3 * PageSize) == 0);
    REQUIRE(space.Unmap(base, 6 * PageSize, 2) == 0);
    REQUIRE(space.table.unlocked_changes == 0);
    REQUIRE(space.table.shootdowns == 3);
    REQUIRE(space.table.shootdown_under_lock == 0);
    REQUIRE(space.table.freed_before_shootdown == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T4: a copy racing Unmap fails or finishes before the frame is freed",
          "[user_mappings][concurrency]")
{
    Space space;
    constexpr std::uint64_t Pages = 3;
    std::atomic<std::uint64_t> published{0};
    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::atomic<int> completed{0};
    std::vector<std::uint8_t> expected(PayloadSize);
    FillPayload(expected, 0x2A);

    std::thread copier(
        [&]
        {
            std::vector<std::uint8_t> buffer(PayloadSize);
            while (!stop.load())
            {
                const std::uint64_t address = published.load();
                if (address == 0)
                {
                    continue;
                }
                for (std::uint64_t page = 0; page < Pages; ++page)
                {
                    if (!UserCopy::CopyIn(space.Target(), address + page * PageSize, buffer.data(),
                                          buffer.size()))
                    {
                        break;
                    }
                    ++completed;
                    const bool zero = buffer == std::vector<std::uint8_t>(PayloadSize, 0);
                    if (!zero && buffer != expected)
                    {
                        ++bad;
                    }
                }
            }
        });

    for (int round = 0; round < 400; ++round)
    {
        const std::uint64_t address = space.Map(Pages);
        REQUIRE_FALSE(IsError(address));
        for (std::uint64_t page = 0; page < Pages; ++page)
        {
            REQUIRE(UserCopy::CopyOut(space.Target(), address + page * PageSize, expected.data(),
                                      expected.size()));
        }
        published = address;
        std::this_thread::yield();
        published = 0;
        REQUIRE(space.Unmap(address, Pages * PageSize) == 0);
        // Whatever reuses the frames next writes over them.
        FillFreeFrames(0xEE, 16);
    }
    stop = true;
    copier.join();
    REQUIRE(bad == 0);
    REQUIRE(completed > 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

namespace
{

constexpr int Mappers = 4;
constexpr int Rounds = 120;
constexpr int SmallMappings = 30;

struct Slot
{
    std::atomic<std::uint64_t> address{0};
};

} // namespace

TEST_CASE("user mappings T5: threads map, touch, copy and unmap together", "[user_mappings][concurrency]")
{
    Space space;
    std::array<Slot, Mappers> slots;
    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::atomic<int> unmap_failures{0};
    std::atomic<int> map_failures{0};

    // Every page holds one stamp in its payload, or zeros, or is not mapped; anything else came
    // from a frame that was freed or never zeroed. The last 8 bytes belong to the copiers.
    const auto consistent = [](const std::vector<std::uint8_t>& page)
    {
        if (page == std::vector<std::uint8_t>(PayloadSize, 0))
        {
            return true;
        }
        for (const std::uint8_t byte : page)
        {
            if (byte != page[0] || byte >= 0x80)
            {
                return false;
            }
        }
        return true;
    };

    std::vector<std::thread> threads;
    for (int copier = 0; copier < 2; ++copier)
    {
        threads.emplace_back(
            [&, copier]
            {
                std::vector<std::uint8_t> buffer(PayloadSize);
                const std::uint8_t tail[8] = {0xD7, 0xD7, 0xD7, 0xD7, 0xD7, 0xD7, 0xD7, 0xD7};
                while (!stop.load())
                {
                    for (std::size_t index = copier; index < slots.size(); index += 2)
                    {
                        const std::uint64_t address = slots[index].address.load();
                        if (address == 0)
                        {
                            continue;
                        }
                        for (std::uint64_t page = 0; page < 5; ++page)
                        {
                            const std::uint64_t at = address + page * PageSize;
                            if (!UserCopy::CopyIn(space.Target(), at, buffer.data(), buffer.size()))
                            {
                                break;
                            }
                            if (!consistent(buffer))
                            {
                                ++bad;
                            }
                            UserCopy::CopyOut(space.Target(), at + PayloadSize, tail, sizeof(tail));
                        }
                    }
                }
            });
    }
    // Takes frames, fills them, and checks that nothing wrote into them while it held them.
    threads.emplace_back(
        [&]
        {
            std::vector<std::uint64_t> held;
            while (!stop.load())
            {
                std::uint64_t frame;
                for (int index = 0; index < 48 && Memory::AllocatePageFrame(&frame); ++index)
                {
                    std::memset(FrameBytes(frame), 0xEE, PageSize);
                    held.push_back(frame);
                }
                std::this_thread::yield();
                for (const std::uint64_t taken : held)
                {
                    for (std::size_t offset = 0; offset < PageSize; ++offset)
                    {
                        if (FrameBytes(taken)[offset] != 0xEE)
                        {
                            ++bad;
                            break;
                        }
                    }
                    Memory::FreePageFrame(taken);
                }
                held.clear();
            }
        });

    std::vector<std::thread> mappers;
    for (int mapper = 0; mapper < Mappers; ++mapper)
    {
        mappers.emplace_back(
            [&, mapper]
            {
                std::vector<std::uint8_t> payload;
                std::vector<std::uint8_t> back(PayloadSize);
                // Many small regions at once, so the array grows while other threads map.
                std::vector<std::uint64_t> small;
                for (int index = 0; index < SmallMappings; ++index)
                {
                    const std::uint64_t address = space.Map(1);
                    if (IsError(address))
                    {
                        ++map_failures;
                        continue;
                    }
                    small.push_back(address);
                }
                for (int round = 0; round < Rounds; ++round)
                {
                    const std::uint64_t pages = 1 + static_cast<std::uint64_t>(round + mapper) % 5;
                    const std::uint64_t address = space.Map(pages);
                    if (IsError(address))
                    {
                        ++map_failures;
                        continue;
                    }
                    const std::uint64_t stamp = static_cast<std::uint64_t>(mapper * 1000 + round);
                    FillPayload(payload, stamp);
                    for (std::uint64_t page = 0; page < pages; ++page)
                    {
                        const std::uint64_t at = address + page * PageSize;
                        if (!UserCopy::CopyIn(space.Target(), at, back.data(), back.size()) ||
                            back != std::vector<std::uint8_t>(PayloadSize, 0) ||
                            !UserCopy::CopyOut(space.Target(), at, payload.data(), payload.size()))
                        {
                            ++bad;
                        }
                    }
                    slots[static_cast<std::size_t>(mapper)].address = address;
                    for (std::uint64_t page = 0; page < pages; ++page)
                    {
                        const std::uint64_t at = address + page * PageSize;
                        if (!UserCopy::CopyIn(space.Target(), at, back.data(), back.size()) ||
                            back != payload)
                        {
                            ++bad;
                        }
                    }
                    slots[static_cast<std::size_t>(mapper)].address = 0;
                    // Half the rounds unmap the middle page first and the ends after: an address
                    // another thread may have mapped by then is not unmapped again.
                    bool unmapped;
                    if (round % 2 == 0 && pages > 2)
                    {
                        unmapped = space.Unmap(address + PageSize, PageSize) == 0 &&
                                   space.Unmap(address, PageSize) == 0 &&
                                   space.Unmap(address + 2 * PageSize, (pages - 2) * PageSize) == 0;
                    }
                    else
                    {
                        unmapped = space.Unmap(address, pages * PageSize) == 0;
                    }
                    if (!unmapped)
                    {
                        ++unmap_failures;
                    }
                }
                for (const std::uint64_t address : small)
                {
                    if (space.Unmap(address, PageSize) != 0)
                    {
                        ++unmap_failures;
                    }
                }
            });
    }
    for (std::thread& thread : mappers)
    {
        thread.join();
    }
    stop = true;
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    REQUIRE(bad == 0);
    REQUIRE(unmap_failures == 0);
    REQUIRE(map_failures == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

namespace
{

// A sized object, with the descriptor's reference until Close.
class ObjectHandle
{
public:
    explicit ObjectHandle(std::uint64_t pages) : object(Memory::CreateObject())
    {
        REQUIRE(object != nullptr);
        REQUIRE(Memory::SizeObject(object, pages, 1) == 0);
    }

    ~ObjectHandle()
    {
        Close();
    }

    ObjectHandle(const ObjectHandle&) = delete;
    ObjectHandle& operator=(const ObjectHandle&) = delete;

    void Close()
    {
        if (object != nullptr)
        {
            Memory::ReleaseObject(object);
            object = nullptr;
        }
    }

    std::uint64_t Map(Space& space, std::uint64_t first_page, std::uint64_t pages,
                      PageFlags protection = ReadWrite) const
    {
        return Memory::MapObject(*space.program, object, first_page, pages, protection);
    }

    Memory::Object* object;
};

// The pages of every sized object in the process: zero once all of them are freed.
std::uint64_t LiveObjectPages()
{
    return Memory::SharedObjectPages();
}

} // namespace

TEST_CASE("user mappings T8: two spaces map the same frames, with the rights asked for", "[user_mappings]")
{
    REQUIRE(LiveObjectPages() == 0);
    Space first;
    Space second;
    {
        ObjectHandle object(8);
        const std::uint64_t whole = object.Map(first, 0, 8);
        const std::uint64_t part = object.Map(second, 2, 3, PageFlags::Read);
        REQUIRE(whole == WindowBase);
        REQUIRE(part == WindowBase);
        for (std::uint64_t page = 0; page < 8; ++page)
        {
            const auto found = first.table.pages.find(whole + page * PageSize);
            REQUIRE(found != first.table.pages.end());
            REQUIRE(found->second.frame == Memory::ObjectFrame(object.object, page));
            REQUIRE(found->second.flags == UserReadWrite);
        }
        REQUIRE(second.table.pages.size() == 3);
        for (std::uint64_t page = 0; page < 3; ++page)
        {
            const auto found = second.table.pages.find(part + page * PageSize);
            REQUIRE(found != second.table.pages.end());
            REQUIRE(found->second.frame == Memory::ObjectFrame(object.object, 2 + page));
            // No write and no execute bit.
            REQUIRE(found->second.flags == (PageFlags::Read | PageFlags::User));
        }
        const auto regions = second.Regions();
        REQUIRE(regions.size() == 1);
        REQUIRE(regions[0].kind == Memory::RegionKind::Object);
        REQUIRE(regions[0].object == object.object);
        REQUIRE(regions[0].object_page == 2);
        // Not charged (D5).
        REQUIRE(first.Charged() == 0);
        REQUIRE(second.Charged() == 0);
        first.RequireConsistent();
        second.RequireConsistent();

        // A write through one mapping shows in the other, and a read-only page refuses a copy.
        const std::uint8_t stamp[4] = {1, 2, 3, 4};
        std::uint8_t back[4] = {};
        REQUIRE(UserCopy::CopyOut(first.Target(), whole + 2 * PageSize + 100, stamp, 4));
        REQUIRE(UserCopy::CopyIn(second.Target(), part + 100, back, 4));
        REQUIRE(std::memcmp(stamp, back, 4) == 0);
        REQUIRE_FALSE(UserCopy::CopyOut(second.Target(), part + 100, stamp, 4));

        // The object outlives its descriptor while a space maps it, and then both unmap.
        object.Close();
        REQUIRE(LiveObjectPages() == 8);
        REQUIRE(first.Unmap(whole, 8 * PageSize) == 0);
        REQUIRE(LiveObjectPages() == 8);
        REQUIRE(second.Unmap(part, 3 * PageSize) == 0);
        REQUIRE(LiveObjectPages() == 0);
    }
    first.RequireEmpty();
    second.RequireEmpty();
    first.RequireNoLeak();
    second.RequireNoLeak();
}

TEST_CASE("user mappings T8: MapObject refuses what the object does not cover and keeps nothing", "[user_mappings]")
{
    Space space(6);
    ObjectHandle object(8);
    const PageFlags executable = ReadWrite | PageFlags::Execute;
    REQUIRE(object.Map(space, 6, 3) == User::SyscallErrorInvalidArgument);
    REQUIRE(object.Map(space, 9, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(object.Map(space, 8, 1) == User::SyscallErrorInvalidArgument);
    REQUIRE(object.Map(space, UINT64_MAX, 2) == User::SyscallErrorInvalidArgument);
    REQUIRE(object.Map(space, 1, UINT64_MAX) == User::SyscallErrorInvalidArgument);
    REQUIRE(object.Map(space, 0, 0) == User::SyscallErrorInvalidArgument);
    REQUIRE(object.Map(space, 0, 2, PageFlags::Write) == User::SyscallErrorInvalidArgument);
    REQUIRE(object.Map(space, 0, 2, executable) == User::SyscallErrorInvalidArgument);
    // The page limit bounds one call, not the object's pages that the process maps in all.
    REQUIRE(object.Map(space, 0, 7) == User::SyscallErrorNoMemory);
    space.RequireEmpty();

    Memory::Object* unsized = Memory::CreateObject();
    REQUIRE(Memory::MapObject(*space.program, unsized, 0, 1, ReadWrite) ==
            User::SyscallErrorInvalidArgument);
    Memory::ReleaseObject(unsized);
    space.RequireEmpty();

    // Every refusal gave its reference back: closing the descriptor frees the object.
    object.Close();
    REQUIRE(LiveObjectPages() == 0);
    space.RequireNoLeak();
}

TEST_CASE("user mappings T8: a MapPage failure at each page undoes the retain, the region and the pages (I8)", "[user_mappings]")
{
    for (int failing = 0; failing < 5; ++failing)
    {
        INFO("MapPage call " << failing << " fails");
        Space space;
        ObjectHandle object(6);
        space.table.fail_map_call = failing;
        REQUIRE(object.Map(space, 1, 5) == User::SyscallErrorNoMemory);
        space.table.fail_map_call = -1;
        // A shootdown only when a page had been mapped.
        REQUIRE(space.table.shootdowns == (failing > 0 ? 1 : 0));
        space.RequireEmpty();
        object.Close();
        REQUIRE(LiveObjectPages() == 0);
        space.RequireNoLeak();
    }
}

TEST_CASE("user mappings T8: a full region list refuses and gives the reference back", "[user_mappings]")
{
    Space space;
    ObjectHandle object(2);
    for (std::uint32_t count = 0; count < Memory::MaximumRegions; ++count)
    {
        REQUIRE_FALSE(IsError(object.Map(space, 0, 1)));
    }
    REQUIRE(object.Map(space, 0, 1) == User::SyscallErrorNoMemory);
    REQUIRE(space.Unmap(WindowBase, 256 * PageSize) == 0);
    space.RequireEmpty();
    object.Close();
    REQUIRE(LiveObjectPages() == 0);
    space.RequireNoLeak();
}

TEST_CASE("user mappings T8: Unmap keeps one reference per region that remains (I10)", "[user_mappings]")
{
    Space space;
    ObjectHandle object(8);
    const std::uint64_t base = object.Map(space, 0, 8);
    const std::uint64_t frame_five = Memory::ObjectFrame(object.object, 5);
    object.Close();
    REQUIRE(LiveObjectPages() == 8);

    // The middle goes: two regions remain, each with a reference of its own.
    REQUIRE(space.Unmap(base + 3 * PageSize, 2 * PageSize) == 0);
    auto regions = space.Regions();
    REQUIRE(regions.size() == 2);
    REQUIRE(regions[0].object_page == 0);
    REQUIRE(regions[0].pages == 3);
    REQUIRE(regions[1].object_page == 5);
    REQUIRE(regions[1].pages == 3);
    // An end trimmed off a region that stays changes no count.
    REQUIRE(space.Unmap(base + 7 * PageSize, PageSize) == 0);
    REQUIRE(space.Unmap(base, PageSize) == 0);
    REQUIRE(LiveObjectPages() == 8);
    // One of the two goes whole; the other still holds the object.
    REQUIRE(space.Unmap(base + PageSize, 2 * PageSize) == 0);
    REQUIRE(space.Regions().size() == 1);
    REQUIRE(LiveObjectPages() == 8);
    const auto found = space.table.pages.find(base + 5 * PageSize);
    REQUIRE(found != space.table.pages.end());
    REQUIRE(found->second.frame == frame_five);
    REQUIRE(space.Unmap(base + 5 * PageSize, 2 * PageSize) == 0);
    REQUIRE(LiveObjectPages() == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T8: a range across regions, a hole and anonymous pages drops each reference once", "[user_mappings]")
{
    Space space;
    ObjectHandle left(4);
    ObjectHandle right(4);
    const std::uint64_t first = left.Map(space, 0, 4);
    const std::uint64_t anonymous = space.Map(2);
    const std::uint64_t second = right.Map(space, 0, 4);
    REQUIRE(anonymous == first + 4 * PageSize);
    REQUIRE(second == anonymous + 2 * PageSize);
    left.Close();
    right.Close();
    REQUIRE(LiveObjectPages() == 8);

    // From the middle of the first object to the middle of the second.
    REQUIRE(space.Unmap(first + 2 * PageSize, 6 * PageSize) == 0);
    REQUIRE(LiveObjectPages() == 8);
    REQUIRE(space.Regions().size() == 2);
    REQUIRE(space.Charged() == 0);
    REQUIRE(space.Unmap(first, 2 * PageSize) == 0);
    REQUIRE(LiveObjectPages() == 4);
    REQUIRE(space.Unmap(second + 2 * PageSize, 2 * PageSize) == 0);
    REQUIRE(LiveObjectPages() == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T8: the last reference goes after the shootdown, outside the lock (I2)", "[user_mappings]")
{
    Space space;
    ObjectHandle object(4);
    const std::uint64_t base = object.Map(space, 0, 4);
    object.Close();
    std::uint64_t alive_during = 0;
    bool locked_during = true;
    space.table.shootdown_hook = [&]
    {
        alive_during = LiveObjectPages();
        locked_during = space.program->memory_lock.IsLocked();
    };
    REQUIRE(space.Unmap(base, 4 * PageSize) == 0);
    space.table.shootdown_hook = nullptr;
    REQUIRE(alive_during == 4);
    REQUIRE_FALSE(locked_during);
    REQUIRE(LiveObjectPages() == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T8: MapObject that reuses an address an unmap has not shot down shoots down itself", "[user_mappings]")
{
    Space space;
    ObjectHandle object(3);
    space.table.record_events = true;
    const std::uint64_t base = space.Map(3);
    space.table.events.clear();
    std::uint64_t reused = 0;
    std::string seen;
    space.table.shootdown_hook = [&]
    {
        space.table.events.clear();
        reused = object.Map(space, 0, 3);
        seen = space.table.events;
    };
    REQUIRE(space.Unmap(base, 3 * PageSize) == 0);
    space.table.shootdown_hook = nullptr;
    REQUIRE(reused == base);
    REQUIRE(seen == "MMMS");
    // Nothing pending afterwards: no extra shootdown.
    space.table.events.clear();
    REQUIRE(space.Unmap(base, 3 * PageSize) == 0);
    REQUIRE(space.table.events == "S");
    object.Close();
    REQUIRE(LiveObjectPages() == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T8: random maps and unmaps of one object in two spaces leave exactly one free", "[user_mappings]")
{
    Space spaces[2];
    ObjectHandle object(12);
    std::uint64_t state = 12345;
    const auto next = [&](std::uint64_t bound)
    {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return (state >> 33) % bound;
    };
    bool closed = false;
    for (int step = 0; step < 3000; ++step)
    {
        if (step == 2000)
        {
            object.Close();
            closed = true;
        }
        Space& space = spaces[next(2)];
        if (!closed && next(3) != 0 && space.Regions().size() < 200)
        {
            const std::uint64_t first = next(12);
            const std::uint64_t pages = 1 + next(12 - first);
            REQUIRE_FALSE(IsError(object.Map(space, first, pages)));
        }
        else
        {
            REQUIRE(space.Unmap(WindowBase + next(300) * PageSize, (1 + next(6)) * PageSize) == 0);
        }
        // While any region maps the object, or the descriptor is open, it is alive; never longer.
        const bool mapped = !spaces[0].Regions().empty() || !spaces[1].Regions().empty();
        REQUIRE((LiveObjectPages() == 12) == (mapped || !closed));
    }
    for (Space& space : spaces)
    {
        REQUIRE(space.Unmap(WindowBase, 4096 * PageSize) == 0);
        space.RequireEmpty();
    }
    REQUIRE(LiveObjectPages() == 0);
    for (Space& space : spaces)
    {
        space.RequireNoLeak();
    }
}

TEST_CASE("user mappings T9: ReleaseMappings removes every object page and keeps the anonymous ones (I1, I3)", "[user_mappings]")
{
    Space space;
    ObjectHandle first(8);
    ObjectHandle second(3);
    const std::uint64_t anonymous = space.Map(5);
    const std::uint64_t big = first.Map(space, 0, 8);
    const std::uint64_t small = second.Map(space, 0, 3, PageFlags::Read);
    const std::uint64_t more = space.Map(2);
    REQUIRE_FALSE(IsError(more));
    REQUIRE(small > big);
    // One region split, so it has two pieces, and the same object is mapped twice.
    REQUIRE(space.Unmap(big + 3 * PageSize, 2 * PageSize) == 0);
    REQUIRE_FALSE(IsError(first.Map(space, 4, 2)));
    first.Close();
    second.Close();
    REQUIRE(Memory::HoldsObjectMappings(*space.program));
    REQUIRE(LiveObjectPages() == 11);
    space.table.check_order = true;
    space.table.free_at_unmap = 0;

    std::uint64_t alive_during = 0;
    space.table.shootdown_hook = [&] { alive_during = LiveObjectPages(); };
    Memory::ReleaseMappings(*space.program, 3);
    space.table.shootdown_hook = nullptr;
    REQUIRE(alive_during > 0);
    REQUIRE_FALSE(Memory::HoldsObjectMappings(*space.program));
    REQUIRE(LiveObjectPages() == 0);
    REQUIRE(space.table.unlocked_changes == 0);
    REQUIRE(space.table.shootdown_under_lock == 0);
    // What is left is what DestroyAddressSpace may free: the anonymous pages only.
    REQUIRE(space.table.pages.size() == 7);
    for (const auto& [address, page] : space.table.pages)
    {
        const bool in_first = address >= anonymous && address < anonymous + 5 * PageSize;
        const bool in_second = address >= more && address < more + 2 * PageSize;
        REQUIRE((in_first || in_second));
        REQUIRE(page.flags == UserReadWrite);
    }
    const auto regions = space.Regions();
    REQUIRE(regions.size() == 2);
    for (const MappedRegion& region : regions)
    {
        REQUIRE(region.kind == Memory::RegionKind::Anonymous);
    }
    REQUIRE(space.Charged() == 7);
    space.RequireConsistent();
    // Again with nothing to do: no shootdown.
    const int shootdowns = space.table.shootdowns;
    Memory::ReleaseMappings(*space.program);
    REQUIRE(space.table.shootdowns == shootdowns);
    REQUIRE(space.Unmap(WindowBase, 64 * PageSize) == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T9: ReleaseMappings is the only thing that frees a mapped object after its descriptors close", "[user_mappings]")
{
    Space space;
    {
        ObjectHandle object(4);
        REQUIRE_FALSE(IsError(object.Map(space, 0, 4)));
    }
    // The program ended with the object mapped and no descriptor: the mapping alone keeps it.
    REQUIRE(LiveObjectPages() == 4);
    Memory::ReleaseMappings(*space.program);
    REQUIRE(LiveObjectPages() == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("user mappings T8: threads map, write and unmap one object in two spaces", "[user_mappings][concurrency]")
{
    Space spaces[2];
    ObjectHandle object(16);
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int index = 0; index < 4; ++index)
    {
        threads.emplace_back(
            [&, index]
            {
                Space& space = spaces[index % 2];
                std::vector<std::uint8_t> payload(64, static_cast<std::uint8_t>(0x40 + index));
                std::vector<std::uint8_t> back(64);
                for (int round = 0; round < 150; ++round)
                {
                    const std::uint64_t first = static_cast<std::uint64_t>(round + index) % 8;
                    const std::uint64_t pages = 1 + static_cast<std::uint64_t>(round) % 8;
                    const std::uint64_t address = object.Map(space, first, pages);
                    if (IsError(address))
                    {
                        ++bad;
                        continue;
                    }
                    // Whoever wrote last owns a page's bytes: only the range, never zero after a
                    // write, and always inside the object.
                    if (!UserCopy::CopyOut(space.Target(), address, payload.data(), 64) ||
                        !UserCopy::CopyIn(space.Target(), address, back.data(), 64) ||
                        back[0] < 0x40 || back[0] > 0x43)
                    {
                        ++bad;
                    }
                    if (round % 2 == 0 && pages > 2)
                    {
                        if (space.Unmap(address + PageSize, PageSize) != 0 ||
                            space.Unmap(address, PageSize) != 0 ||
                            space.Unmap(address + 2 * PageSize, (pages - 2) * PageSize) != 0)
                        {
                            ++bad;
                        }
                    }
                    else if (space.Unmap(address, pages * PageSize) != 0)
                    {
                        ++bad;
                    }
                }
            });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    REQUIRE(bad == 0);
    // The descriptor still holds it.
    REQUIRE(LiveObjectPages() == 16);
    object.Close();
    REQUIRE(LiveObjectPages() == 0);
    for (Space& space : spaces)
    {
        space.RequireEmpty();
        space.RequireNoLeak();
    }
}

namespace
{

constexpr std::uint64_t TestStackTop = 0x0000'7FFF'FFFF'0000ULL;

// Maps `pages` pages at the top of stack slot `slot`, as the thread's demand-grown stack and TLS
// area would be, and takes the slot.
void MapStackPages(Space& space, std::uint32_t slot, std::uint64_t pages)
{
    const std::uint64_t top =
        FeatherOS::ThreadStacks::Top(TestStackTop, Process::UserStackRegionPages, slot);
    FeatherOS::Sync::SpinLockGuard guard(space.program->memory_lock);
    space.program->stack_slots |= 1U << slot;
    for (std::uint64_t page = 1; page <= pages; ++page)
    {
        std::uint64_t frame;
        REQUIRE(Memory::AllocatePageFrame(&frame));
        REQUIRE(Memory::MapPage(space.program->address_space, top - page * PageSize, frame,
                                UserReadWrite));
        ++space.program->mapped_page_count;
    }
}

bool SlotTaken(Space& space, std::uint32_t slot)
{
    FeatherOS::Sync::SpinLockGuard guard(space.program->memory_lock);
    return (space.program->stack_slots & (1U << slot)) != 0;
}

} // namespace

TEST_CASE("user mappings K1: a stack slot stays taken until after the shootdown",
          "[user_mappings][thread_stacks]")
{
    Space space;
    space.program->layout.stack_top = TestStackTop;
    space.program->stack_slots = 1;
    space.table.check_order = true;
    MapStackPages(space, 3, 5);
    MapStackPages(space, 4, 2);
    const std::uint64_t free_mapped = Memory::FreeFrameCount();

    bool taken_during = false;
    bool unmapped_during = false;
    bool frames_kept_during = false;
    bool neighbour_kept_during = false;
    space.table.shootdown_hook = [&]
    {
        // The shootdown runs with no lock held, so another CPU may be placing a thread now: the
        // slot must still read as taken.
        taken_during = SlotTaken(space, 3);
        const std::uint64_t slot_top =
            FeatherOS::ThreadStacks::Top(TestStackTop, Process::UserStackRegionPages, 3);
        unmapped_during = true;
        for (std::uint64_t page = 1; page <= 5; ++page)
        {
            unmapped_during = unmapped_during && space.table.pages.count(slot_top - page * PageSize) == 0;
        }
        frames_kept_during = Memory::FreeFrameCount() == free_mapped;
        neighbour_kept_during = SlotTaken(space, 4) && space.table.pages.size() == 2;
    };
    Memory::ReleaseThreadStack(*space.program, 3);
    space.table.shootdown_hook = nullptr;

    REQUIRE(taken_during);
    REQUIRE(unmapped_during);
    REQUIRE(frames_kept_during);
    REQUIRE(neighbour_kept_during);
    REQUIRE(space.table.shootdowns == 1);
    REQUIRE(space.table.freed_before_shootdown == 0);
    REQUIRE(space.table.shootdown_under_lock == 0);
    REQUIRE(Memory::FreeFrameCount() == free_mapped + 5);
    REQUIRE_FALSE(SlotTaken(space, 3));
    REQUIRE(SlotTaken(space, 4));
    REQUIRE(SlotTaken(space, 0));
    REQUIRE(space.table.pages.size() == 2);
    REQUIRE(space.Charged() == 2);
    REQUIRE(space.table.unlocked_changes == 0);

    Memory::ReleaseThreadStack(*space.program, 4);
    REQUIRE_FALSE(SlotTaken(space, 4));
    REQUIRE(space.table.pages.empty());
    REQUIRE(space.Charged() == 0);
    space.RequireNoLeak();
}

TEST_CASE("user mappings K1: a full stack is freed in batches, each after its own shootdown",
          "[user_mappings][thread_stacks]")
{
    constexpr std::uint64_t Usable = Process::UserStackRegionPages - 1;
    constexpr std::uint64_t Batch = 64;
    Space space;
    space.program->layout.stack_top = TestStackTop;
    space.program->stack_slots = 1;
    space.table.check_order = true;
    MapStackPages(space, 15, Usable);
    const std::uint64_t free_mapped = Memory::FreeFrameCount();
    std::uint64_t freed_at_last_shootdown = 0;
    bool each_batch_full = true;
    space.table.shootdown_hook = [&]
    {
        const std::uint64_t freed = Memory::FreeFrameCount() - free_mapped;
        const std::uint64_t unmapped = Usable - space.table.pages.size();
        each_batch_full = each_batch_full && unmapped - freed == std::min(Batch, Usable - freed);
        freed_at_last_shootdown = freed;
    };
    Memory::ReleaseThreadStack(*space.program, 15);
    space.table.shootdown_hook = nullptr;

    REQUIRE(Usable == 2047);
    REQUIRE(each_batch_full);
    REQUIRE(freed_at_last_shootdown == Usable - (Usable % Batch));
    REQUIRE(space.table.shootdowns == (Usable + Batch - 1) / Batch);
    REQUIRE(space.table.freed_before_shootdown == 0);
    REQUIRE(space.table.shootdown_under_lock == 0);
    REQUIRE(space.table.pages.empty());
    REQUIRE(space.Charged() == 0);
    REQUIRE(Memory::FreeFrameCount() == free_mapped + Usable);
    REQUIRE_FALSE(SlotTaken(space, 15));
    space.RequireNoLeak();
}

TEST_CASE("process layout: all 16 default stack slots sit above the image room and below the "
          "arguments page",
          "[user_mappings][thread_stacks]")
{
    namespace Stacks = FeatherOS::ThreadStacks;
    const std::uint64_t bottom =
        Stacks::Bottom(Process::UserStackTop, Process::UserStackRegionPages,
                       FeatherOS::User::MaximumThreads);
    REQUIRE(Process::UserStackRegionPages * PageSize == 8ULL << 20);
    REQUIRE(bottom < Process::UserStackTop);
    REQUIRE(bottom >= Process::DefaultImageBase + Process::DefaultImageRoom);
    REQUIRE(Process::ArgumentsAddress >= Process::UserStackTop + PageSize);
    REQUIRE_FALSE(Stacks::Overlaps(Process::UserStackTop, Process::UserStackRegionPages,
                                   FeatherOS::User::MaximumThreads, PageSize,
                                   Process::DefaultImageBase, Process::DefaultImageRoom));
    REQUIRE_FALSE(Stacks::Overlaps(Process::UserStackTop, Process::UserStackRegionPages,
                                   FeatherOS::User::MaximumThreads, PageSize,
                                   Process::ArgumentsAddress, Process::ArgumentsPages * PageSize));
    // The highest random stack top still leaves the guard and arguments pages in the window.
    const std::uint64_t highest_top =
        Process::RandomStackWindowBase +
        (Process::RandomStackWindowPages - 2 - Process::ArgumentsPages) * PageSize;
    REQUIRE(highest_top + (1 + Process::ArgumentsPages) * PageSize <=
            Process::RandomStackWindowBase + Process::RandomStackWindowPages * PageSize);
    REQUIRE(Stacks::Bottom(Process::RandomStackWindowBase + Process::UserStackPages * PageSize,
                           Process::UserStackRegionPages, FeatherOS::User::MaximumThreads) ==
            Process::RandomStackWindowBase);
}

TEST_CASE("user mappings K1: a slot that never grew a page is freed without a shootdown",
          "[user_mappings][thread_stacks]")
{
    Space space;
    space.program->layout.stack_top = TestStackTop;
    space.program->stack_slots = 1;
    {
        FeatherOS::Sync::SpinLockGuard guard(space.program->memory_lock);
        space.program->stack_slots |= 1U << 2;
    }
    Memory::ReleaseThreadStack(*space.program, 2);
    REQUIRE_FALSE(SlotTaken(space, 2));
    REQUIRE(SlotTaken(space, 0));
    REQUIRE(space.table.shootdowns == 0);
    space.RequireNoLeak();
}

namespace
{

namespace Accounts = FeatherOS::Accounts;

constexpr std::uint32_t Payer1000 = 1000;

// The frames x86-64 and aarch64 both spend below the root: a table for each 2 MiB, 1 GiB and
// 512 GiB window that holds a mapped page.
std::uint64_t ModelTableFrames(const FakeTable& table)
{
    std::uint64_t frames = 0;
    for (const unsigned shift : {21U, 30U, 39U})
    {
        std::vector<std::uint64_t> windows;
        for (const auto& [address, page] : table.pages)
        {
            (void)page;
            windows.push_back(address >> shift);
        }
        std::sort(windows.begin(), windows.end());
        frames += static_cast<std::uint64_t>(std::unique(windows.begin(), windows.end()) -
                                             windows.begin());
    }
    return frames;
}

struct AccountedSpace : Space
{
    AccountedSpace(std::uint64_t frames = 1 << 20) : Space()
    {
        const std::uint64_t pools[Accounts::ResourceCount] = {};
        Accounts::Reset();
        Accounts::Configure(frames, frames * PageSize, pools);
        program->payer = {Payer1000, false, false};
    }
    ~AccountedSpace()
    {
        Accounts::Reset();
    }

    std::uint64_t Held()
    {
        return Accounts::Charged(Payer1000, Accounts::Resource::UserPages);
    }

    std::uint64_t Tables()
    {
        FeatherOS::Sync::SpinLockGuard guard(program->memory_lock);
        return program->table_pages;
    }

    void RequireAccountMatches()
    {
        RequireConsistent();
        REQUIRE(Held() == Charged() + Tables());
        const std::uint64_t tables = Tables();
        REQUIRE(tables >= ModelTableFrames(table));
        FeatherOS::Sync::SpinLockGuard guard(program->memory_lock);
        REQUIRE(tables == program->regions.TableFrames());
    }
};

} // namespace

TEST_CASE("accounts S5-2 T4: the table bound covers the frames for 1, 2 and 256 regions",
          "[user_mappings][accounts]")
{
    for (const int regions : {1, 2, 256})
    {
        INFO(regions << " regions");
        AccountedSpace space;
        for (int index = 0; index < regions; ++index)
        {
            REQUIRE_FALSE(IsError(space.Map(1)));
        }
        space.RequireAccountMatches();
        REQUIRE(space.Tables() == 3);
        REQUIRE(space.Held() == static_cast<std::uint64_t>(regions) + 3);
        for (const MappedRegion& region : space.Regions())
        {
            REQUIRE(space.Unmap(region.start, PageSize) == 0);
        }
        space.RequireEmpty();
        REQUIRE(space.Held() == 0);
        REQUIRE(space.Tables() == 0);
        space.RequireNoLeak();
    }
}

TEST_CASE("accounts S5-2 T4: regions in different 2 MiB windows each need a table, and give it back",
          "[user_mappings][accounts]")
{
    for (const int keepers : {1, 2, 128})
    {
        INFO(keepers << " windows");
        AccountedSpace space;
        Memory::Object* filler = Memory::CreateObject();
        REQUIRE(Memory::SizeObject(filler, 511, 0) == 0);
        std::vector<std::uint64_t> fillers;
        for (int index = 0; index < keepers; ++index)
        {
            const std::uint64_t at = Memory::MapObject(*space.program, filler, 0, 511, ReadWrite);
            REQUIRE_FALSE(IsError(at));
            fillers.push_back(at);
            REQUIRE_FALSE(IsError(space.Map(1)));
            REQUIRE(space.Held() == space.Charged() + space.Tables());
        }
        space.RequireAccountMatches();
        REQUIRE(space.Tables() == static_cast<std::uint64_t>(keepers) + 2);
        for (const std::uint64_t at : fillers)
        {
            REQUIRE(space.Unmap(at, 511 * PageSize) == 0);
        }
        space.RequireAccountMatches();
        REQUIRE(space.Tables() == static_cast<std::uint64_t>(keepers) + 2);
        for (const MappedRegion& region : space.Regions())
        {
            REQUIRE(space.Unmap(region.start, PageSize) == 0);
        }
        Memory::ReleaseObject(filler);
        space.RequireEmpty();
        REQUIRE(space.Held() == 0);
        space.RequireNoLeak();
    }
}

TEST_CASE("accounts S5-2 T4: a map the account refuses leaves nothing charged", "[user_mappings][accounts]")
{
    // 10 frames: a user may hold 5. One page and its 3 tables, then one more page.
    AccountedSpace space(10);
    REQUIRE_FALSE(IsError(space.Map(1)));
    REQUIRE(space.Held() == 4);
    REQUIRE_FALSE(IsError(space.Map(1)));
    REQUIRE(space.Held() == 5);
    REQUIRE(space.Map(1) == User::SyscallErrorNoMemory);
    REQUIRE(space.Held() == 5);
    REQUIRE(space.Regions().size() == 2);
    space.RequireAccountMatches();
    for (const MappedRegion& region : space.Regions())
    {
        REQUIRE(space.Unmap(region.start, PageSize) == 0);
    }
    REQUIRE(space.Held() == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("accounts S5-2 T4: a map that needs a table the account cannot give is refused whole",
          "[user_mappings][accounts]")
{
    // 3 pages for the user: one page and 3 tables do not fit, so the region is not left behind.
    AccountedSpace space(6);
    REQUIRE(space.Map(1) == User::SyscallErrorNoMemory);
    REQUIRE(space.Held() == 0);
    REQUIRE(space.Regions().empty());
    REQUIRE(space.Tables() == 0);
    space.RequireEmpty();
    space.RequireNoLeak();
}

TEST_CASE("accounts S5-2 T4: MapObject regions are bounded and charged the same way",
          "[user_mappings][accounts]")
{
    for (const int regions : {1, 2, 256})
    {
        INFO(regions << " regions");
        AccountedSpace space;
        Memory::Object* object = Memory::CreateObject();
        REQUIRE(Memory::SizeObject(object, 1, 0) == 0);
        for (int index = 0; index < regions; ++index)
        {
            REQUIRE_FALSE(IsError(Memory::MapObject(*space.program, object, 0, 1, ReadWrite)));
        }
        space.RequireAccountMatches();
        REQUIRE(space.Tables() == 3);
        REQUIRE(space.Tables() >= ModelTableFrames(space.table));
        for (const MappedRegion& region : space.Regions())
        {
            REQUIRE(space.Unmap(region.start, PageSize) == 0);
        }
        Memory::ReleaseObject(object);
        space.RequireEmpty();
        REQUIRE(space.Held() == 0);
        space.RequireNoLeak();
    }
}
