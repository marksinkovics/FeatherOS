#include "user/desktop/compositor/log_budget.h"

namespace FeatherOS::Desktop
{

void LogBudget::Credit(int64_t now)
{
    if (!m_started)
    {
        m_started = true;
        m_last = now;
        return;
    }
    if (now <= m_last)
    {
        return;
    }
    m_earned += now - m_last;
    m_last = now;
    if (m_earned > Capacity * RefillMs)
    {
        m_earned = Capacity * RefillMs;
    }
}

bool LogBudget::Take(int64_t now)
{
    Credit(now);
    if (m_earned < RefillMs)
    {
        return false;
    }
    m_earned -= RefillMs;
    return true;
}

int64_t LogBudget::NextAt(int64_t now)
{
    Credit(now);
    return m_earned >= RefillMs ? now : now + (RefillMs - m_earned);
}

void LogBudget::CountDropped()
{
    ++m_dropped;
}

uint64_t LogBudget::TakeDropped()
{
    const uint64_t dropped = m_dropped;
    m_dropped = 0;
    return dropped;
}

} // namespace FeatherOS::Desktop
