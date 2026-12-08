#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_LOG_BUDGET_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_LOG_BUDGET_H

#include <stdint.h>

namespace FeatherOS::Desktop
{

// How many lines `--log` may print: a burst of Capacity, then one every RefillMs. What a client
// does (windows mapped and unmapped, connections made and dropped, frames asked for) causes log
// lines, so without a bound one hostile client could fill the console with them. Pure; time is the
// loop's milliseconds.
class LogBudget
{
public:
    static constexpr int64_t Capacity = 256;
    static constexpr int64_t RefillMs = 100;

    // Spends `lines` lines (a long report is charged for its size: one per 8 KiB or part), if there
    // are as many; more than Capacity count as Capacity.
    bool Take(int64_t now, int64_t lines = 1);
    // When that many lines can next be taken: now or earlier when they can be taken at once.
    int64_t NextAt(int64_t now, int64_t lines = 1);
    // A line that was not printed for want of budget.
    void CountDropped();
    // The lines dropped since the last call, and forgets them.
    uint64_t TakeDropped();

private:
    void Credit(int64_t now);

    // Time earned toward lines, at most Capacity * RefillMs; a line costs RefillMs.
    int64_t m_earned = Capacity * RefillMs;
    int64_t m_last = 0;
    bool m_started = false;
    uint64_t m_dropped = 0;
};

} // namespace FeatherOS::Desktop

#endif
