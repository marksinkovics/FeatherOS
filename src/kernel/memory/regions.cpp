#include "regions.h"

#include "kernel/memory/heap.h"
#include "kernel/memory/page_allocator.h"

namespace FeatherOS::Memory
{
namespace
{

bool ValidRange(uint64_t start, uint64_t pages)
{
    return pages != 0 && pages <= (UINT64_MAX - start) / PageSize;
}

uint64_t End(const MappedRegion& region)
{
    return region.start + region.pages * PageSize;
}

} // namespace

// The index of the first region that ends after address.
uint32_t RegionList::FirstEndingAfter(uint64_t address) const
{
    uint32_t low = 0;
    uint32_t high = count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (End(regions[middle]) <= address)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

uint64_t RegionList::TableFrames() const
{
    constexpr unsigned Shifts[] = {21, 30, 39};
    uint64_t frames = 0;
    for (const unsigned shift : Shifts)
    {
        // Regions are sorted and apart, so the windows they touch only go up.
        uint64_t next_unseen = 0;
        for (uint32_t index = 0; index < count; ++index)
        {
            const uint64_t first = regions[index].start >> shift;
            const uint64_t last = (End(regions[index]) - 1) >> shift;
            const uint64_t from = first > next_unseen ? first : next_unseen;
            if (last >= from)
            {
                frames += last - from + 1;
                next_unseen = last + 1;
            }
        }
    }
    return frames;
}

const MappedRegion* RegionList::Find(uint64_t address) const
{
    const uint32_t index = FirstEndingAfter(address);
    return index < count && regions[index].start <= address ? &regions[index] : nullptr;
}

uint64_t RegionList::FindFree(uint64_t base, uint64_t limit, uint64_t pages) const
{
    if (pages == 0 || base >= limit || pages > (limit - base) / PageSize)
    {
        return NoAddress;
    }
    uint64_t candidate = base;
    for (uint32_t index = FirstEndingAfter(base); index < count; ++index)
    {
        if (regions[index].start > candidate &&
            regions[index].start - candidate >= pages * PageSize)
        {
            break;
        }
        candidate = End(regions[index]);
        if (candidate >= limit || pages > (limit - candidate) / PageSize)
        {
            return NoAddress;
        }
    }
    return candidate;
}

bool RegionList::Insert(const MappedRegion& region)
{
    if (count >= capacity || !ValidRange(region.start, region.pages))
    {
        return false;
    }
    const uint32_t index = FirstEndingAfter(region.start);
    if (index < count && regions[index].start < End(region))
    {
        return false;
    }
    for (uint32_t move = count; move > index; --move)
    {
        regions[move] = regions[move - 1];
    }
    regions[index] = region;
    ++count;
    return true;
}

uint32_t RegionList::Remove(uint64_t start, uint64_t pages, MappedRegion* removed, uint32_t room)
{
    if (!ValidRange(start, pages))
    {
        return 0;
    }
    const uint64_t end = start + pages * PageSize;
    const uint32_t first = FirstEndingAfter(start);
    uint32_t last = first;
    while (last < count && regions[last].start < end)
    {
        ++last;
    }
    const uint32_t pieces = last - first;
    if (pieces == 0)
    {
        return 0;
    }
    const bool splits = pieces == 1 && regions[first].start < start && End(regions[first]) > end;
    if (pieces > room || (splits && count >= capacity))
    {
        return RemoveRefused;
    }

    MappedRegion left = regions[first];
    MappedRegion right = regions[last - 1];
    for (uint32_t index = first; index < last; ++index)
    {
        MappedRegion piece = regions[index];
        const uint64_t piece_start = piece.start > start ? piece.start : start;
        const uint64_t piece_end = End(piece) < end ? End(piece) : end;
        piece.object_page += (piece_start - piece.start) / PageSize;
        piece.start = piece_start;
        piece.pages = (piece_end - piece_start) / PageSize;
        removed[index - first] = piece;
    }

    uint32_t kept = 0;
    MappedRegion remaining[2];
    if (left.start < start)
    {
        left.pages = (start - left.start) / PageSize;
        remaining[kept++] = left;
    }
    if (End(right) > end)
    {
        right.object_page += (end - right.start) / PageSize;
        right.pages = (End(right) - end) / PageSize;
        right.start = end;
        remaining[kept++] = right;
    }
    // Shift the tail to leave exactly `kept` places where `pieces` regions were.
    if (kept > pieces)
    {
        for (uint32_t move = count; move > last; --move)
        {
            regions[move] = regions[move - 1];
        }
    }
    else if (kept < pieces)
    {
        for (uint32_t move = last; move < count; ++move)
        {
            regions[move - (pieces - kept)] = regions[move];
        }
    }
    for (uint32_t index = 0; index < kept; ++index)
    {
        regions[first + index] = remaining[index];
    }
    count = count - pieces + kept;
    return pieces;
}

MappedRegion* RegionList::NewArray(uint32_t wanted)
{
    if (wanted == 0 || wanted > MaximumRegions)
    {
        return nullptr;
    }
    return static_cast<MappedRegion*>(AllocateZeroed(wanted, sizeof(MappedRegion)));
}

void RegionList::FreeArray(MappedRegion* array)
{
    if (array != nullptr)
    {
        Deallocate(array);
    }
}

MappedRegion* RegionList::Replace(MappedRegion* array, uint32_t new_capacity)
{
    MappedRegion* old = regions;
    for (uint32_t index = 0; index < count; ++index)
    {
        array[index] = regions[index];
    }
    regions = array;
    capacity = new_capacity;
    return old;
}

MappedRegion* RegionList::Detach()
{
    MappedRegion* old = regions;
    regions = nullptr;
    count = 0;
    capacity = 0;
    return old;
}

bool RegionList::Reserve(uint32_t wanted)
{
    if (wanted <= capacity)
    {
        return true;
    }
    MappedRegion* array = NewArray(wanted);
    if (array == nullptr)
    {
        return false;
    }
    FreeArray(Replace(array, wanted));
    return true;
}

} // namespace FeatherOS::Memory
