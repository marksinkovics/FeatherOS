#include "perf.h"

#include "kernel/arch/fine_counter.h"
#include "kernel/storage/page_cache.h"
#include "kernel/string/format.h"

namespace FeatherOS::Perf
{

namespace
{

constexpr const char* EventNames[] = {
    "page_fault", "program_read", "program_copy", "program_map", "program_load",
    "heap_grow",  "disk_read",    "disk_write",   "lazy_fill",
};
constexpr uint32_t MaximumSampleLines = 300;
static_assert(sizeof(EventNames) / sizeof(EventNames[0]) == static_cast<uint32_t>(Event::Count));

} // namespace

size_t Format(char* buffer, size_t capacity)
{
    size_t used = 0;
    auto append = [&](const char* format, auto... values)
    {
        if (used >= capacity)
        {
            return;
        }
        char line[128];
        if (!String::FormatTo(line, sizeof(line), format, values...))
        {
            return;
        }
        size_t length = 0;
        while (line[length] != '\0')
        {
            ++length;
        }
        if (used + length >= capacity)
        {
            used = capacity;
            return;
        }
        for (size_t index = 0; index < length; ++index)
        {
            buffer[used + index] = line[index];
        }
        used += length;
    };
    append("freq {}\nnow {}\n", Arch::FineCounter::Frequency(), Now());
    for (uint32_t number = 0; number < SyscallSlots; ++number)
    {
        const uint64_t count = syscall_slots[number].count.load(std::memory_order_relaxed);
        if (count != 0)
        {
            append("syscall {} {} {}\n", number, count,
                   syscall_slots[number].ticks.load(std::memory_order_relaxed));
        }
    }
    for (uint32_t index = 0; index < static_cast<uint32_t>(Event::Count); ++index)
    {
        const Slot& slot = event_slots[index];
        append("event {} {} {} {}\n", EventNames[index], slot.count.load(std::memory_order_relaxed),
               slot.ticks.load(std::memory_order_relaxed),
               slot.units.load(std::memory_order_relaxed));
    }
    for (uint32_t bucket = 0; bucket < ReadSizeBuckets; ++bucket)
    {
        const uint64_t count = read_sizes[bucket].load(std::memory_order_relaxed);
        if (count != 0)
        {
            append("readsize {} {}\n", uint64_t{1} << bucket, count);
        }
    }
    for (uint32_t bucket = 0; bucket < ReadSizeBuckets; ++bucket)
    {
        const uint64_t count = write_sizes[bucket].load(std::memory_order_relaxed);
        if (count != 0)
        {
            append("writesize {} {}\n", uint64_t{1} << bucket, count);
        }
    }
    for (const SourceSlot& slot : source_slots)
    {
        if (slot.count == 0)
        {
            continue;
        }
        if (slot.syscall == CallsOnly)
        {
            append("wcall {} {} {}\n", slot.name, uint64_t{1} << slot.length_log2, slot.count);
        }
        else
        {
            append("wsrc {} {} {} {} {}\n", slot.name, slot.syscall,
                   uint64_t{1} << slot.length_log2, slot.count, slot.sectors);
        }
    }
    if (BlockDevice::CacheReady())
    {
        const FeatherDisk::PageCacheStatistics cache = BlockDevice::Cache().Statistics();
        append("cache {} {} {} {} {} {} {}\n", cache.pages, cache.limit, cache.hits, cache.misses,
               cache.bypasses, cache.evictions, cache.reclaimed);
    }
    append("samples user {} kernel {}\n", user_samples.load(std::memory_order_relaxed),
           kernel_samples.load(std::memory_order_relaxed));
    // The busiest bins: the lowest count that leaves at most MaximumSampleLines of them.
    uint64_t threshold = 1;
    for (;; threshold *= 2)
    {
        uint32_t above = 0;
        for (const SampleSlot& slot : sample_slots)
        {
            above += slot.key.load(std::memory_order_relaxed) != 0 &&
                     slot.count.load(std::memory_order_relaxed) >= threshold;
        }
        if (above <= MaximumSampleLines)
        {
            break;
        }
    }
    for (const SampleSlot& slot : sample_slots)
    {
        const uint64_t key = slot.key.load(std::memory_order_relaxed);
        const uint64_t count = slot.count.load(std::memory_order_relaxed);
        if (key != 0 && count >= threshold)
        {
            append("sample {} {} {}\n", key >> 48, (key & ((uint64_t{1} << 48) - 1)) << 5, count);
        }
    }
    if (used >= capacity)
    {
        used = capacity - 1;
    }
    buffer[used] = '\0';
    return used;
}

} // namespace FeatherOS::Perf
