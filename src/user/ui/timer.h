#ifndef FEATHEROS_USER_UI_TIMER_H
#define FEATHEROS_USER_UI_TIMER_H

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <vector>

namespace FeatherOS::UI
{

// Timers on a clock the caller passes in. Ids are never 0 and are not reused while their timer
// exists. A callback may add and cancel timers, its own included.
class TimerQueue
{
public:
    // A repeating timer's period is at least 1 ms.
    uint32_t Add(uint64_t now_ms, uint64_t delay_ms, uint64_t period_ms,
                 std::function<void()> callback, const void* owner);
    bool Cancel(uint32_t id);
    // Cancels every timer whose owner satisfies `doomed`; returns how many.
    size_t CancelWhere(const std::function<bool(const void*)>& doomed);

    // Fires every timer that is due at `now_ms`, each at most once, in order of deadline and then
    // of creation. A timer added by a callback waits for the next call, so one call ends. A
    // repeating timer that fell more than a period behind continues from `now_ms` instead of
    // catching up. A clock that went backwards moves the deadlines back with it, which keeps each
    // timer's remaining time. Returns how many fired.
    size_t Run(uint64_t now_ms);
    bool Next(uint64_t* deadline_ms) const;
    size_t Count() const;

private:
    struct Timer
    {
        uint32_t id;
        uint64_t sequence;
        uint64_t deadline;
        uint64_t period;
        std::function<void()> callback;
        const void* owner;
    };

    Timer* Find(uint32_t id);

    std::vector<Timer> m_timers;
    uint64_t m_sequence = 0;
    uint32_t m_last_id = 0;
    uint64_t m_last_run = 0;
};

} // namespace FeatherOS::UI

#endif
