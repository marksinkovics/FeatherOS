#include "random.h"

#include "kernel/arch/cpu_features.h"
#include "kernel/arch/rtc.h"
#include "kernel/entropy/csprng.h"
#include "kernel/string/format.h"
#include "kernel/sync/spinlock.h"
#include "kernel/time/timer.h"

namespace FeatherOS::Random
{
namespace
{

constexpr const char* SourceNames[] = {"hardware", "virtio-rng", "jitter", "rtc", "timing"};
constexpr uint32_t SourceCount = static_cast<uint32_t>(Source::Count);
// Credits are conservative estimates, not measurements. The seed instructions are conditioned by
// the CPU; RDRAND is a DRBG output, so it counts for half. Jitter is credited one bit per eight
// cycle-counter deltas, and never reaches the seeded threshold alone.
constexpr uint32_t SeedCredit = 256;
constexpr uint32_t RandomCredit = 128;
constexpr uint32_t DeviceCredit = 256;
constexpr uint32_t JitterSamples = 512;
constexpr uint32_t JitterCredit = JitterSamples / 8;
constexpr uint32_t ReseedInterval = 256;
constexpr uint32_t DeviceReseedInterval = 4096;
constexpr size_t SeedBytes = 32;
constexpr size_t MaximumChunk = 1024;

constinit Sync::SpinLock random_lock;
Entropy::Csprng generator GUARDED_BY(random_lock);
uint32_t mixed_sources GUARDED_BY(random_lock) = 0;
uint32_t calls GUARDED_BY(random_lock) = 0;
uint32_t device_calls GUARDED_BY(random_lock) = 0;
DeviceReader device_reader GUARDED_BY(random_lock) = nullptr;
const char* hardware_name = nullptr;
bool initialized = false;

uint64_t ReadCycleCounter()
{
#if defined(ARCH_x86_64)
    uint32_t low;
    uint32_t high;
    asm volatile("rdtsc" : "=a"(low), "=d"(high));
    return (static_cast<uint64_t>(high) << 32) | low;
#elif defined(ARCH_aarch64)
    uint64_t count;
    asm volatile("isb\n\tmrs %0, CNTPCT_EL0" : "=r"(count));
    return count;
#else
#error "Unsupported architecture for the random source"
#endif
}

void AddLocked(Source source, const void* data, size_t length, uint32_t credit_bits)
    REQUIRES(random_lock)
{
    generator.AddEntropy(static_cast<uint32_t>(source), data, length, credit_bits);
    mixed_sources |= 1U << static_cast<uint32_t>(source);
}

void GatherHardware()
{
    uint64_t words[SeedBytes / sizeof(uint64_t)];
    uint32_t seeded = 0;
    uint32_t random = 0;
    for (uint64_t& word : words)
    {
        if (Arch::CpuFeatures::ReadHardwareSeed(&word))
        {
            ++seeded;
        }
        else if (Arch::CpuFeatures::ReadHardwareRandom(&word))
        {
            ++random;
        }
        else
        {
            word = 0;
        }
    }
    const uint32_t credit = seeded == 4 ? SeedCredit : seeded + random == 4 ? RandomCredit : 0;
    hardware_name = Arch::CpuFeatures::HardwareRandomName();
    Sync::SpinLockGuard guard(random_lock);
    AddLocked(Source::Hardware, words, sizeof(words), credit);
}

void GatherJitter()
{
    uint64_t deltas[JitterSamples];
    volatile uint64_t sink = 0;
    uint64_t previous = ReadCycleCounter();
    for (uint64_t& delta : deltas)
    {
        // A little dependent memory traffic between readings, so the deltas carry cache and
        // interrupt noise rather than only the cost of the read itself.
        for (uint32_t spin = 0; spin < 8; ++spin)
        {
            sink = sink * 6364136223846793005ULL + previous;
        }
        const uint64_t now = ReadCycleCounter();
        delta = now - previous;
        previous = now;
    }
    Sync::SpinLockGuard guard(random_lock);
    AddLocked(Source::Jitter, deltas, sizeof(deltas), JitterCredit);
}

void GatherClocks()
{
    uint64_t seconds = 0;
    const bool have_rtc = Arch::RealTimeClock::ReadUnixSeconds(&seconds);
    const uint64_t timing[3] = {Time::TickCount(), ReadCycleCounter(), seconds};
    Sync::SpinLockGuard guard(random_lock);
    if (have_rtc)
    {
        AddLocked(Source::Rtc, &seconds, sizeof(seconds), 0);
    }
    AddLocked(Source::Timing, timing, sizeof(timing), 0);
}

void ReseedLocked() REQUIRES(random_lock)
{
    uint64_t fresh[2] = {ReadCycleCounter(), 0};
    Arch::CpuFeatures::ReadHardwareRandom(&fresh[1]);
    AddLocked(Source::Timing, fresh, sizeof(fresh), 0);
    generator.Reseed();
}

void GenerateLocked(void* buffer, size_t length) REQUIRES(random_lock)
{
    if (++calls % ReseedInterval == 0)
    {
        ReseedLocked();
    }
    generator.Generate(buffer, length);
}

} // namespace

void Initialize()
{
    if (initialized)
    {
        return;
    }
    initialized = true;
    GatherHardware();
    GatherJitter();
    GatherClocks();
}

void AddEntropy(Source source, const void* data, size_t length, uint32_t credit_bits)
{
    Sync::SpinLockGuard guard(random_lock);
    AddLocked(source, data, length, credit_bits);
}

void Fill(void* buffer, size_t length)
{
    auto* bytes = static_cast<uint8_t*>(buffer);
    do
    {
        // Chunks keep the interrupts-masked time short for a large request.
        const size_t count = length < MaximumChunk ? length : MaximumChunk;
        uint64_t cycles = ReadCycleCounter();
        Sync::SpinLockGuard guard(random_lock);
        AddLocked(Source::Timing, &cycles, sizeof(cycles), 0);
        GenerateLocked(bytes, count);
        bytes += count;
        length -= count;
    } while (length > 0);
}

void FillMayReseed(void* buffer, size_t length)
{
    DeviceReader reader = nullptr;
    {
        Sync::SpinLockGuard guard(random_lock);
        if (device_reader != nullptr && ++device_calls % DeviceReseedInterval == 0)
        {
            reader = device_reader;
        }
    }
    if (reader != nullptr)
    {
        uint8_t fresh[SeedBytes];
        if (reader(fresh, sizeof(fresh)))
        {
            AddEntropy(Source::VirtioRng, fresh, sizeof(fresh), 0);
        }
        for (uint8_t& byte : fresh)
        {
            byte = 0;
        }
    }
    Fill(buffer, length);
}

uint64_t Next()
{
    uint64_t value;
    Fill(&value, sizeof(value));
    return value;
}

bool Seeded()
{
    Sync::SpinLockGuard guard(random_lock);
    return generator.Seeded();
}

void SetDeviceReader(DeviceReader reader)
{
    Sync::SpinLockGuard guard(random_lock);
    device_reader = reader;
}

namespace
{

bool AppendNames(char* buffer, size_t capacity, size_t* used, uint32_t mask)
{
    bool first = true;
    for (uint32_t index = 0; index < SourceCount; ++index)
    {
        if ((mask & (1U << index)) == 0)
        {
            continue;
        }
        if (!String::FormatTo(buffer + *used, capacity - *used, first ? "{}" : ",{}",
                              SourceNames[index]))
        {
            return false;
        }
        while (buffer[*used] != '\0')
        {
            ++*used;
        }
        first = false;
    }
    if (first)
    {
        if (!String::FormatTo(buffer + *used, capacity - *used, "none"))
        {
            return false;
        }
        *used += 4;
    }
    return true;
}

size_t Length(const char* text)
{
    size_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    return length;
}

} // namespace

size_t Summary(char* buffer, size_t capacity)
{
    uint32_t credited;
    uint32_t bits;
    bool seeded;
    {
        Sync::SpinLockGuard guard(random_lock);
        credited = generator.CreditedSources();
        bits = generator.CreditedBits();
        seeded = generator.Seeded();
    }
    size_t used = 0;
    if (!String::FormatTo(buffer, capacity, "Entropy: sources "))
    {
        return 0;
    }
    used = Length(buffer);
    if (!AppendNames(buffer, capacity, &used, credited))
    {
        return 0;
    }
    if (!String::FormatTo(buffer + used, capacity - used, ", {} bits, quality {}", bits,
                          seeded ? "strong" : "weak"))
    {
        return 0;
    }
    return used + Length(buffer + used);
}

size_t Describe(char* buffer, size_t capacity)
{
    uint32_t credited;
    uint32_t mixed;
    uint32_t bits;
    uint64_t reseeds;
    bool seeded;
    {
        Sync::SpinLockGuard guard(random_lock);
        credited = generator.CreditedSources();
        mixed = mixed_sources;
        bits = generator.CreditedBits();
        reseeds = generator.Reseeds();
        seeded = generator.Seeded();
    }
    if (capacity < 256)
    {
        return 0;
    }
    size_t used = 0;
    if (!String::FormatTo(buffer, capacity, "quality {}\nseeded {}\nbits {}\nsources ",
                          seeded ? "strong" : "weak", seeded ? 1 : 0, bits))
    {
        return 0;
    }
    used = Length(buffer);
    if (!AppendNames(buffer, capacity, &used, credited) ||
        !String::FormatTo(buffer + used, capacity - used, "\nmixed "))
    {
        return 0;
    }
    used += Length(buffer + used);
    if (!AppendNames(buffer, capacity, &used, mixed) ||
        !String::FormatTo(buffer + used, capacity - used, "\nreseeds {}\ncpu {}\n", reseeds,
                          hardware_name != nullptr ? hardware_name : "none"))
    {
        return 0;
    }
    return used + Length(buffer + used);
}

} // namespace FeatherOS::Random
