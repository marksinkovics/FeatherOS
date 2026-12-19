#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

bool ValidModeSide(uint32_t side)
{
    return side >= 1 && side <= MaxModeSide;
}

} // namespace

bool ValidModeSet(const ModeSet& set)
{
    return ValidModeSide(set.width) && ValidModeSide(set.height);
}

bool ValidModeAnswer(const ModeAnswer& answer)
{
    return answer.keep <= 1;
}

bool ValidModes(const Modes& modes)
{
    if (modes.count > MaxModes || (modes.flags & ~(ModesChangeable | ModesTrial)) != 0 ||
        modes.width > MaxModeSide || modes.height > MaxModeSide)
    {
        return false;
    }
    for (uint32_t index = 0; index < modes.count; ++index)
    {
        if (!ValidModeSide(modes.modes[index].width) || !ValidModeSide(modes.modes[index].height))
        {
            return false;
        }
    }
    return true;
}

bool ValidModeResult(const ModeResult& result)
{
    return result.status >= ModeTrial && result.status <= ModeBusy &&
           result.timeout_ms <= ModeConfirmMs;
}

} // namespace FeatherOS::Desktop::Wire
