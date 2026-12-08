#include "kernel/security/signal_rule.h"

#include "user/syscall_abi.h"

namespace FeatherOS::Security
{

uint32_t Owner(uint32_t real_user, uint32_t effective_user, uint32_t saved_user)
{
    return (real_user == 0 || effective_user == 0 || saved_user == 0) ? 0 : effective_user;
}

bool MaySignal(const SignalSender& sender, const SignalTarget& target, bool descends, int signal)
{
    if (target.init)
    {
        return false;
    }
    if (target.process == sender.process)
    {
        return true;
    }
    // A stopped setuid program stays reachable by `fg` for the user who started it.
    if (signal == User::SignalContinue && target.session == sender.session)
    {
        return true;
    }
    if (sender.effective_user != 0 && sender.effective_user != target.owner)
    {
        return false;
    }
    return descends || target.group == sender.group || (sender.rights & User::RightSignal) != 0;
}

} // namespace FeatherOS::Security
