#ifndef FEATHEROS_SECURITY_TRACE_RULE_H
#define FEATHEROS_SECURITY_TRACE_RULE_H

#include <stdint.h>

// Who may trace whom (docs/plans/debugger.md, "Rights and who may trace whom"). Pure: the caller
// reads the fields under its process lock.
namespace FeatherOS::Security
{

struct TraceSubject
{
    uint64_t process;
    uint32_t effective_user;
    uint64_t rights;
};

struct TraceTarget
{
    uint64_t process;
    uint64_t parent;
    bool init;
    uint32_t real_user;
    uint32_t effective_user;
    uint32_t saved_user;
    uint64_t rights;
    // The target is an ancestor of the subject; it cannot be traced by a descendant.
    bool ancestor = false;
};

// 0, SyscallErrorNotChild (init or the subject itself), or SyscallErrorNotPermitted (a uid that is
// not the subject's own in all three places, which also refuses a set-uid program, a right the
// subject lacks, an ancestor, or a process that is not the subject's child while the subject lacks
// RightSignal).
uint64_t MayTrace(const TraceSubject& subject, const TraceTarget& target);

} // namespace FeatherOS::Security

#endif
