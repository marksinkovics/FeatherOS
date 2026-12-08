#include "slider.h"

#include "../fade.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;

} // namespace

Slider::Slider() : m_minimum(0), m_maximum(100), m_step(1), m_value(0), m_dragging(false), m_grab(0)
{
    SetRole(Role::Slider);
}

int32_t Slider::Minimum() const
{
    return m_minimum;
}

int32_t Slider::Maximum() const
{
    return m_maximum;
}

void Slider::SetRange(int32_t minimum, int32_t maximum)
{
    m_minimum = minimum;
    m_maximum = std::max(minimum, maximum);
    SetValue(m_value);
    Notify(SemanticEvent::Value);
}

int32_t Slider::Step() const
{
    return m_step;
}

void Slider::SetStep(int32_t step)
{
    m_step = std::max(step, 1);
    SetValue(m_value);
    Notify(SemanticEvent::Value);
}

int32_t Slider::Value() const
{
    return m_value;
}

void Slider::SetValue(int32_t value)
{
    const int32_t next = Snap(value);
    if (next != m_value)
    {
        m_value = next;
        Invalidate();
        Notify(SemanticEvent::Value);
    }
}

void Slider::SetOnChanged(std::function<void(int32_t)> callback)
{
    m_on_changed = std::move(callback);
}

// The nearest step from the minimum, the maximum being a stop of its own.
int32_t Slider::Snap(int64_t value) const
{
    const int64_t clamped = std::clamp<int64_t>(value, m_minimum, m_maximum);
    const int64_t offset = clamped - m_minimum;
    const int64_t stepped = (offset + m_step / 2) / m_step * m_step;
    return static_cast<int32_t>(std::min<int64_t>(m_minimum + stepped, m_maximum));
}

// The value `steps` stops from the current one, up for a positive count; a value that is not on a
// step (the maximum) first goes to the step below or above it.
int32_t Slider::Moved(int64_t steps) const
{
    const int64_t offset = static_cast<int64_t>(m_value) - m_minimum;
    int64_t index = offset / m_step;
    if (steps < 0 && offset % m_step != 0)
    {
        ++steps;
    }
    index += steps;
    const int64_t value = static_cast<int64_t>(m_minimum) + index * m_step;
    return static_cast<int32_t>(std::clamp<int64_t>(value, m_minimum, m_maximum));
}

int32_t Slider::ThumbLeft() const
{
    const int64_t travel = std::max(0, Bounds().width - Px(ThumbSize));
    const int64_t span = static_cast<int64_t>(m_maximum) - m_minimum;
    if (span == 0)
    {
        return 0;
    }
    const int64_t offset = static_cast<int64_t>(m_value) - m_minimum;
    return static_cast<int32_t>((travel * offset + span / 2) / span);
}

int32_t Slider::ValueAt(int64_t left) const
{
    const int64_t travel = std::max(0, Bounds().width - Px(ThumbSize));
    const int64_t span = static_cast<int64_t>(m_maximum) - m_minimum;
    if (travel == 0)
    {
        return m_value;
    }
    const int64_t at = std::clamp<int64_t>(left, 0, travel);
    return Snap(m_minimum + (at * span + travel / 2) / travel);
}

Size Slider::Measure(int32_t available_width)
{
    return {available_width == Unbounded ? Px(DefaultWidth) : available_width, Px(Height)};
}

bool Slider::Focusable() const
{
    return true;
}

bool Slider::ShowsFocusRing() const
{
    return true;
}

int32_t Slider::FocusRadius() const
{
    return Px(RadiusSmall);
}

bool Slider::StateAffectsPaint() const
{
    return false;
}

void Slider::SetByUser(int32_t value)
{
    if (value == m_value)
    {
        return;
    }
    m_value = value;
    Invalidate();
    Notify(SemanticEvent::Value);
    if (m_on_changed)
    {
        const std::function<void(int32_t)> callback = m_on_changed;
        callback(m_value);
    }
}

