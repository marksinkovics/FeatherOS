#include "wall_clock.h"

#include "kernel/arch/rtc.h"
#include "kernel/string/format.h"
#include "kernel/sync/spinlock.h"
#include "kernel/time/timer.h"

namespace FeatherOS::Time
{
namespace
{

constexpr uint64_t NanosecondsPerSecond = 1000000000;
// Before 2554, so a reading never reaches the syscall error codes at the top of the range.
constexpr uint64_t MaximumNanoseconds = UINT64_MAX / 2;

constinit Sync::SpinLock clock_lock;
bool based GUARDED_BY(clock_lock) = false;
uint64_t base_nanoseconds GUARDED_BY(clock_lock) = 0;
uint64_t base_tick GUARDED_BY(clock_lock) = 0;
uint64_t set_count GUARDED_BY(clock_lock) = 0;
uint64_t last_set_tick GUARDED_BY(clock_lock) = 0;

bool ReadRealTimeClock(uint64_t* nanoseconds)
{
    uint64_t seconds;
    if (!Arch::RealTimeClock::ReadUnixSeconds(&seconds) ||
        seconds > MaximumNanoseconds / NanosecondsPerSecond)
    {
        return false;
    }
    *nanoseconds = seconds * NanosecondsPerSecond;
    return true;
}

uint64_t ElapsedNanoseconds(uint64_t ticks, uint32_t ticks_per_second)
{
    return ticks / ticks_per_second * NanosecondsPerSecond +
           ticks % ticks_per_second * NanosecondsPerSecond / ticks_per_second;
}

} // namespace

bool ReadWallClock(uint64_t* nanoseconds)
{
    const uint32_t ticks_per_second = TicksPerSecond();
    if (ticks_per_second == 0)
    {
        return ReadRealTimeClock(nanoseconds);
    }
    Sync::SpinLockGuard guard(clock_lock);
    const uint64_t tick = TickCount();
    if (!based)
    {
        if (!ReadRealTimeClock(&base_nanoseconds))
        {
            return false;
        }
        base_tick = tick;
        based = true;
    }
    *nanoseconds = base_nanoseconds + ElapsedNanoseconds(tick - base_tick, ticks_per_second);
    return true;
}

bool SetWallClock(uint64_t nanoseconds)
{
    if (TicksPerSecond() == 0 || nanoseconds > MaximumNanoseconds)
    {
        return false;
    }
    Sync::SpinLockGuard guard(clock_lock);
    base_nanoseconds = nanoseconds;
    base_tick = TickCount();
    last_set_tick = base_tick;
    ++set_count;
    based = true;
    return true;
}

size_t DescribeWallClock(char* buffer, size_t capacity)
{
    uint64_t now = 0;
    const bool readable = ReadWallClock(&now);
    uint64_t sets;
    uint64_t last_tick;
    {
        Sync::SpinLockGuard guard(clock_lock);
        sets = set_count;
        last_tick = last_set_tick;
    }
    const uint32_t ticks_per_second = TicksPerSecond();
    const uint64_t last_ms = ticks_per_second != 0 ? last_tick * 1000 / ticks_per_second : 0;
    if (sets == 0)
    {
        if (!String::FormatTo(buffer, capacity,
                              "source rtc\nrtc utc\nsets 0\nlast_set never\nnow {}\n"
                              "drift uncorrected\n",
                              readable ? now / NanosecondsPerSecond : 0))
        {
            return 0;
        }
    }
    else if (!String::FormatTo(buffer, capacity,
                               "source set\nrtc utc\nsets {}\nlast_set_uptime_ms {}\nnow {}\n"
                               "drift uncorrected\n",
                               sets, last_ms, readable ? now / NanosecondsPerSecond : 0))
    {
        return 0;
    }
    size_t length = 0;
    while (buffer[length] != '\0')
    {
        ++length;
    }
    return length;
}

} // namespace FeatherOS::Time
