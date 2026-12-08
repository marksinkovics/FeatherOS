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

namespace
{

int64_t CostOf(int64_t lines)
{
    return (lines < 1 ? 1 : (lines > LogBudget::Capacity ? LogBudget::Capacity : lines)) *
           LogBudget::RefillMs;
}

} // namespace

bool LogBudget::Take(int64_t now, int64_t lines)
{
    Credit(now);
    const int64_t cost = CostOf(lines);
    if (m_earned < cost)
    {
        return false;
    }
    m_earned -= cost;
    return true;
}

int64_t LogBudget::NextAt(int64_t now, int64_t lines)
{
    Credit(now);
    const int64_t cost = CostOf(lines);
    return m_earned >= cost ? now : now + (cost - m_earned);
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
