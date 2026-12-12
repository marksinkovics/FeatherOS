#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_IDLE_LOCK_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_IDLE_LOCK_H

#include <stdint.h>

namespace FeatherOS::Desktop
{

// The lock after idle time (M44 D29). Real time in ms. The only thing it can ask for is the lock
// the key asks for, so a wrong value costs the user a password, never a window.
class IdleLock
{
public:
    // A changed period counts as activity (the user just changed it); the same one does nothing.
    void Configure(uint32_t seconds, int64_t now);
    // A key, a press or a movement of a real device. Injected input never calls this.
    void Activity(int64_t now);
    // True once per idle period; a new Activity arms it again.
    bool Fire(int64_t now);
    // Real time at which Fire becomes true, -1 when off or already fired.
    int64_t Deadline() const;

private:
    uint32_t m_seconds = 0;
    int64_t m_last = 0;
    bool m_armed = false;
};

} // namespace FeatherOS::Desktop

#endif
