#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_FRAME_STATS_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_FRAME_STATS_H

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace FeatherOS::Desktop
{

// "No input event led to this frame": skipped by Summarize(Metric::Input).
constexpr uint32_t NoInput = UINT32_MAX;
// "The poll did not time out for this frame": skipped by Summarize(Metric::Timeout).
constexpr uint32_t NoTimeout = UINT32_MAX;

struct FrameSample
{
    uint32_t frame_us;
    uint32_t paint_us;
    uint32_t present_us;
    uint32_t late_us;
    uint32_t timeout_us;
    uint32_t input_us;
    uint32_t pixels;
    bool slipped;
};

enum class Metric : uint8_t
{
    Frame,
    Paint,
    Present,
    Late,
    Timeout,
    Input,
    Pixels,
};

struct Summary
{
    size_t count;
    uint32_t median;
    uint32_t p95;
    uint32_t max;
};

// The samples of one measured stretch, in an array sized once so that Record neither allocates nor
// reads a clock. A frame past the capacity is counted (and counted as slipped) but not stored, so
// the percentiles then describe the first Capacity frames.
class FrameStats
{
public:
    explicit FrameStats(size_t capacity);

    void Reset();
    void Record(const FrameSample& sample);
    void CountInput();
    // The due time of a frame in milliseconds. A frame whose due time is more than one grid tick
    // after the previous frame's counts the ticks between as skipped, so idle time counts too.
    void CountDue(int64_t due_ms);

    uint64_t Frames() const;
    uint64_t Slipped() const;
    uint64_t Skipped() const;
    uint64_t Inputs() const;
    size_t Stored() const;
    uint64_t Overflow() const;

    // Nearest rank: the median is the value at rank ceil(n/2) and p95 at rank ceil(0.95 n) of the
    // sorted values. Allocates; call it after the measurement.
    Summary Summarize(Metric metric) const;

private:
    std::vector<FrameSample> m_samples;
    size_t m_capacity;
    uint64_t m_frames = 0;
    uint64_t m_slipped = 0;
    uint64_t m_skipped = 0;
    bool m_has_due = false;
    int64_t m_last_due = 0;
    uint64_t m_inputs = 0;
};

} // namespace FeatherOS::Desktop

#endif
