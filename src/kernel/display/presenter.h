#ifndef FEATHEROS_DISPLAY_PRESENTER_H
#define FEATHEROS_DISPLAY_PRESENTER_H

#include "kernel/display/backend.h"

#include <stdint.h>

namespace FeatherOS::Display
{

// Smallest rectangle holding both; an empty one (no width or height) is ignored.
Rect Join(const Rect& first, const Rect& second);

// Passes damaged rectangles to a backend. With a frame period of 0 every Submit presents at once.
// With a period, rectangles join into one that is presented when a period has passed since the
// last present; Flush presents it whatever the time, as panic needs. Not thread safe: the caller
// holds the display lock, and panic runs with the other CPUs stopped.
class Presenter
{
public:
    // A null backend makes every call a no-op.
    void Attach(Backend* backend);
    void Submit(const Rect& rect, uint64_t now_ms);
    // Presents the joined rectangle if a period has passed; false when something is still pending.
    bool FlushIfDue(uint64_t now_ms);
    void Flush();
    bool Pending() const;

private:
    void PresentPending(uint64_t now_ms);

    Backend* backend_ = nullptr;
    uint32_t period_ms_ = 0;
    uint64_t last_ms_ = 0;
    bool presented_ = false;
    bool pending_ = false;
    Rect damage_ = {};
};

} // namespace FeatherOS::Display

#endif
