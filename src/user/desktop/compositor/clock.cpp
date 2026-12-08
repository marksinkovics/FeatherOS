#include "user/desktop/compositor/clock.h"

namespace FeatherOS::Desktop
{

namespace
{

constexpr int64_t TimeLimit = INT64_MAX / 4;

int64_t Min(int64_t first, int64_t second)
{
    return first < second ? first : second;
}

int64_t Max(int64_t first, int64_t second)
{
    return first > second ? first : second;
}

int64_t NextTick(int64_t time)
{
    const int64_t clamped = time < 0 ? 0 : Min(time, TimeLimit);
    return (clamped + FrameGrid - 1) / FrameGrid * FrameGrid;
}

} // namespace

int64_t MillisecondsOf(int64_t seconds, int64_t nanoseconds)
{
    if (seconds < 0)
    {
        return 0;
    }
    if (seconds > TimeLimit / 1000)
    {
        return TimeLimit;
    }
    const int64_t milliseconds = seconds * 1000 + nanoseconds / 1000000;
    return milliseconds < 0 ? 0 : milliseconds;
}

bool TimeBefore(uint32_t first, uint32_t second)
{
    return static_cast<int32_t>(first - second) < 0;
}

void FrameClock::Damaged(int64_t now)
{
    if (!m_damaged || m_damaged_since > now)
    {
        m_damaged_since = now;
    }
    m_damaged = true;
}

void FrameClock::PointerMoved(int64_t now)
{
    if (!m_pointer || m_pointer_since > now)
    {
        m_pointer_since = now;
    }
    m_pointer = true;
}

void FrameClock::Presented(int64_t start, int64_t end)
{
    m_presented = true;
    m_last_start = start;
    m_last_end = Max(start, end);
    m_damaged = false;
    m_pointer = false;
}

void FrameClock::Suspend(bool suspended)
{
    m_suspended = suspended;
}

int64_t FrameClock::DueAt(int64_t now) const
{
    if (m_suspended)
    {
        return NoDeadline;
    }
    // The earliest start of the next frame: PointerGap after the last one began, and an idle share
    // of its duration after it ended.
    int64_t rest = 0;
    if (m_presented)
    {
        const int64_t start = Min(m_last_start, now);
        const int64_t end = Min(m_last_end, now);
        rest = Max(start + PointerGap, end + (end - start + IdleDivisor - 1) / IdleDivisor);
    }
    if (m_damaged)
    {
        return NextTick(Max(Min(m_damaged_since, now), rest));
    }
    if (m_pointer)
    {
        return Max(Max(Min(m_pointer_since, now), rest), 0);
    }
    return NoDeadline;
}

bool FrameClock::Due(int64_t now) const
{
    const int64_t due = DueAt(now);
    return due != NoDeadline && due <= now;
}

int32_t FrameClock::TimeoutMs(int64_t now_us) const
{
    const int64_t now = now_us < 0 ? 0 : now_us / 1000;
    const int64_t due = DueAt(now);
    if (due == NoDeadline)
    {
        return -1;
    }
    if (due <= now)
    {
        return 0;
    }
    const int64_t fraction = now_us < 0 ? 0 : now_us - now * 1000;
    const int64_t wait = due - now - (fraction > 0 ? 1 : 0);
    return wait > INT32_MAX ? INT32_MAX : static_cast<int32_t>(wait);
}

} // namespace FeatherOS::Desktop
