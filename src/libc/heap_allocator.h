#ifndef FEATHEROS_LIBC_HEAP_ALLOCATOR_H
#define FEATHEROS_LIBC_HEAP_ALLOCATOR_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::LibC
{

// A segregated-fit allocator over memory obtained from Grow (ExtendHeap in programs). Every
// block starts with a 16-byte header, so payloads keep the 16-byte alignment malloc promises.
// Free blocks sit in size-class bins, and each header records the free block before it, so
// free merges with both neighbors and every operation takes constant time apart from the scan
// of one bin.
class HeapAllocator
{
public:
    // Returns bytes of new memory, or nullptr. Memory from consecutive calls may be contiguous,
    // as a growing program break is.
    using Grow = void* (*)(size_t bytes, void* context);
    // Gives back the last bytes before end, if end is still where the memory from Grow stops
    // (nothing else grew the break since). False if it could not.
    using Shrink = bool (*)(void* end, size_t bytes, void* context);
    static constexpr size_t Alignment = 16;
    // Requests the heap in steps of at least this much, so small allocations rarely need a
    // syscall. A heap that has grown steps by a quarter of its size, up to MaximumGrowthStep.
    static constexpr size_t GrowthStep = 64 * 1024;
    static constexpr size_t MaximumGrowthStep = 4 * 1024 * 1024;
    // Heaps below this size keep the plain step and release policy.
    static constexpr size_t LargeHeap = 2 * 1024 * 1024;
    // When the free block at the end of the heap reaches this size, it is cut back to
    // ReleaseCushion and the rest is returned, in whole growth steps. The cushion keeps a
    // program that frees and allocates in a loop from making a syscall each time. The
    // threshold is a minimum: with a larger step, the end must hold more than a step plus the
    // cushion, so memory grown for one allocation does not go back when it is freed.
    static constexpr size_t ReleaseThreshold = 256 * 1024;
    static constexpr size_t ReleaseCushion = GrowthStep;

    // Must be called first; a global allocator then needs no constructor.
    void Initialize(Grow grow_function, void* grow_context, Shrink shrink_function = nullptr);
    // nullptr if size does not fit, or if Grow could not provide the memory.
    void* Allocate(size_t size);
    // alignment must be a power of two. The block is freed and resized like any other.
    void* AllocateAligned(size_t size, size_t alignment);
    // False, and nothing changes, for a pointer this allocator did not hand out or that was
    // already freed.
    bool Free(void* pointer);
    // Grows or shrinks an allocation in place when it can, and otherwise moves it. Returns the
    // new pointer, or nullptr (leaving the old allocation intact) if there is no memory.
    void* Resize(void* pointer, size_t size, bool* invalid);
    // The bytes the caller may use, at least what it asked for; 0 for an invalid pointer.
    size_t UsableSize(void* pointer);

    size_t FreeBytes() const;
    size_t FreeBlockCount() const;

private:
    // In a used block only the first three fields are in use: next and previous overlap the
    // first payload bytes. prev_units is the size, in Alignment units, of the free block right
    // before this one, or 0 if that block is used; it lets a free merge backward without a walk.
    struct Block
    {
        size_t size;
        uint32_t magic;
        uint32_t prev_units;
        Block* next;
        Block* previous;
    };

    static constexpr size_t HeaderSize = 16;
    // A free block must hold its header and both list pointers.
    static constexpr size_t MinimumBlockSize = 32;
    // Distinct values catch frees of pointers that never came from malloc, and double frees.
    static constexpr uint32_t UsedMagic = 0x44455355;
    static constexpr uint32_t FreeMagic = 0x45455246;
    // A header-only block that is never freed ends each region, so the block before it never
    // mistakes memory past the region for a neighbor.
    static constexpr size_t EndMarkerSize = HeaderSize;
    // Exact bins for blocks below SmallLimit units, then four bins per power of two.
    static constexpr size_t SmallLimit = 64;
    static constexpr size_t BinCount = (SmallLimit - 2) + 4 * 26;
    static constexpr size_t BitmapWords = (BinCount + 63) / 64;

    static_assert(sizeof(Block) <= MinimumBlockSize, "a free block must fit its list pointers");
    static size_t BlockSize(size_t size);
    static void* Payload(Block* block);
    static void CopyBytes(void* destination, const void* source, size_t count);
    static Block* BlockOf(void* pointer);
    static size_t BinIndex(size_t size);
    static Block* After(Block* block);
    // Splits off the tail of block beyond needed as a free block, if the tail is big enough.
    void Split(Block* block, size_t needed);

    Block* TakeFreeBlock(size_t needed);
    // Unlinks a free block from its bin and marks it used.
    void Remove(Block* target);
    void AddToBin(Block* block);
    void UnlinkFromBin(Block* block);
    // Marks block free and merges it with free neighbors on both sides.
    void Insert(Block* block);
    // The free block that ends where the last region's end marker starts, if there is one.
    Block* TailFreeBlock() const;

    size_t TailFreeBytes() const;
    // The end marker moves down to the new end, so the region stays closed off.
    void ReleaseTail();

    bool Extend(size_t needed);
    size_t CurrentStep() const;
    Grow grow;
    Shrink shrink;
    void* context;
    Block* bins[BinCount];
    uint64_t bitmap[BitmapWords];
    Block* last_marker;
    // Bytes obtained from Grow and not given back.
    size_t grown;
    // The largest growth step so far.
    size_t step;
};

} // namespace FeatherOS::LibC

#endif
