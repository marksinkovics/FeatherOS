#include "heap_allocator.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::LibC
{

void HeapAllocator::Initialize(Grow grow_function, void* grow_context, Shrink shrink_function)
{
    grow = grow_function;
    shrink = shrink_function;
    context = grow_context;
    for (Block*& bin : bins)
    {
        bin = nullptr;
    }
    for (uint64_t& word : bitmap)
    {
        word = 0;
    }
    last_marker = nullptr;
    grown = 0;
    step = GrowthStep;
}

void* HeapAllocator::Allocate(size_t size)
{
    const size_t needed = BlockSize(size);
    if (needed == 0)
    {
        return nullptr;
    }
    Block* block = TakeFreeBlock(needed);
    if (block != nullptr)
    {
        return Payload(block);
    }
    // A free block at the end of the heap only needs the difference, if the new memory
    // continues it; otherwise the full size comes in a separate region.
    const size_t tail = TailFreeBytes();
    if (tail > 0 && Extend(needed - tail))
    {
        block = TakeFreeBlock(needed);
    }
    if (block == nullptr && Extend(needed))
    {
        block = TakeFreeBlock(needed);
    }
    return block == nullptr ? nullptr : Payload(block);
}

// Over-allocates, then gives the bytes before the aligned payload back as a free block. That
// block needs room for its header and list pointer, so a gap smaller than MinimumBlockSize moves
// the payload up by one more alignment step.
void* HeapAllocator::AllocateAligned(size_t size, size_t alignment)
{
    if (alignment <= Alignment)
    {
        return Allocate(size);
    }
    if (size > SIZE_MAX / 2 || alignment > SIZE_MAX / 4)
    {
        return nullptr;
    }
    auto* payload = static_cast<uint8_t*>(Allocate(size + alignment + MinimumBlockSize));
    if (payload == nullptr)
    {
        return nullptr;
    }
    const uintptr_t address = reinterpret_cast<uintptr_t>(payload);
    uintptr_t aligned = (address + alignment - 1) & ~(alignment - 1);
    if (aligned != address && aligned - address < MinimumBlockSize)
    {
        aligned += alignment;
    }
    Block* block = BlockOf(payload);
    const size_t gap = aligned - address;
    if (gap != 0)
    {
        auto* moved = reinterpret_cast<Block*>(aligned - HeaderSize);
        moved->size = block->size - gap;
        moved->magic = UsedMagic;
        moved->prev_units = 0;
        block->size = gap;
        Insert(block);
        block = moved;
    }
    Split(block, BlockSize(size));
    return Payload(block);
}

bool HeapAllocator::Free(void* pointer)
{
    Block* block = BlockOf(pointer);
    if (block == nullptr)
    {
        return false;
    }
    Insert(block);
    ReleaseTail();
    return true;
}

void* HeapAllocator::Resize(void* pointer, size_t size, bool* invalid)
{
    *invalid = false;
    Block* block = BlockOf(pointer);
    if (block == nullptr)
    {
        *invalid = true;
        return nullptr;
    }
    const size_t needed = BlockSize(size);
    if (needed == 0)
    {
        return nullptr;
    }
    if (needed <= block->size)
    {
        Split(block, needed);
        ReleaseTail();
        return pointer;
    }
    // Absorb the free block that follows, if it is adjacent and large enough.
    Block* next = After(block);
    if (next->magic == FreeMagic && block->size + next->size >= needed)
    {
        Remove(next);
        next->magic = 0;
        block->size += next->size;
        After(block)->prev_units = 0;
        Split(block, needed);
        return pointer;
    }
    void* moved = Allocate(size);
    if (moved == nullptr)
    {
        return nullptr;
    }
    CopyBytes(moved, pointer, block->size - HeaderSize);
    Insert(block);
    ReleaseTail();
    return moved;
}

size_t HeapAllocator::UsableSize(void* pointer)
{
    const Block* block = BlockOf(pointer);
    return block == nullptr ? 0 : block->size - HeaderSize;
}

size_t HeapAllocator::FreeBytes() const
{
    size_t total = 0;
    for (const Block* head : bins)
    {
        for (const Block* block = head; block != nullptr; block = block->next)
        {
            total += block->size;
        }
    }
    return total;
}

size_t HeapAllocator::FreeBlockCount() const
{
    size_t count = 0;
    for (const Block* head : bins)
    {
        for (const Block* block = head; block != nullptr; block = block->next)
        {
            ++count;
        }
    }
    return count;
}

size_t HeapAllocator::BlockSize(size_t size)
{
    if (size > SIZE_MAX / 2)
    {
        return 0;
    }
    const size_t rounded = (size + Alignment - 1) & ~(Alignment - 1);
    const size_t total = rounded + HeaderSize;
    return total < MinimumBlockSize ? MinimumBlockSize : total;
}

void* HeapAllocator::Payload(Block* block)
{
    return reinterpret_cast<uint8_t*>(block) + HeaderSize;
}

void HeapAllocator::CopyBytes(void* destination, const void* source, size_t count)
{
    auto* to = static_cast<uint8_t*>(destination);
    const auto* from = static_cast<const uint8_t*>(source);
    for (size_t index = 0; index < count; ++index)
    {
        to[index] = from[index];
    }
}

HeapAllocator::Block* HeapAllocator::BlockOf(void* pointer)
{
    if (pointer == nullptr || reinterpret_cast<uintptr_t>(pointer) % Alignment != 0)
    {
        return nullptr;
    }
    auto* block = reinterpret_cast<Block*>(static_cast<uint8_t*>(pointer) - HeaderSize);
    return block->magic == UsedMagic ? block : nullptr;
}

HeapAllocator::Block* HeapAllocator::After(Block* block)
{
    return reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(block) + block->size);
}

