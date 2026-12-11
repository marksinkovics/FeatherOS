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

// What the user was doing while a frame was drawn (design M40 8). A switcher or overview open
// outranks a grab under it, a grab a running transition.
enum class Activity : uint8_t
{
    None,
    Drag,
    Resize,
    Transition,
    Switcher,
    Overview,
};
constexpr size_t ActivityCount = 6;
const char* ActivityName(Activity activity);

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
    Activity activity = Activity::None;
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

    // The frames of one activity, and its summary of one metric (the samples stored).
    uint64_t FramesOf(Activity activity) const;
    Summary Summarize(Metric metric, Activity activity) const;
    // The activity with the most frames, None for an empty stretch; the first one on a tie.
    Activity Busiest() const;

    // Size requests (design M40 8): the microseconds from the policy's wish to the frame that
    // showed the answer. Fixed room, no allocation; one past ResizeCapacity is counted only.
    static constexpr size_t ResizeCapacity = 512;
    void RecordResize(uint32_t microseconds);
    uint64_t Resizes() const;
    Summary SummarizeResizes() const;

    // The microseconds each capture took (docs/design/screenshot.md 3.3); the first
    // CaptureCapacity of a stretch are kept.
    static constexpr size_t CaptureCapacity = 64;
    void RecordCapture(uint32_t microseconds);
    uint64_t Captures() const;
    Summary SummarizeCaptures() const;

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
    uint64_t m_by_activity[ActivityCount] = {};
    uint32_t m_resize_us[ResizeCapacity] = {};
    uint64_t m_resizes = 0;
    uint32_t m_capture_us[CaptureCapacity] = {};
    uint64_t m_captures = 0;
};

} // namespace FeatherOS::Desktop

#endif
