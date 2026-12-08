#include "user/desktop/wm/animation.h"

#include <algorithm>

namespace FeatherOS::Desktop::Wm
{

UI::Easing EasingOf(Curve curve)
{
    switch (curve)
    {
    case Curve::Flight:
        return {400, 0, 200, 1000};
    case Curve::Preview:
        return {250, 100, 250, 1000};
    case Curve::Standard:
        break;
    }
    return UI::StandardEasing();
}

int32_t Interpolate(int32_t from, int32_t to, int32_t thousandths)
{
    const int64_t scaled = (static_cast<int64_t>(to) - from) * thousandths;
    const int64_t half = scaled >= 0 ? 500 : -500;
    return static_cast<int32_t>(from + (scaled + half) / 1000);
}

bool Pose::operator==(const Pose& other) const
{
    return rectangle.x == other.rectangle.x && rectangle.y == other.rectangle.y &&
           rectangle.width == other.rectangle.width && rectangle.height == other.rectangle.height &&
           opacity == other.opacity;
}

Pose Interpolate(const Pose& from, const Pose& to, int32_t thousandths)
{
    Pose pose;
    pose.rectangle.x = Interpolate(from.rectangle.x, to.rectangle.x, thousandths);
    pose.rectangle.y = Interpolate(from.rectangle.y, to.rectangle.y, thousandths);
    pose.rectangle.width = Interpolate(from.rectangle.width, to.rectangle.width, thousandths);
    pose.rectangle.height = Interpolate(from.rectangle.height, to.rectangle.height, thousandths);
    pose.opacity = Interpolate(from.opacity, to.opacity, thousandths);
    return pose;
}

void Animator::SetReduceMotion(bool reduce)
{
    m_reduce = reduce;
}

bool Animator::ReduceMotion() const
{
    return m_reduce;
}

void Animator::SetHold(int64_t ms)
{
    m_hold = std::max<int64_t>(ms, 0);
}

uint32_t Animator::Start(uint32_t owner, const Timeline& timeline, int64_t now)
{
    if (m_reduce || timeline.duration <= 0)
    {
        return 0;
    }
    m_now = std::max(m_now, now);
    Entry entry{m_next++, owner, timeline, m_now, m_hold, false};
    m_entries.push_back(entry);
    return entry.id;
}

void Animator::EndAll(std::vector<Step>* ended)
{
    for (const Entry& entry : m_entries)
    {
        Step step;
        step.id = entry.id;
        step.owner = entry.owner;
        step.name = entry.timeline.name;
        step.pose = entry.timeline.to;
        step.ended = true;
        ended->push_back(step);
    }
    m_entries.clear();
    m_slow = 0;
}

void Animator::End(uint32_t owner, std::vector<Step>* ended)
{
    for (auto at = m_entries.begin(); at != m_entries.end();)
    {
        if (at->owner != owner)
        {
            ++at;
            continue;
        }
        Step step;
        step.id = at->id;
        step.owner = at->owner;
        step.name = at->timeline.name;
        step.pose = at->timeline.to;
        step.ended = true;
        ended->push_back(step);
        at = m_entries.erase(at);
    }
}

Pose Animator::PoseAt(const Entry& entry, int64_t now) const
{
    int64_t elapsed = now - entry.start;
    if (entry.hold > 0)
    {
        elapsed = std::min(elapsed, entry.hold);
    }
    if (elapsed >= entry.timeline.duration)
    {
        return entry.timeline.to;
    }
    if (elapsed <= 0)
    {
        return entry.timeline.from;
    }
    const auto progress = static_cast<int32_t>(elapsed * 1000 / entry.timeline.duration);
    const int32_t eased = UI::Ease(progress, EasingOf(entry.timeline.curve));
    return Interpolate(entry.timeline.from, entry.timeline.to, eased);
}

void Animator::Advance(int64_t now, std::vector<Step>* steps)
{
    m_now = std::max(m_now, now);
    for (auto at = m_entries.begin(); at != m_entries.end();)
    {
        const int64_t elapsed = m_now - at->start;
        Step step;
        step.id = at->id;
        step.owner = at->owner;
        step.name = at->timeline.name;
        step.pose = PoseAt(*at, m_now);
        if (at->hold > 0 && elapsed >= at->hold)
        {
            step.held_now = !at->held;
            at->held = true;
        }
        else if (at->hold == 0 && elapsed >= at->timeline.duration)
        {
            step.ended = true;
        }
        steps->push_back(step);
        at = step.ended ? m_entries.erase(at) : at + 1;
    }
}

bool Animator::Active() const
{
    return std::any_of(m_entries.begin(), m_entries.end(),
                       [](const Entry& entry) { return !entry.held; });
}

bool Animator::Held() const
{
    return std::any_of(m_entries.begin(), m_entries.end(),
                       [](const Entry& entry) { return entry.held; });
}

bool Animator::Any() const
{
    return !m_entries.empty();
}

int64_t Animator::NextWake(int64_t now) const
{
    int64_t next = -1;
    for (const Entry& entry : m_entries)
    {
        if (entry.held)
        {
            continue;
        }
        int64_t at = entry.start + entry.timeline.duration;
        if (entry.hold > 0)
        {
            at = std::min(at, entry.start + entry.hold);
        }
        if (at > now && (next < 0 || at < next))
        {
            next = at;
        }
    }
    return next;
}

bool Animator::FrameDone(bool ran, int64_t took, std::vector<Step>* ended)
{
    const bool holding = std::any_of(m_entries.begin(), m_entries.end(),
                                     [](const Entry& entry) { return entry.hold > 0; });
    if (!ran || holding || m_entries.empty() || took < BudgetFrameMs)
    {
        m_slow = 0;
        return false;
    }
    if (++m_slow < BudgetSlowFrames)
    {
        return false;
    }
    ++m_budget_ends;
    EndAll(ended);
    return true;
}

uint64_t Animator::BudgetEnds() const
{
    return m_budget_ends;
}

void Spinner::SetReduceMotion(bool reduce)
{
    m_reduce = reduce;
}

void Spinner::SetHold(int64_t ms)
{
    m_hold = std::max<int64_t>(ms, 0);
}

void Spinner::Start(int64_t now)
{
    m_started = true;
    m_reported = false;
    m_start = now;
}

void Spinner::End()
{
    m_started = false;
}

int64_t Spinner::Elapsed(int64_t now) const
{
    const int64_t elapsed = std::max<int64_t>(now - m_start, 0);
    return m_hold > 0 && !m_reduce ? std::min(elapsed, m_hold) : elapsed;
}

bool Spinner::Running(int64_t now) const
{
    if (!m_started)
    {
        return false;
    }
    return (m_hold > 0 && !m_reduce) || Elapsed(now) < Duration;
}

uint32_t Spinner::Frame(int64_t now) const
{
    return m_reduce ? 0 : static_cast<uint32_t>(Elapsed(now) / FrameMs % Frames);
}

int64_t Spinner::NextWake(int64_t now) const
{
    if (!Running(now))
    {
        return -1;
    }
    const int64_t elapsed = Elapsed(now);
    if (m_hold > 0 && !m_reduce)
    {
        return elapsed >= m_hold ? -1
                                 : m_start + std::min(m_hold, (elapsed / FrameMs + 1) * FrameMs);
    }
    return m_start + (m_reduce ? Duration : std::min(Duration, (elapsed / FrameMs + 1) * FrameMs));
}

bool Spinner::HoldDue(int64_t now) const
{
    return m_started && m_hold > 0 && !m_reduce && !m_reported && now - m_start >= m_hold;
}

bool Spinner::TakeHeld(int64_t now)
{
    if (!HoldDue(now))
    {
        return false;
    }
    m_reported = true;
    return true;
}

} // namespace FeatherOS::Desktop::Wm