size_t HeapAllocator::BinIndex(size_t size)
{
    size_t units = size / Alignment;
    if (units > UINT32_MAX)
    {
        units = UINT32_MAX;
    }
    if (units < SmallLimit)
    {
        return units - 2;
    }
    const size_t top = 63 - static_cast<size_t>(__builtin_clzll(units));
    return (SmallLimit - 2) + (top - 6) * 4 + ((units >> (top - 2)) & 3);
}

void HeapAllocator::Split(Block* block, size_t needed)
{
    if (block->size - needed < MinimumBlockSize)
    {
        return;
    }
    auto* tail = reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(block) + needed);
    tail->size = block->size - needed;
    tail->magic = UsedMagic;
    tail->prev_units = 0;
    block->size = needed;
    Insert(tail);
}

void HeapAllocator::AddToBin(Block* block)
{
    const size_t index = BinIndex(block->size);
    block->previous = nullptr;
    block->next = bins[index];
    if (block->next != nullptr)
    {
        block->next->previous = block;
    }
    bins[index] = block;
    bitmap[index / 64] |= uint64_t{1} << (index % 64);
}

void HeapAllocator::UnlinkFromBin(Block* block)
{
    if (block->previous != nullptr)
    {
        block->previous->next = block->next;
    }
    else
    {
        const size_t index = BinIndex(block->size);
        bins[index] = block->next;
        if (block->next == nullptr)
        {
            bitmap[index / 64] &= ~(uint64_t{1} << (index % 64));
        }
    }
    if (block->next != nullptr)
    {
        block->next->previous = block->previous;
    }
}

void HeapAllocator::Remove(Block* target)
{
    UnlinkFromBin(target);
    target->magic = UsedMagic;
}

HeapAllocator::Block* HeapAllocator::TakeFreeBlock(size_t needed)
{
    const size_t first = BinIndex(needed);
    Block* block = nullptr;
    // Blocks in the first bin may be smaller than needed; every later bin holds only larger ones.
    for (Block* candidate = bins[first]; candidate != nullptr; candidate = candidate->next)
    {
        if (candidate->size >= needed)
        {
            block = candidate;
            break;
        }
    }
    for (size_t word = (first + 1) / 64; block == nullptr && word < BitmapWords; ++word)
    {
        uint64_t bits = bitmap[word];
        if (word == (first + 1) / 64 && (first + 1) % 64 != 0)
        {
            bits &= ~uint64_t{0} << ((first + 1) % 64);
        }
        if (bits != 0)
        {
            block = bins[word * 64 + static_cast<size_t>(__builtin_ctzll(bits))];
        }
    }
    if (block == nullptr)
    {
        return nullptr;
    }
    Remove(block);
    After(block)->prev_units = 0;
    Split(block, needed);
    return block;
}

