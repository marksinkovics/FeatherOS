#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_CLOCK_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_CLOCK_H

#include <stdint.h>

namespace FeatherOS::Desktop
{

constexpr int64_t FrameGrid = 20;
constexpr int64_t PointerGap = 10;
// After a frame that took `d` ms the next one starts no sooner than d / IdleDivisor ms (rounded up)
// after it ended, so the compositor never uses more than IdleDivisor / (IdleDivisor + 1) of a CPU.
constexpr int64_t IdleDivisor = 4;
constexpr int64_t NoDeadline = -1;

// Saturating, and 0 for a negative time.
int64_t MillisecondsOf(int64_t seconds, int64_t nanoseconds);

// Event times are milliseconds modulo 2^32: true when `first` is earlier than `second` by less
// than half the range.
bool TimeBefore(uint32_t first, uint32_t second);

// When the next frame is due, from absolute milliseconds of one monotonic clock (D10). Damage waits
// for the next tick of the grid (multiples of FrameGrid); a pointer move alone is due at once. No
// frame starts within PointerGap of the start of the one before, and none before the previous one
// ended and its idle share (IdleDivisor) passed, so a frame that is presented late costs the ticks
// it overran instead of being followed by a burst. Times that go backwards count as the current
// time.
class FrameClock
{
public:
    void Damaged(int64_t now);
    void PointerMoved(int64_t now);
    // A frame that painted all the damage and the pointer was presented: `start` is the time it
    // began composing, `end` the time its present returned.
    void Presented(int64_t start, int64_t end);
    // While suspended nothing is due; what was asked for stays.
    void Suspend(bool suspended);

    // The absolute time of the next frame, NoDeadline when nothing is asked for.
    int64_t DueAt(int64_t now) const;
    bool Due(int64_t now) const;
    // For poll, from the time in microseconds: -1 for no deadline, 0 when due, else the whole
    // milliseconds left, rounded down. The kernel and libc round a wait up to ticks, so asking for
    // the rest of a millisecond too would end a tick late; 0 spins for under a millisecond.
    int32_t TimeoutMs(int64_t now_us) const;

private:
    bool m_damaged = false;
    int64_t m_damaged_since = 0;
    bool m_pointer = false;
    int64_t m_pointer_since = 0;
    bool m_presented = false;
    int64_t m_last_start = 0;
    int64_t m_last_end = 0;
    bool m_suspended = false;
};

} // namespace FeatherOS::Desktop

#endif
