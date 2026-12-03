#ifndef FEATHEROS_USER_DESKTOP_WM_ANIMATION_H
#define FEATHEROS_USER_DESKTOP_WM_ANIMATION_H

#include "user/desktop/wm/geometry.h"
#include "user/ui/animation.h"

#include <stdint.h>

#include <vector>

// The window policy's animations (design M40 1.6, D10, D11), pure: time is an argument, in
// milliseconds on one monotonic clock, and a pose is a pure function of it. Nothing steps per
// frame, so a late frame, a missed one and a finer clock all show the right place.
namespace FeatherOS::Desktop::Wm
{

enum class Curve : uint8_t
{
    // (.2, .7, .2, 1): every transition that names no other, the close and overview fades too.
    Standard,
    // (.4, 0, .2, 1): the outline flight.
    Flight,
    // CSS `ease`, (.25, .1, .25, 1): the snap preview's edges.
    Preview,
};

UI::Easing EasingOf(Curve curve);

// `from + (to - from) * t / 1000`, rounded half away from zero; t is thousandths and may lie
// outside 0 to 1000.
int32_t Interpolate(int32_t from, int32_t to, int32_t thousandths);

// What a timeline moves: a rectangle (a position for a node that does not change size) and an
// opacity, 0 to 255.
struct Pose
{
    Rectangle rectangle{0, 0, 0, 0};
    int32_t opacity = 255;

    bool operator==(const Pose& other) const;
};

Pose Interpolate(const Pose& from, const Pose& to, int32_t thousandths);

struct Timeline
{
    // Printed by the compositor's `held` line; static storage.
    const char* name = "";
    Curve curve = Curve::Standard;
    int64_t duration = 0;
    Pose from;
    Pose to;
};

// A frame whose painting and present took this long or more counts against the budget. It is the
// compositor's FrameGrid.
constexpr int64_t BudgetFrameMs = 20;
// Slow frames in a row, while a transition runs, that end every transition.
constexpr int BudgetSlowFrames = 2;

// What Advance and the ending calls report for a timeline.
struct Step
{
    uint32_t id = 0;
    uint32_t owner = 0;
    const char* name = "";
    Pose pose;
    // The pose is the timeline's `to`, and the timeline is gone.
    bool ended = false;
    // A hold stopped the timeline at this pose, for the first time.
    bool held_now = false;
};

// The running transitions. `owner` is the caller's own number for what a timeline moves (a window,
// or one of its own); ids are never reused.
class Animator
{
public:
    // With reduce motion nothing starts and the picture is final at once.
    void SetReduceMotion(bool reduce);
    bool ReduceMotion() const;
    // A test aid: every timeline stops `ms` after its start, whatever its duration, keeps that pose
    // and is ended only by EndAll or End; the budget rule is off. 0 turns it off for timelines
    // started later; one already running keeps the rule it began with.
    void SetHold(int64_t ms);

    // Starts `timeline` at `now`; the id, or 0 when nothing started (reduce motion, no duration).
    uint32_t Start(uint32_t owner, const Timeline& timeline, int64_t now);
    // Ends every timeline, held ones too, in the order they started.
    void EndAll(std::vector<Step>* ended);
    // Ends the timelines of one owner.
    void End(uint32_t owner, std::vector<Step>* ended);
    // Moves every running timeline to `now` (never back: time that goes backwards counts as the
    // last time heard) and reports the poses, in the order of starting. Ended ones are removed.
    void Advance(int64_t now, std::vector<Step>* steps);

    // A timeline that is not held runs: frames are wanted.
    bool Active() const;
    // A held timeline waits for EndAll.
    bool Held() const;
    bool Any() const;
    // The earliest end of a running timeline after `now`, -1 for none. Frames come from the clock,
    // not from this: it only keeps the loop awake until the last pose.
    int64_t NextWake(int64_t now) const;

    // The compositor reports each frame: `ran` when a timeline ran in it, `took` the milliseconds
    // its painting and present took. True when the budget rule ended everything (into `ended`).
    bool FrameDone(bool ran, int64_t took, std::vector<Step>* ended);
    uint64_t BudgetEnds() const;

private:
    struct Entry
    {
        uint32_t id;
        uint32_t owner;
        Timeline timeline;
        int64_t start;
        // 0 for none.
        int64_t hold;
        bool held;
    };

    Pose PoseAt(const Entry& entry, int64_t now) const;

    std::vector<Entry> m_entries;
    uint32_t m_next = 1;
    int64_t m_now = 0;
    int64_t m_hold = 0;
    bool m_reduce = false;
    int m_slow = 0;
    uint64_t m_budget_ends = 0;
};

// The Working pointer after a window maps (the prototype's `.busy`): the spinner's pointer for
// Duration ms, one of Frames drawings every FrameMs. It moves the pointer only, never the scene,
// so it is not an Animator timeline and asks for no frame of its own: the loop wakes at NextWake.
class Spinner
{
public:
    static constexpr int64_t Duration = 500;
    static constexpr int64_t FrameMs = 90;
    static constexpr uint32_t Frames = 8;

    // With reduce motion the pointer stays on its first drawing.
    void SetReduceMotion(bool reduce);
    // A test aid, as Animator::SetHold: the spinner stops `ms` after its start (0 for none) and
    // runs until End.
    void SetHold(int64_t ms);
    // From now on; a new window restarts it.
    void Start(int64_t now);
    void End();
    // The pointer is the Working one at `now`.
    bool Running(int64_t now) const;
    uint32_t Frame(int64_t now) const;
    // The next time Running or Frame changes after `now`, -1 for none.
    int64_t NextWake(int64_t now) const;
    // A hold was reached and has not been reported: the frame that draws it is wanted.
    bool HoldDue(int64_t now) const;
    // True once when a hold has been reached.
    bool TakeHeld(int64_t now);

private:
    int64_t Elapsed(int64_t now) const;

    bool m_started = false;
    bool m_reported = false;
    bool m_reduce = false;
    int64_t m_start = 0;
    int64_t m_hold = 0;
};

} // namespace FeatherOS::Desktop::Wm

#endif