bool Slider::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Press:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        const int64_t left = ThumbLeft();
        const bool on_thumb = event.position.x >= left && event.position.x < left + Px(ThumbSize);
        m_dragging = true;
        m_grab = on_thumb
                     ? Saturate(static_cast<int64_t>(event.position.x) - left - Px(ThumbSize) / 2)
                     : 0;
        if (!on_thumb)
        {
            SetByUser(ValueAt(static_cast<int64_t>(event.position.x) - Px(ThumbSize) / 2));
        }
        return true;
    }
    case PointerKind::Move:
        if (!m_dragging || (event.buttons & static_cast<uint8_t>(Button::Left)) == 0)
        {
            return false;
        }
        SetByUser(ValueAt(static_cast<int64_t>(event.position.x) - Px(ThumbSize) / 2 - m_grab));
        return true;
    case PointerKind::Release:
        if (event.button != Button::Left || !m_dragging)
        {
            return false;
        }
        m_dragging = false;
        return true;
    case PointerKind::Cancel:
        m_dragging = false;
        return false;
    default:
        return false;
    }
}

bool Slider::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if ((event.modifiers & blockers) != 0)
    {
        return false;
    }
    int32_t target;
    switch (event.code)
    {
    case KeyLeft:
    case KeyDown:
        target = Moved(-1);
        break;
    case KeyRight:
    case KeyUp:
        target = Moved(1);
        break;
    case KeyPageDown:
        target = Moved(-PageSteps);
        break;
    case KeyPageUp:
        target = Moved(PageSteps);
        break;
    case KeyHome:
        target = m_minimum;
        break;
    case KeyEnd:
        target = m_maximum;
        break;
    default:
        return false;
    }
    if (event.action != KeyAction::Release)
    {
        SetByUser(target);
    }
    return true;
}

bool Slider::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->has_range = true;
    node->number = m_value;
    node->minimum = m_minimum;
    node->maximum = m_maximum;
    node->step = m_step;
    node->actions |=
        AllowedActions(Mask(Action::Increment) | Mask(Action::Decrement) | Mask(Action::SetValue));
    return true;
}

bool Slider::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub == 0)
    {
        switch (action)
        {
        case Action::Increment:
            SetByUser(Moved(1));
            return true;
        case Action::Decrement:
            SetByUser(Moved(-1));
            return true;
        case Action::SetValue:
            SetByUser(Snap(value));
            return true;
        default:
            break;
        }
    }
    return Widget::Perform(sub, action, value, text);
}

void Slider::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintSlider(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintSlider(scratch, context.theme); });
}

void Slider::PaintSlider(Graphics::Canvas& canvas, const Theme& theme)
{
    const Rectangle bounds = Bounds();
    const int32_t height = Px(Height);
    const int32_t track_height = Px(TrackHeight);
    const int32_t thumb_size = Px(ThumbSize);
    const int32_t track_y = (height - track_height) / 2;
    const Rectangle track{0, track_y, bounds.width, track_height};
    const int32_t left = ThumbLeft();
    canvas.FillRoundedRectangle(track, track_height / 2, theme.line);
    if (canvas.Save())
    {
        canvas.ClipTo({0, 0, left + thumb_size / 2, height});
        canvas.FillRoundedRectangle(track, track_height / 2, theme.accent);
        canvas.Restore();
    }
    const int32_t inset = (height - thumb_size) / 2;
    const int32_t ring = Px(2);
    const Rectangle thumb{left, inset, thumb_size, thumb_size};
    canvas.FillRoundedRectangle(thumb, thumb_size / 2, theme.accent);
    canvas.FillRoundedRectangle(
        {left + ring, inset + ring, thumb_size - 2 * ring, thumb_size - 2 * ring},
        (thumb_size - 2 * ring) / 2, theme.text);
}

} // namespace FeatherOS::UI
