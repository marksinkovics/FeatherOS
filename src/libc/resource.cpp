#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <errno.h>
#include <sys/resource.h>

using FeatherOS::LibC::Check;
using FeatherOS::User::ResourceLimits;

static_assert(sizeof(rlimit) == sizeof(ResourceLimits) && sizeof(rlim_t) == sizeof(uint64_t));

namespace
{

// The kernel enforces only NOFILE and NPROC; the others report the fixed limits a process runs
// under. The stack region's lowest page is its guard.
bool FixedLimit(int resource, rlim_t* value)
{
    switch (resource)
    {
    case RLIMIT_STACK:
        *value = (FeatherOS::User::StackRegionPages - 1) * 4096;
        return true;
    case RLIMIT_CPU:
    case RLIMIT_FSIZE:
    case RLIMIT_DATA:
    case RLIMIT_CORE:
    case RLIMIT_RSS:
    case RLIMIT_AS:
        *value = RLIM_INFINITY;
        return true;
    default:
        return false;
    }
}

} // namespace

int getrlimit(int resource, struct rlimit* limits)
{
    if (limits == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    rlim_t fixed = 0;
    if (FixedLimit(resource, &fixed))
    {
        limits->rlim_cur = fixed;
        limits->rlim_max = fixed;
        return 0;
    }
    return Check<int>(FeatherOS::User::ResourceLimit(static_cast<uint64_t>(resource), nullptr,
                                                     reinterpret_cast<ResourceLimits*>(limits)));
}

int setrlimit(int resource, const struct rlimit* limits)
{
    if (limits == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    rlim_t fixed = 0;
    if (FixedLimit(resource, &fixed))
    {
        errno = EPERM;
        return -1;
    }
    return Check<int>(FeatherOS::User::ResourceLimit(
        static_cast<uint64_t>(resource), reinterpret_cast<const ResourceLimits*>(limits), nullptr));
}
