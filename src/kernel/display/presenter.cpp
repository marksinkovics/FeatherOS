#include "kernel/display/presenter.h"

namespace FeatherOS::Display
{
namespace
{

bool Empty(const Rect& rect)
{
    return rect.width == 0 || rect.height == 0;
}

} // namespace

Rect Join(const Rect& first, const Rect& second)
{
    if (Empty(first))
    {
        return Empty(second) ? Rect{} : second;
    }
    if (Empty(second))
    {
        return first;
    }
    const uint32_t left = first.x < second.x ? first.x : second.x;
    const uint32_t top = first.y < second.y ? first.y : second.y;
    const uint64_t first_right = static_cast<uint64_t>(first.x) + first.width;
    const uint64_t second_right = static_cast<uint64_t>(second.x) + second.width;
    const uint64_t first_bottom = static_cast<uint64_t>(first.y) + first.height;
    const uint64_t second_bottom = static_cast<uint64_t>(second.y) + second.height;
    const uint64_t right = first_right > second_right ? first_right : second_right;
    const uint64_t bottom = first_bottom > second_bottom ? first_bottom : second_bottom;
    return {left, top, static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top)};
}

void Presenter::Attach(Backend* backend)
{
    backend_ = backend;
    pending_ = false;
    presented_ = false;
    damage_ = {};
    period_ms_ = backend == nullptr ? 0 : (backend->FramePeriodMicros() + 999) / 1000;
}

void Presenter::Submit(const Rect& rect, uint64_t now_ms)
{
    if (backend_ == nullptr || Empty(rect))
    {
        return;
    }
    damage_ = Join(pending_ ? damage_ : Rect{}, rect);
    pending_ = true;
    if (period_ms_ == 0 || !presented_ || now_ms - last_ms_ >= period_ms_)
    {
        PresentPending(now_ms);
    }
}

bool Presenter::FlushIfDue(uint64_t now_ms)
{
    if (!pending_)
    {
        return true;
    }
    if (presented_ && now_ms - last_ms_ < period_ms_)
    {
        return false;
    }
    PresentPending(now_ms);
    return true;
}

void Presenter::Flush()
{
    if (pending_)
    {
        PresentPending(last_ms_);
    }
}

bool Presenter::Pending() const
{
    return pending_;
}

void Presenter::PresentPending(uint64_t now_ms)
{
    const Rect rect = damage_;
    pending_ = false;
    damage_ = {};
    last_ms_ = now_ms;
    presented_ = true;
    backend_->Present(rect);
}

} // namespace FeatherOS::Display
