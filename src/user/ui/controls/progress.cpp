#include "progress.h"

#include "../fade.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr int32_t BlockMilli = 320;
constexpr int32_t BlockStartMilli = -320;
// From -32% to +102.4%, the span of the prototype's translateX(-100%) to translateX(320%).
constexpr int32_t BlockTravelMilli = 1344;
constexpr int32_t StillStartMilli = 340;

} // namespace

ProgressBar::ProgressBar() : m_value(0), m_indeterminate(false)
{
    SetRole(Role::ProgressBar);
}

int32_t ProgressBar::Value() const
{
    return m_value;
}

void ProgressBar::SetValue(int32_t milli)
{
    const int32_t next = std::clamp(milli, 0, Full);
    if (next != m_value)
    {
        m_value = next;
        Invalidate();
        if (!m_indeterminate)
        {
            Notify(SemanticEvent::Value);
        }
    }
}

bool ProgressBar::Indeterminate() const
{
    return m_indeterminate;
}

void ProgressBar::SetIndeterminate(bool indeterminate)
{
    if (m_indeterminate == indeterminate)
    {
        return;
    }
    m_indeterminate = indeterminate;
    Invalidate();
    Notify(SemanticEvent::State);
    if (indeterminate && !ReduceMotion())
    {
        Animate();
    }
}

bool ProgressBar::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    if (m_indeterminate)
    {
        node->states |= Mask(State::Busy);
    }
    else
    {
        node->has_range = true;
        node->number = m_value;
        node->minimum = 0;
        node->maximum = Full;
    }
    return true;
}

Size ProgressBar::Measure(int32_t available_width)
{
    return {available_width == Unbounded ? Px(DefaultWidth) : available_width, Px(Height)};
}

bool ProgressBar::StateAffectsPaint() const
{
    return false;
}

bool ProgressBar::ShownOnScreen() const
{
    for (const Widget* widget = this; widget != nullptr; widget = widget->Parent())
    {
        if (!widget->Visible())
        {
            return false;
        }
    }
    return GetRoot() != nullptr;
}

// Returning false lets a hidden or reduced-motion bar drop out of the frame loop; painting it
// again asks for the loop back.
bool ProgressBar::OnAnimate(uint64_t)
{
    if (!m_indeterminate || ReduceMotion() || !ShownOnScreen())
    {
        return false;
    }
    Invalidate();
    return true;
}

void ProgressBar::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (m_indeterminate && !ReduceMotion())
    {
        Animate();
    }
    if (!Faded(*this))
    {
        PaintBar(canvas, context.theme, context.now_ms);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch)
               { PaintBar(scratch, context.theme, context.now_ms); });
}

void ProgressBar::PaintBar(Graphics::Canvas& canvas, const Theme& theme, uint64_t now_ms)
{
    const int64_t width = Bounds().width;
    const int32_t height = Px(Height);
    const Rectangle bar{0, 0, Bounds().width, height};
    canvas.FillRoundedRectangle(bar, height / 2, theme.line);
    int64_t left = 0;
    int64_t right = 0;
    if (m_indeterminate)
    {
        const int64_t start_milli =
            ReduceMotion() ? StillStartMilli
                           : BlockStartMilli +
                                 BlockTravelMilli * static_cast<int64_t>(now_ms % LoopMs) / LoopMs;
        left = width * start_milli / Full;
        right = left + width * BlockMilli / Full;
    }
    else
    {
        right = (width * m_value + Full / 2) / Full;
    }
    if (right <= left || right <= 0 || left >= width)
    {
        return;
    }
    // The fill is a pill of its own, as in the prototype; where it meets the bar's end it shares
    // the bar's cap.
    const int64_t from = std::max<int64_t>(left, 0);
    const int64_t to = std::min(right, width);
    canvas.FillRoundedRectangle(
        {static_cast<int32_t>(from), 0, static_cast<int32_t>(to - from), height}, height / 2,
        theme.accent);
}

} // namespace FeatherOS::UI
