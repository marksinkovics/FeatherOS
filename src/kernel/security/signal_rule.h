#ifndef FEATHEROS_SECURITY_SIGNAL_RULE_H
#define FEATHEROS_SECURITY_SIGNAL_RULE_H

#include <stdint.h>

// Who may signal whom (docs/design/security.md 5.6, D2, I13). Pure: the caller reads the fields
// under its process lock and says whether the target descends from the sender.
namespace FeatherOS::Security
{

struct SignalSender
{
    uint64_t process;
    uint32_t effective_user;
    uint64_t rights;
    uint64_t group;
    uint64_t session;
};

struct SignalTarget
{
    uint64_t process;
    bool init;
    // Owner(...) of the target's three uids.
    uint32_t owner;
    uint64_t group;
    uint64_t session;
};

// 0 while any of the three uids is 0, else the effective uid, so a daemon that uses seteuid is not
// handed to that user (D2).
uint32_t Owner(uint32_t real_user, uint32_t effective_user, uint32_t saved_user);

bool MaySignal(const SignalSender& sender, const SignalTarget& target, bool descends, int signal);

} // namespace FeatherOS::Security

#endif
