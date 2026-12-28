#ifndef FEATHEROS_PERF_H
#define FEATHEROS_PERF_H

#include "kernel/scheduler.h"

#include <atomic>
#include <stddef.h>
#include <stdint.h>

#ifndef FEATHEROS_HOST_TEST
#include "kernel/arch/fine_counter.h"
#endif

// Event counters behind /proc/perf: each one counts calls, fine-counter ticks and a unit (bytes,
// sectors or pages). Relaxed adds only, so they cost a few cycles where they sit.
namespace FeatherOS::Perf
{

enum class Event : uint32_t
{
    PageFault,
    ProgramFileRead,
    ProgramCopy,
    ProgramMap,
    ProgramLoad,
    HeapGrow,
    DiskRead,
    DiskWrite,
    LazyFill,
    Count,
};

constexpr uint32_t SyscallSlots = 128;

struct Slot
{
    std::atomic<uint64_t> count;
    std::atomic<uint64_t> ticks;
    std::atomic<uint64_t> units;
};

inline Slot syscall_slots[SyscallSlots];
inline Slot event_slots[static_cast<uint32_t>(Event::Count)];

// Device reads by size: bucket n counts reads of 2^n sectors or fewer and more than half that.
constexpr uint32_t ReadSizeBuckets = 12;
inline std::atomic<uint64_t> read_sizes[ReadSizeBuckets];
inline std::atomic<uint64_t> write_sizes[ReadSizeBuckets];

inline void CountDiskSize(bool write, uint64_t sectors)
{
    uint32_t bucket = 0;
    while (bucket + 1 < ReadSizeBuckets && (uint64_t{1} << bucket) < sectors)
    {
        ++bucket;
    }
    (write ? write_sizes : read_sizes)[bucket].fetch_add(1, std::memory_order_relaxed);
}

// Where device writes come from: the process and syscall that were running, and the length of the
// `write` call, plus a count of `write` calls by process and length. Fixed table, claimed under a
// spin flag; a full table drops the entry.
constexpr uint32_t SourceSlots = 192;
constexpr uint32_t SourceNameLength = 16;

struct SourceSlot
{
    char name[SourceNameLength];
    uint32_t syscall; // CallsOnly counts `write` calls rather than device writes
    uint32_t length_log2;
    uint64_t count;
    uint64_t sectors;
};

inline SourceSlot source_slots[SourceSlots];
inline std::atomic_flag source_lock = ATOMIC_FLAG_INIT;
inline const char* (*process_name)(const void* process) = nullptr;
constexpr uint32_t CallsOnly = 0xFFFFFFFFU;

inline void CountSource(uint32_t syscall, uint32_t length_log2, uint64_t sectors,
                        const void* process)
{
    char name[SourceNameLength] = {};
    const char* source = process != nullptr && process_name != nullptr ? process_name(process) : "";
    if (source == nullptr || source[0] == '\0')
    {
        source = "(kernel)";
    }
    for (uint32_t index = 0; index + 1 < SourceNameLength && source[index] != '\0'; ++index)
    {
        name[index] = source[index];
    }
    while (source_lock.test_and_set(std::memory_order_acquire))
    {
    }
    for (SourceSlot& slot : source_slots)
    {
        bool same = slot.count != 0 && slot.syscall == syscall && slot.length_log2 == length_log2;
        for (uint32_t index = 0; same && index < SourceNameLength; ++index)
        {
            same = slot.name[index] == name[index];
        }
        if (same || slot.count == 0)
        {
            for (uint32_t index = 0; index < SourceNameLength; ++index)
            {
                slot.name[index] = name[index];
            }
            slot.syscall = syscall;
            slot.length_log2 = length_log2;
            ++slot.count;
            slot.sectors += sectors;
            break;
        }
    }
    source_lock.clear(std::memory_order_release);
}

inline uint32_t Log2Of(uint64_t value)
{
    uint32_t log = 0;
    while (log < 40 && (uint64_t{1} << log) < value)
    {
        ++log;
    }
    return log;
}

inline void BeginSyscall(const void* process, uint64_t number, uint64_t length, bool is_write)
{
    Scheduler::TaskLocal& local = Scheduler::CurrentLocal();
    local.perf_process = process;
    local.perf_syscall = number;
    local.perf_length = length;
    if (is_write)
    {
        CountSource(CallsOnly, Log2Of(length), 0, process);
    }
}

inline void EndSyscall()
{
    Scheduler::TaskLocal& local = Scheduler::CurrentLocal();
    local.perf_process = nullptr;
    local.perf_syscall = 0;
    local.perf_length = 0;
}

inline void CountDiskWrite(uint64_t sectors)
{
    const Scheduler::TaskLocal& local = Scheduler::CurrentLocal();
    CountSource(static_cast<uint32_t>(local.perf_syscall), Log2Of(local.perf_length), sectors,
                local.perf_process);
}

// A statistical profile: the interrupted program counter, in bins of 32 bytes, taken at each
// interrupt. A user sample is tagged with its image's size in pages and holds the offset from the
// image's load bias (the address in the file's symbols); a kernel one has tag KernelTag and the
// low 44 bits of the address.
constexpr uint32_t SampleSlots = 16384;
constexpr uint64_t KernelTag = 0xFFFF;
constexpr uint32_t SampleProbes = 16;

struct SampleSlot
{
    std::atomic<uint64_t> key;
    std::atomic<uint64_t> count;
};

inline SampleSlot sample_slots[SampleSlots];
inline std::atomic<uint64_t> user_samples;
inline std::atomic<uint64_t> kernel_samples;

inline void Sample(uint64_t tag, uint64_t offset)
{
    const uint64_t key = (tag << 48) | ((offset >> 5) & ((uint64_t{1} << 48) - 1));
    const uint64_t hash = (key * 0x9E3779B97F4A7C15ull) >> 40;
    for (uint32_t probe = 0; probe < SampleProbes; ++probe)
    {
        SampleSlot& slot = sample_slots[(hash + probe) % SampleSlots];
        uint64_t seen = slot.key.load(std::memory_order_relaxed);
        if (seen == 0 && slot.key.compare_exchange_strong(seen, key, std::memory_order_relaxed))
        {
            seen = key;
        }
        if (seen == key)
        {
            slot.count.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}

inline void SampleKernel(uint64_t pc)
{
    kernel_samples.fetch_add(1, std::memory_order_relaxed);
    Sample(KernelTag, pc & ((uint64_t{1} << 44) - 1));
}

inline uint64_t Now()
{
#ifdef FEATHEROS_HOST_TEST
    return 0;
#else
    return Arch::FineCounter::Read();
#endif
}

inline void Add(Slot& slot, uint64_t start, uint64_t units = 0)
{
    slot.count.fetch_add(1, std::memory_order_relaxed);
    slot.ticks.fetch_add(Now() - start, std::memory_order_relaxed);
    slot.units.fetch_add(units, std::memory_order_relaxed);
}

inline void Add(Event event, uint64_t start, uint64_t units = 0)
{
    Add(event_slots[static_cast<uint32_t>(event)], start, units);
}

// Whole lines "freq <Hz>", "syscall <number> <calls> <ticks>" and "event <name> <calls> <ticks>
// <units>", "readsize <sectors> <calls>", "writesize <sectors> <calls>" and "cache <pages> <limit>
// <hits> <misses> <bypasses> <evictions> <reclaimed>" for what happened; returns the length.
size_t Format(char* buffer, size_t capacity);

} // namespace FeatherOS::Perf

#endif
