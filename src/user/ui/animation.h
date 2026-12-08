#ifndef FEATHEROS_USER_UI_ANIMATION_H
#define FEATHEROS_USER_UI_ANIMATION_H

#include "tokens.h"

#include <stdint.h>

namespace FeatherOS::UI
{

// A cubic Bezier from (0, 0) to (1, 1) with control points (x1, y1) and (x2, y2), all in
// thousandths. x1 and x2 must lie in 0..1000 for the curve to be a function of time.
struct Easing
{
    int32_t x1;
    int32_t y1;
    int32_t x2;
    int32_t y2;
};

// The design's (.2, .7, .2, 1) from EasingMilli.
Easing StandardEasing();

// The eased progress, in thousandths, at a time progress in thousandths: exact at 0 and 1000,
// otherwise solved in fixed point with an error under one thousandth.
int32_t Ease(int32_t time_milli, const Easing& easing);

// A value moving from one integer to another over a time, eased. Values are whatever the owner
// wants (thousandths of a position, a colour channel); nothing is clamped.
class Animation
{
public:
    // At rest at 0.
    Animation();
    // Starts at `start_ms`. With `reduce_motion` it is over at once.
    Animation(int32_t from, int32_t to, uint32_t duration_ms, uint64_t start_ms,
              bool reduce_motion = false, const Easing& easing = StandardEasing());

    // Starts a new movement to `to` from the value at `now_ms`, so a reversal in the middle of
    // one does not jump.
    void Retarget(int32_t to, uint32_t duration_ms, uint64_t now_ms, bool reduce_motion = false);
    // At rest at `value`.
    void Jump(int32_t value);

    // The value at `now_ms`: `from` before the start, `to` at and after the end, rounded to the
    // nearest integer.
    int32_t Value(uint64_t now_ms) const;
    bool Running(uint64_t now_ms) const;
    int32_t Target() const;

private:
    int32_t m_from;
    int32_t m_to;
    uint64_t m_start;
    uint64_t m_duration;
    Easing m_easing;
};

} // namespace FeatherOS::UI

#endif
