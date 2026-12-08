#ifndef FEATHEROS_STORAGE_COMPLETION_DEADLINE_H
#define FEATHEROS_STORAGE_COMPLETION_DEADLINE_H

#include <stdint.h>

namespace FeatherOS::BlockDevice
{

constexpr uint32_t MaximumDeadlineRestarts = 4;

// The deadline of a polled request, on a counter that keeps running while the guest does not. A
// gap above `gap_limit` between two consecutive reads means the host did not run the guest, so the
// wait starts again from that read. The restarts are bounded: a device that really hangs while
// the host keeps stalling the guest still ends after (restarts + 1) timeouts of guest time.
class CompletionDeadline
{
public:
    CompletionDeadline(uint64_t timeout, uint64_t gap_limit, uint32_t maximum_restarts);

    void Start(uint64_t now);
    bool Expired(uint64_t now);

    uint64_t LargestGap() const;
    uint32_t Restarts() const;

private:
    uint64_t m_timeout;
    uint64_t m_gap_limit;
    uint32_t m_maximum_restarts;
    uint32_t m_restarts = 0;
    uint64_t m_start = 0;
    uint64_t m_last = 0;
    uint64_t m_largest_gap = 0;
};

enum class WaitResult : uint8_t
{
    Completed,
    TimedOut,
};

// `done` is evaluated once more after the deadline passes, so a completion that landed while the
// guest was not running is not lost.
template <typename Clock, typename Done, typename Idle>
WaitResult WaitForCompletion(CompletionDeadline& deadline, Clock clock, Done done, Idle idle)
{
    deadline.Start(clock());
    while (!done())
    {
        if (deadline.Expired(clock()))
        {
            return done() ? WaitResult::Completed : WaitResult::TimedOut;
        }
        idle();
    }
    return WaitResult::Completed;
}

} // namespace FeatherOS::BlockDevice

#endif
