#include "user/desktop/compositor/frame_stats.h"

#include "user/desktop/compositor/clock.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

uint32_t ValueOf(const FrameSample& sample, Metric metric)
{
    switch (metric)
    {
    case Metric::Frame:
        return sample.frame_us;
    case Metric::Paint:
        return sample.paint_us;
    case Metric::Present:
        return sample.present_us;
    case Metric::Late:
        return sample.late_us;
    case Metric::Timeout:
        return sample.timeout_us;
    case Metric::Input:
        return sample.input_us;
    case Metric::Pixels:
        return sample.pixels;
    }
    return 0;
}

uint32_t Rank(const std::vector<uint32_t>& sorted, uint64_t percent)
{
    const uint64_t count = sorted.size();
    const uint64_t rank = (count * percent + 99) / 100;
    return sorted[rank == 0 ? 0 : rank - 1];
}

} // namespace

FrameStats::FrameStats(size_t capacity) : m_capacity(capacity)
{
    m_samples.reserve(capacity);
}

void FrameStats::Reset()
{
    m_samples.clear();
    m_frames = 0;
    m_slipped = 0;
    m_skipped = 0;
    m_has_due = false;
    m_inputs = 0;
}

void FrameStats::Record(const FrameSample& sample)
{
    ++m_frames;
    if (sample.slipped)
    {
        ++m_slipped;
    }
    if (m_samples.size() < m_capacity)
    {
        m_samples.push_back(sample);
    }
}

void FrameStats::CountInput()
{
    ++m_inputs;
}

void FrameStats::CountDue(int64_t due_ms)
{
    if (m_has_due && due_ms >= m_last_due)
    {
        const int64_t ticks = due_ms / FrameGrid - m_last_due / FrameGrid;
        if (ticks > 1)
        {
            m_skipped += static_cast<uint64_t>(ticks - 1);
        }
    }
    m_has_due = true;
    m_last_due = due_ms;
}

uint64_t FrameStats::Skipped() const
{
    return m_skipped;
}

uint64_t FrameStats::Frames() const
{
    return m_frames;
}

uint64_t FrameStats::Slipped() const
{
    return m_slipped;
}

uint64_t FrameStats::Inputs() const
{
    return m_inputs;
}

size_t FrameStats::Stored() const
{
    return m_samples.size();
}

uint64_t FrameStats::Overflow() const
{
    return m_frames - m_samples.size();
}

Summary FrameStats::Summarize(Metric metric) const
{
    std::vector<uint32_t> values;
    values.reserve(m_samples.size());
    for (const FrameSample& sample : m_samples)
    {
        const uint32_t value = ValueOf(sample, metric);
        const bool absent = (metric == Metric::Input && value == NoInput) ||
                            (metric == Metric::Timeout && value == NoTimeout);
        if (!absent)
        {
            values.push_back(value);
        }
    }
    if (values.empty())
    {
        return {0, 0, 0, 0};
    }
    std::sort(values.begin(), values.end());
    return {values.size(), Rank(values, 50), Rank(values, 95), values.back()};
}

} // namespace FeatherOS::Desktop
