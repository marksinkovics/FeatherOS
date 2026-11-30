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

    // Spends one line if there is one.
    bool Take(int64_t now);
    // When a line can next be taken: now or earlier when one can be taken at once.
    int64_t NextAt(int64_t now);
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
