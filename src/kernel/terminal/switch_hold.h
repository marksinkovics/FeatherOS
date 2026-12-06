#ifndef FEATHEROS_TERMINAL_SWITCH_HOLD_H
#define FEATHEROS_TERMINAL_SWITCH_HOLD_H

#include "kernel/sync/spinlock.h"
#include "user/thread_safety.h"

#include <stdint.h>

namespace FeatherOS::Terminals
{

// The console switch hold (security design 5.5, I21): while one process holds it, a console whose
// terminal has a session other than the holder's cannot be shown. A console with no session, one
// at its login prompt, always can. The lock is a leaf: nothing is called under it, so Show, which
// runs in interrupt context, may take it before it reads a terminal's session.
class SwitchHold
{
public:
    // 0, or SyscallErrorBusy while another holder has it. The same holder again changes nothing.
    uint64_t Take(const void* holder, uint64_t session);
    // 0, or SyscallErrorNotPermitted from a process that is not the holder. Not held is 0.
    uint64_t Release(const void* holder);
    // The holder's exit.
    void End(const void* holder);
    bool Held();
    // target_session is the session the terminal of the console to show has, or zero.
    bool Permits(uint64_t target_session);

private:
    Sync::SpinLock lock;
    const void* holder GUARDED_BY(lock) = nullptr;
    uint64_t holder_session GUARDED_BY(lock) = 0;
};

} // namespace FeatherOS::Terminals

#endif
