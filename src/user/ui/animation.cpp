#include "animation.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr int Precision = 30;
constexpr int64_t One = int64_t{1} << Precision;

int64_t Multiply(int64_t a, int64_t b)
{
    return (a * b) >> Precision;
}

// The Bernstein form with P0 = 0 and P3 = 1; every product stays below 2^62.
int64_t Bezier(int64_t s, int64_t p1, int64_t p2)
{
    const int64_t u = One - s;
    const int64_t first = Multiply(Multiply(u, u), s) * 3;
    const int64_t second = Multiply(Multiply(s, s), u) * 3;
    return Multiply(first, p1) + Multiply(second, p2) + Multiply(Multiply(s, s), s);
}

int64_t ToFixed(int32_t milli)
{
    return (static_cast<int64_t>(milli) << Precision) / 1000;
}

} // namespace

Easing StandardEasing()
{
    return {EasingMilli[0], EasingMilli[1], EasingMilli[2], EasingMilli[3]};
}

int32_t Ease(int32_t time_milli, const Easing& easing)
{
    if (time_milli <= 0)
    {
        return 0;
    }
    if (time_milli >= 1000)
    {
        return 1000;
    }
    const int64_t x1 = ToFixed(std::clamp(easing.x1, 0, 1000));
    const int64_t x2 = ToFixed(std::clamp(easing.x2, 0, 1000));
    const int64_t target = ToFixed(time_milli);
    int64_t low = 0;
    int64_t high = One;
    for (int step = 0; step < Precision; ++step)
    {
        const int64_t middle = (low + high) / 2;
        if (Bezier(middle, x1, x2) < target)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    const int64_t y = Bezier((low + high) / 2, ToFixed(easing.y1), ToFixed(easing.y2));
    return static_cast<int32_t>((y * 1000 + One / 2) >> Precision);
}

Animation::Animation() : m_from(0), m_to(0), m_start(0), m_duration(0), m_easing(StandardEasing())
{
}

Animation::Animation(int32_t from, int32_t to, uint32_t duration_ms, uint64_t start_ms,
                     bool reduce_motion, const Easing& easing)
    : m_from(from), m_to(to), m_start(start_ms), m_duration(reduce_motion ? 0 : duration_ms),
      m_easing(easing)
{
}

void Animation::Retarget(int32_t to, uint32_t duration_ms, uint64_t now_ms, bool reduce_motion)
{
    *this = Animation(Value(now_ms), to, duration_ms, now_ms, reduce_motion, m_easing);
}

void Animation::Jump(int32_t value)
{
    m_from = value;
    m_to = value;
    m_start = 0;
    m_duration = 0;
}

int32_t Animation::Value(uint64_t now_ms) const
{
    if (now_ms >= m_start + m_duration)
    {
        return m_to;
    }
    if (now_ms <= m_start)
    {
        return m_from;
    }
    const int32_t progress = static_cast<int32_t>(((now_ms - m_start) * 1000) / m_duration);
    const int64_t eased = Ease(progress, m_easing);
    const int64_t span = static_cast<int64_t>(m_to) - m_from;
    const int64_t scaled = span * eased;
    const int64_t half = scaled >= 0 ? 500 : -500;
    return static_cast<int32_t>(m_from + (scaled + half) / 1000);
}

bool Animation::Running(uint64_t now_ms) const
{
    return now_ms < m_start + m_duration;
}

int32_t Animation::Target() const
{
    return m_to;
}

} // namespace FeatherOS::UI
