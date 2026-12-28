#include "kernel/security/trace_rule.h"

#include "user/syscall_abi.h"

namespace FeatherOS::Security
{

uint64_t MayTrace(const TraceSubject& subject, const TraceTarget& target)
{
    if (target.init || target.process == subject.process)
    {
        return User::SyscallErrorNotChild;
    }
    if (target.parent != subject.process &&
        (target.ancestor || (subject.rights & User::RightSignal) == 0))
    {
        return User::SyscallErrorNotPermitted;
    }
    if (target.real_user != subject.effective_user ||
        target.effective_user != subject.effective_user ||
        target.saved_user != subject.effective_user)
    {
        return User::SyscallErrorNotPermitted;
    }
    if ((target.rights & ~subject.rights) != 0)
    {
        return User::SyscallErrorNotPermitted;
    }
    return 0;
}

} // namespace FeatherOS::Security
