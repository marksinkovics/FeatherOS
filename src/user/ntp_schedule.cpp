#include "ntp_schedule.h"

#include "command_line.h"

namespace FeatherOS::User::Ntp
{

bool ParseRepeat(const char* text, unsigned long* seconds)
{
    unsigned long long value = 0;
    if (text == nullptr || !ParseUnsigned(text, &value) || value < MinimumRepeatSeconds ||
        value > MaximumRepeatSeconds)
    {
        return false;
    }
    *seconds = static_cast<unsigned long>(value);
    return true;
}

unsigned long NextWaitSeconds(unsigned long repeat_seconds, bool synchronized)
{
    return synchronized ? repeat_seconds : RetrySeconds;
}

} // namespace FeatherOS::User::Ntp
