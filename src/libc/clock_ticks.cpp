#include "clock_ticks.h"

namespace FeatherOS::LibC
{

int64_t ElapsedMicroseconds(uint64_t now_nanoseconds, uint64_t base_nanoseconds)
{
    if (now_nanoseconds < base_nanoseconds)
    {
        return 0;
    }
    return static_cast<int64_t>((now_nanoseconds - base_nanoseconds) / 1000);
}

} // namespace FeatherOS::LibC
