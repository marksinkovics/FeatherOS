#ifndef FEATHEROS_TIME_WALL_CLOCK_H
#define FEATHEROS_TIME_WALL_CLOCK_H

#include <stddef.h>
#include <stdint.h>

// UTC in nanoseconds since 1970-01-01. Once the timer runs, the clock advances by its ticks from
// one RTC reading, or from the last time it was set; before that it reads the RTC each time and
// cannot be set.
namespace FeatherOS::Time
{

bool ReadWallClock(uint64_t* nanoseconds);
bool SetWallClock(uint64_t nanoseconds);
// The text of /proc/clock: where the time came from (the RTC, read as UTC, or a SetWallClock),
// how often it was set and when, and "now" in seconds. Nothing disciplines the clock's rate.
size_t DescribeWallClock(char* buffer, size_t capacity);

} // namespace FeatherOS::Time

#endif
