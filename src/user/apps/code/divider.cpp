#include "divider.h"

#include "user/ui/layout.h"

namespace FeatherOS::CodeApp
{

PanelDivider::PanelDivider(std::function<void(int32_t)> on_drag) : m_on_drag(std::move(on_drag))
{
    SetRole(UI::Role::Separator);
    SetPointerShape(UI::PointerId::ResizeVertical);
    SetLabel("Resize bottom panel");
}

void PanelDivider::SetOnPress(std::function<void()> on_press)
{
    m_on_press = std::move(on_press);
}

UI::Size PanelDivider::Measure(int32_t available_width)
{
    return {available_width == UI::Unbounded ? 0 : available_width, Px(Height)};
}

void PanelDivider::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const UI::Rectangle bounds = Bounds();
    if (m_dragging || Hovered())
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, context.theme.accent_soft);
    }
}

bool PanelDivider::StateAffectsPaint() const
{
    return true;
}

int32_t PanelDivider::WindowY(const UI::PointerEvent& event) const
{
    int32_t y = event.position.y + Bounds().y;
    for (const UI::Widget* parent = Parent(); parent != nullptr; parent = parent->Parent())
    {
        y += parent->Bounds().y;
    }
    return y;
}

bool PanelDivider::OnPointer(const UI::PointerEvent& event)
{
    switch (event.kind)
    {
    case UI::PointerKind::Press:
        if (event.button != UI::Button::Left)
        {
            return false;
        }
        m_dragging = true;
        m_press_y = WindowY(event);
        if (m_on_press)
        {
            m_on_press();
        }
        Invalidate();
        return true;
    case UI::PointerKind::Move:
        if (!m_dragging || (event.buttons & static_cast<uint8_t>(UI::Button::Left)) == 0)
        {
            return false;
        }
        if (m_on_drag)
        {
            m_on_drag(m_press_y - WindowY(event));
        }
        return true;
    case UI::PointerKind::Release:
        if (event.button != UI::Button::Left || !m_dragging)
        {
            return false;
        }
        m_dragging = false;
        Invalidate();
        return true;
    case UI::PointerKind::Cancel:
        m_dragging = false;
        return false;
    default:
        return false;
    }
}

} // namespace FeatherOS::CodeApp
