#include "divider.h"

#include "../layout.h"

namespace FeatherOS::UI
{

Divider::Divider(Orientation orientation, std::function<void(int32_t)> on_drag)
    : m_orientation(orientation), m_on_drag(std::move(on_drag))
{
    SetRole(Role::Separator);
    const bool horizontal = orientation == Orientation::Horizontal;
    SetPointerShape(horizontal ? PointerId::ResizeVertical : PointerId::ResizeHorizontal);
    SetLabel(horizontal ? "Resize bottom panel" : "Resize side panel");
}

void Divider::SetOnPress(std::function<void()> on_press)
{
    m_on_press = std::move(on_press);
}

void Divider::SetOnRelease(std::function<void()> on_release)
{
    m_on_release = std::move(on_release);
}

void Divider::SetOnDoubleClick(std::function<void()> on_double_click)
{
    m_on_double_click = std::move(on_double_click);
}

Size Divider::Measure(int32_t available_width)
{
    if (m_orientation == Orientation::Vertical)
    {
        return {Px(Thickness), 0};
    }
    return {available_width == Unbounded ? 0 : available_width, Px(Thickness)};
}

void Divider::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle bounds = Bounds();
    if (m_dragging || Hovered())
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, context.theme.accent_soft);
    }
}

bool Divider::StateAffectsPaint() const
{
    return true;
}

int32_t Divider::WindowCoordinate(const PointerEvent& event) const
{
    const bool horizontal = m_orientation == Orientation::Horizontal;
    int32_t value = horizontal ? event.position.y + Bounds().y : event.position.x + Bounds().x;
    for (const Widget* parent = Parent(); parent != nullptr; parent = parent->Parent())
    {
        value += horizontal ? parent->Bounds().y : parent->Bounds().x;
    }
    return value;
}

int32_t Divider::Moved(const PointerEvent& event) const
{
    const int32_t now = WindowCoordinate(event);
    return m_orientation == Orientation::Horizontal ? m_press - now : now - m_press;
}

bool Divider::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Press:
        if (event.button != Button::Left)
        {
            return false;
        }
        if (event.click_count >= 2 && m_on_double_click)
        {
            m_dragging = false;
            m_on_double_click();
            Invalidate();
            return true;
        }
        m_dragging = true;
        m_press = WindowCoordinate(event);
        if (m_on_press)
        {
            m_on_press();
        }
        Invalidate();
        return true;
    case PointerKind::Move:
        if (!m_dragging || (event.buttons & static_cast<uint8_t>(Button::Left)) == 0)
        {
            return false;
        }
        if (m_on_drag)
        {
            m_on_drag(Moved(event));
        }
        return true;
    case PointerKind::Release:
        if (event.button != Button::Left || !m_dragging)
        {
            return false;
        }
        m_dragging = false;
        Invalidate();
        if (m_on_release)
        {
            m_on_release();
        }
        return true;
    case PointerKind::Cancel:
        m_dragging = false;
        return false;
    default:
        return false;
    }
}

} // namespace FeatherOS::UI