void HeapAllocator::Insert(Block* block)
{
    Block* next = After(block);
    if (next->magic == FreeMagic)
    {
        UnlinkFromBin(next);
        block->size += next->size;
        next->magic = 0;
    }
    if (block->prev_units != 0)
    {
        auto* previous = reinterpret_cast<Block*>(
            reinterpret_cast<uint8_t*>(block) - static_cast<size_t>(block->prev_units) * Alignment);
        UnlinkFromBin(previous);
        previous->size += block->size;
        block->magic = 0;
        block = previous;
    }
    block->magic = FreeMagic;
    After(block)->prev_units = static_cast<uint32_t>(block->size / Alignment);
    AddToBin(block);
}

HeapAllocator::Block* HeapAllocator::TailFreeBlock() const
{
    if (last_marker == nullptr || last_marker->prev_units == 0)
    {
        return nullptr;
    }
    return reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(last_marker) -
                                    static_cast<size_t>(last_marker->prev_units) * Alignment);
}

size_t HeapAllocator::TailFreeBytes() const
{
    const Block* tail = TailFreeBlock();
    return tail == nullptr ? 0 : tail->size;
}

void HeapAllocator::ReleaseTail()
{
    Block* tail = TailFreeBlock();
    const size_t threshold =
        step + ReleaseCushion > ReleaseThreshold ? step + ReleaseCushion : ReleaseThreshold;
    if (shrink == nullptr || tail == nullptr || tail->size < threshold)
    {
        return;
    }
    const size_t release = (tail->size - ReleaseCushion) & ~(GrowthStep - 1);
    uint8_t* end = reinterpret_cast<uint8_t*>(last_marker) + EndMarkerSize;
    if (release == 0 || !shrink(end, release, context))
    {
        return;
    }
    UnlinkFromBin(tail);
    tail->size -= release;
    grown -= release;
    auto* marker = After(tail);
    marker->size = EndMarkerSize;
    marker->magic = UsedMagic;
    marker->prev_units = static_cast<uint32_t>(tail->size / Alignment);
    last_marker = marker;
    AddToBin(tail);
}

bool HeapAllocator::Extend(size_t needed)
{
    // The new memory may continue the previous region, whose end marker then becomes part
    // of the free block.
    size_t bytes = needed + EndMarkerSize;
    bytes = bytes < GrowthStep ? GrowthStep : (bytes + GrowthStep - 1) & ~(GrowthStep - 1);
    // The step never shrinks with the heap: a heap that went back to a smaller size would
    // otherwise release its cushion again at the next free.
    if (CurrentStep() > step)
    {
        step = CurrentStep();
    }
    if (bytes < step)
    {
        bytes = step;
    }
    auto* memory = static_cast<uint8_t*>(grow == nullptr ? nullptr : grow(bytes, context));
    if (memory == nullptr || reinterpret_cast<uintptr_t>(memory) % Alignment != 0)
    {
        return false;
    }
    auto* region = reinterpret_cast<Block*>(memory);
    region->size = bytes - EndMarkerSize;
    region->prev_units = 0;
    auto* marker = reinterpret_cast<Block*>(memory + region->size);
    marker->size = EndMarkerSize;
    marker->magic = UsedMagic;
    marker->prev_units = 0;
    if (last_marker != nullptr && reinterpret_cast<uint8_t*>(last_marker) + EndMarkerSize == memory)
    {
        region = last_marker;
        region->size = bytes;
    }
    last_marker = marker;
    grown += bytes;
    Insert(region);
    return true;
}

size_t HeapAllocator::CurrentStep() const
{
    if (grown < LargeHeap)
    {
        return GrowthStep;
    }
    size_t wanted = (grown / 4) & ~(GrowthStep - 1);
    if (wanted > MaximumGrowthStep)
    {
        wanted = MaximumGrowthStep;
    }
    return wanted < GrowthStep ? GrowthStep : wanted;
}

} // namespace FeatherOS::LibC
