#ifndef FEATHEROS_LIBC_CLOCK_TICKS_H
#define FEATHEROS_LIBC_CLOCK_TICKS_H

#include <stdint.h>

namespace FeatherOS::LibC
{

// Microseconds (CLOCKS_PER_SEC) between two monotonic readings in nanoseconds.
int64_t ElapsedMicroseconds(uint64_t now_nanoseconds, uint64_t base_nanoseconds);

} // namespace FeatherOS::LibC

#endif
