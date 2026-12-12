#ifndef FEATHEROS_MEMORY_REGIONS_H
#define FEATHEROS_MEMORY_REGIONS_H

#include "kernel/memory/virtual_memory.h"

#include <stdint.h>

// The ranges a process has mapped in its mapping window, sorted by address and never overlapping.
// Addresses and lengths are in whole pages. The list takes no lock and never allocates by itself:
// the caller grows its array (NewArray, outside any spinlock) and changes the list under the lock
// that guards it. A zeroed list is empty.
namespace FeatherOS::Memory
{

// A memory object (a later step's type); a region only points at it.
class Object;

enum class RegionKind : uint8_t
{
    Anonymous,
    Object,
};

struct MappedRegion
{
    uint64_t start;
    uint64_t pages;
    PageFlags protection;
    RegionKind kind;
    Object* object;
    // The page of the object that the region's first page shows.
    uint64_t object_page;
};

constexpr uint32_t MaximumRegions = 256;
constexpr uint64_t NoAddress = UINT64_MAX;
// What Remove returns when it changed nothing.
constexpr uint32_t RemoveRefused = UINT32_MAX;

class RegionList
{
public:
    const MappedRegion* Find(uint64_t address) const;
    // The start of the lowest gap of `pages` pages at or above base that ends at or below limit,
    // or NoAddress.
    uint64_t FindFree(uint64_t base, uint64_t limit, uint64_t pages) const;
    // Refuses an overlap, an empty or wrapping range, and a full array.
    bool Insert(const MappedRegion& region);
    // Takes [start, start + pages) out, cutting the regions it meets, and writes each removed piece
    // to `removed` in address order, with the object_page of its own first page. A cut that leaves
    // both ends of one region needs a free slot. Returns the number of pieces, or RemoveRefused
    // (nothing changed) when there is no such slot or `room` is below the pieces.
    uint32_t Remove(uint64_t start, uint64_t pages, MappedRegion* removed, uint32_t room);
    // An upper bound on the page-table frames the regions need below the root: one for each 2 MiB,
    // 1 GiB and 512 GiB window that a region touches. Taking pages out never raises it.
    uint64_t TableFrames() const;
    uint32_t Count() const
    {
        return count;
    }
    uint32_t Capacity() const
    {
        return capacity;
    }
    const MappedRegion& At(uint32_t index) const
    {
        return regions[index];
    }

    // An array of `capacity` regions, or null; at most MaximumRegions. Allocates: call it with no
    // spinlock held.
    static MappedRegion* NewArray(uint32_t capacity);
    static void FreeArray(MappedRegion* array);
    // Moves the regions into `array`, which must hold at least Count() of them, and returns the
    // old array for the caller to free after it unlocks. Under the lock that guards the list.
    MappedRegion* Replace(MappedRegion* array, uint32_t new_capacity);
    // Empties the list and returns its array, for teardown.
    MappedRegion* Detach();
    // For a caller that is the only one changing the list: NewArray and Replace in one call.
    bool Reserve(uint32_t wanted);

private:
    uint32_t FirstEndingAfter(uint64_t address) const;
    // Regions are stored in the array's first `count` places.
    MappedRegion* regions;
    uint32_t count;
    uint32_t capacity;
};

} // namespace FeatherOS::Memory

#endif
