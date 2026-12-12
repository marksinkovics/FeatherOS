#include "idle_lock.h"

namespace FeatherOS::Desktop
{

void IdleLock::Configure(uint32_t seconds, int64_t now)
{
    if (seconds == m_seconds)
    {
        return;
    }
    m_seconds = seconds;
    m_last = now;
    m_armed = seconds != 0;
}

void IdleLock::Activity(int64_t now)
{
    m_last = now;
    m_armed = m_seconds != 0;
}

bool IdleLock::Fire(int64_t now)
{
    if (!m_armed || now - m_last < static_cast<int64_t>(m_seconds) * 1000)
    {
        return false;
    }
    m_armed = false;
    return true;
}

int64_t IdleLock::Deadline() const
{
    return m_armed ? m_last + static_cast<int64_t>(m_seconds) * 1000 : -1;
}

} // namespace FeatherOS::Desktop
