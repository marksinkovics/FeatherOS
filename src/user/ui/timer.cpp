#include "timer.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

uint64_t SaturatedSum(uint64_t a, uint64_t b)
{
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

} // namespace

uint32_t TimerQueue::Add(uint64_t now_ms, uint64_t delay_ms, uint64_t period_ms,
                         std::function<void()> callback, const void* owner)
{
    do
    {
        ++m_last_id;
    } while (m_last_id == 0 || Find(m_last_id) != nullptr);
    m_timers.push_back({m_last_id, m_sequence++, SaturatedSum(now_ms, delay_ms),
                        period_ms == 0 ? 0 : std::max<uint64_t>(period_ms, 1), std::move(callback),
                        owner});
    return m_last_id;
}

TimerQueue::Timer* TimerQueue::Find(uint32_t id)
{
    for (Timer& timer : m_timers)
    {
        if (timer.id == id)
        {
            return &timer;
        }
    }
    return nullptr;
}

bool TimerQueue::Cancel(uint32_t id)
{
    for (auto it = m_timers.begin(); it != m_timers.end(); ++it)
    {
        if (it->id == id)
        {
            m_timers.erase(it);
            return true;
        }
    }
    return false;
}

size_t TimerQueue::CancelWhere(const std::function<bool(const void*)>& doomed)
{
    const size_t before = m_timers.size();
    std::erase_if(m_timers, [&doomed](const Timer& timer) { return doomed(timer.owner); });
    return before - m_timers.size();
}

size_t TimerQueue::Run(uint64_t now_ms)
{
    if (now_ms < m_last_run)
    {
        const uint64_t back = m_last_run - now_ms;
        for (Timer& timer : m_timers)
        {
            timer.deadline -= std::min(timer.deadline, back);
        }
    }
    m_last_run = now_ms;

    struct Due
    {
        uint64_t deadline;
        uint64_t sequence;
        uint32_t id;
    };
    std::vector<Due> due;
    for (const Timer& timer : m_timers)
    {
        if (timer.deadline <= now_ms)
        {
            due.push_back({timer.deadline, timer.sequence, timer.id});
        }
    }
    std::sort(
        due.begin(), due.end(), [](const Due& a, const Due& b)
        { return a.deadline != b.deadline ? a.deadline < b.deadline : a.sequence < b.sequence; });

    size_t fired = 0;
    for (const Due& entry : due)
    {
        Timer* timer = Find(entry.id);
        if (timer == nullptr)
        {
            continue;
        }
        ++fired;
        if (timer->period == 0)
        {
            const std::function<void()> callback = std::move(timer->callback);
            Cancel(entry.id);
            callback();
        }
        else
        {
            const std::function<void()> callback = timer->callback;
            timer->deadline = SaturatedSum(timer->deadline, timer->period);
            if (timer->deadline <= now_ms)
            {
                timer->deadline = SaturatedSum(now_ms, timer->period);
            }
            callback();
        }
    }
    return fired;
}

bool TimerQueue::Next(uint64_t* deadline_ms) const
{
    if (m_timers.empty())
    {
        return false;
    }
    uint64_t earliest = UINT64_MAX;
    for (const Timer& timer : m_timers)
    {
        earliest = std::min(earliest, timer.deadline);
    }
    *deadline_ms = earliest;
    return true;
}

size_t TimerQueue::Count() const
{
    return m_timers.size();
}

} // namespace FeatherOS::UI
