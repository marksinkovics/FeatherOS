#include "kernel/memory/user_mappings.h"

#include "kernel/accounts.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/memory_object.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/memory/regions.h"
#include "kernel/string/memory_functions.h"
#include "kernel/thread_stacks.h"
#include "user/syscall_abi.h"

namespace FeatherOS::Memory
{
namespace
{

using Process::UserProgram;

constexpr uint64_t WindowEnd = Process::MapWindowBase + Process::MapWindowSize;
constexpr uint32_t FirstRegionCapacity = 8;

uint32_t GrownCapacity(uint32_t current)
{
    const uint32_t grown = current < FirstRegionCapacity ? FirstRegionCapacity : current * 2;
    return grown > MaximumRegions ? MaximumRegions : grown;
}

// A bigger array for the region list, allocated with no spinlock held and installed under the
// lock only if it is still bigger than the list's own.
struct SpareArray
{
    MappedRegion* array = nullptr;
    uint32_t capacity = 0;
};

// Returns the array the list gave up, to free after the lock is dropped.
MappedRegion* InstallSpareLocked(UserProgram& program, SpareArray& spare)
    REQUIRES(program.memory_lock)
{
    if (spare.array == nullptr || spare.capacity <= program.regions.Capacity())
    {
        return nullptr;
    }
    MappedRegion* old = program.regions.Replace(spare.array, spare.capacity);
    spare = {};
    return old;
}

// False when the list already holds as many regions as a process may have, or memory is short.
bool GrowSpare(SpareArray& spare, uint32_t seen_capacity)
{
    if (seen_capacity >= MaximumRegions)
    {
        return false;
    }
    RegionList::FreeArray(spare.array);
    spare = {};
    const uint32_t wanted = GrownCapacity(seen_capacity);
    spare.array = RegionList::NewArray(wanted);
    if (spare.array == nullptr)
    {
        return false;
    }
    spare.capacity = wanted;
    return true;
}

enum class MapAttempt : uint8_t
{
    Mapped,
    NoRoom,
    NoMemory,
};

// Maps `wanted` (its start is chosen here) at the lowest free address. The frames come from
// `frames`, or from the region's object when that is null. On NoMemory nothing is left in the
// list or the page tables, and *touched says whether a page was mapped and unmapped meanwhile, so
// a shootdown is due before anything is freed. On Mapped, *pending says another thread's unmap
// still has its shootdown to do.
MapAttempt AttemptMapLocked(UserProgram& program, MappedRegion wanted, const uint64_t* frames,
                            uint64_t* address, bool* touched, bool* pending)
    REQUIRES(program.memory_lock)
{
    const uint64_t pages = wanted.pages;
    const uint64_t start = program.regions.FindFree(program.layout.map_base, WindowEnd, pages);
    if (start == NoAddress)
    {
        return MapAttempt::NoMemory;
    }
    if (program.regions.Count() >= program.regions.Capacity())
    {
        return MapAttempt::NoRoom;
    }
    wanted.start = start;
    if (!program.regions.Insert(wanted))
    {
        return MapAttempt::NoMemory;
    }
    if (!SyncTableChargeLocked(program))
    {
        MappedRegion removed;
        program.regions.Remove(start, pages, &removed, 1);
        return MapAttempt::NoMemory;
    }
    for (uint64_t page = 0; page < pages; ++page)
    {
        const uint64_t frame = frames != nullptr
                                   ? frames[page]
                                   : ObjectFrame(wanted.object, wanted.object_page + page);
        if (MapPage(program.address_space, start + page * PageSize, frame, wanted.protection))
        {
            continue;
        }
        for (uint64_t undone = 0; undone < page; ++undone)
        {
            uint64_t ignored;
            UnmapUserPage(program.address_space, start + undone * PageSize, &ignored);
        }
        MappedRegion removed;
        program.regions.Remove(start, pages, &removed, 1);
        SyncTableChargeLocked(program);
        *touched = page > 0;
        if (*touched)
        {
            NoteUnmappedLocked(program);
        }
        return MapAttempt::NoMemory;
    }
    *pending = UnmappedPendingLocked(program);
    *address = start;
    return MapAttempt::Mapped;
}

// Grows the region list outside the lock when it is full, and retries.
MapAttempt PlaceRegion(UserProgram& program, const MappedRegion& wanted, const uint64_t* frames,
                       uint64_t* address, bool* touched, bool* pending)
{
    SpareArray spare;
    MapAttempt attempt;
    for (;;)
    {
        MappedRegion* retired;
        uint32_t seen_capacity;
        {
            Sync::SpinLockGuard guard(program.memory_lock);
            retired = InstallSpareLocked(program, spare);
            seen_capacity = program.regions.Capacity();
            attempt = AttemptMapLocked(program, wanted, frames, address, touched, pending);
        }
        RegionList::FreeArray(retired);
        if (attempt != MapAttempt::NoRoom)
        {
            break;
        }
        if (!GrowSpare(spare, seen_capacity))
        {
            attempt = MapAttempt::NoMemory;
            break;
        }
    }
    RegionList::FreeArray(spare.array);
    return attempt;
}

uint64_t RegionEnd(const MappedRegion& region)
{
    return region.start + region.pages * PageSize;
}

// Returns the region count, or RemoveRefused with nothing changed. An object region holds one
// reference (I10). Cutting its middle leaves two regions, so that takes one more, atomically in
// this hold; a piece cut off an end of a region that stays keeps that region's reference; only a
// piece that took its whole region leaves one reference to drop, which the caller does after the
// shootdown. Pieces with nothing to drop have object cleared.
uint32_t UnmapChunkLocked(UserProgram& program, uint64_t start, uint64_t pages,
                          MappedRegion* pieces, uint32_t room, uint64_t* frames,
                          uint64_t* frame_count, uint64_t* unmapped) REQUIRES(program.memory_lock)
{
    const uint64_t end = start + pages * PageSize;
    const MappedRegion* first = program.regions.Find(start);
    const MappedRegion* last = program.regions.Find(end - PageSize);
    const bool keeps_left = first != nullptr && first->start < start;
    const bool keeps_right = last != nullptr && RegionEnd(*last) > end;
    const bool splits = keeps_left && keeps_right && first == last;
    Object* const split_object =
        splits && first->kind == RegionKind::Object ? first->object : nullptr;

    const uint32_t count = program.regions.Remove(start, pages, pieces, room);
    if (count == RemoveRefused)
    {
        return count;
    }
    SyncTableChargeLocked(program);
    if (count != 0)
    {
        if (split_object != nullptr)
        {
            RetainObject(split_object);
        }
        if (keeps_left)
        {
            pieces[0].object = nullptr;
        }
        if (keeps_right)
        {
            pieces[count - 1].object = nullptr;
        }
    }
    for (uint32_t index = 0; index < count; ++index)
    {
        for (uint64_t page = 0; page < pieces[index].pages; ++page)
        {
            uint64_t frame;
            if (!UnmapUserPage(program.address_space, pieces[index].start + page * PageSize,
                               &frame))
            {
                continue;
            }
            ++*unmapped;
            if (pieces[index].kind == RegionKind::Anonymous)
            {
                frames[(*frame_count)++] = frame;
                UnchargePagesLocked(program, 1);
            }
        }
    }
    if (*unmapped != 0)
    {
        NoteUnmappedLocked(program);
    }
    return count;
}

// After the shootdown, with no spinlock held: the last release of an object frees its frames.
void ReleasePieces(const MappedRegion* pieces, uint32_t count)
{
    for (uint32_t index = 0; index < count; ++index)
    {
        if (pieces[index].kind == RegionKind::Object && pieces[index].object != nullptr)
        {
            ReleaseObject(pieces[index].object);
        }
    }
}

void Uncharge(UserProgram& program, uint64_t pages)
{
    Sync::SpinLockGuard guard(program.memory_lock);
    UnchargePagesLocked(program, pages);
}

// Frames that were never mapped, or unmapped with the shootdown done, back to the allocator.
void FreeFrames(const uint64_t* frames, uint64_t count)
{
    for (uint64_t index = 0; index < count; ++index)
    {
        FreePageFrame(frames[index]);
    }
}

} // namespace

bool ChargePagesLocked(UserProgram& program, uint64_t pages)
{
    if (pages > program.page_limit || program.mapped_page_count + pages > program.page_limit ||
        !Accounts::Charge(program.payer, Accounts::Resource::UserPages, pages))
    {
        return false;
    }
    program.mapped_page_count += static_cast<uint32_t>(pages);
    if (program.mapped_page_count > program.peak_page_count)
    {
        program.peak_page_count = program.mapped_page_count;
    }
    return true;
}

void UnchargePagesLocked(UserProgram& program, uint64_t pages)
{
    program.mapped_page_count -= static_cast<uint32_t>(pages);
    Accounts::Uncharge(program.payer, Accounts::Resource::UserPages, pages);
}

bool SyncTableChargeLocked(UserProgram& program)
{
    const uint64_t needed = program.regions.TableFrames();
    if (needed > program.table_pages)
    {
        if (!Accounts::Charge(program.payer, Accounts::Resource::UserPages,
                              needed - program.table_pages))
        {
            return false;
        }
    }
    else if (needed < program.table_pages)
    {
        Accounts::Uncharge(program.payer, Accounts::Resource::UserPages,
                           program.table_pages - needed);
    }
    program.table_pages = static_cast<uint32_t>(needed);
    return true;
}

void NoteUnmappedLocked(UserProgram& program)
{
    ++program.unflushed_unmaps;
}

bool UnmappedPendingLocked(UserProgram& program)
{
    return program.unflushed_unmaps != 0;
}

void ReleaseUnmapped(UserProgram& program, const uint64_t* frames, uint64_t count, bool noted)
{
    if (noted)
    {
        ShootDownUserMappings(program.address_space);
    }
    FreeFrames(frames, count);
    if (noted)
    {
        Sync::SpinLockGuard guard(program.memory_lock);
        --program.unflushed_unmaps;
    }
}

uint64_t MapAnonymous(UserProgram& program, uint64_t pages, PageFlags protection)
{
    if (protection != PageFlags::Read && protection != (PageFlags::Read | PageFlags::Write))
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (pages == 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (pages > program.page_limit || pages > Process::MapWindowSize / PageSize)
    {
        return User::SyscallErrorNoMemory;
    }
    {
        Sync::SpinLockGuard guard(program.memory_lock);
        if (!ChargePagesLocked(program, pages))
        {
            return User::SyscallErrorNoMemory;
        }
    }

    auto* frames = static_cast<uint64_t*>(AllocateZeroed(pages, sizeof(uint64_t)));
    if (frames == nullptr)
    {
        Uncharge(program, pages);
        return User::SyscallErrorNoMemory;
    }
    const uint64_t hhdm_offset = HhdmOffset();
    uint64_t allocated = 0;
    while (allocated < pages)
    {
        if (!AllocatePageFrame(&frames[allocated]))
        {
            break;
        }
        memset(reinterpret_cast<void*>(static_cast<uintptr_t>(hhdm_offset + frames[allocated])), 0,
               PageSize);
        ++allocated;
    }
    if (allocated < pages)
    {
        FreeFrames(frames, allocated);
        Deallocate(frames);
        Uncharge(program, pages);
        return User::SyscallErrorNoMemory;
    }

    bool touched = false;
    bool pending = false;
    uint64_t address = 0;
    const MappedRegion wanted = {
        0, pages, protection | PageFlags::User, RegionKind::Anonymous, nullptr, 0};
    const MapAttempt attempt = PlaceRegion(program, wanted, frames, &address, &touched, &pending);

    if (attempt != MapAttempt::Mapped)
    {
        ReleaseUnmapped(program, frames, pages, touched);
        Deallocate(frames);
        Uncharge(program, pages);
        return User::SyscallErrorNoMemory;
    }
    Deallocate(frames);
    // The mapping is in place; whatever an unmap in another thread cleared may still be in a TLB.
    if (pending)
    {
        ShootDownUserMappings(program.address_space);
    }
    return address;
}

uint64_t MapObject(UserProgram& program, Object* object, uint64_t first_page, uint64_t pages,
                   PageFlags protection)
{
    if (protection != PageFlags::Read && protection != (PageFlags::Read | PageFlags::Write))
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t object_pages = ObjectPages(object);
    if (pages == 0 || object_pages == 0 || first_page > object_pages ||
        pages > object_pages - first_page)
    {
        return User::SyscallErrorInvalidArgument;
    }
    // One call maps at most what an anonymous one could, which also bounds the time memory_lock
    // is held; object pages are not charged, so the limit does not count them.
    if (pages > program.page_limit)
    {
        return User::SyscallErrorNoMemory;
    }

    RetainObject(object);
    bool touched = false;
    bool pending = false;
    uint64_t address = 0;
    const MappedRegion wanted = {
        0, pages, protection | PageFlags::User, RegionKind::Object, object, first_page};
    const MapAttempt attempt = PlaceRegion(program, wanted, nullptr, &address, &touched, &pending);
    if (attempt != MapAttempt::Mapped)
    {
        ReleaseUnmapped(program, nullptr, 0, touched);
        ReleaseObject(object);
        return User::SyscallErrorNoMemory;
    }
    if (pending)
    {
        ShootDownUserMappings(program.address_space);
    }
    return address;
}

void ReleaseMappings(UserProgram& program, uint64_t chunk_pages)
{
    if (chunk_pages == 0)
    {
        chunk_pages = 1;
    }
    // One region at a time, from its top in chunks, with nothing to allocate: this runs at exit
    // and cannot fail, or DestroyAddressSpace would later free an object's frames.
    for (;;)
    {
        MappedRegion piece{0, 0, PageFlags::Read, RegionKind::Object, nullptr, 0};
        bool removed_region = false;
        bool unmapped = false;
        {
            Sync::SpinLockGuard guard(program.memory_lock);
            uint32_t index = 0;
            while (index < program.regions.Count() &&
                   program.regions.At(index).kind != RegionKind::Object)
            {
                ++index;
            }
            if (index == program.regions.Count())
            {
                return;
            }
            const MappedRegion region = program.regions.At(index);
            const uint64_t chunk = region.pages < chunk_pages ? region.pages : chunk_pages;
            program.regions.Remove(RegionEnd(region) - chunk * PageSize, chunk, &piece, 1);
            SyncTableChargeLocked(program);
            removed_region = chunk == region.pages;
            for (uint64_t page = 0; page < piece.pages; ++page)
            {
                uint64_t ignored;
                unmapped |=
                    UnmapUserPage(program.address_space, piece.start + page * PageSize, &ignored);
            }
            if (unmapped)
            {
                NoteUnmappedLocked(program);
            }
        }
        ReleaseUnmapped(program, nullptr, 0, unmapped);
        if (removed_region)
        {
            ReleaseObject(piece.object);
        }
    }
}

bool HoldsObjectMappings(UserProgram& program)
{
    Sync::SpinLockGuard guard(program.memory_lock);
    for (uint32_t index = 0; index < program.regions.Count(); ++index)
    {
        if (program.regions.At(index).kind == RegionKind::Object)
        {
            return true;
        }
    }
    return false;
}

uint64_t Unmap(UserProgram& program, uint64_t address, uint64_t length, uint64_t chunk_pages)
{
    if (chunk_pages == 0)
    {
        chunk_pages = 1;
    }
    if (address % PageSize != 0 || length == 0 || address < Process::MapWindowBase ||
        address >= WindowEnd)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t total_pages = length / PageSize + (length % PageSize != 0 ? 1 : 0);
    if (total_pages > (WindowEnd - address) / PageSize)
    {
        return User::SyscallErrorInvalidArgument;
    }

    const uint64_t first_chunk = total_pages < chunk_pages ? total_pages : chunk_pages;
    const uint32_t room =
        first_chunk < MaximumRegions ? static_cast<uint32_t>(first_chunk) : MaximumRegions;
    auto* frames = static_cast<uint64_t*>(AllocateZeroed(first_chunk, sizeof(uint64_t)));
    auto* pieces = static_cast<MappedRegion*>(AllocateZeroed(room, sizeof(MappedRegion)));
    SpareArray spare;
    uint64_t result = 0;
    if (frames == nullptr || pieces == nullptr)
    {
        result = User::SyscallErrorNoMemory;
    }
    for (uint64_t remaining = total_pages; remaining > 0 && result == 0;)
    {
        const uint64_t chunk = remaining < chunk_pages ? remaining : chunk_pages;
        const uint64_t start = address + (remaining - chunk) * PageSize;
        for (;;)
        {
            MappedRegion* retired = nullptr;
            uint32_t seen_capacity;
            uint32_t count;
            uint64_t frame_count = 0;
            uint64_t unmapped = 0;
            {
                Sync::SpinLockGuard guard(program.memory_lock);
                count = UnmapChunkLocked(program, start, chunk, pieces, room, frames, &frame_count,
                                         &unmapped);
                if (count == RemoveRefused)
                {
                    retired = InstallSpareLocked(program, spare);
                    if (retired != nullptr)
                    {
                        count = UnmapChunkLocked(program, start, chunk, pieces, room, frames,
                                                 &frame_count, &unmapped);
                    }
                }
                seen_capacity = program.regions.Capacity();
            }
            RegionList::FreeArray(retired);
            if (count != RemoveRefused)
            {
                ReleaseUnmapped(program, frames, frame_count, unmapped != 0);
                ReleasePieces(pieces, count);
                break;
            }
            if (!GrowSpare(spare, seen_capacity))
            {
                result = User::SyscallErrorNoMemory;
                break;
            }
        }
        remaining -= chunk;
    }
    RegionList::FreeArray(spare.array);
    Deallocate(pieces);
    Deallocate(frames);
    return result;
}

uint64_t HeapCeiling(uint64_t heap_start, uint64_t stack_region_base)
{
    if (heap_start < Process::MapWindowBase && stack_region_base > Process::MapWindowBase)
    {
        return Process::MapWindowBase;
    }
    return stack_region_base;
}

uint64_t HeapStartOutsideWindow(uint64_t heap_start)
{
    return heap_start >= Process::MapWindowBase && heap_start < WindowEnd ? WindowEnd : heap_start;
}

void ReleaseThreadStack(UserProgram& program, uint32_t slot)
{
    const uint64_t top =
        ThreadStacks::Top(program.layout.stack_top, Process::UserStackRegionPages, slot);
    const uint64_t bottom = top - (Process::UserStackRegionPages - 1) * PageSize;
    // A full stack's frame list would fill the kernel stack, so frames are freed in batches, each
    // only after its own shootdown.
    constexpr uint64_t BatchPages = 64;
    uint64_t page = bottom;
    while (page < top)
    {
        uint64_t frames[BatchPages];
        uint64_t count = 0;
        {
            Sync::SpinLockGuard guard(program.memory_lock);
            for (; page < top && count < BatchPages; page += PageSize)
            {
                if (UnmapUserPage(program.address_space, page, &frames[count]))
                {
                    ++count;
                    UnchargePagesLocked(program, 1);
                }
            }
        }
        if (count != 0)
        {
            ShootDownUserMappings(program.address_space);
            FreeFrames(frames, count);
        }
    }
    Sync::SpinLockGuard guard(program.memory_lock);
    program.stack_slots &= ~(1U << slot);
}

} // namespace FeatherOS::Memory
