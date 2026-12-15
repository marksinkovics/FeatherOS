#include "transfer_rate.h"

#include <stdio.h>

namespace FeatherOS::User
{

int FormatTransfer(uint64_t bytes, uint64_t microseconds, char* buffer, size_t size)
{
    // A byte per microsecond is 1 MB/s.
    const auto hundredths = [microseconds](uint64_t scaled) -> unsigned long long
    { return microseconds == 0 ? 0 : (scaled + microseconds / 2) / microseconds; };
    const unsigned long long megabytes = hundredths(bytes * 100);
    const unsigned long long megabits = hundredths(bytes * 800);
    const unsigned long long seconds = (microseconds + 5000) / 10000;
    return snprintf(buffer, size, "%llu bytes in %llu.%02llu s, %llu.%02llu MB/s, %llu.%02llu Mb/s",
                    static_cast<unsigned long long>(bytes), seconds / 100, seconds % 100,
                    megabytes / 100, megabytes % 100, megabits / 100, megabits % 100);
}

} // namespace FeatherOS::User
