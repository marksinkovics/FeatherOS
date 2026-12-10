#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Wire
{

bool ValidAdvanceStatus(uint32_t status)
{
    return status >= AdvanceDone && status <= AdvanceSteps;
}

bool ValidWait(const Wait& wait)
{
    // A wake is both halves NoWake or a compositor time that fits a signed 64-bit count.
    const bool none = wait.wake_low == NoWake && wait.wake_high == NoWake;
    return none || wait.wake_high < 0x80000000U;
}

bool ValidAdvance(const Advance& advance)
{
    return advance.milliseconds <= MaxAdvanceMs;
}

bool ValidAdvanced(const Advanced& advanced)
{
    const uint32_t known = AdvancedWorked | AdvancedFrameOwed | AdvancedTransition;
    return ValidAdvanceStatus(advanced.status) && (advanced.flags & ~known) == 0 &&
           advanced.now_high < 0x80000000U;
}

} // namespace FeatherOS::Desktop::Wire
