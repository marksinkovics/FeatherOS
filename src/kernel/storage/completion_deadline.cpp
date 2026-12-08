#include "kernel/storage/completion_deadline.h"

namespace FeatherOS::BlockDevice
{

CompletionDeadline::CompletionDeadline(uint64_t timeout, uint64_t gap_limit,
                                       uint32_t maximum_restarts)
    : m_timeout(timeout), m_gap_limit(gap_limit), m_maximum_restarts(maximum_restarts)
{
}

void CompletionDeadline::Start(uint64_t now)
{
    m_start = now;
    m_last = now;
    m_restarts = 0;
    m_largest_gap = 0;
}

bool CompletionDeadline::Expired(uint64_t now)
{
    const uint64_t gap = now - m_last;
    m_last = now;
    if (gap > m_largest_gap)
    {
        m_largest_gap = gap;
    }
    if (gap > m_gap_limit && m_restarts < m_maximum_restarts)
    {
        ++m_restarts;
        m_start = now;
    }
    return now - m_start >= m_timeout;
}

uint64_t CompletionDeadline::LargestGap() const
{
    return m_largest_gap;
}

uint32_t CompletionDeadline::Restarts() const
{
    return m_restarts;
}

} // namespace FeatherOS::BlockDevice
