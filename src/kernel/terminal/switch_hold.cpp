#include "switch_hold.h"

#include "user/syscall_abi.h"

namespace FeatherOS::Terminals
{

uint64_t SwitchHold::Take(const void* new_holder, uint64_t session)
{
    Sync::SpinLockGuard guard(lock);
    if (holder != nullptr && holder != new_holder)
    {
        return User::SyscallErrorBusy;
    }
    holder = new_holder;
    holder_session = session;
    return 0;
}

uint64_t SwitchHold::Release(const void* caller)
{
    Sync::SpinLockGuard guard(lock);
    if (holder == nullptr)
    {
        return 0;
    }
    if (holder != caller)
    {
        return User::SyscallErrorNotPermitted;
    }
    holder = nullptr;
    holder_session = 0;
    return 0;
}

void SwitchHold::End(const void* ending)
{
    Sync::SpinLockGuard guard(lock);
    if (holder == ending)
    {
        holder = nullptr;
        holder_session = 0;
    }
}

bool SwitchHold::Held()
{
    Sync::SpinLockGuard guard(lock);
    return holder != nullptr;
}

bool SwitchHold::Permits(uint64_t target_session)
{
    Sync::SpinLockGuard guard(lock);
    return holder == nullptr || target_session == 0 || target_session == holder_session;
}

} // namespace FeatherOS::Terminals
